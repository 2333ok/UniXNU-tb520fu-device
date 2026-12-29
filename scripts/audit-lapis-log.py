#!/usr/bin/env python3
"""Audit a saved single-boot LPR2 export. Never grants DMA ownership."""
import argparse
from pathlib import Path
import re
import runpy

recover = runpy.run_path(str(Path(__file__).with_name('read-lapis-log.py')))['recover']


def require(ok, reason):
    if not ok:
        raise ValueError(reason)


def audit(blob):
    groups = recover(blob)
    require(len(groups) == 1, 'ambiguous boot records')
    offset, good, frame = groups[0]
    require(frame[5] == 48, 'truncated report')
    text = frame[31:].decode('ascii')
    lines = [x for x in text.split('\r\n') if x]
    require(lines and lines[0] in ('SYNTHETIC',
            'TB520FU   /   UFS read-only diagnostic     Continue in 8 seconds'), 'source')
    source = 'simulation' if lines.pop(0) == 'SYNTHETIC' else 'export (boot identity unknown)'
    info = [f'{source} offset={offset} crc={good}/3']
    issues = []

    def take(prefix, names=''):
        require(lines and lines[0].startswith('LAPIS '+prefix+' '), 'expected '+prefix)
        tokens = lines.pop(0)[len(prefix)+7:].split()
        keys = names.split()
        require(len(tokens) == len(keys)+1, prefix+' fields')
        values = []
        for key, token in zip(keys, tokens[1:]):
            require(re.fullmatch(key+'=[0-9a-f]{1,16}', token), prefix+' '+key)
            values.append(int(token.split('=')[1], 16))
        return tokens[0], values

    def raw(prefix, names, label='raw'):
        label_seen, values = take(prefix, names)
        require(label_seen == label and max(values) <= 0xffffffff, prefix+' invalid')
        return values

    def exact(line):
        require(lines and lines.pop(0) == 'LAPIS '+line, 'expected '+line)

    def snapshot(phase):
        exact('MMIO '+phase)
        if lines[:1] == ['LAPIS HCI SKIP_MAP']:
            lines.pop(0)
            issues.append(phase+' HCI SKIP_MAP')
        else:
            power, *branches = raw('GCC', 'gdsc axi ahb aggr')
            hci, h = take('HCI', 'cap ver hce hcs')
            irq, ie = raw('IRQ', 'is ie')
            q = raw('QUEUE', 'db tm run tmrun mcq')
            info.append(f'{phase} HCI={hci} queue={q} is={irq:x} ie={ie:x}')
            if hci != 'STOPPED_READY':
                issues.append(phase+' HCI '+hci)
            elif not (power >= 1 << 31 and all(v & 3 and (v < 1 << 31 or v & 2)
                      for v in branches) and max(power, *branches, *h, irq) < 0xffffffff
                      and h[2] & 1 and h[3] & 15 == 15 and not (irq & 0x71880 or ie or any(q))):
                issues.append(phase+' inconsistent HCI')
        if lines[:1] == ['LAPIS SMMU SKIP_MAP']:
            lines.pop(0)
            issues.append(phase+' SMMU SKIP_MAP')
            return None
        cr, i0, i1, i2, faults = raw('SMMU', 'cr id0 id1 id2 gfsr')
        state, route = take('SID60', 'matches slot smr s2cr')
        n, slot, smr, s2cr = route
        valid, ctl, peers, users, top = raw('CB', 'valid ctl peers topusers topctl')
        info.append(f'{phase} SID60={state} slot={slot:x} smr={smr:x} s2cr={s2cr:x} '
                    f'ctl={ctl:x} peers={peers} gfsr={faults:x}')
        count, banks = i0 & 255, i1 & 255
        pages = 2 << ((i1 >> 28) & 7)
        bank = s2cr & 255
        if state != 'TRANSLATED':
            issues.append(phase+' '+state)
        elif not (not (cr & 9 or faults or peers or (s2cr & 0x30000))
                  and i0 & (1 << 27) and i1 < 1 << 31 and 2 <= banks <= 128
                  and pages <= 128 and pages+banks <= 208 and bank < banks
                  and n == 1 and slot < count <= 128 and 1 <= valid <= count
                  and smr == 0x80000060 and ctl & 1 and max(i2, ctl, top, s2cr) < 0xffffffff
                  and ((users == 1 and top == ctl) if bank == banks-1 else users < valid)):
            issues.append(phase+' inconsistent SID60 or fault')
        return cr, i0, i1, i2, state, route, valid, ctl, peers, users, top

    exact('DIAG v1 hex')
    skip = lines[:1] == ['LAPIS MMIO SKIP']
    if skip:
        lines.pop(0)
        issues.append('MMIO SKIP')
    else:
        before = snapshot('before')
    media = []
    while lines and lines[0].startswith('LAPIS LU0 '):
        media.append(take('LU0', 'block last align present ro'))
    if lines and lines[0].startswith('LAPIS BIO ERROR '):
        _, (error,) = take('BIO', 'status')
        issues.append(f'BIO ERROR {error:x}')
    else:
        paths, unknown = raw('BIO', 'paths unknown', 'scan')
        if paths != 1 or unknown or len(media) != 1:
            issues.append('no unique LU0')
        else:
            kind, (block, last, align, present, ro) = media[0]
            if (kind not in ('QCOM', 'UFS') or block != 4096 or last != 60884991
                    or align > block or align & (align-1) or present != 1 or ro > 1):
                issues.append('LU0 geometry')
        if lines[:1] != ['LAPIS UFSDXE FV_CALLBACK_MATCH files=1 owners=1']:
            issues.append('UFSDXE unconfirmed')
        require(lines and lines.pop(0).startswith('LAPIS UFSDXE '), 'UFSDXE')
        if lines[:1] == ['LAPIS READ SKIP']:
            lines.pop(0)
            issues.append('READ SKIP')
        else:
            if not skip and snapshot('after') != before:
                issues.append('route or context changed')
            if lines and lines[0].startswith('LAPIS READ ERROR '):
                _, (error,) = take('READ', 'status')
                issues.append(f'READ ERROR {error:x}')
            else:
                exact('READ OK LBA1')
                if lines[:1] != ['LAPIS GPT HEADER_OK']:
                    issues.append('GPT invalid')
                take('GPT')
    result, (status,) = take('RESULT', 'status')
    require(not lines and status == int(frame[14:30], 16), 'status mismatch or trailing data')
    if result != 'OK' or status:
        issues.append(f'RESULT {result} {status:x}')
    return info, issues


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('console', type=Path)
    path = parser.parse_args().console
    print('DMA ownership UNKNOWN. Takeover BLOCKED.')
    try:
        require(path.is_file() and path.stat().st_size <= 2097152, 'expected file <= 2 MiB')
        details, problems = audit(path.read_bytes())
    except (OSError, ValueError) as error:
        parser.error(str(error))
    print(*details, sep='\n')
    print('Observations:', ', '.join(problems) or 'consistent pair only')
    raise SystemExit(int(bool(problems)))
