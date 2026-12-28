#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Build Lenovo TB520FU (lapis, SM8650) SSCPACK1 sensors.pack from stock vendor configs.

Reads stock /vendor/etc/sensors/ from repos/proprietary_vendor_lenovo_TB520FU (read-only),
generates soc0 metadata for lapis-qrd (hw_platform=QRD, soc_id=557, sensor_tp=Lapis),
excludes kirby-only configs, and emits a validated SSCPACK1 image.
"""
import argparse
from pathlib import Path, PurePosixPath
import struct
import sys

MAX_ENTRIES = 8192
MAX_NAMES = 0x100000

SOC0_DEFAULTS = {
    'hw_platform': 'QRD',
    'soc_id': '557',
    'platform_subtype': '0',
    'platform_subtype_id': '0',
    'platform_version': '65536',
    'revision': '2.0',
    'sensor_tp': 'Lapis',
}


def build_pack(files: dict[str, bytes]) -> bytes:
    directories = {'/', '/mnt', '/mnt/vendor', '/mnt/vendor/persist',
                   '/mnt/vendor/persist/sensors',
                   '/mnt/vendor/persist/sensors/registry',
                   '/mnt/vendor/persist/sensors/registry/registry'}
    for path in files:
        parent = PurePosixPath(path).parent
        while str(parent) != '/':
            directories.add(str(parent))
            parent = parent.parent
    clash = directories & set(files)
    if clash:
        raise SystemExit(f'file/dir clash: {sorted(clash)}')
    names = sorted(directories | set(files), key=lambda s: s.encode())
    if len(names) > MAX_ENTRIES:
        raise SystemExit(f'too many entries: {len(names)} > {MAX_ENTRIES}')
    area = bytearray()
    offsets = {}
    for name in names:
        enc = name.encode()
        if len(enc) >= 256:
            raise SystemExit(f'path too long: {name}')
        offsets[name] = len(area)
        area.extend(enc)
        area.append(0)
    if len(area) > MAX_NAMES:
        raise SystemExit(f'names too large: {len(area)} > {MAX_NAMES}')
    at = 32 + 24 * len(names) + len(area)
    table = bytearray()
    blobs = []
    for name in names:
        if name in directories:
            table.extend(struct.pack('<QQII', 0, 0, offsets[name], 1))
        else:
            body = files[name]
            table.extend(struct.pack('<QQII', at, len(body), offsets[name], 0))
            blobs.append(body)
            at += len(body)
    head = bytes(table) + bytes(area)
    header = b'SSCPACK1' + struct.pack('<IIQII', len(names), len(area), at, sum(head) & 0xffffffff, 0)
    return header + head + b''.join(blobs)


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        '--vendor-sensors',
        type=Path,
        default=Path('/home/dkl/UniXNU-TB520FU/repos/proprietary_vendor_lenovo_TB520FU/proprietary/vendor/etc/sensors'),
        help='Path to stock vendor/etc/sensors directory',
    )
    parser.add_argument('--out', type=Path, required=True, help='Output sensors.pack path')
    args = parser.parse_args()

    src = args.vendor_sensors
    reg_cfg_path = src / 'sns_reg_config'
    cfg_dir = src / 'config'
    if not reg_cfg_path.is_file() or not cfg_dir.is_dir():
        raise SystemExit(f'Missing vendor sensors tree at {src}')

    files: dict[str, bytes] = {}
    for k, v in SOC0_DEFAULTS.items():
        files[f'/sys/devices/soc0/{k}'] = (v + '\n').encode()

    reg_lines = reg_cfg_path.read_text().splitlines()
    if not any('sensor_tp=' in line for line in reg_lines):
        reg_lines.append('file=sensor_tp=/sys/devices/soc0/sensor_tp')
    files['/vendor/etc/sensors/sns_reg_config'] = ('\n'.join(reg_lines) + '\n').encode()

    # Keep all stock configs except kirby-specific variants so only lapis configs match.
    json_names = []
    json_lst_src = cfg_dir / 'json.lst'
    if json_lst_src.is_file():
        raw_list = [line.strip() for line in json_lst_src.read_text().splitlines() if line.strip()]
    else:
        raw_list = sorted(p.name for p in cfg_dir.glob('*.json'))

    for name in raw_list:
        if 'kirby' in name.lower():
            continue
        fp = cfg_dir / name
        if not fp.is_file():
            continue
        files[f'/vendor/etc/sensors/config/{name}'] = fp.read_bytes()
        json_names.append(name)

    files['/vendor/etc/sensors/config/json.lst'] = ('\n'.join(json_names) + '\n').encode()

    blob = build_pack(files)
    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_bytes(blob)
    print(f'wrote {args.out} ({len(blob)} bytes, {len(json_names)} JSON configs)')
    return 0


if __name__ == '__main__':
    sys.exit(main())
