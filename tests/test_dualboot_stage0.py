# SPDX-License-Identifier: BSD-2-Clause-Patent
import importlib.util
import struct
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
SPEC = importlib.util.spec_from_file_location('lapis_stage0_hook', ROOT / 'scripts/lapis-stage0-hook.py')
HOOK = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(HOOK)


def make_fake_android_kernel(size=0x20000, img_size=0x30000):
    buf = bytearray(size)
    # code0=nop, code1=b +0x1000 (0x140003ff), text_off=0, image_size, flags=0xa, ARMd
    struct.pack_into('<IIQQQ', buf, 0, 0xD503201F, 0x140003FF, 0, img_size, 0xA)
    buf[56:60] = b'ARMd'
    buf[0x1000:0x1010] = b'ANDROID_ENTRY_OK'
    return bytes(buf)


def make_fake_stage0():
    # 256 bytes code + 272 bytes meta + 8192 bytes stack
    code = bytearray(256)
    meta = HOOK.STAGE0_MAGIC + bytes(HOOK.STAGE0_META_BYTES - 16)
    stack = bytes(HOOK.STAGE0_STACK_BYTES)
    return bytes(code) + meta + stack


def make_fake_shim(size=0x4000):
    buf = bytearray(size)
    struct.pack_into('<IIQQQ', buf, 0, 0xD503201F, 0x14000010, 0xA7100000, size, 0)
    buf[56:60] = b'ARMd'
    return bytes(buf)


class TestStage0Hook(unittest.TestCase):
    def test_hook_unhook_and_idempotent_rehook(self):
        ak = make_fake_android_kernel()
        s0 = make_fake_stage0()
        shim = make_fake_shim()
        meta_pos = HOOK.validate_stage0(s0)
        combined, info = HOOK.compose(ak, s0, meta_pos, shim, force_uefi=False)
        self.assertEqual(info['stage0_offset'], 0x30000)
        self.assertEqual(info['uefi_offset'] % HOOK.SHIM_ALIGN, 0)
        self.assertEqual(combined[info['uefi_offset']:info['uefi_offset'] + len(shim)], shim)
        # Branch at +4 targets stage0_offset exactly.
        code1 = struct.unpack_from('<I', combined, 4)[0]
        self.assertEqual(code1 >> 26, 0b000101)
        self.assertEqual(4 + ((code1 & 0x03FFFFFF) << 2), info['stage0_offset'])
        # Unhook restores original Android kernel byte-for-byte.
        restored, extracted_shim = HOOK.unhook_kernel(combined)
        self.assertEqual(restored, ak)
        self.assertEqual(extracted_shim, shim)
        # Re-hooking produces byte-identical output.
        combined2, _ = HOOK.compose(restored, s0, meta_pos, shim, force_uefi=False)
        self.assertEqual(combined, combined2)

    def test_force_uefi_and_default_menu_flags(self):
        ak = make_fake_android_kernel()
        s0 = make_fake_stage0()
        shim = make_fake_shim()
        meta_pos = HOOK.validate_stage0(s0)
        # Default mode sets FLAG_DEFAULT_MENU and SDAM2 metadata.
        combined, info = HOOK.compose(ak, s0, meta_pos, shim, force_uefi=False)
        fields = HOOK.META_TAIL.unpack_from(combined, info['stage0_offset'] + meta_pos + 16)
        self.assertEqual(fields[10], HOOK.FLAG_DEFAULT_MENU)
        self.assertEqual(fields[7], HOOK.SPMI_CORE)
        self.assertEqual(fields[8], HOOK.SPMI_CNFG)
        self.assertEqual(fields[9], HOOK.SPMI_OBSV)
        self.assertEqual(fields[11], HOOK.PON_PPID)
        self.assertEqual(fields[12], HOOK.GPIO6_PPID)
        self.assertEqual(fields[16], HOOK.SDAM_OFFSET)
        self.assertEqual(fields[17], HOOK.SDAM_PPID)
        self.assertEqual(fields[18], HOOK.SPMI_CHNL)
        # Legacy --key-trigger clears FLAG_DEFAULT_MENU; --force-uefi sets bit 0.
        combined_k, info_k = HOOK.compose(ak, s0, meta_pos, shim, force_uefi=True, default_menu=False)
        fields_k = HOOK.META_TAIL.unpack_from(combined_k, info_k['stage0_offset'] + meta_pos + 16)
        self.assertEqual(fields_k[10], HOOK.FLAG_FORCE_UEFI)


if __name__ == '__main__':
    unittest.main()
