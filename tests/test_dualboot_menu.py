"""Host-only checks for the simulation menu, including refusal of reset arguments."""
from pathlib import Path
import runpy
import sys
import tomllib
import unittest

scripts = Path(__file__).resolve().parents[1] / 'scripts'
sys.path.insert(0, str(scripts))
menu = runpy.run_path(str(scripts / 'stage-dualboot-menu.py'))['menu']
BASE = b'''[[entry]]
type="xnu"
path="Payloads/kernel.macho"
initrd="Payloads/scratch-data.img"
args="tb520fu-root-partition=macos tb520fu-data-partition=macos_data data-persist=2 vsync=120"
'''


class MenuTests(unittest.TestCase):
    def test_actions(self):
        cfg = tomllib.loads(menu(BASE, 10).decode())
        self.assertEqual(cfg['boot'], {'timeout': 10, 'default': 'android'})
        self.assertEqual(cfg['ui']['theme'], 'oc-like')
        android, xnu, power = cfg['entry']
        self.assertEqual((android['id'], android['action']), ('android', 'reset'))
        self.assertEqual(xnu['args'], tomllib.loads(BASE.decode())['entry'][0]['args'])
        self.assertEqual(power['action'], 'shutdown')
        self.assertNotIn('driver', cfg)

    def test_ambiguous(self):
        for extra in (b'data-reset=2', b'log-reserve=0', b'data-persist=1',
                      b'tb520fu-root-partition=userdata', b'tb520fu-data-partition=macos_data'):
            with self.subTest(extra=extra), self.assertRaises(ValueError):
                menu(BASE.replace(b'vsync=120', extra), 10)

    def test_wrong_paths(self):
        for path in (b'Payloads/kernel.macho', b'Payloads/scratch-data.img', b'macos_data'):
            with self.subTest(path=path), self.assertRaises(ValueError):
                menu(BASE.replace(path, b'elsewhere'), 10)

    def test_timeout_limits(self):
        for n in (0, -1, 61):
            with self.assertRaises(ValueError):
                menu(BASE, n)


if __name__ == '__main__':
    unittest.main()
