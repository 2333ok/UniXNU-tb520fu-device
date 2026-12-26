#!/usr/bin/env python3
"""Build libTb520fuA750.a for Lenovo TB520FU (SM8650 Adreno 750v2, native 16 KiB pages).

Compiles into build/tb520fu-a750/libTb520fuA750.a:
  1. Upstream UniXNU kits/ArmSmmu4K, kits/AdrenoFirmware, kits/AdrenoPM4, and
     drivers/Adreno740@0bd6c5e (16 KiB-safe VM/BO/Publish/UserClient core;
     compile-time views in build/tb520fu-a750/ only for Gen7 HFI 2.6.1 queue
     layout, A750 39-bit SMMU + 84 KiB SQE + ACTLR=0x32b, single-ring fence
     seeding, and removing unused weak_import scheduler hook).
  2. Upstream staged AGXAccelerator (scripts/build-adreno740-accelerator.py
     against scripts/data/ioaccelerator-base-abi-26C5035r.json).
  3. TB520FU board bring-up package/Tb520fuA750/ (NGPUADD2 RAM firmware reader
     with HA2437CC gen70900_zap.mbn SHA-256, QcomRpmh, ShengGmu, 16 KiB DMA/GMU
     bring-up, and DCVS worker).
"""
import hashlib
import importlib.util
import json
import os
from pathlib import Path
import shutil
import subprocess
import sys
import tempfile

TARGET = 'arm64e-apple-ios27.0'
FORBIDDEN_SYMBOLS = (
    'metal2vulkan',
    'libvulkan_freedreno',
    'NativeBridgeMetalFrontend',
)
REQUIRED_SYMBOLS = (
    '_native_adreno_publish',
    '_native_adreno_surface_fence',
    '_native_adreno_register_display_wake',
    '_native_adreno_arm_display_watch',
    '_native_adreno_disarm_display_watch',
    '_native_adreno_display_fence_wait',
    '__ZN14AGXAccelerator10gMetaClassE',
    '_native_adreno_accelerator_allocate',
    '_tb710fu_a750_prepare_firmware',
    '_tb710fu_a750_start',
    '_tb710fu_a750_report',
    '_native_gop_handoff_call',
    '_native_gop_handoff_memory',
)


def sha(path: Path) -> str:
    return hashlib.sha256(path.read_bytes()).hexdigest()


def helper(name: str, path: Path):
    spec = importlib.util.spec_from_file_location(name, path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def make_compile_view(out_dir: Path, source: Path, replacements: dict, prefix: str = '') -> Path:
    text = source.read_text()
    for old, spec in replacements.items():
        new, expected = spec if isinstance(spec, tuple) else (spec, 1)
        actual = text.count(old)
        if actual != expected:
            raise SystemExit(
                f'Compile view anchor mismatch in {source.name}: expected {expected}, found {actual} for:\n{old}'
            )
        text = text.replace(old, new)
    dest = out_dir / source.name
    dest.write_text(prefix + text)
    return dest


def build_compile_cmd(record: dict, source: Path, dest: Path, includes: list, extra_flags: list, is_cpp: bool) -> list:
    args = record['arguments']
    cmd = []
    i = 0
    replaced = False
    while i < len(args):
        v = args[i]
        if v == record['file']:
            cmd.append(str(source))
            replaced = True
        elif v == '-o':
            cmd.extend(['-o', str(dest)])
            i += 1
        elif v in ('-MF', '-MT', '-MQ', '-MJ'):
            i += 1
        elif v in ('-MD', '-MMD', '-MP'):
            pass
        elif v == '-Xclang' and i + 1 < len(args) and args[i + 1].startswith('-W'):
            i += 1
        elif v.startswith('-W'):
            pass
        elif v.startswith('--target='):
            cmd.append('--target=' + TARGET)
        else:
            cmd.append(v)
        i += 1
    if not replaced:
        raise SystemExit(f'Compile record did not name its source file: {record["file"]}')
    for inc in includes:
        cmd.extend(['-I', str(inc)])
    cmd.extend([
        '-Wall', '-Wextra', '-Werror',
        '-Wno-unused-parameter',
        '-Wno-unused-function',
        '-Wno-sign-compare',
        '-Wno-missing-field-initializers',
        '-Wno-c99-designator',
        '-Wno-reserved-identifier',
        '-Wno-pre-c11-compat',
        '-Wno-ms-bitfield-padding',
        '-Wno-overriding-option',
    ])
    if is_cpp:
        cmd.extend([
            '-Wno-unnecessary-virtual-specifier',
            '-Wno-reorder-init-list',
            '-Wno-deprecated-enum-enum-conversion',
            '-Wno-overloaded-virtual',
            '-Wno-suggest-override',
            '-Wno-suggest-destructor-override',
            '-DXNU_TARGET_OS_OSX=1',
        ])
    cmd.extend(extra_flags)
    return cmd


def main() -> int:
    device = Path(os.environ['UNIXNU_DEVICE']).resolve()
    tree = Path.cwd().resolve()
    framework = (tree / 'components.toml').resolve().parent

    records = tree / 'build/xnu/ios-obj/DEVELOPMENT_ARM64_BCM2837'
    c_record = json.loads((records / 'bsd/DEVELOPMENT/bsd_init.o.json').read_text().strip().rstrip(','))
    cpp_record = json.loads((records / 'iokit/DEVELOPMENT/IOPlatformExpert.cpo.json').read_text().strip().rstrip(','))

    target = helper('tb520fu_a750_target', framework / 'scripts/kernel_target.py')

    pkg = device / 'package/Tb520fuA750'
    smmu = framework / 'kits/ArmSmmu4K'
    fw_kit = framework / 'kits/AdrenoFirmware'
    pm4 = framework / 'kits/AdrenoPM4'
    adreno = framework / 'drivers/Adreno740'

    out = tree / 'build/tb520fu-a750'
    out.mkdir(parents=True, exist_ok=True)
    archive = out / 'libTb520fuA750.a'
    archive.unlink(missing_ok=True)

    # 1. Build upstream staged AGXAccelerator against macOS 27.3 26C5035r IOAccelerator ABI.
    adreno_link = tree / 'drivers/Adreno740'
    if not adreno_link.exists():
        adreno_link.parent.mkdir(parents=True, exist_ok=True)
        adreno_link.symlink_to(adreno)
    plan_src = framework / 'scripts/data/ioaccelerator-base-abi-26C5035r.json'
    plan_dst = tree / 'build/gpu-analysis/ioaccelerator-base-abi-26C5035r.json'
    plan_dst.parent.mkdir(parents=True, exist_ok=True)
    plan_dst.write_bytes(plan_src.read_bytes())
    accel_env = dict(os.environ)
    if not shutil.which('brew'):
        shim_bin = out / 'bin'
        shim_bin.mkdir(parents=True, exist_ok=True)
        brew_shim = shim_bin / 'brew'
        brew_shim.write_text(f'#!/bin/sh\necho "{out}"\n')
        brew_shim.chmod(0o755)
        objcopy_shim = shim_bin / 'llvm-objcopy'
        objcopy_shim.write_text('''#!/usr/bin/env python3
import struct, sys
from pathlib import Path
args = sys.argv[1:]
sym = None
paths = []
for a in args:
    if a.startswith('--globalize-symbol='):
        sym = a.split('=', 1)[1]
    elif not a.startswith('-'):
        paths.append(Path(a))
if not sym or len(paths) != 2:
    raise SystemExit(f'Unsupported llvm-objcopy shim invocation: {args}')
data = bytearray(paths[0].read_bytes())
if struct.unpack_from('<I', data)[0] != 0xfeedfacf:
    raise SystemExit('Not a 64-bit Mach-O object')
count = struct.unpack_from('<I', data, 16)[0]
symtab, renamed, offset = None, 0, 32
for _ in range(count):
    command, size = struct.unpack_from('<II', data, offset)
    if command == 0x19:
        sections = struct.unpack_from('<I', data, offset + 64)[0]
        for index in range(sections):
            sec = offset + 72 + index * 80
            if data[sec:sec + 16].rstrip(b'\\0') == b'__mod_init_func':
                data[sec:sec + 16] = b'__mod_deferred\\0\\0'
                flags = struct.unpack_from('<I', data, sec + 64)[0]
                struct.pack_into('<I', data, sec + 64, flags & ~0xff)
                renamed += 1
    elif command == 0x2:
        symtab = struct.unpack_from('<IIII', data, offset + 8)
    offset += size
if not renamed or symtab is None:
    raise SystemExit('Missing __mod_init_func or LC_SYMTAB')
symoff, nsyms, stroff, _ = symtab
external = 0
for index in range(nsyms):
    entry = symoff + index * 16
    string, n_type = struct.unpack_from('<IB', data, entry)
    name = bytes(data[stroff + string:]).split(b'\\0', 1)[0]
    if name == sym.encode():
        struct.pack_into('<B', data, entry + 4, n_type | 0x01)
        external += 1
if not external:
    raise SystemExit(f'Symbol {sym} not found')
paths[1].write_bytes(bytes(data))
''')
        objcopy_shim.chmod(0o755)
        accel_env['PATH'] = f"{shim_bin}:{accel_env.get('PATH', '')}"
    accel_env.update({
        'UNIXNU_XNU_ARCH': 'arm64e',
        'UNIXNU_IOS_VERSION': '27.0',
        'UNIXNU_XNU_TARGET': 'macosx',
        'UNIXNU_IPSW_BUILD': '26C5035r',
    })
    subprocess.run([sys.executable, str(tree / 'scripts/build-adreno740-accelerator.py')],
                   cwd=tree, env=accel_env, check=True)
    accel_dir = tree / 'build/adreno740-accelerator'
    accel_objs = [
        accel_dir / 'NativeAdrenoAccelerator.late.o',
        accel_dir / 'original-bindings.o',
        accel_dir / 'original-addresses.o',
    ]
    for ao in accel_objs:
        if not ao.is_file():
            raise SystemExit(f'Missing staged AGXAccelerator object: {ao}')

    # 2. Generate SM8650/A750 compile-time views in build/tb520fu-a750/ (zero edits to work/dev).
    gen_hfi = make_compile_view(out, fw_kit / 'AdrenoHfi.c', {
        '        if(packet[2]) {*error=packet[2];return poison(h,AdrenoHfiFirmwareError);}': (
            '        if ((h->pending_header & 255u) == 12u) {\n'
            '            if (count < 4 || ((header >> 16) & 3u) != 1u ||\n'
            '                ((packet[1] ^ h->pending_header) & ~(1u << 19)))\n'
            '                return poison(h, AdrenoHfiCorrupt);\n'
            '            *error = packet[3];\n'
            '            payload[0] = packet[2];\n'
            '            *payload_words = 1;\n'
            '            complete(); v[10] = (read + padded) & (WORDS - 1); publish();\n'
            '            h->pending_header = 0;\n'
            '            return *error ? AdrenoHfiFirmwareError : AdrenoHfiSuccess;\n'
            '        }\n'
            '        if(packet[2]) {*error=packet[2];return poison(h,AdrenoHfiFirmwareError);}'
        ),
        'm[1]!=168': 'm[1]!=TB710FU_HFI_TABLE_DWORDS',
        'h->iova+(q+1)*4096': 'h->iova+TB710FU_HFI_RING_DWORD_OFFSET*4+q*4096',
        'v[2]!=(0xa00|q)': 'v[2]!=TB710FU_HFI_QUEUE_TYPE(q)',
        '*data=m+(q+1)*WORDS': '*data=m+TB710FU_HFI_RING_DWORD_OFFSET+q*WORDS',
        'shared[1]=168': 'shared[1]=TB710FU_HFI_TABLE_DWORDS',
        'v[1]=(uint32_t)iova+(q+1)*4096': 'v[1]=(uint32_t)iova+TB710FU_HFI_RING_DWORD_OFFSET*4+q*4096',
        'v[2]=0xa00|q': 'v[2]=TB710FU_HFI_QUEUE_TYPE(q)',
        '        v[6]=1;v[7]=1;v[8]=1;\n': '',
        'if(read==write) {v[8]=1;publish();return AdrenoHfiEmpty;}': 'if(read==write)return AdrenoHfiEmpty;',
        '(packet[1]>>20)==(h->pending_header>>20)':
            '((header>>16)&15)==1 && (packet[1]&~(1u<<19))==(h->pending_header&~(1u<<19))',
    }, '#include "Tb710fuA750HfiSource.h"\n')

    gen_gpu_ctx = make_compile_view(out, adreno / 'NativeAdrenoGpuContext.cpp', {
        '#include "AdrenoPM4.h"':
            '#include "AdrenoPM4.h"\n\nstatic constexpr unsigned kTbA750KernelBufferCount = 5;',
        'static const size_t kBytes[GpuBufferCount]={GpuSqeBytes,GpuRingBytes,GpuPageBytes,GpuPageBytes,GpuPageBytes,\n'
        '    GpuPreemptRecordBytes,GpuPreemptRecordBytes,GpuPageBytes,GpuPageBytes,GpuRingBytes,GpuPageBytes};':
            'static const size_t kBytes[kTbA750KernelBufferCount] =\n'
            '    {0x15000, GpuRingBytes, GpuPageBytes, GpuPageBytes, GpuPageBytes};',
        'input_bits_=NativeAdrenoSmmuInputBits(report->id2);':
            'input_bits_ = NativeAdrenoSmmuInputBits(report->id2);\n'
            '        if (input_bits_ > 39) input_bits_ = 39;',
        'unsigned i=0;!status && i<GpuBufferCount;++i':
            ('unsigned i = 0; !status && i < kTbA750KernelBufferCount; ++i', 3),
        'if(!status)status=buffers_[i].declareSynchronized();':
            'if (!status) status = buffers_[i].declareSynchronized();\n'
            '        if (!status && i) status = buffers_[i].makeWriteCombined();',
        '        report->image=p->readback;':
            '        report->image = p->readback;\n'
            '        if (!status) {\n'
            '            constexpr uint32_t kStockActlr = 0x32b;\n'
            '            const size_t offset = p->context_offset + 4;\n'
            '            uint32_t actual = 0;\n'
            '            ArmSmmu4KProgramResult invalidated{};\n'
            '            if (io->write32(io->cookie, offset, kStockActlr) || io->barrier(io->cookie) ||\n'
            '                io->read32(io->cookie, offset, &actual) || actual != kStockActlr ||\n'
            '                ArmSmmu4KInvalidateAllOwnedContext(io, bank, smmu_.configHandle(), 1000, &invalidated))\n'
            '                status = kIOReturnIOError;\n'
            '        }',
        'for(unsigned i=0;i<GpuBufferCount;++i) {':
            'for (unsigned i = 0; i < kTbA750KernelBufferCount; ++i) {',
    })

    gen_publish = make_compile_view(out, adreno / 'NativeAdrenoPublish.cpp', {
        '#include "NativeAdrenoUserClient.h"':
            '#include "NativeAdrenoUserClient.h"\n#include "LapisSurfacePrefault.h"',
        '        NativeAdrenoPreparedImport prepared{};':
            '        if (!kernel_ && bits && request.bytes <= limit)\n'
            '            lapisSurfacePrefault(name_, request.address, request.bytes);\n'
            '        NativeAdrenoPreparedImport prepared{};',
        'extern "C" void sheng_sched_note_gpu_client_thread(void) __attribute__((weak_import));\n': '',
        '        if(is_submit &&\n'
        '           !status && !connection->kernel_ && !isRenderServer(connection->name_,sizeof(connection->name_)) &&\n'
        '           &sheng_sched_note_gpu_client_thread)\n'
        '            sheng_sched_note_gpu_client_thread();\n': '',
        '        g.fence_call=g.wake_lock?thread_call_allocate(fenceCall,nullptr):nullptr;\n':
            '        g.fence_call=g.wake_lock?thread_call_allocate_with_options(fenceCall,nullptr,THREAD_CALL_PRIORITY_HIGH,THREAD_CALL_OPTIONS_ONCE):nullptr;\n',
    })

    gen_submit = make_compile_view(out, adreno / 'NativeAdrenoSubmit.cpp', {
        '    uint32_t issued=fence_issued_;\n'
        '    uint32_t r_ret[2]={ring(0)->lastSubmitted(),0};\n':
        '    uint32_t r_ret[2]={ring(0)->lastSubmitted(),0};\n'
        '    const uint32_t issued=ring_count_==1 ? r_ret[0] : fence_issued_;\n',
        '    for(size_t i=0;i<job.count;++i) {\n'
        '        IOReturn retired=vm->retireJobAfterCompletion(job.handles[i]);\n'
        '        if(retired)status=retired;else ++stats_.references_retired;\n'
        '    }\n'
        '    if(status)return poison();\n'
        '    if(acquire_imports) {\n'
        '        if(job.scoped_imports) {\n'
        '            size_t write_count=0;\n'
        '            for(size_t i=0;i<job.count;++i)if(job.handle_write_import[i])retire_handles_[write_count++]=job.handles[i];\n'
        '            if(vm->acquireImportedScoped(retire_handles_,write_count))return poison();\n'
        '        } else {\n'
        '            if(vm->acquireImportedScoped(job.manifest,job.is_ws))return poison();\n'
        '        }\n'
        '    }\n':
        '    if(acquire_imports) {\n'
        '        if(job.scoped_imports) {\n'
        '            size_t write_count=0;\n'
        '            for(size_t i=0;i<job.count;++i)if(job.handle_write_import[i])retire_handles_[write_count++]=job.handles[i];\n'
        '            if(vm->acquireImportedScoped(retire_handles_,write_count))return poison();\n'
        '        } else {\n'
        '            if(vm->acquireImportedScoped(job.manifest,job.is_ws))return poison();\n'
        '        }\n'
        '    }\n'
        '    for(size_t i=0;i<job.count;++i) {\n'
        '        IOReturn retired=vm->retireJobAfterCompletion(job.handles[i]);\n'
        '        if(retired)status=retired;else ++stats_.references_retired;\n'
        '    }\n'
        '    if(status)return poison();\n',
    })

    c_sources = [
        smmu / 'ArmSmmu4K.c',
        smmu / 'ArmSmmu4KContext.c',
        smmu / 'ArmSmmu4KMmio.c',
        smmu / 'ArmSmmu4KProgram.c',
        smmu / 'ArmSmmu4KStreams.c',
        smmu / 'ArmSmmu4KLive.c',
        fw_kit / 'AdrenoFirmware.c',
        fw_kit / 'AdrenoHfiStartup.c',
        fw_kit / 'AdrenoHfiVotes.c',
        gen_hfi,
        pm4 / 'AdrenoPM4.c',
        pkg / 'Tb710fuAddon.c',
        pkg / 'QcomRpmh.c',
        pkg / 'ShengGmu.c',
        pkg / 'ShengGmuCommandDb.c',
        pkg / 'ShengGmuVotes.c',
    ]

    cpp_sources = [
        adreno / 'NativeAdrenoSha256.cpp',
        adreno / 'NativeAdrenoCpInit.cpp',
        adreno / 'NativeAdrenoRing.cpp',
        adreno / 'NativeAdrenoPreempt.cpp',
        adreno / 'NativeAdrenoPwrup.cpp',
        adreno / 'NativeAdrenoCpu.cpp',
        adreno / 'NativeAdrenoMemory.cpp',
        adreno / 'NativeAdrenoPool.cpp',
        adreno / 'NativeAdrenoSmmuMemory.cpp',
        adreno / 'NativeAdrenoSmmuContext.cpp',
        gen_gpu_ctx,
        adreno / 'NativeAdrenoVm.cpp',
        gen_submit,
        adreno / 'NativeAdrenoUserClient.cpp',
        gen_publish,
        adreno / 'NativeAdrenoTimer.cpp',
        pkg / 'Tb710fuA750Driver.cpp',
    ]

    includes = [
        pkg, smmu, fw_kit, pm4, adreno, out,
        tree / 'build/storage-abi/include',
        tree / '.cache/xnu-work/osfmk',
        tree / '.cache/xnu-work/libkern',
    ]

    objects = []
    for source in c_sources + cpp_sources:
        is_cpp = source.suffix == '.cpp'
        record = cpp_record if is_cpp else c_record
        obj = out / (source.stem + '.o')
        cmd = build_compile_cmd(record, source, obj, includes, [], is_cpp)
        res = subprocess.run(cmd, cwd=record['directory'], text=True,
                             stdout=subprocess.PIPE, stderr=subprocess.STDOUT)
        (out / (source.stem + '.log')).write_text(res.stdout)
        if res.returncode:
            raise SystemExit(f'{source.name} compile failed:\n{res.stdout[-8000:]}')
        target.check_object(obj.read_bytes(), source.name)
        objects.append(obj)

    objects.extend(accel_objs)

    defined = subprocess.check_output(['xcrun', 'nm', '-g', '-U', '-n', *map(str, objects)], text=True)
    all_syms = subprocess.check_output(['xcrun', 'nm', *map(str, objects)], text=True)
    for bad in FORBIDDEN_SYMBOLS:
        if bad in all_syms:
            raise SystemExit(f'Forbidden legacy GPU symbol leaked into libTb520fuA750.a: {bad}')
    for sym in REQUIRED_SYMBOLS:
        if sym not in defined:
            raise SystemExit(f'Required symbol missing from libTb520fuA750.a: {sym}')

    subprocess.run(['xcrun', 'libtool', '-static', '-o', str(archive), *map(str, objects)], check=True)
    digest = sha(archive)
    (out / 'build-report.json').write_text(json.dumps({
        'archive': str(archive),
        'archive_sha256': digest,
        'accelerator_abi_sha256': sha(plan_src),
        'objects_sha256': {o.name: sha(o) for o in objects},
        'required_symbols_verified': list(REQUIRED_SYMBOLS),
    }, indent=2) + '\n')

    link_target = records / 'mach.development.bcm2837.unstripped.noctf'
    stamp = records / '.tb520fu-a750-link-input.json'
    stamp_text = json.dumps({'archive': str(archive), 'archive_sha256': digest}, indent=2) + '\n'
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
