#!/usr/bin/env python3
"""Create a non-installable ARM64 QEMU menu fixture from a B-111 host image."""
import argparse
import json
import os
from pathlib import Path
import struct
import tempfile
import tomllib

import dualboot as d


def menu(blob, timeout):
    source = tomllib.loads(blob.decode())
    xnu, = [e for e in source['entry'] if e['type'] == 'xnu']
    args = xnu['args'].split()
    d.require(all(args.count(flag) == 1 for flag in d.FLAGS) and 'data-persist=2' in args,
              'missing split layout')
    for key in ('tb520fu-root-partition', 'tb520fu-data-partition', 'data-persist'):
        d.require(sum(w.startswith(key + '=') for w in args) == 1, 'ambiguous ' + key)
    d.require(not any(w.split('=')[0] in ('data-reset', 'log-reserve') for w in args), 'unsafe arguments')
    d.require(xnu['path'] == 'Payloads/kernel.macho' and xnu['initrd'] == 'Payloads/scratch-data.img',
              'unexpected XNU paths')
    d.require(1 <= timeout <= 60, 'countdown outside 1..60 seconds')
    # Reset returns to the normal Android route if the menu key is released.
    result = f'''version = 1
[boot]
timeout = {timeout}
default = "android"
[ui]
theme = "oc-like"
[kits]
autoload = false
[[entry]]
id = "android"
title = "Android (restart)"
type = "action"
action = "reset"
[[entry]]
id = "xnu"
title = "macOS 27.3"
type = "xnu"
path = "Payloads/kernel.macho"
initrd = "Payloads/scratch-data.img"
args = {json.dumps(xnu['args'])}
[[entry]]
id = "shutdown"
title = "Shut Down"
type = "action"
action = "shutdown"
'''
    d.require(tomllib.loads(result)['entry'][1]['args'] == xnu['args'], 'argument roundtrip')
    return result.encode()


def stage(source, efi, output, timeout, receiver=None):
    d.recheck(source)
    report = json.loads((source / 'verified.json').read_text())
    d.require(report['mode'] == 'install-image', 'requires a real payload simulation')
    d.require(efi.is_file() and not efi.is_symlink() and 0 < efi.stat().st_size < 16 * 1024**2,
              'expected a local EFI application')
    app = efi.read_bytes()
    pe = struct.unpack_from('<I', app, 60)[0]
    d.require(app[:2] == b'MZ' and app[pe:pe+6] == b'PE\0\0\x64\xaa' and
              struct.unpack_from('<H', app, pe + 24 + 68)[0] == 10, 'expected ARM64 EFI application')
    layout, info = d.plan(*(report[k + '_gib'] for k in ('android', 'root', 'data', 'esp')))
    offset = layout.entries[16]['start'] * d.B
    output.mkdir(mode=0o700, exist_ok=False)
    with tempfile.TemporaryDirectory(dir=output) as td:
        temp = Path(td).resolve()
        image = temp / 'menu.sim'
        # Deliberately exclude the OS, Android, and Data partitions from the VM.
        with image.open('xb') as dst, (source / 'lun0.sim').open('rb') as src:
            dst.write(layout.primary)
            dst.seek(offset)
            src.seek(offset)
            d.require(d.transfer(src, info['esp_gib'] * d.G, dst) == report['esp_sha256'], 'ESP changed')
            dst.seek(d.TOTAL * d.B - len(layout.backup))
            dst.write(layout.backup)
        volume = f'{image}@@{offset}'
        config = d.esp_path('unixnu.toml')
        text = menu(d.mtool('mtype', volume, config), timeout)
        if receiver is not None:
            d.require(receiver.is_file() and receiver.stat().st_size < 1024**2, 'invalid test receiver')
            text += b'[[driver]]\npath = "Receiver.efi"\n'
            d.mtool('mcopy', volume, receiver.resolve(), '::/EFI/UniXNU/Receiver.efi')
        (temp / 'menu').write_bytes(text)
        d.mtool('mcopy', volume, '-o', temp / 'menu', config)
        d.mtool('mmd', volume, '::/EFI/BOOT')
        path = '::/EFI/BOOT/BOOTAA64.EFI'
        d.mtool('mcopy', volume, efi.resolve(), path)
        d.require(d.mtool('mtype', volume, path) == app and d.mtool('mtype', volume, config) == text,
                  'EFI or menu readback mismatch')
        os.link(image, output / image.name)
    print('QEMU only, no Android or OS partitions populated:', output / image.name)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('efi', type=Path)
    parser.add_argument('output', type=Path)
    parser.add_argument('--timeout', type=int, default=10)
    parser.add_argument('--receiver', type=Path, help='QEMU test driver only')
    opts = parser.parse_args()
    stage(opts.source, opts.efi, opts.output, opts.timeout, opts.receiver)
