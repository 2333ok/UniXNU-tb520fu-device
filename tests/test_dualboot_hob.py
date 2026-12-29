"""Synthetic SEC window and PI HOB fixtures, no binaries or MMIO."""
from pathlib import Path
import struct
import unittest

import lapis_hob as h
import stock_fv as fv


class StockWindow(unittest.TestCase):
    def setUp(self):
        self.w = bytearray(1 << 20)
        for pos, key, address, guid in [(0x100, h.SCHED, 0x900, 0x800),
                                        (0x200, h.DTB, 0xa00, 0x810)]:
            self.w[guid:guid+16] = key
            struct.pack_into('<15I', self.w, pos, 0xd10083ff, 0xa9017bfd, 0x910043fd,
                             0x90000008, 0x91000108 | address << 10, 0xf90007e8,
                             0x90000000, 0x91000000 | guid << 10, 0x52800108,
                             0x2a0803e2, 0x910023e1, 0x94000000, 0xa9417bfd,
                             0x910083ff, 0xd65f03c0)
        struct.pack_into('<Q80xQ', self.w, 0x900, 0x1000b, h.BASE+0xb00)
        struct.pack_into('<QQ', self.w, 0xa00, 0x10002, h.BASE+0x300)
        struct.pack_into('<II', self.w, 0x300, 0xd65f03c0, 0xd65f03c0)
        struct.pack_into('<Q', self.w, 0xb00, h.BASE+0x304)

    def parse(self):
        return h.interfaces(self.w, (0x100, 0x500), (0x800, 0x400))

    def test_valid(self):
        self.assertEqual(self.parse(), tuple(h.BASE+x for x in (0x900,0xa00,0xb00,0x304)))

    def test_duplicate(self):
        self.w[0x400:0x440] = self.w[0x100:0x140]
        with self.assertRaises(ValueError):
            self.parse()

    def test_truncated_missing_unterminated(self):
        for pos in (0x100, 0x200, 0x138):
            orig = self.w[pos]
            self.w[pos] ^= 1
            with self.assertRaises(ValueError):
                self.parse()
            self.w[pos] = orig
        with self.assertRaises(ValueError):
            h.candidates(self.w[:-1])

    def test_versions_pointers(self):
        for offset, val in [(0x900, 0x10004), (0xa00, 0), (0x958, 0), (0x958, h.BASE+0xbf8),
                            (0xb00, h.BASE+h.LIMIT), (0xb00, h.BASE+0x301),
                            (0xa08, h.BASE+0x800)]:
            old = self.w[offset:offset+8]
            struct.pack_into('<Q', self.w, offset, val)
            with self.assertRaises(ValueError):
                self.parse()
            self.w[offset:offset+8] = old

    def test_guid_hobs(self):
        sched, dtb, _, _ = self.parse()
        expected = {h.INFO: 0xa7601000, h.SCHED: sched, h.DTB: dtb, h.SHIM: 0xa7103000}
        rows = b''.join(struct.pack('<HHI16sQ', 4, 32, 0, k, v) for k,v in expected.items())
        end = struct.pack('<HHI', 0xffff, 8, 0)
        self.assertEqual(h.check_hobs(end, expected), set(expected))
        self.assertEqual(h.check_hobs(rows+end, expected), set())
        self.assertEqual(h.check_hobs(rows[32:]+end, expected), {h.INFO})
        for bad in (rows, rows+rows+end, rows[:24]+bytes(8)+end, rows[:-1]+end,
                    end+end, bytes(8)+end, rows[:24]+bytes([1])*8+end):
            with self.assertRaises(ValueError):
                h.check_hobs(bad, expected)


class CompiledMap(unittest.TestCase):
    def test_table(self):
        first = h.ROW.pack(b'RSRV0', 4096, 4096, 1, 0, 0, 0, 1)
        last = h.ROW.pack(b'APSS_HM', 8192, 4096, 2, 1, 1024, 11, 6)
        s = h.ROW.pack(b'SMMU', 0x15000000, 0x200000, 2, 1, 1024, 11, 6)
        self.assertEqual(h.descriptors(b'SMMU\0'+first+s+last)[0]['SMMU'][0], 0x15000000)
        for bad in (first+last[:-1], first+first+last, first+s+s+last,
                    first+s[:64]+bytes(8)+last):
            with self.assertRaises(ValueError):
                h.descriptors(bad)

    def test_unexpected_mmio(self):
        board = fv.regions(Path(__file__).resolve().parents[1] /
                           'firmware/overlay/Platforms/Lenovo/tb520fuPkg')
        for key in ('UFS_HCI', 'UFS_GCC'):
            subset = {k:v for k,v in board.items() if k != key}
            with self.assertRaisesRegex(ValueError, 'unexpected UFS'):
                fv.layout(subset, subset, 0x300000, 0x300000)
