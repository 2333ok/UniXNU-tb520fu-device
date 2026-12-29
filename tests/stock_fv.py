"""Offline-only, unpatched lapis stock dispatch prefix. Never boot this FD."""
from pathlib import Path
import hashlib
import os
import re
import runpy
import sys
import struct
from uuid import UUID

import lapis_hob

PKG = Path('Platforms/Lenovo/tb520fuPkg')
FV = Path('Build/tb520fuPkg/DEBUG_CLANGPDB/FV')
REPORT = '468680b5-5d02-4944-80eb-3ccf13b593a1'
APRIORI = 'fc510ee7-ffdc-11d4-bd41-0080c73c8881'


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def audit(root):
    ref = root/'repos/SteamOS-ARM-Port-TB520FU'
    saved = root/'inputs/tb520fu'
    port = ref/'external-and-mods/tb520fu/uefi'
    for path, digest in [
        ('stock-inventory.json', '6c01a4a039a5aba8b92a2556559d9aed6d68a5658dea7ddb2e8d0d9d499dae44'),
        ('Platforms/Lenovo/tb520fuPkg/Include/APRIORI.inc',
         '9ee260bb6bb04118bed5a406c903a9cce0a39846f426a1e82988d1c667a719c5')]:
        check(hashlib.sha256((port/path).read_bytes()).hexdigest() == digest, path)
    args = sys.argv
    try:
        sys.argv = list(map(str, ['audit', ref, saved/'partitions/uefi_b.img',
                                  saved/'device-dump/live.dtb', '--xbl',
                                  saved/'partitions/xbl_config_b.img']))
        return runpy.run_path(str(Path(__file__).with_name('check_lapis_stock_ufs.py')))
    finally:
        sys.argv = args


def prepare(a):
    for name in a['names']:
        guid = a['stock'][name]['guid']
        d = Path('Binaries/tb520fu')/name
        d.mkdir(parents=True)
        (d/(name+'.efi')).write_bytes(a['images'][name])
        inf = f"""[Defines]
  INF_VERSION = 0x00010005
  BASE_NAME = {name}
  FILE_GUID = {guid}
  MODULE_TYPE = DXE_DRIVER
  VERSION_STRING = 1.0
[Packages]
  MdePkg/MdePkg.dec
[Binaries.AARCH64]
  PE32|{name}.efi|*
"""
        if a['stock'][name].get('depex_sha256'):
            dep, = [v for g, _, ss in a['modules'] if g == guid.lower() for t,v in ss if t == 19]
            (d/(name+'.depex')).write_bytes(dep)
            inf += f'  DXE_DEPEX|{name}.depex|*\n'
        (d/(name+'.inf')).write_text(inf)
    prefix = a['order']+'UFSDxe.inf\n'
    (PKG/'Include/APRIORI.inc').write_text(prefix+'}\n')
    (PKG/'Include/DXE.inc').write_text(prefix.split('{',1)[1])
    # Omit the boot manager, key observer and Qcom extras. No broad vendor switches.
    fdf = PKG/'tb520fu.fdf'
    text = fdf.read_text()
    start = text.index('  INF MdeModulePkg/Universal/SmbiosDxe')
    fdf.write_text(text[:start]+text[text.index('[FV.FVMAIN_COMPACT]'):])
    dsc = PKG/'tb520fu.dsc'
    platform = dsc.read_text().split('[Components]')[0]
    platform = platform.replace('  gUniXNUPkgTokenSpaceGuid.PcdUniXNUDeviceModel|"TB520FU"', '')
    drivers = re.findall(r'INF (Binaries/\S+)', prefix)
    dsc.write_text(platform+'[Components]\n'+''.join('  '+p+'\n' for p in drivers))


def regions(pkg):
    text = (pkg/'Library/MemoryMapLib/MemoryMapLib.c').read_text()
    rows = re.findall(r'^\s*\{"([^"]+)",\s*(0x\w+),\s*(0x\w+),', text, re.M)
    check(len(rows) == len(set(n for n, _, _ in rows)) > 0, 'duplicate or empty map')
    return {name: (int(addr, 16), int(size, 16)) for name, addr, size in rows}


def layout(local, ref, fd, fv):
    end = 0
    for start, size in sorted(local.values()):
        check(start >= end and size > 0 and (start | size) % 4096 == 0, 'overlap/alignment')
        end = start + size
    for name in ('UEFI_FD', 'UEFI_Stack', 'SEC_Heap', 'Sched_Heap', 'FV_Region', 'SMEM'):
        check(local[name] == ref[name], name+' mismatch')
    check(local['UEFI_FD'] == (0xa7100000, 0x300000) and fd == 0x300000, 'FD bounds')
    check(0 < fv <= local['FV_Region'][1], 'decompressed FV overflow')
    check(local['FD_Reserved'] == (0xa7000000, 0x100000), 'original SEC reservation')
    check(local['SMMU'] == (0x15000000, 0x200000), 'SMMU window')
    for addr, size in local.values():
        for base, length in ((0x1d84000, 0x3000), (0x177000, 0x1000)):
            check(addr+size <= base or addr >= base+length, 'unexpected UFS HCI/GCC mapping')
    check(local['Ramoops_Reserved'] == (0xa2000000, 0x400000), 'console/pmsg')
    check(sum(local['DXE_Heap']) <= 0xd3000000, 'rmtfs collision')
    return local['FV_Region'][1] - fv


def expected_ids(prefix):
    roots = [Path.cwd(), *map(Path, os.environ['PACKAGES_PATH'].split(':'))]
    ids = []
    for path in re.findall(r'INF (\S+\.inf)', prefix):
        inf = next(d/path for d in roots if (d/path).is_file())
        guid, = re.findall(r'^\s*FILE_GUID\s*=\s*([0-9A-Fa-f-]+)', inf.read_text(), re.M)
        ids.append(str(UUID(guid)))
    return ids


def dispatch(files, ids):
    check(len(ids) == 40 and len(set(ids)) == 40, 'duplicate or missing INF')
    check([g for g, _, _ in files] == [APRIORI, *ids, REPORT], 'unexpected FFS lineup')
    check(files[0][2] == [(25, b''.join(UUID(g).bytes_le for g in ids))], 'APRIORI drift')
    modules = {}
    for g, kind, sections in files[1:]:
        check(kind == (5 if not modules else 7), 'unexpected FFS type')
        name, = [v.decode('utf-16le').rstrip('\0') for t,v in sections if t == 21]
        pe, = [v for t,v in sections if t == 16]
        check(name not in modules and name not in ('Tb520fuKeyInputDxe','LapisWarm','LapisUfs',
              'IortDtDxe','BdsDxe'), 'duplicate/conflicting driver '+name)
        modules[name] = (g, pe, [v for t,v in sections if t == 19])
    return modules


def pushes(code):
    # Read PUSH operands, not opaque GUID-sized substrings of the DEPEX stream.
    i = 0
    while i < len(code):
        op = code[i]
        i += 1
        if op == 2:
            yield UUID(bytes_le=code[i:i+16])
            i += 16
        elif op == 8:
            check(i == len(code), 'DEPEX trailing data')
            return
        else:
            check(op in (3,4,5,6,7), 'unsupported DEPEX')
    raise ValueError('unterminated DEPEX')


def protocol_check(modules):
    # Shared constants in a PE may be consumers. Require the expected pair
    # without treating other hits (e.g. SDCC BlockIo) as duplicate producers.
    roots = [Path(d) for d in os.environ['PACKAGES_PATH'].split(':')]
    tokens = {}
    for path in ('QcomPkg/QcomPkg.dec', 'MdePkg/MdePkg.dec'):
        dec = next(d/path for d in roots if (d/path).is_file())
        for line in dec.read_text().splitlines():
            name, _, value = line.partition('=')
            if name.strip().endswith('ProtocolGuid'):
                nums = re.findall(r'0x[0-9a-fA-F]+', value)
                if len(nums) == 11:
                    tokens[name.strip()] = struct.pack('<IHH8B', *(int(n, 16) for n in nums))
    pairs = [
        ('gEfiClockProtocolGuid', 'ClockDxe', 'UFSDxe'),
        ('gQcomScmProtocolGuid', 'ScmDxeCompat', 'UFSDxe'),
        ('gEfiPlatformInfoProtocolGuid', 'PlatformInfoDxeDriver', 'UFSDxe'),
        ('gEfiDiskIoProtocolGuid', 'DiskIoDxe', 'PartitionDxe'),
        ('gEfiBlockIoProtocolGuid', 'DiskIoDxe', 'UFSDxe'),
        ('gEfiBlockIo2ProtocolGuid', 'PartitionDxe', 'UFSDxe'),
    ]
    for label, first, last in pairs:
        hits = [n for n, (_, pe, _) in modules.items() if tokens[label] in pe]
        check(first in hits and last in hits and hits.index(first) < hits.index(last), label)
        print('GUID', label, ','.join(hits))


def verify_handoff(a):
    fd = (FV/'SILICIUM_UEFI.fd').read_bytes()
    fv = (FV/'FVMAIN.Fv').read_bytes()
    board = lapis_hob.compiled_map((FV.parent/'AARCH64/Sec.efi').read_bytes(), fd)
    declared = regions(PKG)
    for name in ('UFS_HCI', 'UFS_GCC'):
        declared.pop(name)
    check(board == declared, 'compiled region list or range')
    lapis_hob.validate(a, board, FV.parent)
    spare = layout(board, regions(a['inc'].parent), len(fd), len(fv))
    print('Compiled SEC regions', len(board), 'SMMU present, UFS HCI/GCC absent')
    return len(fd), fv, spare


def verify(a):
    fd_size, fv, spare = verify_handoff(a)
    parse = runpy.run_path(str(a['script']))['files']
    files = list(parse(fv))
    modules = dispatch(files, expected_ids(a['order']+'UFSDxe.inf'))
    check([n for n in modules if n in a['names']] == a['names'], 'vendor order')
    for name in a['names']:
        guid, pe, deps = modules[name]
        item = a['stock'][name]
        check(guid == item['guid'].lower() and pe == a['images'][name], 'PE '+name)
        check([hashlib.sha256(d).hexdigest() for d in deps] ==
              ([item['depex_sha256']] if item.get('depex_sha256') else []), 'DEPEX '+name)
    # Replay the real APRIORI list without executing firmware. DXE can bypass
    # DEPEX here. A GUID in an earlier PE is NOT proof of an installed protocol.
    protocol_check(modules)
    prev = {}
    for name, (_, pe, deps) in modules.items():
        for dep in deps:
            for token in pushes(dep):
                hits = [n for n, blob in prev.items() if token.bytes_le in blob]
                if not hits:
                    check(name == 'PcdDxe' and str(token) == '13a3f0f6-264a-3ef0-f2e0-dec512342f34'
                          and token.bytes_le in pe, 'unmatched DEPEX '+name+' '+str(token))
                    hits = ['PcdDxe-self/APRIORI']
                print('PUSH', name, token, ','.join(hits))
        prev[name] = pe
    print('FD bytes', fd_size, 'FV bytes', len(fv), 'FV reserve remaining', spare)
    print('OFFLINE ONLY: 40 APRIORI entries, 28 original vendor modules, no BDS')
    print('Unresolved: XBL HOBs disabled, SID ownership, protocol publication, vendor init')


if __name__ == '__main__':
    mode, root = sys.argv[1:]
    root = Path(root).resolve()
    check(Path.cwd().is_relative_to(root/'build/tb520fu-dev') and Path.cwd().name == 'fv-work',
          'isolated dev workspace required')
    data = audit(root)
    if mode == 'prepare':
        prepare(data)
    elif mode == 'handoff':
        verify_handoff(data)
    elif mode == 'verify':
        verify(data)
    else:
        raise ValueError(mode)
