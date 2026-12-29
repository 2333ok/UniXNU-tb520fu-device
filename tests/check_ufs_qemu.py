"""Host-only AAVMF UFS test. Both the boot helper and LUN 0 are read-only."""
import argparse
from pathlib import Path
import subprocess
import tempfile
import time

parser = argparse.ArgumentParser(description=__doc__)
parser.add_argument('output', type=Path)
parser.add_argument('image', type=Path)
parser.add_argument('--qemu', default='qemu-system-aarch64')
parser.add_argument('--bios', default='/usr/share/AAVMF/AAVMF_CODE.fd')
parser.add_argument('--diag-test', action='store_true')
parser.add_argument('--report',choices=('ok','missing'))
a = parser.parse_args()
image = a.image.resolve()
out = a.output.resolve()
if not image.is_file() or image.name != 'menu.sim' or image.stat().st_size != 60884992*4096 or ',' in str(image)+str(out):
    raise ValueError('expected B-112 probe/menu.sim')
with tempfile.TemporaryDirectory(dir=out) as temp:
    helper = Path(temp)/'helper.fat'
    with helper.open('xb') as f:
        f.truncate(64*1024**2)
    for tool, *args in [('mformat','::'), ('mmd','::/EFI','::/EFI/BOOT'),
                        ('mcopy',out/'Probe.efi','::/EFI/BOOT/BOOTAA64.EFI')]:
        subprocess.run([tool,'-i',helper,*args],check=True)
    log, trace = out/'ufs.log', out/'scsi.log'
    log.write_text("")
    cmd = [a.qemu,'-M','virt','-cpu','cortex-a72','-m','768','-bios',a.bios,
           '-nodefaults','-nic','none','-monitor','stdio','-display','none',
           '-serial','file:'+str(log),'-device','virtio-gpu-pci','-device','qemu-xhci',
           '-device','usb-kbd','-drive',f'file={helper},if=none,id=h,format=raw,readonly=on',
           '-device','virtio-blk-pci,drive=h,bootindex=1',
           '-drive',f'file={image},format=raw,if=none,id=img,readonly=on',
           '-device','ufs,id=u,serial=lapis','-device','ufs-lu,bus=u,drive=img,lun=0',
           '-trace','enable=ufs_exec_scsi_cmd,file='+str(trace),'-no-reboot']
    with subprocess.Popen(cmd,stdin=subprocess.PIPE,stdout=subprocess.DEVNULL,text=True) as vm:
        def wait(marker):
            end = time.monotonic()+70
            while time.monotonic() < end and vm.poll() is None:
                text = log.read_text(errors='replace') if log.exists() else ''
                if marker in text:
                    print(marker)
                    return
                if 'LAPIS VM STOP' in text:
                    break
                time.sleep(.1)
            raise RuntimeError(f'missing {marker}, inspect {log}')

        def send(key):
            vm.stdin.write(key+'\n')
            vm.stdin.flush()
        try:
            if a.report:
                wait('Console record appended')
                start = time.monotonic()
                picture = out/'report.png'
                if picture.exists():
                    raise RuntimeError('use a fresh report directory')
                time.sleep(1)
                send('screendump "' + str(out/'report.png') + '" -f png')
                wait('LAPIS REPORT CRC PASS')
                if time.monotonic()-start < 7 or not picture.read_bytes().startswith(b'\x89PNG'):
                    raise RuntimeError('missing screen or short dwell time')
                wait('LAPIS GPT HEADER_OK' if a.report == 'ok' else 'LAPIS READ SKIP')
                if log.read_text(errors='replace').count('LAPIS DIAG v1') != 1:
                    raise RuntimeError('expected exactly one report')
            for marker in ('LAPIS UFS LUN0 4096 PASS','LAPIS ESP RO PASS','LAPIS ESP BOOTAA64 PASS',
                           "default 0 'android'",'ui: graphics'):
                wait(marker)
            send('sendkey down')
            time.sleep(.8)
            send('sendkey ret')
            wait('LAPIS HANDOFF PASS')
            send('quit')
            if vm.wait(timeout=10):
                raise RuntimeError('VM failed')
        finally:
            if vm.poll() is None:
                vm.kill()
    if a.diag_test:
        text = log.read_text(errors='replace')
        expected = {'LAPIS DIAG PASS': 1, 'LAPIS MMIO SKIP': 7, 'LAPIS READ SKIP': 3,
                    'LAPIS UFSDXE UNCONFIRMED files=1 owners=0': 3,
                    'LAPIS UFSDXE FV_CALLBACK_MATCH files=1 owners=1': 1,
                    'LAPIS READ ERROR': 2, 'LAPIS GPT INVALID': 1, 'LAPIS GPT HEADER_OK': 1}
        for marker, count in expected.items():
            if text.count(marker) != count:
                raise RuntimeError(f'expected {count} instances of {marker}, inspect {log}')
        print('LAPIS DIAG PASS (seven cases, mock FV origin and error paths)')
    commands = trace.read_text().splitlines()
    prefix = 'ufs_exec_scsi_cmd slot 0, lun 0x0, opcode '
    capacity = commands.count(prefix+'0x25')
    reads = commands.count(prefix+'0x28')
    if capacity not in (1,2) or reads < 12 or reads+capacity != len(commands):
        raise RuntimeError('unexpected SCSI command trace')
    print(f'READ CAPACITY(10) {capacity}, READ(10) {reads}, no other commands')
