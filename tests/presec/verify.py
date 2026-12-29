"""Unpack the boot image and check actual SEC vectors and report contents."""
import json
import re
import struct
import sys
import subprocess
import zlib
from hashlib import sha256
from pathlib import Path
from uuid import UUID

sys.path.insert(0, str(Path('work/dev/scripts').resolve()))
from unixnu import ramdisk

build, img, dtb = map(Path,sys.argv[1:])
out = img.parent
tree = build/'fv-work/Build/tb520fuPkg/DEBUG_CLANGPDB'
sec = tree/'AARCH64/SiliciumPkg/Sec/Sec/OUTPUT'
symbols = (sec/'Sec.dll.map').read_text()
fd = (tree/'FV/SILICIUM_UEFI.fd').read_bytes()


def check(ok, reason):
    if not ok:
        raise ValueError(reason)


def symbol(name):
    values = {int(a,16) for a in re.findall(r'^([0-9a-f]+)\s+\w+\s+\d+\s+'+name+r'$', symbols, re.M)}
    check(len(values)==1, name)
    return values.pop()


def branch(addr):
    op = struct.unpack_from('<I',fd,addr)[0]
    check(op>>26==5, 'expected unconditional branch')
    return addr+(((op&0x3ffffff)^0x2000000)-0x2000000)*4


def unpack(path):
    data = path.read_bytes()
    size, ram = struct.unpack_from('<II',data,8)
    check(data[:8]==b'ANDROID!' and data[40:44]==bytes([4,0,0,0]) and not ram, 'v4')
    z = zlib.decompressobj(31)
    body = z.decompress(data[4096:4096+size], 0x1000000)
    check(z.eof and z.unused_data==dtb.read_bytes(), 'gzip or DTB')
    check(struct.unpack_from('<Q',body,16)[0]==len(body), 'arm64 span')
    return body


check(not any(s in symbols for s in ('ArmSmmuDetach','PlatformSecLib','ArmSmmuGr0Write')), 'detach linked')
check(branch(0)==symbol('_ModuleEntryPoint'), 'entry')
check(branch(symbol('SecVectorTable')+512)==symbol('LapisSync'), 'vector')
check(struct.unpack_from('<I',fd,symbol('LapisReadPC'))[0]==0xb9400009, 'probe load')
check(len(fd)==0x300000 and len((tree/'FV/FVMAIN.Fv').read_bytes())<=0x400000, 'FV sizing')
# GenFv rebases DIR64 literals to the FD load address. Include the
# literal used by MainEntryPoint when comparing executable sections.
pe = sec/'Sec.efi'
rebased = bytearray(pe.read_bytes())
relocs = subprocess.check_output(['llvm-readobj-18','--coff-basereloc',pe],text=True)
text_relocs = []
for entry in re.findall(r'Type: DIR64\s+Address: (0x[0-9a-fA-F]+)',relocs):
    i = int(entry,16)
    if 4096 <= i < 0xb000:
        target = struct.unpack_from('<Q',rebased,i)[0]
        text_relocs.append(target)
        struct.pack_into('<Q',rebased,i,0xa7100000+target)
check(text_relocs==[symbol('SecEntry')] and fd[4096:0xb000]==rebased[4096:0xb000], 'SEC code')
fv = (tree/'FV/FVMAIN.Fv').read_bytes()
check(fv.count((build/'LapisReport.efi').read_bytes())==1, 'driver')
check(UUID('0d35cd8e-97ea-4f9a-96af-0f0d89f76567').bytes_le not in fv, 'stock UFS')
check(UUID('8347db54-b023-4e29-a104-934373235a77').bytes_le in fd, 'handoff')
body = unpack(img)
prior = unpack(Path('build/B117/B116-diag.img'))
check(body[:304]==prior[:304] and body[304:304+len(fd)]==fd, 'BootShim or firmware')
payload = body[304+len(fd):]
check(payload.startswith(b'UNXNFAT1') and payload==prior[304+len(fd):], 'menu transport')
(out/'packed.bin').write_bytes(payload)
ramdisk.decode(out/'packed.bin',out/'decoded.fat')
check((out/'decoded.fat').read_bytes()==(out/'menu.fat').read_bytes(), 'FAT round trip')
report = json.loads((out/'boot.json').read_text())
check(report['image_sha256']==sha256(img.read_bytes()).hexdigest() and
      report['fd_sha256']==sha256(fd).hexdigest(), 'manifest')
print('SEC entry, sync guard, FD, reset-only FAT and DTB PASS')
