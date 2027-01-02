#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
"""Nested repetitions: the size of the Pablo program, and lines of many blocks.

Usage: nested_repetitions_test.py <path to icgrep>

The program for n levels of nested repetitions must not grow exponentially with n:
compiling the body of each level twice gives one of 2^n parts. It may grow as the square
of n: the bounded forms, and X* and X+ with a characteristic subexpression (a MatchStar
over its occurrences), match their bodies from every position too.  (By a loop,
-DisableCharacteristicStar, X* and X+ grow linearly.) The lines searched match by construction, and
are long enough for each loop to continue from one block to the next.

The cases are those of QA/testcase.py: most are of the extended tier (QA/test-tiers.json),
run with PARABIX_TEST_TIER=all.
"""

import random
import sys
import tempfile

import testcase

DRIVER = 'nested_repetitions'
LETTERS = 'bcdefghijklm'
LEVELS = 10


def nested(quantifier, levels):
    re = 'a+'
    for i in range(levels):
        re = '(?:%s%s)%s' % (re, LETTERS[i], quantifier)
    return '^%s$' % re


def run(program, case, args):
    p = testcase.run(case, [program, '-enable-object-cache=0'] + args, capture_output=True,
                     universal_newlines=True, timeout=600)
    if p.returncode > 1:
        raise RuntimeError('%s: exit code %d: %s' % (args, p.returncode, p.stderr[-300:]))
    return p


def program_size(program, case, regexp, path):
    return run(program, case, ['--max-star-height=0', '--max-log2-repetition-steps=0', '-ShowPablo', '-c', regexp, path]).stderr.count(' = ')


def match(rng, levels):
    """A match of the body of the outermost of the nested repetitions."""
    if levels == 0:
        return 'a' * rng.randint(1, 3)
    return ''.join(match(rng, levels - 1) for _ in range(rng.randint(1, 2))) + LETTERS[levels - 1]


# The growth of the program for X with each quantifier, from LEVELS // 2 to LEVELS levels.
GROWTH = (('*', 6), ('+', 6), ('{2}', 6), ('{0,2}', 6), ('{2,}', 6), ('{3,}', 6), ('{2,3}', 6), ('{3,9}', 6))

# The matches of lines, by the levels of nested repetitions: the inner and outer quantifiers,
# and the least number of repetitions of the outer.
MATCHES = (('+', '*', 0), ('+', '+', 1), ('+', '{2,}', 2), ('+', '{3,}', 3),
           ('{1,2}', '{3,}', 3), ('{1,2}', '+', 1), ('{1,3}', '{2,}', 2))
MATCH_LEVELS = (1, 2, 4)
MATCH_OPTIONS = ([], ['-BlockSize=128'], ['-UnicodeIndexing'])
# X* and X{lb,} with a characteristic subexpression in X (the last letter) are a MatchStar over
# its occurrences, for any lb; -DisableCharacteristicStar repeats them by a loop instead.
CHARACTERISTIC = (('+', '*', 0), ('+', '{2,}', 2))
LOOP_OPTIONS = ['-DisableCharacteristicStar']


def growth_case(quantifier):
    return testcase.case_id(DRIVER, ['-ShowPablo', 'X' + quantifier], 'growth')


def match_regexp(inner, quantifier, levels):
    return nested(inner, levels)[:-1 - len(inner)] + quantifier + '$'


def match_case(options, regexp, levels):
    return testcase.case_id(DRIVER, options + [regexp], 'levels %d' % levels)


def form_case(options):
    return testcase.case_id(DRIVER, options + ['-ShowPablo', 'X*'], 'characteristic')


def all_cases():
    """The ids of every case (for QA/test-tiers.json)."""
    cases = [growth_case(q) for q, _ in GROWTH]
    cases += [form_case(o) for o in ([], LOOP_OPTIONS)]
    for n in MATCH_LEVELS:
        for regexp in dict.fromkeys(match_regexp(i, q, n) for i, q, _ in MATCHES):
            cases += [match_case(o, regexp, n) for o in MATCH_OPTIONS]
        cases += [match_case(LOOP_OPTIONS, match_regexp(i, q, n), n) for i, q, _ in CHARACTERISTIC]
    return cases


def main():
    program = sys.argv[1]
    rng = random.Random(1)
    failures = 0
    tests = 0
    with tempfile.NamedTemporaryFile('w', suffix='.txt') as f:
        f.write('a\n')
        f.flush()
        for quantifier, growth in GROWTH:
            case = growth_case(quantifier)
            if not testcase.selected(case):
                continue
            sizes = [program_size(program, case, nested(quantifier, n), f.name) for n in (LEVELS // 2, LEVELS)]
            tests += 1
            if sizes[1] > growth * sizes[0]:
                print('X%s: %d statements for %d levels, but %d for %d' %
                      (quantifier, sizes[0], LEVELS // 2, sizes[1], LEVELS))
                failures += 1
        # The form of X*: a MatchStar, or with the option a loop.
        for options, form in (([], 'characteristic_star'), (LOOP_OPTIONS, 'while')):
            case = form_case(options)
            if not testcase.selected(case):
                continue
            tests += 1
            pablo = run(program, case, options + ['-ShowPablo', '-c', nested('*', 2), f.name]).stderr
            if form not in pablo:
                print('%s %s: no %s in the program' % (' '.join(options), nested('*', 2), form))
                failures += 1
    for levels in MATCH_LEVELS:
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
            seen = set()
            loop = [(i, q, l, LOOP_OPTIONS) for i, q, l in CHARACTERISTIC]
            for inner, quantifier, least, *extra in [m + (None,) for m in MATCHES] + loop:
                # (Each inner repetition is of 1 or 2; a line may have fewer than the least of the outer.)
                expected = len([line for line in lines if line.count(LETTERS[levels - 1]) >= least])
                regexp = match_regexp(inner, quantifier, levels)
                # (With one level, the inner quantifier is replaced, and so the REs may be the same.)
                if (regexp, extra[0] is None) in seen:
                    continue
                seen.add((regexp, extra[0] is None))
                for options in (MATCH_OPTIONS if extra[0] is None else (extra[0],)):
                    case = match_case(options, regexp, levels)
                    if not testcase.selected(case):
                        continue
                    tests += 1
                    count = int(run(program, case, options + ['-c', regexp, f.name]).stdout)
                    if count != expected:
                        print('%s %s: %d lines, not %d' % (' '.join(options), regexp, count, expected))
                        failures += 1
    print('%d tests, %d failures%s' % (tests, failures, testcase.left_out()))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
