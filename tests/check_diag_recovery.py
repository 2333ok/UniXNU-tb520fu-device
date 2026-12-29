"""Exercise the actual firmware encoder against the saved B-117 error pattern."""
from pathlib import Path
import runpy
import subprocess
import sys
from tempfile import TemporaryDirectory

lib = runpy.run_path(str(Path(__file__).resolve().parents[1]/'scripts/read-lapis-log.py'))
recover, stride = lib['recover'], lib['STRIDE']
exe, log, saved = map(Path,sys.argv[1:])
sim = log.read_bytes()
a = sim.index(b'TB520FU   /')
expected = sim[a:sim.index(b'Console record appended',a)]
real = saved.read_bytes()
assert len(real) == len(expected) == 244
errors = [(i,x^y) for i,(x,y) in enumerate(zip(real,expected)) if x != y]
assert [i for i,_ in errors] == [120,144,150,226,228,240]
with TemporaryDirectory() as td:
    path = Path(td)/'expected'
    path.write_bytes(expected)
    clean = subprocess.check_output([exe,path])
    path.write_bytes(expected+b'!')
    other = subprocess.check_output([exe,path])


def verify(data,good):
    (offset,count,frame), = recover(b'prefix'+data)
    assert offset == 6 and count == good and frame[31:] == expected
    assert int(frame[14:30],16) == 0x800000000000000e


def reject(data):
    try:
        recover(data)
    except ValueError:
        return
    raise AssertionError('accepted a corrupt record')


verify(clean,3)
assert len(recover(clean+clean)) == 2
bad = bytearray(clean)
for i,bit in errors:
    bad[31+i] ^= bit
verify(bad,2)
for j in (1,2):
    bad[j*stride+31+errors[j][0]+j] ^= errors[j][1]
verify(bad,0)
bad = bytearray(clean)
for j in range(3):
    for i,bit in errors:
        bad[j*stride+31+i] ^= bit
reject(bad)
reject(clean[:-1])
reject(other[:stride]+clean[stride:])
reject(real)
for i in (0,5,8,16,30,31,31+len(expected)):
    bad=bytearray(clean)
    for j in (0,1):
        bad[j*stride+i]^=1
    verify(bad,1)
print('B-117 replay, CRC fallback, bit majority, repeated errors and truncation PASS')
