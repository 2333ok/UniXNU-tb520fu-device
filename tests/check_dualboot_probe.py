"""Compare all simulated stock LBAs to a local, previously saved lapis probe."""
from pathlib import Path
import re
import sys

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / 'scripts'))
import dualboot


def check(text):
    rows = re.findall(r'^sda(\d+) start=(\d+) size_sectors=(\d+) partname=(\w+)\s*$', text, re.M)
    parts = dualboot.fixture().entries
    if len(rows) != len(parts):
        raise ValueError('expected all 16 LUN 0 entries')
    for p, (i, first, count, name) in zip(parts, sorted(rows, key=lambda r: int(r[0]))):
        actual = int(i), name, int(first) * 512, int(count) * 512
        expected = p['index'], p['name'], p['start'] * 4096, (p['end'] - p['start'] + 1) * 4096
        if actual != expected:
            raise ValueError(f"probe mismatch at partition {p['index']}")


if __name__ == '__main__':
    check(Path(sys.argv[1]).read_text())
    print('All 16 recorded LUN 0 partition numbers, labels, starts and sizes match')
