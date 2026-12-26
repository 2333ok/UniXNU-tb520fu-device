#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Append WCN7850 hw2.0 AMSS to the local audio addon, preserving its signed HAL."""
import argparse
import hashlib
from pathlib import Path
import runpy


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    for key in ('framework', 'addon', 'amss', 'output'):
        parser.add_argument(key, type=Path)
    args = parser.parse_args()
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
    codec['write'](args.output, files)
    if codec['read'](args.output) != files:
        raise ValueError('addon round-trip mismatch')


if __name__ == '__main__':
    main()
