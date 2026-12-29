import json
from pathlib import Path
import struct
import sys
import tempfile
import unittest
from unittest.mock import patch
import zlib

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import dualboot as d


class LayoutTests(unittest.TestCase):
    def test_stock_and_default(self):
        layout, info = d.plan()
        original = d.fixture()
        self.assertEqual(layout.table[:15 * 128], original.table[:15 * 128])
        self.assertEqual([p['name'] for p in layout.entries[15:]],
                         ['userdata', 'macos_esp', 'macos', 'macos_data'])
        self.assertEqual(original.entries[7]['start'], 721984 // 8)
        self.assertEqual(layout.entries[15]['start'], 5972392)
        self.assertEqual(layout.entries[-1]['end'], 60884986)
        self.assertEqual(info['overlay_lba'], 39650682)
        self.assertEqual(info['bitmap_blocks'], 640)
        self.assertEqual(info['partitions'][15]['bytes'], 96 * d.G)

    def test_capacity_matrix(self):
        for android, root, data, esp in [(48, 24, 128, 1), (128, 24, 48, 2), (96, 24, 80, 1),
                                         (16, 17, 174, 1), (56, 22, 128, 2)]:
            layout, info = d.plan(android, root, data, esp)
            for p in layout.entries[16:]:
                self.assertEqual(p['start'] % d.ALIGN, 0)
            self.assertLess(info['alignment_gap_blocks'], d.ALIGN)
            self.assertGreaterEqual(info['extra_blocks'], 0)
            sizes = [p['bytes'] for p in info['partitions'][15:]]
            self.assertEqual(sizes[:3], [android * d.G, esp * d.G, root * d.G])
            self.assertEqual(sum(sizes) + info['alignment_gap_blocks'] * d.B, 439300760 * 512)

    def test_reject_overflow_and_missing_reserve(self):
        for args in [(96, 24, 128), (96, 24, 88), (96, 16, 80), (209, 24, 1), (16, 17, 175)]:
            with self.assertRaises(ValueError):
                d.plan(*args)

    def test_bad_inputs(self):
        for bad in (-1, 0, 1.25, True, '96', 10**100):
            for idx in range(4):
                args = [96, 24, 80, 1]
                args[idx] = bad
                with self.assertRaises(ValueError):
                    d.plan(*args)

    def test_corrupt_primary_and_backup(self):
        layout, _ = d.plan()
        for side, offset in [(0, 510), (0, 4096 + 16), (0, 8192), (1, 3), (1, -4096 + 16)]:
            copies = [bytearray(layout.primary), bytearray(layout.backup)]
            copies[side][offset] ^= 1
            with self.assertRaises(ValueError):
                d.gpt.GPT(*copies, d.B, d.TOTAL)

    def test_overlapping_and_duplicate_entries(self):
        layout, _ = d.plan()
        for field in [16, 32]:
            table = bytearray(layout.table)
            width = 16 if field == 16 else 8
            offset = 17 * 128 + field
            table[offset:offset + width] = table[offset - 128:offset - 128 + width]
            with self.assertRaises(ValueError):
                d.tables(table)

    def test_seed_mismatch(self):
        info = d.plan()[1]
        with self.assertRaisesRegex(ValueError, 'logical size'):
            d.data_header(d.prepare(None, d.plan(48, 24, 128)[1])[d.SEED], info)
        with self.assertRaises(ValueError):
            d.data_header(b'DBRDISK1', info)

    def test_header_crc(self):
        info = d.plan()[1]
        header = d.data_header(d.prepare(None, info)[d.SEED], info)
        self.assertEqual(header[:8], b'SHNGDATA')
        self.assertEqual(struct.unpack_from('<I', header, 60)[0], zlib.crc32(header[:60]))

    def test_unsafe_arguments(self):
        for flag in ['data-reset=1', 'log-reserve=0', 'tb520fu-data-partition=userdata',
                     'tb520fu-root-partition=userdata', 'x' * 1024]:
            menu = f'''[[entry]]
type="xnu"
path="Payloads/kernel.macho"
initrd="Payloads/{d.SEED}"
args="data-persist=2 {flag}"
'''
            with patch.object(d, 'regular'), patch.object(d, 'mtool', return_value=menu.encode()):
                with self.assertRaises(ValueError):
                    d.prepare(Path('unused'), d.plan()[1])


class OfflineTests(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.out = Path(tmp.name) / 'result'
        self.layout, self.info = d.plan()

    def test_install_and_readback(self):
        report = d.install(self.out, self.layout, self.info)
        image = self.out / 'lun0.sim'
        self.assertEqual(image.stat().st_size, d.TOTAL * d.B)
        self.assertLess(image.stat().st_blocks * 512, 64 * 1024**2)
        self.assertFalse(report['bootable'])
        self.assertEqual(json.loads((self.out / 'verified.json').read_text()), report)
        d.recheck(self.out)
        with image.open('r+b') as f:
            f.seek((self.info['overlay_lba'] + 1) * d.B)
            f.write(b'X')
        with self.assertRaisesRegex(ValueError, 'bitmap'):
            d.recheck(self.out)
        files = d.prepare(None, self.info)
        with self.assertRaisesRegex(ValueError, 'bitmap'):
            d.verify(image, self.layout, self.info, files, d.data_header(files[d.SEED], self.info),
                     None, report['esp_sha256'])

    def test_failed_verification_not_published(self):
        with patch.object(d, 'verify', side_effect=ValueError('interrupted')):
            with self.assertRaises(ValueError):
                d.install(self.out, self.layout, self.info)
        self.assertEqual(list(self.out.iterdir()), [])

    def test_refuses_existing_destination_and_symlink(self):
        self.out.mkdir()
        marker = self.out / 'lun0.sim'
        marker.write_bytes(b'keep')
        link = self.out.parent / 'link'
        link.symlink_to(self.out)
        for path in [self.out, marker, link]:
            with self.assertRaises((OSError, ValueError)):
                d.install(path, self.layout, self.info)
        self.assertEqual(marker.read_bytes(), b'keep')

    def test_invalid_receipt(self):
        self.out.mkdir()
        fake = dict(self.info, synthetic_gpt=True, bootable=False)
        fake['overlay_lba'] -= 1
        (self.out / 'verified.json').write_text(json.dumps(fake))
        with self.assertRaisesRegex(ValueError, 'layout differs'):
            d.recheck(self.out)

    def test_reject_incomplete_sources(self):
        with self.assertRaises(ValueError):
            d.install(self.out, self.layout, self.info, root=self.out)
        with self.assertRaises(ValueError):
            d.install(self.out, self.layout, self.info, root=Path(__file__), payload=Path(__file__))
        self.assertFalse(self.out.exists())


if __name__ == '__main__':
    unittest.main()
