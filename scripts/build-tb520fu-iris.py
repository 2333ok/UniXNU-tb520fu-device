#!/usr/bin/env python3
"""Build the TB520FU SM8650 IRIS33 QcomIris + VideoToolbox paravirtualization archive.

Embeds the owner-supplied, SHA-256-verified vpu33_4v.mbn image locally into the
kernel archive (no firmware committed to git and no additional Data writes).
"""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import struct
import subprocess
import sys
import tempfile

EXPECTED_FW_SIZE = 2339528
ALLOWED_FW_SHA256 = frozenset({
    'e8903737271d2f93fc45c7104608194c65b5ac016e98b74d78a893da1dad69bc',  # old ZUI base dump
    'c012ba63389e7340fa3947da458e6052b9f7708c35344c8e4a6c3faaee2f3ee3',  # ColorOS 17
})


def sha(path):
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_helper(name, path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def defer_constructor(obj, late, init_sym):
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
        raise SystemExit(f'{obj}: deferred constructor symbol {init_sym} not found')
    late.write_bytes(bytes(data))


def compile_command(record, source, output, includes, extra):
    arguments = record['arguments']
    command = [arguments[0]]
    for inc in includes:
        command.extend(['-I', str(inc)])
    index = 1
    replaced = False
    while index < len(arguments):
        value = arguments[index]
        if value == record['file']:
            command.append(str(source))
            replaced = True
        elif value == '-o':
            command.extend(['-o', str(output)])
            index += 1
        elif value in ('-MF', '-MT', '-MQ', '-MJ'):
            index += 1
        elif value in ('-MD', '-MMD', '-MP'):
            pass
        elif value == '-Xclang' and index + 1 < len(arguments) and arguments[index + 1].startswith('-W'):
            index += 1
        elif value.startswith('-Wno-'):
            command.append(value)
        elif not value.startswith('-W'):
            command.append(value)
        index += 1
    if not replaced:
        raise SystemExit(f'Compile record missing source argument for {source.name}')
    command += ['-Wall', '-Wextra', '-Wno-overriding-option', '-Wno-unused-parameter',
                '-mgeneral-regs-only']
    if source.suffix != '.c':
        command += ['-Wno-c99-designator', '-Wno-reorder-init-list',
                    '-Wno-deprecated-enum-enum-conversion', '-Wno-unnecessary-virtual-specifier']
    command += list(extra)
    return command


def assemble_firmware_blob(c_rec, fw_path, out_dir):
    blob = fw_path.read_bytes()
    digest = hashlib.sha256(blob).hexdigest()
    if len(blob) != EXPECTED_FW_SIZE or digest not in ALLOWED_FW_SHA256:
        raise SystemExit(
            f'Unexpected lapis Iris33 firmware at {fw_path}: '
            f'size={len(blob)} sha256={digest}'
        )
    asm_path = out_dir / 'LapisIrisFirmwareBlob.S'
    escaped = str(fw_path.resolve()).replace('\\', '\\\\').replace('"', '\\"')
    asm_path.write_text(
        '.section __TEXT,__const\n'
        '.p2align 4\n'
        '.globl _lapis_iris_firmware\n'
        '_lapis_iris_firmware:\n'
        f'    .incbin "{escaped}"\n'
        '.p2align 2\n'
        '.globl _lapis_iris_firmware_size\n'
        '_lapis_iris_firmware_size:\n'
        f'    .long {len(blob)}\n',
        encoding='ascii',
    )
    obj = out_dir / 'LapisIrisFirmwareBlob.o'
    compiler = c_rec['arguments'][0]
    cmd = [compiler, '--target=arm64e-apple-ios27.0', '-mllvm', '-arm64e-kernel-abi', '-mkernel',
           '-c', str(asm_path), '-o', str(obj)]
    res = subprocess.run(cmd, cwd=c_rec['directory'], text=True,
                         stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
    (out_dir / 'LapisIrisFirmwareBlob.log').write_text(res.stdout)
    if res.returncode:
        raise SystemExit(f'Assemble failed for LapisIrisFirmwareBlob.S:\n{res.stdout[-4000:]}')
    return obj


def main():
    device = Path(os.environ['UNIXNU_DEVICE']).resolve()
    tree = Path.cwd().resolve()
    catalog = tree / 'components.toml'
    framework = catalog.resolve().parent if catalog.is_symlink() else tree
    target = load_helper('kernel_target', framework / 'scripts/kernel_target.py')

    package = device / 'package/Tb520fuIris'
    audio = device / 'package/Tb520fuAudio'
    a750 = device / 'package/Tb520fuA750'
    patches = device / 'patches/iris33'
    smmu_kit = framework / 'kits/ArmSmmu4K'

    out_dir = tree / 'build/tb520fu-iris'
    out_dir.mkdir(parents=True, exist_ok=True)
    archive = out_dir / 'libTb520fuIris.a'
    archive.unlink(missing_ok=True)

    records = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    c_rec_path = records / 'osfmk/DEVELOPMENT/startup.o.json'
    cpp_rec_path = records / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json'
    bsd_rec_path = records / 'bsd/DEVELOPMENT/bsd_init.o.json'
    for rec_path in (c_rec_path, cpp_rec_path, bsd_rec_path):
        if not rec_path.is_file():
            raise SystemExit(f'{rec_path} missing; build the XNU kernel first')
    c_rec = json.loads(c_rec_path.read_text().strip().rstrip(','))
    cpp_rec = json.loads(cpp_rec_path.read_text().strip().rstrip(','))
    bsd_rec = json.loads(bsd_rec_path.read_text().strip().rstrip(','))

    # Owner firmware stays in the local kernel build. No additional Data paths.
    fw_path = Path(os.environ.get(
        'TB520FU_VPU_FW',
        device.parents[1] / 'inputs/tb520fu/firmware/vendor/firmware/vpu33_4v.mbn',
    ))
    if not fw_path.is_file():
        raise SystemExit(f'Missing lapis Iris33 firmware: {fw_path} (set TB520FU_VPU_FW)')

    stage = out_dir / 'qcom-iris-src'
    if stage.exists():
        shutil.rmtree(stage)
    for sub in ('include', 'src', 'kernel', 'shim'):
        shutil.copytree(package / 'qcom-iris' / sub, stage / sub)
    for patch_name in ('caihong-hfi-queues.patch', 'caihong-vpu33.patch'):
        subprocess.run(
            ['patch', '--batch', '--fuzz=0', '-p1', '-i', str(patches / patch_name)],
            cwd=stage,
            check=True,
        )

    linux_iris = package / 'linux-iris'
    c_includes = [
        stage / 'include',
        stage / 'src',
        stage / 'shim',
        linux_iris,
        package,
        audio,
        a750,
        smmu_kit,
    ]
    cpp_includes = [
        stage / 'include',
        stage / 'kernel',
        stage / 'shim',
        linux_iris,
        package,
        audio,
        a750,
        smmu_kit,
        tree / '.cache/xnu-work/osfmk',
        tree / '.cache/xnu-work/libkern',
        tree / '.cache/xnu-work/bsd',
    ]

    objects = []
    fw_obj = assemble_firmware_blob(c_rec, fw_path, out_dir)
    target.check_object(fw_obj.read_bytes(), fw_obj.name)
    objects.append(fw_obj)

    c_sources = (
        [package / 'Sm8550AppsSmmu.c', package / 'PadIrisClock.c', package / 'Tb520fuIrisFirmware.c']
        + sorted((stage / 'src').glob('*.c'))
        + [linux_iris / 'iris_vpu_buffer.c']
    )
    c_extra = [
        '-Oz',
        '-Wno-implicit-fallthrough', '-Wno-sign-compare',
        '-Wno-missing-field-initializers', '-Wno-unused-function',
    ]
    for source in c_sources:
        output = out_dir / (source.stem + '.o')
        rec = bsd_rec if source.name == 'Tb520fuIrisFirmware.c' else c_rec
        cmd = compile_command(rec, source, output, c_includes, c_extra)
        res = subprocess.run(cmd, cwd=rec['directory'], text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        (out_dir / (source.stem + '.log')).write_text(res.stdout)
        if res.returncode:
            raise SystemExit(f'Compile failed for {source.name}:\n{res.stdout[-6000:]}')
        target.check_object(output.read_bytes(), source.name)
        objects.append(output)

    cpp_sources = [
        package / 'Tb520fuIrisVideo.cpp',
        stage / 'kernel/IrisMedia.cpp',
        stage / 'kernel/VtHost.cpp',
        stage / 'kernel/VtParavirt.cpp',
        stage / 'kernel/AvdProvider.cpp',
    ]
    cpp_extra = [
        '-Os',
        '-Wno-implicit-fallthrough', '-Wno-missing-designated-field-initializers',
        '-Wno-sign-compare', '-Wno-unused-function', '-Wno-deprecated-declarations',
    ]
    for source in cpp_sources:
        output = out_dir / (source.stem + '.o')
        cmd = compile_command(cpp_rec, source, output, cpp_includes, cpp_extra)
        res = subprocess.run(cmd, cwd=cpp_rec['directory'], text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        (out_dir / (source.stem + '.log')).write_text(res.stdout)
        if res.returncode:
            raise SystemExit(f'Compile failed for {source.name}:\n{res.stdout[-6000:]}')
        target.check_object(output.read_bytes(), source.name)
        if source.name in ('VtParavirt.cpp', 'AvdProvider.cpp'):
            late = out_dir / (source.stem + '.late.o')
            defer_constructor(output, late, '__GLOBAL__sub_I_' + source.name)
            target.check_object(late.read_bytes(), source.name + ' deferred')
            objects.append(late)
        else:
            objects.append(output)

    subprocess.run(['xcrun', 'libtool', '-static', '-o', str(archive), *[str(o) for o in objects]], check=True)
    digest = sha(archive)
    (out_dir / 'report.json').write_text(json.dumps({
        'archive': str(archive),
        'archive_sha256': digest,
        'firmware_sha256': digest,
        'objects_sha256': {o.name: sha(o) for o in objects},
    }, indent=2) + '\n')

    link_target = records / 'mach.development.bcm2837.unstripped.noctf'
    stamp = records / '.tb520fu-iris-link-input.json'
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
