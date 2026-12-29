"""Negative controls for the offline snapshot audit."""
from pathlib import Path
import runpy
import sys
import unittest
import zlib

audit = runpy.run_path(str(Path(__file__).resolve().parents[1]/'scripts/audit-lapis-log.py'))['audit']
SIZE = 4160*3


def encode(text, truncated=0):
    body = b'LPR2 %d%08x%016x\n' % (truncated, len(text), 0) + text
    record = (body + b'%08x\n' % zlib.crc32(body)).ljust(4160)
    return b''.join(record[:4]+bytes([i])+record[5:] for i in b'ABC')


class TestReplay(unittest.TestCase):
    def test_ambiguous(self):
        with self.assertRaisesRegex(ValueError, 'ambiguous'):
            audit(encode(b'one')+encode(b'two'))

    def test_truncated(self):
        with self.assertRaisesRegex(ValueError, 'truncated'):
            audit(encode(b'x', 1))

    def test_damaged(self):
        with self.assertRaisesRegex(ValueError, 'no recoverable'):
            audit(encode(b'data').replace(b'data', b'DATA'))

    def test_incomplete(self):
        with self.assertRaisesRegex(ValueError, 'MMIO'):
            audit(encode(b'SYNTHETIC\r\nLAPIS DIAG v1 hex\r\n'))

    def test_conflicting(self):
        with self.assertRaisesRegex(ValueError, 'no recoverable'):
            audit(encode(b'a')[:4160]+encode(b'b')[4160:])


def replay(blob):
    expected = ['', 'HCI SKIP_MAP', 'SMMU SKIP_MAP', 'CLOCK_OFF', 'BUSY',
                'SHARED', 'MULTIPLE', 'route or context changed', 'UNSTABLE',
                'UNMATCHED_BYPASS', 'fault', 'MMIO SKIP', 'READ SKIP']
    assert len(blob) == SIZE*len(expected)
    for index, reason in enumerate(expected):
        info, issues = audit(blob[index*SIZE:(index+1)*SIZE])
        assert (reason in str(issues) if reason else not issues), (info, issues)
        print(index, issues or 'consistent simulation, ownership unknown')
    text = blob[31:31+int(blob[6:14], 16)]
    for old, new, reason in [
        (b'peers=0', b'peers=1', 'SID60'),
        (b'smr=80000060', b'smr=80010060', 'SID60'),
        (b'id1=50000010', b'id1=50000001', 'SID60'),
        (b'topusers=1', b'topusers=0', 'SID60'),
        (b'db=0', b'db=1', 'HCI'),
        (b'axi=3', b'axi=0', 'HCI'),
        (b'align=4', b'align=3', 'geometry'),
        (b'last=3a107ff', b'last=0', 'geometry'),
        (b'owners=1', b'owners=2', 'unconfirmed'),
        (b'HEADER_OK', b'INVALID', 'GPT')]:
        assert reason in str(audit(encode(text.replace(old, new)))[1]), old
    for old, new in [(b'MMIO after', b'MMIO before'), (b'status=0', b'status=1'),
                     (b'slot=0', b'slot=0 slot=0'), (b'cap=0', b'cap=-1')]:
        with unittest.TestCase().assertRaises(ValueError):
            audit(encode(text.replace(old, new)))
    print('13 paired/partial scenarios and 14 valid-CRC mutations PASS')


if __name__ == '__main__':
    replay(Path(sys.argv[1]).read_bytes())
