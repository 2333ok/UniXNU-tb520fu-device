"""Exercise the ARM64 ESP menu in a VM with no network, no passthrough and a read-only disk."""
import argparse
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path
import subprocess
import time


def run(case):
    log = (opts.output / (case + '.log')).resolve()
    image = opts.plain if case == 'missing' else opts.probe
    if not image.is_file() or image.is_symlink() or image.name != 'menu.sim' or ',' in str(image.resolve()):
        raise ValueError('expected regular menu.sim')
    cmd = [opts.qemu, '-M', 'virt', '-cpu', 'cortex-a72', '-m', '768', '-bios', opts.bios,
           '-nodefaults', '-nic', 'none', '-monitor', 'stdio', '-display', 'none',
           '-serial', 'file:' + str(log), '-device', 'virtio-gpu-pci', '-device', 'qemu-xhci',
           '-device', 'usb-kbd', '-drive', f'file={image.resolve()},format=raw,if=none,id=img,readonly=on',
           '-device', 'virtio-blk-pci,drive=img,logical_block_size=4096,physical_block_size=4096',
           '-no-reboot']

    with subprocess.Popen(cmd, stdin=subprocess.PIPE, stdout=subprocess.DEVNULL, text=True) as vm:
        def wait_for(marker):
            until = time.monotonic() + 80
            while time.monotonic() < until:
                if log.exists() and marker in log.read_text(errors='replace'):
                    return
                if vm.poll() is not None:
                    break
                time.sleep(.1)
            raise RuntimeError(f'{case}: expected {marker}, inspect {log}')

        def send(command):
            vm.stdin.write(command + '\n')
            vm.stdin.flush()

        try:
            wait_for("default 0 'android'")
            wait_for('ui: graphics')
            if case == 'timeout':
                wait_for('timeout, booting default 0')
                wait_for('action: reset')
            elif case == 'shutdown':
                send('sendkey 3')
                wait_for('action: shutdown')
            else:
                send('sendkey down')
                time.sleep(.8)
                if case == 'handoff':
                    send('screendump "' + str(log.with_suffix('.png')) + '" -f png')
                    time.sleep(.4)
                send('sendkey ret')
                wait_for("boot: entry 'xnu'")
                wait_for('no loader protocol installed' if case == 'missing' else 'LAPIS HANDOFF PASS')
                wait_for('timeout -1 ms')
                send('quit')
            if vm.wait(timeout=10):
                raise RuntimeError(f'{case}: QEMU failed')
        finally:
            if vm.poll() is None:
                vm.kill()
    return case + ' OK'


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('plain', type=Path)
    parser.add_argument('probe', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--qemu', default='qemu-system-aarch64')
    parser.add_argument('--bios', default='/usr/share/AAVMF/AAVMF_CODE.fd')
    opts = parser.parse_args()
    opts.output.mkdir(exist_ok=False, mode=0o700)
    with ThreadPoolExecutor(max_workers=2) as pool:
        for result in pool.map(run, ('timeout', 'handoff', 'missing', 'shutdown')):
            print(result, flush=True)
