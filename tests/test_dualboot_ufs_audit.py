"""Synthetic inputs only; the stock cross-check is run separately by audit.sh."""
import struct
import unittest

import lapis_ufs_audit as audit


class Dal(unittest.TestCase):
    def setUp(self):
        self.data = bytearray(0x41000)
        struct.pack_into('<5Q', self.data, 0x409f0, 0x100, *audit.PARENT,
                         audit.PARENT[0], 0x2b7a8)
        self.name(0x100, 'UFS_MEM_UFS_2LANE_G5_REGS')
        for i in range(26):
            ptr = 0x200 + 64*i
            key = ['UFS_MEM_UFS', 'UFS_MEM_ICE'][i] if i < 2 else 'UFS_MEM_%d' % i
            self.name(ptr, key)
            base, size = audit.REGIONS.get(key, (audit.PARENT[0], 1))
            struct.pack_into('<3Q', self.data, 0x2b7a8 + 24*i, ptr, base-audit.PARENT[0], size)

    def name(self, ptr, key):
        self.data[ptr:ptr+len(key)+1] = key.encode() + b'\0'

    def test_valid(self):
        self.assertEqual(len(audit.dal(self.data)), 26)

    def test_bounds(self):
        for end in (0, 0x409f0, 0x40a17):
            with self.assertRaises(ValueError):
                audit.dal(self.data[:end])
        for pos, val in [(0x409f0, 0xffffffffffffffff), (0x40a10, 0x2b7b0),
                         (0x2b7a8, 0), (0x2b7b0, 0xffffffffffffffff),
                         (0x2b7b8, 0), (0x2b7c0, 0x200), (0x2b7d0, 0x8000),
                         (0x2ba18, 0x200)]:
            with self.subTest(pos=pos), self.assertRaises(ValueError):
                data = self.data.copy()
                struct.pack_into('<Q', data, pos, val)
                audit.dal(data)


class Evidence(unittest.TestCase):
    def test_publication_before_parse(self):
        self.assertIn('no HALIOMMU protocol', audit.blockers({}, False, False))
        self.assertIn('IORT initialization unconfirmed', audit.blockers({}, True, False))

    def test_no_mapping_from_preset(self):
        board = {'SMMU': audit.SMMU, 'short': (0x1d84000, 0x2fff)}
        self.assertIn('UFS_MEM_UFS not statically covered', audit.blockers(board, True, True))
        board.update(audit.REGIONS, GCC=audit.GCC)
        self.assertEqual(audit.blockers(board, True, True), ['DMA ownership unknown'])

    def test_consumer_does_not_publish(self):
        # An earlier, unrelated GUID copy cannot stand in for the provider.
        image = bytearray(0x20000)
        key = bytes(range(16))
        image[0x1e258:0x1e268] = key
        provider = bytearray(0xc000)
        provider[0xb068:0xb078] = key
        modules = {'other': ('', key, []), 'HALIOMMU': ('', provider, []),
                   'UFSDxe': ('', image, [])}
        edge = ('UFSDxe', 'HALIOMMU')
        self.assertNotIn(edge, audit.gaps(modules, set()))
        self.assertIn(edge, audit.gaps(modules, {'HALIOMMU'}))
        modules['HALIOMMU'] = modules.pop('HALIOMMU')
        self.assertIn(edge, audit.gaps(modules, set()))
        with self.assertRaises(ValueError):
            audit.gaps(modules, {'UFSDxe'})


class Policy(unittest.TestCase):
    def test_directory(self):
        data = bytearray(0x28650 + 0x128)
        struct.pack_into('<6I', data, 0x28650, 0x128, 0x38, 0, 0, 0, 4)
        struct.pack_into('<2I', data, 0x28670, 0x02000070, 0xcc)
        data[0x28694:0x286a6] = b'BaseMap\0AlwaysMap\0'
        struct.pack_into('<5I', data, 0x2871c, 0x1280000c, 0, 0x02800014, 1, 0xff00ff00)
        self.assertEqual(audit.dal_policy(data), 1)
        data[0x28728] = 0
        self.assertEqual(audit.dal_policy(data), 0)
        for pos in (0x28670, 0x2869c, 0x28724, 0x28728):
            with self.subTest(pos=pos), self.assertRaises(ValueError):
                bad = data.copy()
                bad[pos] ^= 2
                audit.dal_policy(bad)
