"""Read a saved lapis ELF in memory using the audited SteamOS 872db5c parser."""
import argparse
import hashlib
import json
import re
import struct
from pathlib import Path
import runpy
import subprocess
import uuid


def require(ok, label):
    if not ok:
        raise ValueError(label)


parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('steamos', type=Path)
parser.add_argument('uefi', type=Path)
parser.add_argument('dtb', type=Path)
parser.add_argument("--xbl", type=Path)
parser.add_argument("--dec", type=Path, nargs="+", default=[])
a = parser.parse_args()
script = a.steamos / 'scripts/prepare-tb520fu-uefi.py'
require(hashlib.sha256(script.read_bytes()).hexdigest() ==
        '376ee0b0349cdc48f34f0d08a146bb8c9d10f91b52abe976a576d386eba59f56', 'unexpected parser')
require(a.uefi.is_file() and a.uefi.stat().st_size <= 8*1024**2 and a.dtb.is_file(), 'saved inputs only')
elf = a.uefi.read_bytes()
require(hashlib.sha256(elf).hexdigest() ==
        '6c373fca1377fc4230a87a93da97c9dc0fbba7353d22b23f645cd3ea12ae0cad', 'unknown stock ELF')
modules = runpy.run_path(str(script))['volumes_from_elf'](elf)
sections, = [ss for guid, _, ss in modules if guid == '0d35cd8e-97ea-4f9a-96af-0f0d89f76567']
pe, = [payload for kind, payload in sections if kind == 16]
require(hashlib.sha256(pe).hexdigest() ==
        '6a38102a7c3c1e255f527ef01e7e1bf66ce315b8914f5b6305d8db8f53d56a1f', 'unexpected UFSDxe')
lu0 = uuid.UUID('860845c1-be09-4355-8bc1-30d64ff8e63a').bytes_le
lu1 = uuid.UUID('8d90d477-39a3-4a38-ab9e-586ff69ed051').bytes_le
require(lu0+lu1 in pe and bytes.fromhex('01041400') in pe, 'missing QcomPkg LU GUIDs or vendor node')


def prop(key):
    return [int(x, 16) for x in subprocess.check_output(
        ['fdtget', '-tx', a.dtb, '/soc/ufshc@1d84000', key], text=True).split()]


require(prop('reg')[:2] == [0x1d84000, 0x3000] and prop('iommus')[1:] == [0x60, 0], 'DT mismatch')
print('Saved UFSDxe SHA, LU0/LU1 table, vendor node template, DT HCI and SID PASS')

# Dispatch order is not a claim of transitive dependency. Check original
# module inputs (before any SteamOS changes) without writing any PE files.
port = a.steamos / 'external-and-mods/tb520fu/uefi'
manifest = json.loads((port/'stock-inventory.json').read_text())

def check_extent(data, name):
    # Partition images may include padding after the last file-backed segment.
    require(data.startswith(b'\x7fELF\x02\x01'), name+' ELF64 LE')
    off, = struct.unpack_from('<Q', data, 32)
    size, count = struct.unpack_from('<HH', data, 54)
    require(count and size == 56 and off+count*size <= len(data), name+' headers')
    end = max(sum(struct.unpack_from('<Q16xQ', data, off+i*size+8)) for i in range(count))
    require(end <= len(data) and hashlib.sha256(data[:end]).hexdigest() ==
            manifest['source']['stock'][name], name+' stock extent')
    print(name, end, 'MATCH')


check_extent(elf, 'uefi.elf')
if a.xbl:
    require(a.xbl.is_file() and a.xbl.stat().st_size <= 8*1024**2, 'saved XBL only')
    check_extent(a.xbl.read_bytes(), 'xbl_config.elf')
stock = {item['name']: item for item in manifest['stock_modules']}
inc = port/'Platforms/Lenovo/tb520fuPkg/Include'
order = (inc/'APRIORI.inc').read_text().split('UFSDxe.inf')[0]
names = re.findall(r'INF Binaries/tb520fu/(\w+)/', order)
expected = '''
EnvDxeEnhanced SmemDxe DALSys HWIODxeDriver
ChipInfo PlatformInfoDxeDriver HALIOMMU ULogDxe
IPCCDxe Smp2pDxe SSRDxe CmdDbDxe
PwrUtilsDxe NpaDxe RpmhDxe VcsDxe
ClockDxe ICBDxe ShmBridgeDxeLA ScmDxeCompat
DALTLMM I2C SPMI PmicDxe
DiskIoDxe PartitionDxe SdccDxe UFSDxe
'''.split()
require(names == expected, 'dispatch list changed')
images = {}
for name in names:
    item = stock[name]
    ss, = [ss for guid, _, ss in modules if guid == item['guid'].lower()]
    binary, = [v for t, v in ss if t == 16]
    images[name] = binary
    depex = [v for t, v in ss if t == 19]
    original = item.get('binary_patch', {}).get('input_sha256', item['pe_sha256'])
    match = hashlib.sha256(binary).hexdigest() == original
    require(match, name+' stock PE')
    require([hashlib.sha256(d).hexdigest() for d in depex] ==
            ([item['depex_sha256']] if item.get('depex_sha256') else []), name+' DEPEX')
    if name == 'UFSDxe':
        patch = item['binary_patch']
        rva = int(patch['rva'], 0)
        before = bytes.fromhex(patch['before'])
        nt, = struct.unpack_from('<I', binary, 60)
        count, = struct.unpack_from('<H', binary, nt+6)
        opt, = struct.unpack_from('<H', binary, nt+20)
        sections = [struct.unpack_from('<III', binary, nt+24+opt+i*40+12) for i in range(count)]
        pos, = [raw+rva-va for va, size, raw in sections if va <= rva and rva+len(before) <= va+size]
        require(binary[pos:pos+len(before)] == before, 'WLUN patch preimage')
    require(f'/{name}/{name}.inf' in (inc/'DXE.inc').read_text(), 'missing DXE '+name)
    print(name, 'MATCH' if match else 'DIFF', 'patch' if item.get('binary_patch') else '-',
          'TRUE' if depex == [b'\x06\x08'] else 'none' if not depex else 'expression', len(binary))
print('APRIORI vendor prefix', len(names), 'raw PE bytes', sum(map(len, images.values())))
# Match declared identifiers only. Presence does not establish call direction.
for path in a.dec:
    for line in path.read_text(errors='ignore').splitlines():
        if '=' not in line or 'Protocol' not in line:
            continue
        name, value = line.split('=', 1)
        words = re.findall(r'0x[0-9a-fA-F]+', value)
        if len(words) != 11:
            continue
        guid = struct.pack('<IHH8B', *(int(w,16) for w in words))
        if guid in pe:
            print(name.strip(), 'also in', ','.join(k for k,v in images.items() if guid in v and k!='UFSDxe'))
