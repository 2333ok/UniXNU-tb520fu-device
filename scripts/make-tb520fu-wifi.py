#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Append WCN7850 hw2.0 AMSS to the local audio addon, preserving its signed HAL."""
import argparse
import hashlib
from pathlib import Path
import runpy
import struct


def records(blob):
    at = 0
    while at < len(blob):
        if len(blob) - at < 8:
            raise ValueError('short board record')
        kind, size = struct.unpack_from('<II', blob, at)
        at += 8
        end = at + ((size + 3) & ~3)
        if end > len(blob):
            raise ValueError('board record overrun')
        yield kind, blob[at:at + size]
        at = end


def pci_regdb(blob):
    if not blob.startswith(b'QCA-ATH12K-BOARD\0'):
        raise ValueError('invalid board-2 header')
    matches = []
    for kind, section in records(blob[20:]):
        if kind == 1:
            fields = list(records(section))
            if len(fields) == 2 and fields[0] == (0, b'bus=pci') and fields[1][0] == 1:
                matches.append(fields[1][1])
    if len(matches) != 1 or len(matches[0]) != 24310:
        raise ValueError('expected one WCN7850 PCI regulatory database')
    return matches[0]


def wcn7850_board(blob):
    # UniXNU docs/devices/aston.md, boots 9/11. This container aliases the
    # same data under several names. Pin the payload, never pick by chip alone.
    digest = 'd4f92e9f11bc530d7287f346b96ad3f7e56e6ad6c12f2a0977b267a0ee274a6a'
    matches = set()
    if not blob.startswith(b'QCA-ATH12K-BOARD\0'):
        raise ValueError('invalid board-2 header')
    for kind, section in records(blob[20:]):
        if kind != 0:
            continue
        fields = list(records(section))
        if not any(t == 0 and name.startswith(b'bus=pci,vendor=17cb,device=1107,')
                   and name.endswith(b',qmi-chip-id=2,qmi-board-id=255') for t, name in fields):
            continue
        for t, data in fields:
            if t == 1 and len(data) == 88760 and hashlib.sha256(data).hexdigest() == digest:
                matches.add(data)
    if len(matches) != 1:
        raise ValueError('missing pinned WCN7850 board data')
    return matches.pop()


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('framework', 'addon', 'amss', 'output'):
        parser.add_argument(key, type=Path)
    parser.add_argument('--wcn7850', action='store_true', help='wifi=3: include pinned PCI board data, regdb and M3')
    args = parser.parse_args()
    extra = []
    if args.wcn7850:
        def verified(name, digest):
            path = args.amss.with_name(name)
            data = path.read_bytes()
            if path.resolve() == args.output.resolve() or hashlib.sha256(data).hexdigest() != digest:
                parser.error(f'invalid firmware input: {name}')
            return data

        boards = verified('board-2.bin', '1abee7132dbccb523cca44a8de4e8968aa7bf5a5fcc032c338f687f94ea5bf4e')
        m3 = verified('m3.bin', '0e72f44df7defc269fe92dcea25d4d409046c04b77d41c510c52879b3dfc1055')
        extra = [('Wifi/board.elf', 0o600, wcn7850_board(boards)),
                 ('Wifi/m3.bin', 0o600, m3),
                 ('Wifi/regdb.bin', 0o600, pci_regdb(boards))]
    if args.output.resolve() in (args.addon.resolve(), args.amss.resolve()):
        parser.error('choose a separate output')
    data = args.amss.read_bytes()
    # linux-firmware 20260916, pinned by SteamOS-ARM-Port-TB520FU.
    if hashlib.sha256(data).hexdigest() != '43aadfd3df887f27de74020273aee484bac6a31dd53068f91baf2a9b094d6a68':
        parser.error('unexpected WCN7850 amss.bin')
    codec = runpy.run_path(str(args.framework / 'scripts/addon-add-dir.py'))
    files = codec['read'](args.addon)
    if any(path.casefold().startswith('wifi/') for path, _, _ in files):
        parser.error('addon already contains Wifi entries')
    files.append(('Wifi/amss.bin', 0o600, data))
    files.extend(extra)
    codec['write'](args.output, files)
    if codec['read'](args.output) != files:
        raise ValueError('addon round-trip mismatch')


if __name__ == '__main__':
    main()
