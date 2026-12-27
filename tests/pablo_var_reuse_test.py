#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
"""Compare pablo_var_reuse with a reference, with and without the Pablo simplifier.

Usage: pablo_var_reuse_test.py <path to pablo_var_reuse>
"""

import random
import subprocess
import sys
import tempfile

CASES = ['assignment in the same scope', 'assignment in an If', 'assignments in two Ifs',
         'assignment in a nested If', 'test of a While']
# (Without code motion, which moves a statement that reads a Var past an If that assigns the Var:
# see doc/known-bugs.md, Pablo.)
CONFIGURATIONS = [['-DisableCodeMotion'] + options for options in
                  ([], ['-DisableSimplification'], ['-BlockSize=128'], ['-DisableSimplification', '-BlockSize=128'])]


def reference(data):
    out = bytearray()
    follows = 0
    for i, byte in enumerate(data):
        x, y, z, c, d = ((byte >> k) & 1 for k in range(5))
        c1 = (data[i - 1] >> 3) & 1 if i >= 1 else 0
        d1 = (data[i - 1] >> 4) & 1 if i >= 1 else 0
        d2 = (data[i - 2] >> 4) & 1 if i >= 2 else 0
        v1 = x | (c1 & z)
        v2 = v1 | (d2 & z)
        v3 = x | (d1 & z)
        follows = x | (follows & y)
        results = [((x | y) & z) | y, (x | y) ^ (v1 | y), (v1 | y) ^ (v2 | y), (x | y) ^ (v3 | y), follows]
        out.append(sum(r << k for k, r in enumerate(results)))
    return bytes(out)


def make_input(rng, length, density):
    """Bytes with each bit set at the given density, but bit 1 (the runs of the While) mostly set."""
    return bytes(sum((rng.random() < (0.97 if k == 1 and length > 500 else density)) << k for k in range(5))
                 for _ in range(length))


def main():
    program = sys.argv[1]
    rng = random.Random(1)
    failures = 0
    runs = 0
    inputs = [make_input(rng, length, density) for length in (1, 127, 3000, 70000) for density in (0.004, 0.1, 0.5)]
    for configuration in CONFIGURATIONS:
        wrong = {}
        for data in inputs:
            runs += 1
            with tempfile.NamedTemporaryFile() as f:
                f.write(data)
                f.flush()
                p = subprocess.run([program, '-enable-object-cache=0'] + configuration + [f.name], stdout=subprocess.PIPE)
            expected = reference(data)
            if p.returncode != 0 or len(p.stdout) != len(expected):
                print('%s: exit code %d, %d bytes of %d' % (configuration, p.returncode, len(p.stdout), len(expected)))
                failures += 1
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
