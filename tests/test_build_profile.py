"""Check the build wrapper with isolated fake framework commands."""
import os
from pathlib import Path
import shutil
import subprocess
import tempfile
import unittest

SOURCE = Path(__file__).resolve().parents[1]


class BuildProfileTests(unittest.TestCase):
    def setUp(self):
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.config = self.root / 'inputs/tb520fu'
        self.config.mkdir(parents=True)
        for flavor, device in [('main', 'tb520fu-main'), ('dev', 'tb520fu')]:
            template = (SOURCE / f'configs/unixnu.{flavor}.toml.example').read_text()
            self.assertIn('unique_chip_id = ""', template)
            (self.config / f'unixnu.{flavor}.toml').write_text(
                template.replace('unique_chip_id = ""', 'unique_chip_id = "1"'))
            for tree in (device, flavor):
                subprocess.run(['git', 'init', '-q', '-b', flavor, self.root / 'work' / tree], check=True)
            stub = self.root / 'work' / flavor / 'unixnu'
            stub.write_text('#!/bin/bash\nset -eu\necho "$UNIXNU_DEVICE $UNIXNU_OUT $*" >> "$UNIXNU_OUT/calls"\n')
            stub.chmod(0o700)
        self.wrapper = self.root / 'work/tb520fu/build-tb520fu.sh'
        shutil.copy2(SOURCE / self.wrapper.name, self.wrapper)

    def invoke(self, *args):
        return subprocess.run([self.wrapper, *args], text=True, capture_output=True,
                              env=dict(os.environ, UNIXNU_DEVICE='/wrong', UNIXNU_OUT='/wrong'))

    def test_output_and_input_isolation(self):
        for flavor, device, out in [('dev', 'tb520fu', 'tb520fu-dev/dual'),
                                    ('main', 'tb520fu-main', 'tb520fu-main')]:
            result = self.invoke(flavor, 'kernel')
            self.assertEqual(result.returncode, 0, result.stderr)
            output = self.root / 'build' / out
            calls = (output / 'calls').read_text().splitlines()
            self.assertEqual(len(calls), 2)
            for line in calls:
                self.assertTrue(line.startswith(f'{self.root}/work/{device} {output} '))
                self.assertTrue(line.endswith(f'--config {self.config}/unixnu.{flavor}.toml'))

    def test_invalid_arguments(self):
        for args in [(), ('release',), ('main', 'flash'), ('dev', 'all', 'extra')]:
            self.assertEqual(self.invoke(*args).returncode, 2)
        self.assertFalse((self.root / 'build').exists())

    def test_swapped_config(self):
        shutil.copyfile(self.config / 'unixnu.dev.toml', self.config / 'unixnu.main.toml')
        self.assertIn('wrong device path', self.invoke('main', 'kernel').stderr)
        self.assertFalse((self.root / 'build').exists())

    def test_wrong_branch(self):
        subprocess.run(['git', '-C', self.root / 'work/main', 'symbolic-ref',
                        'HEAD', 'refs/heads/dev'], check=True)
        self.assertIn('must be on main', self.invoke('main', 'kernel').stderr)
        self.assertFalse((self.root / 'build').exists())


if __name__ == '__main__':
    unittest.main()
