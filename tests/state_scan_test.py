#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# Checks state_scan (BlockPrefixMaps, BlockEntryScan) against a reference
# computed here: random transition maps (a byte for each position: for each
# state i of 4, bits 2i and 2i + 1 the state after the position), of lengths
# around block and segment boundaries, with one and several threads and
# segments of one or a few strides.
#
# usage: state_scan_test.py <path to state_scan>

import random
import subprocess
import sys
import tempfile

LENGTHS = [0, 1, 2, 63, 64, 65, 127, 128, 129, 255, 256, 257, 511, 513, 1000, 4096, 33023, 100003]
RUNS = [[], ['-thread-num=1'], ['-thread-num=4', '-segment-size=1'], ['-thread-num=4', '-segment-size=3']]


def reference(data):
    state, out = 0, bytearray()
    for c in data:
        state = (c >> (2 * state)) & 3
        out.append(ord('0') + state)
    return bytes(out)


def main():
    exe = sys.argv[1]
    rng = random.Random(23)
    failures = 0
    for n in LENGTHS:
        #  (Maps mostly constant or identity-like, with some of every kind.)
        data = bytes(rng.choice([rng.randrange(256), 0xE4, 0x00, 0x55, 0xAA, 0xFF, 0x1B]) for _ in range(n))
        with tempfile.NamedTemporaryFile(delete=False) as f:
            f.write(data)
            path = f.name
        want = reference(data)
        for extra in RUNS:
            got = subprocess.run([exe, path] + extra, stdout=subprocess.PIPE).stdout
            if got != want:
                failures += 1
                first = next((i for i in range(min(len(got), len(want))) if got[i] != want[i]), min(len(got), len(want)))
                print('FAIL length %d %s: first difference at %d (of %d, got %d bytes)' % (n, ' '.join(extra), first, n, len(got)))
    print('%d failures' % failures)
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
