#!/usr/bin/env python3
"""Build a lapis audio addon from the board's local ZUI firmware dump."""
import argparse
import hashlib
from pathlib import Path
import runpy
import struct


def join(directory, name):
    # QcomMdt.c split format: program header i is stored in .bNN.
    header = (directory / (name + '.b00')).read_bytes()
    if header[:6] != b'\x7fELF\x01\x01':
        raise ValueError('expected ELF32 little endian')
    result = bytearray()
    for i in range(struct.unpack_from('<H', header, 44)[0]):
        off, size = struct.unpack_from('<I8xI', header, 52 + 32*i + 4)
        if not size:
            continue
        piece = (directory / f'{name}.b{i:02}').read_bytes()
        if len(piece) != size or off < len(result) or off + size > 64 << 20:
            raise ValueError(f'{name} segment {i} has invalid geometry')
        result.extend(bytes(off - len(result)))
        result.extend(piece)
    return bytes(result)


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('framework', 'addon', 'vendor', 'output'):
        parser.add_argument(key, type=Path)
    parser.add_argument('--hal', type=Path, help='signed Tb520fuAudio.driver')
    args = parser.parse_args()
    codec = runpy.run_path(str(args.framework / 'scripts/addon-add-dir.py'))
    files = codec['read'](args.addon)
    image = args.vendor / 'firmware_mnt/image'
    for path, data, digest in (
        ('Adsp/adsp.mbn', join(image, 'adsp'), 'c3acca22a90c9f2c39ff42e11c1b22309dcf9196baaf57d961718ad7e514c515'),
        ('Adsp/adsp_dtb.mbn', join(image, 'adsp_dtb'), '642144fffd196010a5195c7f6e690f7cc248e167293a9d25bb8011a3cd1493af'),
        ('Adsp/aw882xx_acf.bin', (args.vendor / 'firmware/aw882xx_acf.bin').read_bytes(),
         '12ead9e2a6d18c5b923269c8496e169c7d304ab7ff3543485f062b999adff4c1'),
    ):
        if hashlib.sha256(data).hexdigest() != digest or any(f[0] == path for f in files):
            raise ValueError(f'{path}: unexpected firmware or duplicate entry')
        files.append((path, 0o600, data))
    if args.hal:
        for name, mode in (('Info.plist', 0o644), ('_CodeSignature/CodeResources', 0o644),
                           ('MacOS/Tb520fuAudio', 0o755)):
            dest = 'Library/Audio/Plug-Ins/HAL/Tb520fuAudio.driver/Contents/' + name
            if any(f[0] == dest for f in files):
                raise ValueError(f'{dest}: duplicate entry')
            files.append((dest, mode, (args.hal / 'Contents' / name).read_bytes()))
    if args.output.resolve() == args.addon.resolve():
        parser.error('choose a separate output')
    codec['write'](args.output, files)
    if codec['read'](args.output) != files:
        raise ValueError('addon round-trip mismatch')
