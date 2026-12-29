"""Offline B-121/B-128 evidence checks. No PE loading, hardware or build actions."""
from pathlib import Path
from uuid import UUID
import hashlib
import runpy
import struct
import subprocess
import sys

import lapis_hob
import stock_fv as fv

check = fv.check
PARENT = (0x01d80000, 0x40000)
GCC = (0x177000, 0x1000)
SMMU = (0x15000000, 0x200000)
REGIONS = {'UFS_MEM_UFS': (0x1d84000, 0x3000), 'UFS_MEM_ICE': (0x1d88000, 0x18000)}
DEFER = {'SdccDxe', 'DiskIoDxe', 'PartitionDxe'}
ASYNC = {'IPCCDxe', 'Smp2pDxe', 'SSRDxe'}

# Reviewed lookup sites (UFSDxe file offsets) and matching GUIDs in earlier PEs.
# Each row is an observed dependency candidate, not a proof of publication.
LOOKUPS = {
    'HWIODxeDriver': (0x1e1f8, 0x6058),
    'HALIOMMU': (0x1e258, 0xb068),
    'ClockDxe': (0x1e1e8, 0x20068),
    'PlatformInfoDxeDriver': (0x1e2e8, 0x6058),
    'NpaDxe': (0x1e318, 0x11058),
    'ShmBridgeDxeLA': (0x1e348, 0x7018),
    'ScmDxeCompat': (0x1e218, 0xb098),
    'EnvDxeEnhanced': (0x1e278, 0xf1c8),
}


def label(data, off):
    end = data.find(b'\0', off, off+128)
    check(0 < off < end, 'DAL name pointer')
    return data[off:end].decode('ascii')


def dal(data):
    """Pinned image uses file offsets equal to RVAs. No pointer dereference."""
    check(len(data) >= 0x40a18, 'short DAL image')
    key, base, size, preset, pos = struct.unpack_from('<5Q', data, 0x409f0)
    check(label(data, key) == 'UFS_MEM_UFS_2LANE_G5_REGS', 'DAL parent')
    check((base, size) == PARENT and preset == base, 'DAL parent extent')
    check(pos == 0x2b7a8, 'DAL child table')
    rows = {}
    for i in range(27):
        key, delta, length = struct.unpack_from('<3Q', data, pos+24*i)
        if not key:
            check(i == 26 and not delta and not length, 'DAL terminator')
            break
        name = label(data, key)
        check(name not in rows and name.startswith('UFS_MEM_'), 'DAL duplicate/name')
        check(0 < length <= size and delta <= size-length, 'DAL child extent')
        rows[name] = (base+delta, length)
    else:
        raise ValueError('missing DAL terminator')
    check(all(rows.get(k) == v for k, v in REGIONS.items()), 'DAL HCI/ICE')
    return rows


def covered(regions, target):
    a, n = target
    return any(b <= a and a+n <= b+length for b, length in regions.values())


def dal_policy(data):
    # Fixed DAL property directory in the B-121 image. Decode values, not pointers.
    base = 0x28650
    check(len(data) >= base + 0x128, 'short DAL properties')
    length, strings, _, _, _, count = struct.unpack_from('<6I', data, base)
    check((length, strings, count) == (0x128, 0x38, 4), 'DAL directory')
    devices = [struct.unpack_from('<II', data, base+24+i*8) for i in range(count)]
    matches = [off for device, off in devices if device == 0x02000070]
    check(matches == [0xcc], 'HWIO directory')
    start = base + matches[0]
    kind, index, policy, value, end = struct.unpack_from('<5I', data, start)
    check((kind, index, policy, end) == (0x1280000c, 0, 0x02800014, 0xff00ff00),
          'HWIO properties')
    check(label(data, base+strings+12) == 'BaseMap' and
          label(data, base+strings+20) == 'AlwaysMap', 'HWIO property names')
    check(value in (0, 1), 'AlwaysMap value')
    return value


def registers(tree):
    def get(*args):
        return subprocess.check_output(['fdtget', *args[:1], tree, *args[1:]], text=True).strip()

    result = {}
    for child in get('-l', '/soc/registermap').splitlines():
        path = '/soc/registermap/' + child
        name = get('-ts', path, 'MemLabel')
        hi, lo, sn, size = [int(v, 16) for v in get('-tx', path, 'reg').split()]
        check(name not in result and not hi and not sn and size > 0, 'registermap row')
        result[name] = (lo, size)
    check(len(result) == 14, 'registermap count')
    return result


def blockers(board, published, parsed):
    # Even a complete static map is never permission to access the controller.
    result = ['DMA ownership unknown']
    if not published:
        result.append('no HALIOMMU protocol')
    elif not parsed:
        result.append('IORT initialization unconfirmed')
    for name, span in {**REGIONS, 'GCC': GCC, 'SMMU': SMMU}.items():
        if not covered(board, span):
            result.append(name + ' not statically covered')
    return result


def gaps(modules, drop):
    check(set(drop) <= modules.keys() and 'UFSDxe' not in drop, 'invalid exclusions')
    earlier, missing = {}, []
    for name, (_, pe, deps) in modules.items():
        if name in drop:
            continue
        for dep in deps:
            for guid in fv.pushes(dep):
                if name == 'PcdDxe' and str(guid) == '13a3f0f6-264a-3ef0-f2e0-dec512342f34':
                    continue
                if not any(guid.bytes_le in b for b in earlier.values()):
                    missing.append((name, str(guid)[:8]))
        if name == 'UFSDxe':
            for provider, (src, dst) in LOOKUPS.items():
                token = pe[src:src+16]
                if len(token) != 16 or earlier.get(provider, b'')[dst:dst+16] != token:
                    missing.append((name, provider))
        earlier[name] = pe
    return missing


def replay(modules, names):
    check(len(names) == 28 and set(names) <= modules.keys(), 'vendor set')
    for drop in (set(), {'SdccDxe'}, DEFER, DEFER | ASYNC):
        check(not gaps(modules, drop), 'unexpected candidate gap')
        print('Vendor count', len(names)-len(drop), 'static probes only, deferred', sorted(drop))
    for provider in LOOKUPS:
        check(('UFSDxe', provider) in gaps(modules, {provider}), 'lost runtime probe')
    for remove, dependent, prefix in [('SmemDxe', 'DALSys', 'f4e5c7d0'),
                                      ('SPMI', 'PmicDxe', 'fa5f306b'),
                                      ('DALTLMM', 'I2C', 'ad9aec18')]:
        check((dependent, prefix) in gaps(modules, {remove}), 'lost DEPEX probe')
    print('8 lookup and 3 DEPEX omission controls PASS')


def main(root, tree):
    work = root/'build/tb520fu-dev/B121-stock/fv-work'
    check(Path.cwd() == work, 'run via tests/ufs_config/audit.sh')
    a = fv.audit(root)
    fv.verify(a)
    fd = (fv.FV/'SILICIUM_UEFI.fd').read_bytes()
    check(hashlib.sha256(fd).hexdigest() ==
          'f386798f715f0f75ed1d7edd305f7b49ffce3d8211124046b75ef0ec42de8fca', 'B-121 FD')
    board = lapis_hob.compiled_map((fv.FV.parent/'AARCH64/Sec.efi').read_bytes(), fd)
    check(len(board) == 48 and board.get('SMMU') == SMMU, 'compiled memory table')
    stock = registers(tree)
    check(stock.items() <= board.items(), 'XBL versus SEC register map')
    print('XBL 14 register ranges match 48-entry SEC/FD table')
    for a0, n in (PARENT, GCC, (0x16f1000, 4096), (0x16e1100, 4096)):
        check(all(b+m <= a0 or a0+n <= b for b, m in board.values()), 'unexpected overlap')
    files = runpy.run_path(str(a['script']))['files']
    modules = fv.dispatch(list(files((fv.FV/'FVMAIN.Fv').read_bytes())),
                          fv.expected_ids(a['order']+'UFSDxe.inf'))
    rows = dal(modules['DALSys'][1])
    check(dal_policy(modules['DALSys'][1]) == 1, 'DAL AlwaysMap changed')
    check(struct.unpack_from('<2Q', modules['HWIODxeDriver'][1], 0x60d0) ==
          (0x10000, 0x13ec), 'HWIO dispatch')
    ops = struct.unpack_from('<9Q', modules['HALIOMMU'][1], 0xb0d0)
    check((ops[0], ops[8], ops[2]) == (0x15e8, 0x2098, 0x16e8), 'IOMMU dispatch')
    print('DAL child count', len(rows), 'HCI/ICE extents verified')
    replay(modules, a['names'])
    glink = UUID('3bfcf64d-00cd-41cb-bea5-a76c3a243ded').bytes_le
    pe, = [data for guid, _, ss in a['modules']
           if guid == '7942a7eb-b7d5-4e2e-b908-831e4de55b58'
           for kind, data in ss if kind == 16]
    check(pe[0xd068:0xd078] == glink and 'GlinkDxe' not in modules, 'Glink provider')
    check(all(glink in modules[n][1] for n in ('ClockDxe', 'SSRDxe')), 'Glink consumers')
    order = (a['inc']/'APRIORI.inc').read_text()
    check(order.index('/UFSDxe.inf') < order.index('/GlinkDxe.inf'), 'SteamOS order')
    # Pin the ADRP/ADD, InstallMultipleProtocolInterfaces load and BLR sequence
    # checked in the saved image. Do not invoke it or assume dispatch succeeded.
    check(struct.unpack_from('<I', pe, 0x152c)[0] == 0x90000061 and
          struct.unpack_from('<I', pe, 0x1534)[0] == 0x9101a021 and
          struct.unpack_from('<I', pe, 0x1548)[0] == 0xf940a508 and
          struct.unpack_from('<I', pe, 0x1550)[0] == 0xd63f0100, 'Glink publication site')
    print('GlinkDxe outside prefix; Clock and SSR paths unresolved')
    print('OFFLINE ONLY. Runtime blocked:', ', '.join(blockers(board, True, False)))


if __name__ == '__main__':
    main(Path(sys.argv[1]).resolve(), Path(sys.argv[2]).resolve())
