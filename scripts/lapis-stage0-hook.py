#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Hook/unhook TB520FU Stage 0 + BootShim/UEFI onto an Android v4 boot.img.

Default mode produces a dualboot boot.img with boot-time OS selection menu:
  - Normal boot -> enters UniXNU graphical boot menu on macos_esp
  - Selecting Android in menu -> LapisUfsDxe writes one-shot PMK8550 SDAM2 token
    ([0x01, 0xFE] at 0x50..0x51), reboots, Stage 0 clears it & jumps to Android
  - Charger / recovery bootargs -> jumps immediately to original Android kernel
  - Optional --key-trigger restores Android-direct with single-key Vol+/Vol- -> UEFI
  - Optional --force-uefi sets LAPIS_STAGE0_FLAG_FORCE_UEFI strictly for testing
  - Optional --seal <avbtool.py> pads & seals to 96 MiB (100663296 B) with AVB NONE/SHA-256
"""
import argparse
import hashlib
import hmac
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import zlib

PAGE = 4096
SHIM_ALIGN = 2 << 20
BRANCH_LIMIT = 1 << 27
V4_HEADER_BYTES = 1584
BOOT_CAPACITY = 96 << 20  # 100663296 bytes (HA2437CC boot_a/boot_b)
KERNEL_LOAD = 0xA8000000
MAX_TOTAL_IMAGE = 0x0E000000  # 224 MiB, clear of 0xB6FA4000 initrd/DTB

STAGE0_MAGIC = b'LAPIS-STAGE0-V1\0'
STAGE0_META_BYTES = 272
STAGE0_STACK_BYTES = 8192
STAGE0_LIMIT = 65536
BOOTARG_CAP = 64

# Verified HA2437CC SPMI v7 & physical key / PMK8550 SDAM2 constants (live.dts).
SPMI_CORE = 0x0C400000
SPMI_CNFG = 0x0C42D000
SPMI_OBSV = 0x0C440000
SPMI_CHNL = 0x0C500000
PON_PPID = 0x013
GPIO6_PPID = 0x18D
SDAM_PPID = 0x071
SDAM_OFFSET = 0x50
PON_PWR_BIT = 0x80
PON_VOLDOWN_BIT = 0x40
GPIO6_VOLUP_BIT = 0x01

FLAG_FORCE_UEFI = 1 << 0
FLAG_DEFAULT_MENU = 1 << 1

CHARGER_ARGS = b'androidboot.mode=charger androidboot.mode=charging'.ljust(BOOTARG_CAP, b'\0')
RECOVERY_ARGS = b'androidboot.mode=recovery'.ljust(BOOTARG_CAP, b'\0')

# struct lapis_stage0_meta after 16-byte magic (256 bytes):
#   Q   stage0_offset
#   I   orig_code1
#   I   have_android
#   4Q  uefi_offset, uefi_size, orig_image_size, orig_kernel_size
#   3Q  spmi_core, spmi_cnfg, spmi_obsv
#   I   flags
#   2H  pon_ppid, gpio_ppid
#   4B  pon_power_bit, pon_vol_down_bit, gpio_vol_up_bit, sdam_offset
#   H2x sdam_ppid, pad2[2]
#   Q   spmi_chnl
#   32x reserved[32]
#   64s charger_args
#   64s recovery_args
META_TAIL = struct.Struct('<QII4Q3QIHH4BH2xQ32x64s64s')
assert 16 + META_TAIL.size == STAGE0_META_BYTES


def need(cond, msg):
    if not cond:
        raise ValueError(msg)


def align(n, b=PAGE):
    return (n + b - 1) // b * b


def u32(buf, off):
    return struct.unpack_from('<I', buf, off)[0]


def validate_stage0(stage0):
    need(STAGE0_META_BYTES + STAGE0_STACK_BYTES < len(stage0) <= STAGE0_LIMIT and len(stage0) % 4 == 0,
         f'invalid stage0 size ({len(stage0)})')
    pos = stage0.find(STAGE0_MAGIC)
    need(pos >= 0 and stage0.find(STAGE0_MAGIC, pos + 1) < 0, 'stage0 magic not found uniquely')
    need(pos % 16 == 0 and pos + STAGE0_META_BYTES + STAGE0_STACK_BYTES <= len(stage0),
         'stage0 metadata/stack alignment or bounds invalid')
    need(not any(stage0[pos + 16:pos + STAGE0_META_BYTES]), 'stage0 metadata already populated')
    need(not any(stage0[pos + STAGE0_META_BYTES:pos + STAGE0_META_BYTES + STAGE0_STACK_BYTES]),
         'stage0 stack non-zero')
    return pos


def parse_avb_footer(data):
    if len(data) < 64 or data[-64:-60] != b'AVBf':
        return None
    _, _, orig_size, vb_off, vb_size = struct.unpack_from('>IIQQQ', data[-64:], 4)
    need(0 < orig_size <= vb_off and 256 <= vb_size and vb_off + vb_size <= len(data) - 64,
         'invalid AVB footer bounds')
    vb = data[vb_off:vb_off + vb_size]
    need(vb[:4] == b'AVB0', 'missing AVB0 header')
    fields = struct.unpack_from('>IIQQIQQQQQQQQQQQII', vb, 4)
    auth_size, aux_size = fields[2], fields[3]
    desc_off, desc_size = fields[13], fields[14]
    rollback, flags, rollback_loc = fields[15], fields[16], fields[17]
    pos = 256 + auth_size + desc_off
    end = pos + desc_size
    props = {}
    while pos < end:
        tag, num_bytes = struct.unpack_from('>QQ', vb, pos)
        pos += 16
        body = vb[pos:pos + num_bytes]
        pos += num_bytes
        if tag == 0:
            klen, vlen = struct.unpack_from('>QQ', body, 0)
            key = body[16:16 + klen].decode('utf-8')
            val = body[16 + klen + 1:16 + klen + 1 + vlen].decode('utf-8')
            props[key] = val
        elif tag == 2:
            img_len = struct.unpack_from('>Q', body, 0)[0]
            alg = body[8:40].split(b'\0', 1)[0].decode('ascii')
            nlen, slen, dlen = struct.unpack_from('>III', body, 40)
            need(img_len == orig_size and alg in ('sha256', 'sha512'), 'invalid AVB hash descriptor')
            h = hashlib.new(alg, body[116 + nlen:116 + nlen + slen])
            h.update(memoryview(data)[:orig_size])
            need(hmac.compare_digest(h.digest(), body[116 + nlen + slen:116 + nlen + slen + dlen]),
                 'AVB digest mismatch')
    return dict(original_size=orig_size, partition_size=len(data),
                rollback_index=rollback, rollback_index_location=rollback_loc,
                flags=flags, props=props)


def unhook_kernel(kernel):
    pos = kernel.find(STAGE0_MAGIC)
    if pos < 0:
        return None
    need(kernel.find(STAGE0_MAGIC, pos + 1) < 0, 'duplicate Stage 0 magic')
    need(len(kernel) >= pos + STAGE0_META_BYTES and kernel[56:60] == b'ARMd', 'corrupt hooked kernel')
    fields = META_TAIL.unpack_from(kernel, pos + 16)
    s0_off, orig_code1, have_android, uefi_off, uefi_size, orig_img_size, orig_kern_size = fields[:7]
    code1 = u32(kernel, 4)
    need(code1 >> 26 == 0b000101 and 4 + ((code1 & 0x03FFFFFF) << 2) == s0_off,
         'hooked code1 does not branch to stage0_offset')
    need(have_android == 1 and 64 <= orig_kern_size <= orig_img_size <= s0_off,
         'invalid restored Android kernel bounds')
    need(not any(kernel[orig_kern_size:s0_off]), 'non-zero gap before stage0')
    need(uefi_size > 0 and uefi_off + uefi_size <= len(kernel), 'invalid UEFI bounds')
    restored = bytearray(kernel[:orig_kern_size])
    struct.pack_into('<I', restored, 4, orig_code1)
    struct.pack_into('<Q', restored, 16, orig_img_size)
    need(STAGE0_MAGIC not in restored, 'restored kernel still has stage0 magic')
    return bytes(restored), bytes(kernel[uefi_off:uefi_off + uefi_size])


def read_android_v4(data):
    avb = parse_avb_footer(data)
    body = data[:avb['original_size']] if avb else data
    need(len(body) >= PAGE and body[:8] == b'ANDROID!' and u32(body, 40) == 4,
         'expected Android boot image v4')
    ksize, rsize, os_ver, hsz = struct.unpack_from('<4I', body, 8)
    need(hsz == V4_HEADER_BYTES, f'expected v4 header {V4_HEADER_BYTES}, got {hsz}')
    sig_size = u32(body, V4_HEADER_BYTES - 4)
    roff = PAGE + align(ksize)
    need(roff + align(rsize) + align(sig_size) <= len(body), 'truncated Android v4 boot image')
    kernel = bytes(body[PAGE:PAGE + ksize])
    if kernel[:2] == b'\x1f\x8b':
        kernel = zlib.decompress(kernel, wbits=31)
    unhooked = unhook_kernel(kernel)
    if unhooked is not None:
        kernel = unhooked[0]
    need(len(kernel) >= 64 and kernel[56:60] == b'ARMd', 'Android kernel is not uncompressed arm64 Image')
    return dict(header=bytearray(body[:hsz]), kernel=kernel,
                ramdisk=bytes(body[roff:roff + rsize]), os_version=os_ver, avb=avb)


def read_uefi_shim(data):
    if len(data) >= PAGE and data[:8] == b'ANDROID!' and u32(data, 40) == 4:
        ksize, rsize, _, hsz = struct.unpack_from('<4I', data, 8)
        need(hsz == V4_HEADER_BYTES and rsize == 0 and PAGE + ksize <= len(data), 'invalid UEFI v4 image')
        k = data[PAGE:PAGE + ksize]
        if k[:2] == b'\x1f\x8b':
            dec = zlib.decompressobj(wbits=31)
            k = dec.decompress(k) + dec.flush()
        shim = bytes(k)
    else:
        shim = bytes(data)
    need(len(shim) >= 64 and shim[56:60] == b'ARMd', 'UEFI input is not an arm64 BootShim Image')
    img_size = struct.unpack_from('<Q', shim, 16)[0]
    need(img_size == len(shim), f'BootShim image_size ({img_size:#x}) != byte length ({len(shim):#x})')
    return shim


def compose(android_kernel, stage0, meta_pos, shim, force_uefi=False, default_menu=True):
    code1, _, orig_img_size, flags = struct.unpack_from('<IQQQ', android_kernel, 4)
    need((flags & 1) == 0 and orig_img_size >= len(android_kernel), 'invalid Android arm64 Image header')
    need(code1 >> 26 == 0b000101, 'Android code1 is not unconditional branch')
    imm = code1 & 0x03FFFFFF
    if imm & 0x02000000:
        imm -= 0x04000000
    target = 4 + imm * 4
    need(64 <= target <= len(android_kernel) - 4, 'Android branch target outside kernel')

    s0_off = align(orig_img_size, PAGE)
    need(s0_off - 4 < BRANCH_LIMIT, 'Stage 0 exceeds 128 MiB branch range')
    uefi_off = align(s0_off + len(stage0), SHIM_ALIGN)
    end = uefi_off + len(shim)
    total_img_size = align(end, PAGE)
    need(total_img_size <= MAX_TOTAL_IMAGE, f'combined image ({total_img_size:#x}) too large')

    meta_flags = (FLAG_FORCE_UEFI if force_uefi else 0) | (FLAG_DEFAULT_MENU if default_menu else 0)
    populated = bytearray(stage0)
    META_TAIL.pack_into(
        populated, meta_pos + 16,
        s0_off, code1, 1,
        uefi_off, len(shim), orig_img_size, len(android_kernel),
        SPMI_CORE, SPMI_CNFG, SPMI_OBSV,
        meta_flags,
        PON_PPID, GPIO6_PPID,
        PON_PWR_BIT, PON_VOLDOWN_BIT, GPIO6_VOLUP_BIT, SDAM_OFFSET,
        SDAM_PPID,
        SPMI_CHNL,
        CHARGER_ARGS, RECOVERY_ARGS,
    )
    out = bytearray(end)
    out[:len(android_kernel)] = android_kernel
    out[s0_off:s0_off + len(populated)] = populated
    out[uefi_off:end] = shim
    struct.pack_into('<I', out, 4, 0x14000000 | ((s0_off - 4) >> 2))
    struct.pack_into('<Q', out, 16, total_img_size)
    return bytes(out), dict(stage0_offset=s0_off, uefi_offset=uefi_off,
                            uefi_size=len(shim), total_image_size=total_img_size,
                            flags=meta_flags)


def write_v4(header, kernel, ramdisk):
    hdr = bytearray(header)
    struct.pack_into('<I', hdr, 8, len(kernel))
    struct.pack_into('<I', hdr, V4_HEADER_BYTES - 4, 0)
    out = bytearray(hdr) + bytes(PAGE - len(hdr))
    for sec in (kernel, ramdisk):
        if sec:
            out += sec + bytes((-len(sec)) % PAGE)
    return bytes(out)


def seal_avb(payload, avb_meta, avbtool, out_path):
    need(len(payload) + (1 << 20) <= BOOT_CAPACITY, 'payload exceeds 96 MiB boot partition')
    props = avb_meta['props'] if avb_meta else {}
    salt_seed = bytearray(b'lapis-avb-salt\0boot\0') + hashlib.sha256(payload).digest()
    for k in sorted(props):
        salt_seed += k.encode('utf-8') + b'\0' + props[k].encode('utf-8') + b'\0'
    cmd = [
        sys.executable, str(avbtool), 'add_hash_footer',
        '--partition_name', 'boot',
        '--partition_size', str(BOOT_CAPACITY),
        '--algorithm', 'NONE',
        '--hash_algorithm', 'sha256',
        '--salt', hashlib.sha256(salt_seed).hexdigest(),
        '--rollback_index', str(avb_meta['rollback_index'] if avb_meta else 0),
        '--rollback_index_location', str(avb_meta['rollback_index_location'] if avb_meta else 0),
        '--flags', str(avb_meta['flags'] if avb_meta else 0),
    ]
    for k in sorted(props):
        cmd.extend(['--prop', f'{k}:{props[k]}'])
    out_path.parent.mkdir(parents=True, exist_ok=True)
    fd, tmp = tempfile.mkstemp(prefix='.lapis-s0.', dir=out_path.parent)
    tmp_p = Path(tmp)
    try:
        with os.fdopen(fd, 'wb') as f:
            f.write(payload)
        subprocess.run([*cmd, '--image', str(tmp_p)], check=True, capture_output=True, text=True)
        os.replace(tmp_p, out_path)
    except Exception:
        tmp_p.unlink(missing_ok=True)
        raise


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('--android', type=Path, required=True, help='Android v4 boot.img (fresh or hooked)')
    ap.add_argument('--stage0', type=Path, help='Stage 0 flat binary (stage0.bin)')
    ap.add_argument('--uefi', type=Path, help='BootShim+UEFI image (v4 boot.img or raw arm64 Image)')
    ap.add_argument('--force-uefi', action='store_true', help='Test-only: force Stage 0 -> UEFI path')
    ap.add_argument('--key-trigger', action='store_true',
                    help='Legacy Android-direct mode (hold Vol+/Vol- after splash for UEFI menu)')
    ap.add_argument('--seal', type=Path, help='Optional avbtool.py to seal to 96 MiB with AVB hash footer')
    ap.add_argument('--unhook-kernel', action='store_true', help='Extract original Android kernel only')
    ap.add_argument('-o', '--output', type=Path, required=True)
    args = ap.parse_args(argv)

    android = read_android_v4(args.android.read_bytes())
    if args.unhook_kernel:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(android['kernel'])
        print(hashlib.sha256(android['kernel']).hexdigest(), args.output)
        return

    need(args.stage0 and args.uefi, '--stage0 and --uefi are required')
    stage0 = args.stage0.read_bytes()
    meta_pos = validate_stage0(stage0)
    shim = read_uefi_shim(args.uefi.read_bytes())
    combined, info = compose(android['kernel'], stage0, meta_pos, shim,
                             force_uefi=args.force_uefi, default_menu=not args.key_trigger)
    payload = write_v4(android['header'], combined, android['ramdisk'])

    if args.seal:
        seal_avb(payload, android['avb'], args.seal, args.output)
    else:
        args.output.parent.mkdir(parents=True, exist_ok=True)
        args.output.write_bytes(payload)

    final = args.output.read_bytes()
    print(f"stage0={info['stage0_offset']:#x} uefi={info['uefi_offset']:#x} "
          f"uefi_size={info['uefi_size']:#x} total_img={info['total_image_size']:#x} "
          f"flags={info['flags']:#x} file_bytes={len(final)}")
    print(hashlib.sha256(final).hexdigest(), args.output)


if __name__ == '__main__':
    main()
