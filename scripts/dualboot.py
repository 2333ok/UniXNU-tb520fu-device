#!/usr/bin/env python3
"""TB520FU fresh dual boot: plan and install into a NEW sparse host image only."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import tomllib
import uuid
import zlib

# Use the same GPT validator and seed identity as the paired UniXNU framework.
BOARD = Path(__file__).resolve().parents[1]
FRAMEWORK = BOARD.parent / 'dev'
sys.path[:0] = [str(FRAMEWORK / 'scripts/dual_sys'), str(FRAMEWORK / 'drivers/DarwinBoot/Test')]
import gpt
import packed_ramdisk

B = 4096
G = 1024**3
ALIGN = 8 * 1024**2 // B
ROOT_BYTES = 17603493888
ROOT_SHA = '35b1c581c7074c626b4b3750af93901a988425e42671f1aaeafd7fd6e13de199'
# LUN 0 from lapis probe.txt, converted from 512-byte sectors. GUIDs NOT captured.
# This is a synthetic fixture, never a backup or a device flashing source.
NAMES = 'proinfo lenovolock lenovocust lenovoraw ssd persist misc keystore frp super vbmeta_system_a vbmeta_system_b metadata rawdump pstoredump userdata'.split()
STARTS = [6, 774, 902, 77702, 81798, 81800, 89992, 90248, 90376, 90504,
          5857672, 5857688, 5857704, 5874088, 5939624, 5972392, 60884987]
TOTAL = STARTS[-1] + 5
ESP = uuid.UUID('c12a7328-f81f-11d2-ba4b-00a0c93ec93b').bytes_le
FLAGS = ['tb520fu-root-partition=macos', 'tb520fu-data-partition=macos_data']
FILES = ['kernel.macho' + suffix for suffix in ('', '.adt', '.vroot', '.trustcache', '.gpuaddon')]
SEED = 'scratch-data.img'
require = gpt.require


def guid(name):
    return uuid.uuid5(uuid.NAMESPACE_URL, 'lapis-host-simulation/' + name).bytes_le


def entry(name, first, end, kind):
    return struct.pack('<16s16sQQQ72s', kind, guid(name), first, end - 1, 0, name.encode('utf-16-le'))


def tables(table):
    def header(here, other, entries):
        data = bytearray(B)
        struct.pack_into('<8sIIIIQQQQ16sQIII', data, 0, b'EFI PART', 65536, 92, 0, 0,
                         here, other, 6, TOTAL - 6, guid('disk'), entries, 128, 128, zlib.crc32(table))
        struct.pack_into('<I', data, 16, zlib.crc32(data[:92]))
        return data

    mbr = bytearray(B)
    mbr[450] = 0xee
    struct.pack_into('<II', mbr, 454, 1, TOTAL - 1)
    mbr[510:512] = b'\x55\xaa'
    return gpt.GPT(bytes(mbr + header(1, TOTAL - 1, 2) + table),
                   bytes(table + header(TOTAL - 1, 1, TOTAL - 5)), B, TOTAL)


def fixture():
    table = b''.join(entry(n, a, b, guid('mock-type/' + n))
                     for n, a, b in zip(NAMES, STARTS, STARTS[1:]))
    return tables(table.ljust(4 * B, b'\0'))


def plan(android=96, root=24, data=80, esp=1):
    for value in (android, root, data, esp):
        require(type(value) is int and 1 <= value <= 209, 'use positive whole GiB within the disk')
    require(android >= 16, 'planner minimum for Android is 16 GiB')
    require(root * G >= ROOT_BYTES, 'macos cannot hold the 26C5035r SHNGROOT image')
    geometry = tomllib.loads((BOARD / 'board.toml').read_text())['userdata']
    require((geometry['first_lba'], geometry['last_lba'] + 1, geometry['lba_bytes'])
            == (STARTS[-2], STARTS[-1], B), 'board geometry mismatch')
    original = fixture()
    table = bytearray(original.table)
    # Like OnePlus, retain the Android start and align only new partitions.
    end = STARTS[-2] + android * G // B
    struct.pack_into('<Q', table, 15 * 128 + 40, end - 1)
    cursor = (end + ALIGN - 1) // ALIGN * ALIGN
    first_data = cursor + (esp + root) * G // B
    pages = data * G // B
    bitmap = (pages + 32767) // 32768
    # NativeUfs::native_ufs_store_open, default log-reserve=1024 MiB.
    overlay = STARTS[-1] - G // B - (1 + bitmap + pages)
    require(first_data + 1024 <= overlay, 'insufficient space for Data, bitmap, guard and log reserve')
    for i, (name, size, kind) in enumerate([
            ('macos_esp', esp * G // B, ESP), ('macos', root * G // B, gpt.LINUX_DATA),
            ('macos_data', STARTS[-1] - first_data, gpt.LINUX_DATA)], 16):
        table[i * 128:(i + 1) * 128] = entry(name, cursor, cursor + size, kind)
        cursor += size
    result = tables(table)
    require(result.table[:15 * 128 + 40] == original.table[:15 * 128 + 40], 'protected prefix changed')
    return result, dict(profile='lapis-256-host-only-v1', sector_bytes=B, sectors=TOTAL,
                        android_gib=android, root_gib=root, data_gib=data, esp_gib=esp,
                        overlay_lba=overlay, bitmap_blocks=bitmap, guard_blocks=1024,
                        reserve_mib=1024, alignment_gap_blocks=result.entries[16]['start'] - end,
                        extra_blocks=overlay - first_data - 1024, boot_args=FLAGS,
                        partitions=[dict(p, bytes=(p['end'] - p['start'] + 1) * B) for p in result.entries])


def data_header(blob, info):
    logical, extents = packed_ramdisk.regions(blob)
    require(logical == info['data_gib'] * G, 'DBRDISK1 logical size differs from --data-gib')
    seed = bytes.fromhex(packed_ramdisk.logical_hash(logical, extents))
    block = bytearray(B)
    struct.pack_into('<8sIIQ32sI', block, 0, b'SHNGDATA', 1, 64, logical // B, seed, 1)
    struct.pack_into('<I', block, 60, zlib.crc32(block[:60]))
    return bytes(block)


def root_header(block, size):
    require(len(block) == B and hashlib.sha256(block[:4064]).digest() == block[4064:], 'root manifest digest')
    magic, version, count, length = struct.unpack_from('<8sIIQ', block)
    require((magic, version, count, length) == (b'SHNGROOT', 2, 6, size), 'wrong root image')
    end = B
    for i, name in enumerate(('OS', 'SystemOS', 'App', 'OS.vroot', 'SystemOS.vroot', 'App.vroot')):
        label, offset, n, width, flags = struct.unpack_from('<32sQQII', block, 24 + 128 * i)
        require(label.rstrip(b'\0') == name.encode() and offset >= end and not offset % B
                and n > 0 and offset + n <= size and (width, flags) == ((512, 1) if i < 3 else (4096, 3)),
                'invalid root window: ' + name)
        end = offset + n


def regular(path, size):
    require(path.is_file() and not path.is_symlink() and path.stat().st_size == size,
            f'expected a regular file of {size} bytes: {path}')


def mtool(command, image, *args):
    return subprocess.check_output([command, '-i', str(image), *map(str, args)],
                                   env=dict(PATH='/usr/bin:/bin', HOME='/nonexistent', LC_ALL='C'))


def prepare(payload, info):
    if payload is None:
        # Synthetic DBR header for sizing only, deliberately no executable.
        return {'SIM.TXT': b'HOST SIMULATION ONLY\n',
                SEED: struct.pack('<8sIIQQ', b'DBRDISK1', 1, B, info['data_gib'] * G, 0)}
    regular(payload, 208 * 1024**2)
    prefix = '::/EFI/UniXNU/'
    menu = mtool('mtype', payload, prefix + 'unixnu.toml').decode()
    entries = [e for e in tomllib.loads(menu)['entry'] if e['type'] == 'xnu']
    require(len(entries) == 1 and entries[0]['path'] == 'Payloads/kernel.macho'
            and entries[0]['initrd'] == 'Payloads/' + SEED, 'expected one standard XNU entry')
    args = entries[0]['args']
    words = args.split()
    require('data-persist=2' in words and not any(w.split('=')[0] in
            ('data-reset', 'log-reserve', 'tb520fu-root-partition', 'tb520fu-data-partition')
            for w in words), 'unsafe or conflicting storage arguments')
    updated = ' '.join([args, *FLAGS])
    require(len(updated.encode()) < 1024 and menu.count(args) == 1, 'invalid or oversized boot arguments')
    files = {name: mtool('mtype', payload, prefix + 'Payloads/' + name) for name in [*FILES, SEED]}
    require(all(files.values()) and all(flag.split('=')[0].encode() in files['kernel.macho'] for flag in FLAGS),
            'missing payload or kernel partition selector')
    files['unixnu.toml'] = menu.replace(args, updated).encode()
    return files



def esp_path(name):
    base = '::/EFI/UniXNU/'
    return base + ('' if name in ('unixnu.toml', 'SIM.TXT') else 'Payloads/') + name


def make_esp(temp, size, files):
    image = temp / 'esp.fat'
    with image.open('xb') as out:
        out.truncate(size)
    mtool('mformat', image, '-F', '-S', 5, '-c', 1, '-T', size // B, '-v', 'LAPIS', '::')
    for directory in ('EFI', 'EFI/UniXNU', 'EFI/UniXNU/Payloads'):
        mtool('mmd', image, '::/' + directory)
    for name, blob in files.items():
        source = temp / name
        source.write_bytes(blob)
        mtool('mcopy', image, source, esp_path(name))
    regular(image, size)
    return image


def transfer(stream, length, target=None):
    digest = hashlib.sha256()
    while length:
        chunk = stream.read(min(4 * 1024**2, length))
        require(chunk, 'short read')
        digest.update(chunk)
        if target is not None:
            if chunk.count(0) == len(chunk):
                target.seek(len(chunk), 1)
            else:
                target.write(chunk)
        length -= len(chunk)
    return digest.hexdigest()


def verify(path, layout, info, files, header, root_hash, esp_hash):
    regular(path, TOTAL * B)
    with path.open('rb') as disk:
        def read(lba, count):
            disk.seek(lba * B)
            return disk.read(count * B)

        current = gpt.read_gpt(read, B, TOTAL)
        require(current.primary == layout.primary and current.backup == layout.backup, 'GPT differs from plan')
        esp, root, data = current.entries[-3:]
        require(read(info['overlay_lba'], 1) == header, 'SHNGDATA header mismatch')
        require(not any(read(info['overlay_lba'] + 1, info['bitmap_blocks'])), 'nonempty fresh bitmap')
        require(read(data['start'], 1) == bytes(B) and read(data['end'], 1) == bytes(B), 'Data boundary')
        if root_hash:
            root_header(read(root['start'], 1), ROOT_BYTES)
            disk.seek(root['start'] * B)
            require(transfer(disk, ROOT_BYTES) == root_hash == ROOT_SHA, 'SHNGROOT readback mismatch')
        else:
            require(read(root['start'], 1).startswith(b'SIMULATION'), 'simulation marker')
        disk.seek(esp['start'] * B)
        require(transfer(disk, info['esp_gib'] * G) == esp_hash, 'ESP readback mismatch')
        for name, blob in files.items():
            content = mtool('mtype', f"{path}@@{esp['start'] * B}", esp_path(name))
            require(content == blob, 'ESP file mismatch: ' + name)


def install(output, layout, info, root=None, payload=None):
    require((root is None) == (payload is None), 'root and payload must be supplied together')
    if root is not None:
        regular(root, ROOT_BYTES)
        with root.open('rb') as src:
            root_header(src.read(B), ROOT_BYTES)
    files = prepare(payload, info)
    header = data_header(files[SEED], info)
    require(output.parent.is_dir() and not output.is_symlink(), 'expected a new directory under an existing directory')
    output.mkdir(mode=0o700, exist_ok=False)
    # Only create new files. Never accept a target disk, an existing image or a transport.
    with tempfile.TemporaryDirectory(dir=output) as tmp:
        temp = Path(tmp).resolve()
        esp = make_esp(temp, info['esp_gib'] * G, files)
        disk = temp / 'lun0.sim'
        with disk.open('xb') as dst:
            dst.truncate(TOTAL * B)
            dst.seek(TOTAL * B - len(layout.backup))
            dst.write(layout.backup)
            dst.seek(layout.entries[16]['start'] * B)
            with esp.open('rb') as src:
                esp_hash = transfer(src, esp.stat().st_size, dst)
            dst.seek(layout.entries[17]['start'] * B)
            root_hash = None
            if root is None:
                dst.write(b'SIMULATION - NO OS')
            else:
                with root.open('rb') as src:
                    root_hash = transfer(src, ROOT_BYTES, dst)
                require(root_hash == ROOT_SHA, 'wrong 26C5035r root digest')
            dst.seek(info['overlay_lba'] * B)
            dst.write(header)
            dst.seek(0)
            dst.write(layout.primary)
            dst.flush()
            os.fsync(dst.fileno())
        verify(disk, layout, info, files, header, root_hash, esp_hash)
        report = dict(info, mode='install-image' if root else 'simulate', bootable=False,
                      hardware_tested=False, synthetic_gpt=True, android_provisioned=False,
                      root_sha256=root_hash, esp_sha256=esp_hash, seed_identity=header[24:56].hex(),
                      files={n: hashlib.sha256(b).hexdigest() for n, b in files.items()})
        # Publish by exclusive hard link after verification. The report is the completion marker.
        os.link(disk, output / 'lun0.sim')
        with (temp / 'verified.json').open('x') as f:
            json.dump(report, f, indent=2)
            f.write('\n')
        os.link(temp / 'verified.json', output / 'verified.json')
        return report


def recheck(directory):
    """Replay the planner and compare an existing simulation to its local receipt."""
    receipt = directory / 'verified.json'
    require(receipt.is_file() and not receipt.is_symlink() and receipt.stat().st_size < 65536,
            'expected verified.json from an offline run')
    report = json.loads(receipt.read_text())
    require(isinstance(report, dict) and report['synthetic_gpt'] is True and report['bootable'] is False,
            'not a simulation receipt')
    layout, info = plan(*(report[key + '_gib'] for key in ('android', 'root', 'data', 'esp')))
    require(all(report.get(k) == v for k, v in info.items()), 'layout differs from plan')
    path = directory / 'lun0.sim'
    regular(path, TOTAL * B)
    full = report['mode'] == 'install-image'
    require(report['mode'] in ('simulate', 'install-image') and
            report['root_sha256'] == (ROOT_SHA if full else None), 'invalid receipt mode or root')
    names = [*FILES, SEED, 'unixnu.toml'] if full else ['SIM.TXT', SEED]
    require(set(report['files']) == set(names), 'unexpected file set')
    files = {}
    for name in names:
        blob = mtool('mtype', f"{path.resolve()}@@{layout.entries[16]['start'] * B}", esp_path(name))
        require(hashlib.sha256(blob).hexdigest() == report['files'][name], 'ESP content: ' + name)
        files[name] = blob
    header = data_header(files[SEED], info)
    require(header[24:56].hex() == report['seed_identity'], 'seed identity mismatch')
    verify(path.resolve(), layout, info, files, header, report['root_sha256'], report['esp_sha256'])


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest='action', required=True)
    commands.add_parser('verify').add_argument('directory', type=Path)
    for action in ('plan', 'simulate', 'install-image'):
        sub = commands.add_parser(action)
        for field, default in [('android', 96), ('root', 24), ('data', 80), ('esp', 1)]:
            sub.add_argument('--' + field + '-gib', type=int, default=default)
        if action != 'plan':
            sub.add_argument('--output', type=Path, required=True, help='new host directory')
        if action == 'install-image':
            sub.add_argument('--root', type=Path, required=True, help='raw 26C5035r userdata-root.img')
            sub.add_argument('--payload', type=Path, required=True, help='208 MiB payload.img')
    args = parser.parse_args()
    try:
        if args.action == 'verify':
            recheck(args.directory)
            print('Rechecked host simulation:', args.directory)
            return
        layout, info = plan(args.android_gib, args.root_gib, args.data_gib, args.esp_gib)
        if args.action == 'plan':
            print(json.dumps(info, indent=2))
        else:
            report = install(args.output, layout, info, getattr(args, 'root', None), getattr(args, 'payload', None))
            print(f"Verified {report['mode']} (host only, not bootable): {args.output}/verified.json")
    except (ValueError, OSError, subprocess.CalledProcessError, KeyError, TypeError, struct.error) as exc:
        parser.error(str(exc))


if __name__ == '__main__':
    main()
