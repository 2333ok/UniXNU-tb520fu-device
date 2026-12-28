#!/usr/bin/env python3
"""Build the TB520FU USB-C OTG / Host archive (runtime AppleUSBXHCI subclass + DWC3 + PS5169).

Zero __PRELINK_TEXT (__TEXT) growth: relocates __TEXT,__const / __cstring / __literal*
sections into __DATA_CONST and defers __GLOBAL__sub_I_Tb520fuOtg.cpp until post-boot
preModLoad/postModLoad.
"""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile

TARGET = 'arm64e-apple-ios27.0'


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_helper(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def relocate_text_rodata(obj_path: Path) -> int:
    data = bytearray(obj_path.read_bytes())
    if struct.unpack_from('<I', data)[0] != 0xfeedfacf:
        raise SystemExit(f'{obj_path}: not a 64-bit Mach-O object')
    ncmds = struct.unpack_from('<I', data, 16)[0]
    off = 32
    rename_map = {
        b'__const': b'__tb_const',
        b'__cstring': b'__tb_cstr',
        b'__literal4': b'__tb_lit4',
        b'__literal8': b'__tb_lit8',
        b'__literal16': b'__tb_lit16',
        b'__os_log': b'__tb_oslog',
        b'__ustring': b'__tb_ustr',
    }
    moved = 0
    for _ in range(ncmds):
        cmd, sz = struct.unpack_from('<II', data, off)
        if cmd == 0x19:
            nsects = struct.unpack_from('<I', data, off + 64)[0]
            for i in range(nsects):
                s = off + 72 + i * 80
                sect = bytes(data[s:s + 16]).rstrip(b'\0')
                seg = bytes(data[s + 16:s + 32]).rstrip(b'\0')
                if seg == b'__TEXT' and sect in rename_map:
                    data[s:s + 16] = rename_map[sect].ljust(16, b'\0')
                    data[s + 16:s + 32] = b'__DATA_CONST'.ljust(16, b'\0')
                    flags = struct.unpack_from('<I', data, s + 64)[0]
                    struct.pack_into('<I', data, s + 64, flags & ~0xff)
                    moved += 1
        off += sz
    if moved:
        obj_path.write_bytes(bytes(data))
    return moved


def defer_constructor(obj: Path, late: Path, init_sym: str) -> None:
    data = bytearray(obj.read_bytes())
    if struct.unpack_from('<I', data)[0] != 0xfeedfacf:
        raise SystemExit(f'{obj}: not a 64-bit Mach-O object')
    count = struct.unpack_from('<I', data, 16)[0]
    symtab, renamed, offset = None, 0, 32
    for _ in range(count):
        command, size = struct.unpack_from('<II', data, offset)
        if command == 0x19:
            sections = struct.unpack_from('<I', data, offset + 64)[0]
            for index in range(sections):
                sec = offset + 72 + index * 80
                if data[sec:sec + 16].rstrip(b'\0') == b'__mod_init_func':
                    data[sec:sec + 16] = b'__mod_deferred\0\0'
                    flags = struct.unpack_from('<I', data, sec + 64)[0]
                    struct.pack_into('<I', data, sec + 64, flags & ~0xff)
                    renamed += 1
        elif command == 0x2:
            symtab = struct.unpack_from('<IIII', data, offset + 8)
        offset += size
    if not renamed:
        raise SystemExit(f'{obj}: expected __mod_init_func section missing')
    if symtab is None:
        raise SystemExit(f'{obj}: no LC_SYMTAB')
    symoff, nsyms, stroff, _ = symtab
    external = 0
    for index in range(nsyms):
        entry = symoff + index * 16
        string, n_type = struct.unpack_from('<IB', data, entry)
        name = bytes(data[stroff + string:]).split(b'\0', 1)[0]
        if name == init_sym.encode():
            struct.pack_into('<B', data, entry + 4, n_type | 0x01)
            external += 1
    if not external:
        raise SystemExit(f'{obj}: expected deferred constructor {init_sym} missing from symbols')
    late.write_bytes(bytes(data))


def compile_command(record, source, output, includes, extra):
    arguments = record['arguments']
    command, replaced, output_seen = [], False, False
    i = 0
    while i < len(arguments):
        v = arguments[i]
        if v == record['file']:
            if not replaced:
                command.append(str(source))
                replaced = True
        elif v == '-o':
            if not output_seen:
                command.extend(['-o', str(output)])
                output_seen = True
            i += 1
        elif v in ('-MF', '-MT', '-MQ', '-MJ'):
            i += 1
        elif v in ('-MD', '-MMD', '-MP'):
            pass
        elif v == '-Xclang' and i + 1 < len(arguments) and arguments[i + 1].startswith('-W'):
            i += 1
        elif v.startswith('-Wno-'):
            command.append(v)
        elif not v.startswith('-W'):
            command.append(v)
        i += 1
    if not replaced:
        raise SystemExit(f'{record["file"]}: compile record missing source')
    if not output_seen:
        command.extend(['-o', str(output)])
    command = ['--target=' + TARGET if v.startswith('--target=') else v for v in command]
    command += ['-Wall', '-Wextra', '-Werror', '-Wno-overriding-option', '-Wno-unused-parameter']
    for inc in includes:
        command += ['-I', str(inc)]
    command += extra
    return command


def main() -> int:
    device = Path(os.environ['UNIXNU_DEVICE']).resolve()
    tree = Path.cwd().resolve()
    catalog = tree / 'components.toml'
    if not catalog.is_symlink():
        raise SystemExit('Expected fixed framework catalog link')
    framework = catalog.resolve().parent

    records = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    rec_cpp = records / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json'
    if not rec_cpp.is_file():
        raise SystemExit(f'{rec_cpp} missing; build minimal XNU first')
    cpp_rec = json.loads(rec_cpp.read_text().strip().rstrip(','))

    target = load_helper('tb520fu_otg_target', framework / 'scripts/kernel_target.py')

    pkg = device / 'package/Tb520fuOtg'
    a750 = device / 'package/Tb520fuA750'
    out_dir = tree / 'build/tb520fu-otg'
    out_dir.mkdir(parents=True, exist_ok=True)
    archive = out_dir / 'libTb520fuOtg.a'
    archive.unlink(missing_ok=True)

    includes = [
        pkg,
        a750,
        device / 'package',
        tree / '.cache/xnu-work/osfmk',
        tree / '.cache/xnu-work/libkern',
        tree / '.cache/xnu-work/bsd',
    ]

    src = pkg / 'Tb520fuOtg.cpp'
    obj = out_dir / 'Tb520fuOtg.o'
    cmd = compile_command(cpp_rec, src, obj, includes, [
        '-Wno-implicit-fallthrough',
        '-Wno-missing-designated-field-initializers',
        '-Wno-reorder-init-list',
        '-Wno-unused-const-variable',
        '-Wno-sign-compare',
        '-Wno-deprecated-declarations',
    ])
    res = subprocess.run(cmd, cwd=cpp_rec['directory'], text=True,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (out_dir / 'Tb520fuOtg.log').write_text(res.stdout)
    if res.returncode:
        raise SystemExit(f'{src.name}:\n{res.stdout[-6000:]}')
    target.check_object(obj.read_bytes(), src.name)
    late = out_dir / 'Tb520fuOtg.late.o'
    defer_constructor(obj, late, '__GLOBAL__sub_I_Tb520fuOtg.cpp')
    relocate_text_rodata(late)
    target.check_object(late.read_bytes(), src.name + ' deferred')

    subprocess.run(['xcrun', 'libtool', '-static', '-o', str(archive), str(late)], check=True)
    digest = sha(archive)
    link_target = records / 'mach.development.bcm2837.unstripped.noctf'
    stamp = records / '.tb520fu-otg-link-input.json'
    stamp_text = json.dumps({'archive_sha256': digest}, indent=2) + '\n'
    if not stamp.is_file() or stamp.read_text() != stamp_text:
        link_target.unlink(missing_ok=True)
        with tempfile.NamedTemporaryFile(mode='w', dir=records, prefix=stamp.name + '.', delete=False) as tf:
            tmp = Path(tf.name)
            tf.write(stamp_text)
        os.replace(tmp, stamp)
    print(f'== wrote {archive} ({archive.stat().st_size} bytes, {digest[:12]})')
    return 0


if __name__ == '__main__':
    sys.exit(main())
