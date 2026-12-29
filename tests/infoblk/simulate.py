"""Boot only the synthetic fixture in QEMU virt, no stock image or tablet."""
from pathlib import Path
import subprocess
import struct
import runpy
import sys
import tempfile
import time

out, tools = map(Path, sys.argv[1:])
# B-121 parser and an independent little-endian model check the C output.
lib = runpy.run_path(str(Path(__file__).resolve().parents[1]/'lapis_hob.py'))
data = subprocess.check_output([out/'host', 'x'])
base, stream, before, after = struct.unpack('<Q40s4096s4096s', data)
if not base or base % 4096 or lib['check_hobs'](stream, {lib['INFO']: base}):
    raise ValueError('unexpected private GUID HOB')
expected = bytearray(4096)
struct.pack_into('<4sIQ', expected, 0, b'IBlk', 0x10010, base+0x5d8)
struct.pack_into('<14s', expected, 0x5d8, b'lapis-private')
if before != expected:
    raise ValueError('unexpected initial page')
struct.pack_into('<Q', expected, 0x70, 0x1122334455667788)
struct.pack_into('<Q', expected, 0x98, 0x8877665544332211)
if after != expected:
    raise ValueError('unexpected writeback')
print('B-121 GUID HOB and full page comparison PASS')
log = out/'serial.log'
with tempfile.TemporaryDirectory(dir=out) as temp:
    image = Path(temp)/'test.fat'
    with image.open('xb') as f:
        f.truncate(64*1024**2)
    for tool, *args in [('mformat','::'), ('mmd','::/EFI','::/EFI/BOOT'),
                        ('mcopy',out/'InfoBlk.efi','::/EFI/BOOT/BOOTAA64.EFI')]:
        subprocess.run([tool, '-i', image, *args], check=True)
    cmd = [tools/'bin/qemu-system-aarch64', '-M','virt','-cpu','cortex-a72','-m','768',
           '-bios',tools/'share/AAVMF/AAVMF_CODE.fd','-nodefaults','-nic','none',
           '-display','none','-monitor','none','-serial','file:'+str(log),'-no-reboot',
           '-drive',f'file={image},if=none,id=h,format=raw,readonly=on',
           '-device','virtio-blk-pci,drive=h,bootindex=1']
    with (out/'qemu.log').open('wb') as err, subprocess.Popen(
            cmd, stdout=subprocess.DEVNULL, stderr=err) as vm:
        try:
            deadline = time.monotonic()+60
            while time.monotonic() < deadline:
                text = log.read_bytes() if log.exists() else b''
                if b'LAPIS PRIVATE INFOBLK FAIL' in text:
                    raise RuntimeError('fixture rejected')
                if b'LAPIS PRIVATE INFOBLK PASS' in text:
                    print('AAVMF private InfoBlk PASS')
                    break
                if vm.poll() is not None:
                    raise RuntimeError('QEMU exited early')
                time.sleep(.1)
            else:
                raise RuntimeError('missing serial verdict')
        finally:
            if vm.poll() is None:
                vm.terminate()
