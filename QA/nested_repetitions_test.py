#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
"""Nested repetitions: the size of the Pablo program, and lines of many blocks.

Usage: nested_repetitions_test.py <path to icgrep>

The program for n levels of X* or X+ must grow linearly with n: compiling the body of
each level twice gives one of 2^n parts. For the bounded forms, whose bodies are also
matched from every position, it may grow as the square of n. The lines searched match by construction, and
are long enough for each loop to continue from one block to the next.
"""

import random
import subprocess
import sys
import tempfile

LETTERS = 'bcdefghijklm'
LEVELS = 10


def nested(quantifier, levels):
    re = 'a+'
    for i in range(levels):
        re = '(?:%s%s)%s' % (re, LETTERS[i], quantifier)
    return '^%s$' % re


def run(program, args):
    p = subprocess.run([program, '-enable-object-cache=0'] + args, stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                       universal_newlines=True, timeout=600)
    if p.returncode > 1:
        raise RuntimeError('%s: exit code %d: %s' % (args, p.returncode, p.stderr[-300:]))
    return p


def program_size(program, regexp, path):
    return run(program, ['--max-star-height=0', '--max-log2-repetition-steps=0', '-ShowPablo', '-c', regexp, path]).stderr.count(' = ')


def match(rng, levels):
    """A match of the body of the outermost of the nested repetitions."""
    if levels == 0:
        return 'a' * rng.randint(1, 3)
    return ''.join(match(rng, levels - 1) for _ in range(rng.randint(1, 2))) + LETTERS[levels - 1]


def main():
    program = sys.argv[1]
    rng = random.Random(1)
    failures = 0
    tests = 0
    with tempfile.NamedTemporaryFile('w', suffix='.txt') as f:
        f.write('a\n')
        f.flush()
        for quantifier, growth in (('*', 3), ('+', 3), ('{2}', 6), ('{0,2}', 6), ('{2,}', 6),
                                   ('{3,}', 6), ('{2,3}', 6), ('{3,9}', 6)):
            sizes = [program_size(program, nested(quantifier, n), f.name) for n in (LEVELS // 2, LEVELS)]
            tests += 1
            if sizes[1] > growth * sizes[0]:
                print('X%s: %d statements for %d levels, but %d for %d' %
                      (quantifier, sizes[0], LEVELS // 2, sizes[1], LEVELS))
                failures += 1
    for levels in (1, 2, 4):
        lines = []
        for length in (10, 130, 600, 3000):
            for _ in range(25):
                line = ''
                while len(line) < length:
                    line += match(rng, levels)
                lines.append(line)
        # Each line, and the line with its last character removed, which does not match.
        with tempfile.NamedTemporaryFile('w', suffix='.txt') as f:
            f.write(''.join('%s\n%s\n' % (line, line[:-1]) for line in lines))
            f.flush()
            for inner, quantifier, least in (('+', '*', 0), ('+', '+', 1), ('+', '{2,}', 2), ('+', '{3,}', 3),
                                             ('{1,2}', '{3,}', 3), ('{1,2}', '+', 1), ('{1,3}', '{2,}', 2)):
                # (Each inner repetition is of 1 or 2; a line may have fewer than the least of the outer.)
                expected = len([line for line in lines if line.count(LETTERS[levels - 1]) >= least])
                regexp = nested(inner, levels)[:-1 - len(inner)] + quantifier + '$'
                for options in ([], ['-BlockSize=128'], ['-UnicodeIndexing']):
                    tests += 1
                    count = int(run(program, options + ['-c', regexp, f.name]).stdout)
                    if count != expected:
                        print('%s %s: %d lines, not %d' % (' '.join(options), regexp, count, expected))
                        failures += 1
    print('%d tests, %d failures' % (tests, failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
