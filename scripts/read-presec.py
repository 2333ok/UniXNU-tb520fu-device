#!/usr/bin/env python3
"""Check one LPS1 observation and correlate peers with offline declarations."""
import argparse
from pathlib import Path
import runpy
import re
import struct
import zlib

STATES = ('DENIED GEOMETRY INVALID CHANGED NONE MULTIPLE BYPASS FAULT ROUTE_ONLY '
          'DISABLED TRANSLATED SHARED MASKED GLOBAL_FAULT').split()
MDP = (0x1c00, 0x1c01, 0x1c04, 0x1c06)


def need(ok, message):
    if not ok:
        raise ValueError(message)


def decode(data, all_slots=False):
    need(len(data) == 1096 and data[:4] == b'LPS1', 'length or magic')
    v = struct.unpack('<274I', data)
    need(v[1] == len(data) and v[-1] == zlib.crc32(data[:-4]), 'CRC or size')
    _, _, epoch, el, state, cr, id0, id1, id2, fault = v[:10]
    need(state < len(STATES), 'unknown status')
    need(state >= 4, 'discard incomplete sample '+STATES[state])
    count, banks, pages = id0 & 255, id1 & 255, 2 << ((id1 >> 28) & 7)
    need(epoch and el in (1, 2) and not cr & 9 and id0 & (1 << 27)
         and 0 < count <= 128 and 2 <= banks <= 128 and id1 < 1 << 31
         and pages + banks <= 208 and max(v[5:10]) < 0xffffffff, 'geometry')
    slots = {}
    hits = []
    for i in range(128):
        m, t = v[17+2*i:19+2*i]
        if i >= count:
            need(not (m or t), 'unused tail')
        if m < 1 << 31:
            need(not t, 'invalid slot with route')
            continue
        sid, mask, kind, cb = m & 65535, (m >> 16) & 32767, (t >> 16) & 3, t & 255
        need(m != 0xffffffff and kind != 3 and (kind or cb < banks), 'bad slot')
        slots[i] = (sid, mask, kind, cb)
        if not (sid ^ 0x60) & ~mask:
            hits.append(i)
    missing = 0xffffffff
    first = hits[0] if hits else missing
    bank, peers, alias, ctl = missing, [], 0, v[16]

    def display(i):
        sid, mask = slots[i][:2]
        return any(not (sid ^ d) & ~mask for d in MDP)

    result = 'MULTIPLE' if hits else 'NONE'
    if len(hits) == 1:
        sid, mask, kind, cb = slots[first]
        alias = int(display(first))
        if kind:
            result = 'FAULT' if kind == 2 else 'BYPASS'
        else:
            bank = cb
            peers = [i for i, row in slots.items() if i != first and row[2:] == (0, cb)]
            result = ('ROUTE_ONLY' if ctl == missing else 'DISABLED' if not ctl & 1
                      else 'SHARED' if peers else 'MASKED' if mask else 'TRANSLATED')
    if bank == missing:
        need(ctl == missing, 'unexpected CB read')
    need(v[10:16] == (len(hits), first, bank, len(peers), sum(map(display, peers)), alias),
         'summary inconsistent with slots')
    need(STATES[state] == ('GLOBAL_FAULT' if fault else result), 'state inconsistent')
    rows = [f'epoch={epoch} EL{el} SID60={STATES[state]} hits={hits} '
            f'bank={bank if bank != missing else "-"} peers={peers} '
            f'ctl={ctl:08x} gfsr={fault:x}']
    return rows, [(i, *slots[i], display(i)) for i in (slots if all_slots else hits + peers)]


def extract(blob, epoch):
    need(0 < epoch <= 0xffffffff, 'invalid expected epoch')
    if len(blob) == 1096:
        data = blob
    else:
        recover = runpy.run_path(str(Path(__file__).with_name('read-lapis-log.py')))['recover']
        groups = recover(blob)
        need(len(groups) == 1, 'ambiguous boot records')
        _, _, frame = groups[0]
        match = re.fullmatch(rb'LAPIS PRESEC ([0-9a-f]{2192})\r\n', frame[31:])
        need(frame[5] == 48 and match, 'bad wrapper')
        data = bytes.fromhex(match[1].decode('ascii'))
        need(int(frame[14:30], 16) == struct.unpack_from('<I', data, 16)[0], 'status mismatch')
    need(struct.unpack_from('<I', data, 8)[0] == epoch, 'wrong capture epoch')
    return data


def report(data, catalog, all_slots=False):
    rows, relevant = decode(data, all_slots)
    for i, sid, mask, kind, bank, display in relevant:
        rows.append(f'slot={i} sid={sid:x} mask={mask:x} type={kind} '
                    f'cb={bank if not kind else "-"} LanaiMDP={display}')
        candidates = []
        for line in catalog:
            origin, start, other, path = line.split()
            if not (sid ^ int(start, 16)) & ~(mask | int(other, 16)):
                candidates.append(f'  {origin} {path}')
        rows.extend(sorted(set(candidates)) or ['  unknown'])
    return '\n'.join(rows)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('record', type=Path)
    parser.add_argument('catalog', type=Path)
    parser.add_argument('--epoch', required=True, type=lambda s: int(s, 0))
    parser.add_argument('--all-slots', action='store_true')
    args = parser.parse_args()
    print('Static candidates only. Live owner UNKNOWN. Takeover BLOCKED.')
    try:
        need(args.record.is_file() and args.record.stat().st_size <= 2097152, 'record size')
        need(args.catalog.is_file() and args.catalog.stat().st_size <= 65536, 'catalog size')
        print(report(extract(args.record.read_bytes(), args.epoch), args.catalog.read_text().splitlines(), args.all_slots))
    except (OSError, ValueError) as error:
        parser.error(str(error))
