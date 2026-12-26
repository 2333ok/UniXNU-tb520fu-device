#!/usr/bin/env python3
"""Build removable TB520FU SM8650 DWC3 USB CDC-ACM debug serial archive (libTb520fuCdcLog.a)."""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

SOURCES = (
    'CdcKernelTap.c',
    'CdcLogRing.c',
    'CdcAcmProtocol.c',
    'CdcTransportGuard.c',
    'CdcDwc3.c',
    'CdcSsh.c',
    'CdcXnu.c',
)


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def load_helper(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def compile_command(record: dict, source: Path, output: Path, includes: list[Path]) -> list[str]:
    arguments = record['arguments']
    command = []
    index = 0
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
        elif not value.startswith('-W'):
            command.append(value)
        index += 1
    if not replaced:
        raise SystemExit(f'Compile record missing source argument: {record["file"]}')
    for inc in includes:
        command.extend(['-I', str(inc)])
    command += [
        '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-function', '-Wno-unused-variable', '-Wno-unused-parameter',
        '-mgeneral-regs-only',
    ]
    return command


def main() -> int:
    device = Path(os.environ['UNIXNU_DEVICE']).resolve()
    tree = Path.cwd().resolve()
    target = load_helper('tb520fu_cdc_target', tree / 'scripts/kernel_target.py')

    pkg = device / 'package/Tb520fuUsbCdc'
    out = tree / 'build/tb520fu-cdc-log'
    out.mkdir(parents=True, exist_ok=True)
    archive = out / 'libTb520fuCdcLog.a'
    archive.unlink(missing_ok=True)

    records = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    record = json.loads((records / 'osfmk/DEVELOPMENT/startup.o.json').read_text().strip().rstrip(','))
    bsd_record = json.loads((records / 'bsd/DEVELOPMENT/bsd_init.o.json').read_text().strip().rstrip(','))
    includes = [pkg, tree / 'build/storage-abi/include']

    objects = []
    for name in SOURCES:
        src = pkg / name
        obj = out / (src.stem + '.o')
        rec = bsd_record if name == "CdcSsh.c" else record
        cmd = compile_command(rec, src, obj, includes)
        res = subprocess.run(cmd, cwd=rec['directory'], text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        (out / f'{src.stem}.log').write_text(res.stdout)
        if res.returncode:
            raise SystemExit(f'{name} compile failed:\n{res.stdout[-6000:]}')
        target.check_object(obj.read_bytes(), name)
        objects.append(obj)

    subprocess.run(['xcrun', 'libtool', '-static', '-o', str(archive), *map(str, objects)], check=True)
    digest = sha(archive)
    link_target = records / 'mach.development.bcm2837.unstripped.noctf'
    stamp = records / '.tb520fu-cdc-link-input.json'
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
