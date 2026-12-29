"""Pure host tests. No stock binaries, device or firmware execution needed."""
from pathlib import Path
import unittest
from uuid import UUID

import stock_fv as fv


class OfflineVolume(unittest.TestCase):
    def setUp(self):
        self.board = fv.regions(Path(__file__).resolve().parents[1] /
                                'firmware/overlay/Platforms/Lenovo/tb520fuPkg')
        self.board.pop('UFS_HCI')
        self.board.pop('UFS_GCC')
        self.ids = [str(UUID(int=n)) for n in range(1, 41)]
        order = b''.join(UUID(g).bytes_le for g in self.ids)
        self.files = [(fv.APRIORI, 2, [(25, order)])]
        for i, g in enumerate([*self.ids, fv.REPORT]):
            self.files.append((g, 7 if i else 5, [(21, str(i).encode('utf-16le')), (16, b'pe')]))

    def test_boundary(self):
        self.assertEqual(fv.layout(self.board, self.board, 0x300000, 0x400000), 0)

    def test_capacity(self):
        for fd, size in [(0x300001, 1), (0x300000, 0x400001), (0x300000, 0)]:
            with self.assertRaises(ValueError):
                fv.layout(self.board, self.board, fd, size)

    def test_reservations(self):
        for key, region in [('extra', (0xa7101000, 4096)), ('DXE_Heap', (0xb8000000, 0x1ba00000)),
                            ('Ramoops_Reserved', (0xa2000000, 0x200000)), ('SMEM', (0x81d00000, 4096))]:
            with self.assertRaises(ValueError):
                fv.layout({**self.board, key: region}, self.board, 0x300000, 1)

    def test_apriori(self):
        self.assertEqual(len(fv.dispatch(self.files, self.ids)), 41)
        self.files[0][2][0] = (25, bytes(640))
        with self.assertRaisesRegex(ValueError, 'APRIORI'):
            fv.dispatch(self.files, self.ids)

    def test_extra_missing_duplicate(self):
        for rows in [self.files[:-1], self.files+[self.files[1]], self.files[::-1]]:
            with self.assertRaises(ValueError):
                fv.dispatch(rows, self.ids)
        with self.assertRaisesRegex(ValueError, 'duplicate'):
            fv.dispatch(self.files, self.ids[:-1]+self.ids[:1])

    def test_driver_conflicts(self):
        for name in ['DiskIoDxe', 'PartitionDxe', 'Tb520fuKeyInputDxe', 'LapisWarm', 'LapisUfs']:
            for index in [2, 3]:
                self.files[index][2][0] = (21, name.encode('utf-16le'))
            with self.assertRaisesRegex(ValueError, 'conflicting'):
                fv.dispatch(self.files, self.ids)

    def test_depex(self):
        token = UUID(fv.REPORT)
        self.assertEqual(list(fv.pushes(b'\x02'+token.bytes_le+b'\x08')), [token])
        for code in [b'\x02', b'\x06', b'\x08\x08', b'\x09\x08']:
            with self.assertRaises(ValueError):
                list(fv.pushes(code))
