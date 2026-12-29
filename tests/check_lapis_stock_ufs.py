"""Read a saved lapis ELF in memory using the audited SteamOS 872db5c parser."""
import argparse
import hashlib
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
