#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
"""Compare pablo_var_reuse with a reference, with and without the Pablo simplifier and code motion.

Usage: pablo_var_reuse_test.py <path to pablo_var_reuse>
"""

import random
import subprocess
import sys
import tempfile

CASES = ['assignment in the same scope', 'assignment in an If', 'assignments in two Ifs',
         'assignment in a nested If', 'test of a While', 'motion into an If',
         'motion into a While', 'motion of an If']
CONFIGURATIONS = [[], ['-DisableSimplification'], ['-DisableCodeMotion'],
                  ['-DisableSimplification', '-DisableCodeMotion'], ['-BlockSize=128'],
                  ['-DisableSimplification', '-BlockSize=128']]


def reference(data):
    out = bytearray()
    follows = 0
    accums = [0, 0]     # case 6, at the last two positions
    for i, byte in enumerate(data):
        x, y, z, c, d, e = ((byte >> k) & 1 for k in range(6))
        c1 = (data[i - 1] >> 3) & 1 if i >= 1 else 0
        d1 = (data[i - 1] >> 4) & 1 if i >= 1 else 0
        c2 = (data[i - 2] >> 3) & 1 if i >= 2 else 0
        d2 = (data[i - 2] >> 4) & 1 if i >= 2 else 0
        v1 = x | (c1 & z)
        v2 = v1 | (d2 & z)
        v3 = x | (d1 & z)
        follows = x | (follows & y)
        v5 = v1 | (d2 & e)
        w5 = (c1 & (v1 | y)) | (c2 & v5)
        v6 = v1 | accums[0]
        accum = x | (accums[1] & v1 & y)
        accums = [accums[1], accum]
        results = [((x | y) & z) | y, (x | y) ^ (v1 | y), (v1 | y) ^ (v2 | y), (x | y) ^ (v3 | y), follows,
                   w5 ^ v5, accum ^ v6, (d1 & v1) ^ (v1 | (c2 & e))]
        out.append(sum(r << k for k, r in enumerate(results)))
    return bytes(out)


def make_input(rng, length, density):
    """Bytes with each bit set at the given density, but bit 1 (the runs of the While) mostly set."""
    return bytes(sum((rng.random() < (0.97 if k == 1 and length > 500 else density)) << k for k in range(6))
                 for _ in range(length))


def main():
    program = sys.argv[1]
    rng = random.Random(1)
    failures = 0
    runs = 0
    inputs = [make_input(rng, length, density) for length in (1, 127, 3000, 70000) for density in (0.004, 0.1, 0.5)]
    references = [reference(data) for data in inputs]
    for configuration in CONFIGURATIONS:
        wrong = {}
        for data, expected in zip(inputs, references):
            runs += 1
            with tempfile.NamedTemporaryFile() as f:
                f.write(data)
                f.flush()
                p = subprocess.run([program, '-enable-object-cache=0'] + configuration + [f.name], stdout=subprocess.PIPE)
            if p.returncode != 0 or len(p.stdout) != len(expected):
                print('%s: exit code %d, %d bytes of %d' % (configuration, p.returncode, len(p.stdout), len(expected)))
                failures += 1
                continue
            if p.stdout == expected:
                continue
            for k, name in enumerate(CASES):
                n = sum(((a ^ b) >> k) & 1 for a, b in zip(p.stdout, expected))
                wrong[name] = wrong.get(name, 0) + n
        for name, n in wrong.items():
            if n:
                print('%s: %s: %d wrong positions' % (' '.join(configuration) or 'default', name, n))
                failures += 1
    print('%d runs, %d failures' % (runs, failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
