#!/usr/bin/env python3
"""Recover LPR2 reports from a binary pstore export, without changing the input."""
import argparse
from pathlib import Path
import re
import sys
import zlib

STRIDE = 4160
TOTAL = 3*STRIDE


def decode(frame):
    if not re.match(rb'LPR2 [01][0-9a-f]{24}\n', frame):
        return None
    end = 31+int(frame[6:14],16)
    if not 31 < end <= 4126 or len(frame) < end+9:
        return None
    if frame[end:end+9] != b'%08x\n' % zlib.crc32(frame[:end]):
        return None
    return frame[:end]


def recover(blob):
    # Copy indices anchor each group independently, even if two tags are lost.
    candidates = set()
    for m in re.finditer(rb'LPR2([ABC])',blob):
        start = m.start() - (m[1][0]-65)*STRIDE
        if 0 <= start <= len(blob)-TOTAL:
            candidates.add(start)
    results = []
    for start in sorted(candidates):
        parts = []
        for i in range(3):
            p = blob[start+i*STRIDE:start+(i+1)*STRIDE]
            parts.append(p[:4]+b' '+p[5:])
        valid = [d for d in map(decode,parts) if d is not None]
        if len(set(valid)) > 1:
            continue
        vote = decode(bytes((a&b)|(b&c)|(c&a) for a,b,c in zip(*parts)))
        if valid and vote and valid[0]!=vote:
            continue
        if valid or vote:
            results.append((start, len(valid), valid[0] if valid else vote))
    if any(b[0]-a[0] < TOTAL for a,b in zip(results,results[1:])):
        raise ValueError('ambiguous overlapping groups')
    if not results:
        raise ValueError('no recoverable LPR2 group')
    return results


if __name__ == '__main__':
    parser=argparse.ArgumentParser(description=__doc__)
    parser.add_argument('console',type=Path)
    args=parser.parse_args()
    if not args.console.is_file() or args.console.stat().st_size > 2097152:
        parser.error('expected a saved console up to 2 MiB')
    try:
        for pos,good,frame in recover(args.console.read_bytes()):
            print(f'offset={pos} crc_ok={good}/3 truncated={chr(frame[5])} '
                  f'status=0x{frame[14:30].decode()}',flush=True)
            sys.stdout.buffer.write(frame[31:])
    except ValueError as error:
        parser.error(str(error))
