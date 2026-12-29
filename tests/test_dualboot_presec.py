"""Independent LPS1 decoder tests and cross-architecture export checks."""
from pathlib import Path
import runpy
import struct
import sys
import unittest
import zlib

reader = runpy.run_path(str(Path(__file__).resolve().parents[1]/'scripts/read-presec.py'))
decode, extract = reader['decode'], reader['extract']


def record(**changes):
    fields = [0] * 274
    fields[:19] = [0x3153504c, 1096, 77, 1, 10, 0, 0x8000010, 0x50000010, 0, 0,
                   1, 0, 3, 0, 0, 0, 1, 0x80000060, 3]
    for k, v in changes.items():
        fields[int(k[1:])] = v
    data = struct.pack('<273I', *fields[:-1])
    return data + struct.pack('<I', zlib.crc32(data))


class TestPresec(unittest.TestCase):
    def test_hci_export(self):
        a = [7, 0, 0x80000000, 1, 1, 1, 0, 0, 0x400, 1, 15, 0, 0, 0xffffffff, 1, 0, 0, 0]
        b = a.copy()
        b[0], b[14] = 9, 0
        raw = struct.pack('<37I', *a, *b, 1 << 12)
        trace = raw + struct.pack('<I', zlib.crc32(raw))
        text = b'LAPIS PRESEC ' + record().hex().encode() + b'\r\nLAPIS HCI1 ' + trace.hex().encode() + b'\r\n'
        body = b'LPR2 0%08x%016x\n' % (len(text), 10) + text
        frame = (body + b'%08x\n' % zlib.crc32(body)).ljust(4160)
        blob = b''.join(frame[:4] + bytes([c]) + frame[5:] for c in b'ABC')
        extra = []
        self.assertEqual(extract(blob, 77, extra), record())
        self.assertIn('PENDING', extra[0])
        self.assertIn('STOPPED', extra[1])
        with self.assertRaises(ValueError):
            reader['hci_report'](trace[:-4] + bytes(4))

    def test_hci2_export(self):
        a = [8, 0, 0xf822f800, 1, 0x80000003, 1, 0x4001, 0xf5c7031f, 0x400, 1,
             0x10f, 0x400, 0, 0, 0, 0, 1, 0, 0, 0x88001000, 0, 0, 0x88002000, 0]
        b = a.copy()
        raw = struct.pack('<49I', *a, *b, 0)
        trace = raw + struct.pack('<I', zlib.crc32(raw))
        text = b'LAPIS PRESEC ' + record().hex().encode() + b'\r\nLAPIS HCI2 ' + trace.hex().encode() + b'\r\n'
        body = b'LPR2 0%08x%016x\n' % (len(text), 10) + text
        frame = (body + b'%08x\n' % zlib.crc32(body)).ljust(4160)
        blob = b''.join(frame[:4] + bytes([c]) + frame[5:] for c in b'ABC')
        extra = []
        self.assertEqual(extract(blob, 77, extra), record())
        self.assertIn('RUNNING AHB_HWCG_OFF', extra[0])
        self.assertIn('utrlba=88001000', extra[0])
        self.assertIn('utmrlba=88002000', extra[1])
        self.assertEqual(extra[2], 'HCI delta=000000')
        with self.assertRaises(ValueError):
            reader['hci_report'](trace[:-4] + bytes(4), 2)

    def test_match(self):
        self.assertEqual(decode(record())[1], [(0, 96, 0, 0, 3, False)])

    def test_alias(self):
        self.assertTrue(decode(record(w4=12, w15=1, w17=0x9c600060))[1][0][-1])

    def test_shared(self):
        rows, slots = decode(record(w4=11, w13=1, w14=1, w19=0x80001c01, w20=3))
        self.assertIn('SHARED', rows[0])
        self.assertEqual(slots[-1], (1, 0x1c01, 0, 0, 3, True))

    def test_untrusted_summary(self):
        for i in (1, 3, 4, 6, 7, 10, 11, 12, 13, 14, 15, 16, 17, 18, 272):
            with self.subTest(i=i), self.assertRaises(ValueError):
                decode(record(**{f'w{i}': 0xffffffff}))

    def test_incomplete(self):
        for state in range(4):
            with self.assertRaisesRegex(ValueError, 'incomplete'):
                decode(record(w4=state))

    def test_stale(self):
        with self.assertRaisesRegex(ValueError, 'epoch'):
            extract(record(), 78)

    def test_damage(self):
        with self.assertRaises(ValueError):
            decode(record()[:-1])
        with self.assertRaises(ValueError):
            decode(record()[:-4]+bytes(4))


if __name__ == '__main__':
    out = Path(sys.argv[1])
    raw = (out/'host.bin').read_bytes()
    blob = (out/'console').read_bytes()
    damaged = bytearray(blob)
    for i in range(3):
        damaged[4160*i+100+i] ^= 1
    assert extract(damaged, 77) == raw
    for i in range(3):
        damaged[4160*i+200] ^= 1
    for data in (damaged, blob+blob, blob[:-1]):
        with unittest.TestCase().assertRaises(ValueError):
            extract(data, 77)
    print('LPS1/LPR2 recovery and rejection PASS')
    unittest.main(argv=[sys.argv[0]])
