#!/usr/bin/env python3
"""Build weak fallback archive for optional ArmCpu static-kernel hooks."""
import os
from pathlib import Path
import subprocess
import sys

def main():
    device = Path(os.environ['UNIXNU_DEVICE'])
    tree = Path(os.environ.get('UNIXNU_TREE', Path.cwd()))
    arch = os.environ.get('UNIXNU_XNU_ARCH', 'arm64e')
    ios_ver = os.environ.get('UNIXNU_IOS_VERSION', '27.0')
    src = device / 'package/ArmCpuWeakDefaults.c'
    out_dir = tree / 'build/tb520fu-armcpu-weak'
    out_dir.mkdir(parents=True, exist_ok=True)
    obj = out_dir / 'ArmCpuWeakDefaults.o'
    arc = out_dir / 'libTb520fuArmCpuWeak.a'
    subprocess.run([
        'xcrun', '--sdk', 'iphoneos', 'clang',
        '-target', f'{arch}-apple-ios{ios_ver}',
        '-mkernel', '-O2', '-Wall', '-Werror',
        '-c', str(src), '-o', str(obj),
    ], check=True)
    arc.unlink(missing_ok=True)
    subprocess.run(['xcrun', 'libtool', '-static', '-o', str(arc), str(obj)], check=True)
    print(f'== wrote {arc}')

if __name__ == '__main__':
    sys.exit(main())
