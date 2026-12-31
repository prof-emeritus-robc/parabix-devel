#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  icgrep: atomic groups (?>...), which take the first way they match, as in PCRE,
#  and give no other back (see lib/re/transforms/resolve_atomic.cpp).  The lines
#  selected, of all the strings of 1 to 6 of the characters a, b and é, are
#  compared with those of GNU grep's PCRE mode, stored here as their number and
#  a hash, in the three indexing modes.
#
#  atomic_groups_test.py <icgrep binary>
#  atomic_groups_test.py --pcre [ggrep]     (write the table of the cases again)

import hashlib
import itertools
import os
import subprocess
import sys
import tempfile

import testcase

MODES = ([], ['-UnicodeIndexing'], ['-UnicodeIndexing', '-UnicodeBasisMode'])

# (pattern, the number of lines, the hash of their numbers); (?g), which PCRE does
# not have, makes no difference to these lines
CASES = [
    (r'^(?>a|ab)é', 121, '4019bc5b74'),
    (r'^(?>|a)b', 364, '6c06b60a03'),
    (r'(?>ab|a)b', 141, '5a6499d533'),
    (r'^(?>(?:a|ab)é)a', 53, '7b5089d835'),
    (r'^(?>(?:a|ab)*é)a$', 12, 'b1f1d59735'),
    (r'^(?>(?:a|ab){2,}b)a', 23, '3bbf0ca078'),
    (r'^(?>[ab]*b)é', 301, 'ef51859816'),
    (r'^(?>[ab]{1,3}b)a', 138, '97a7b8ef3d'),
    (r'^(?>[ab]{2,}?b)é', 72, 'd1a48617c2'),
    (r'^(?>(?:a|ab)*?b)é', 179, '13be8073c0'),
    (r'^(?>(?:ab|a){1,2}?b)a', 62, '86bea193ab'),
    (r'^(?>a??b)a', 161, '840d1a7e33'),
    (r'^(?>a*?)b', 364, '6c06b60a03'),
    (r'^(?>(?:a{2,3}){1,2}a)b', 17, '847f1d308c'),
    (r'^(?>(?>a|ab)(?:b|bé)a)b', 17, 'df30094253'),
    (r'(?<=(?>a|ab)é)b', 141, '8d3c74c33c'),
    (r'é(?=(?>a|ab)b)', 141, 'c099fe9656'),
    (r'^(?>(?=ab|é)(?:a|é))b', 242, 'e79e74d815'),
    (r'^(?>(a|ab)b)(?:a|é)$', 2, 'a8db8abf87'),
    # no lookahead needed: first characters apart, a class subtracted (from all of
    # it: dead), a single end repeated beyond the limit of copies
    (r'^(?>[ab]*é|[ab]b)a', 331, 'eeebbfe50f'),
    (r'^(?>a|[ab]b|ab)é', 161, '5a1bf789af'),
    (r'^(?>[ab]*?é)a', 301, '9d9accd236'),
    (r'^(?>(?:a*b){0,11}é)b', 211, '3c4ad11e57'),
    (r'^(?>(?:[ab]*é|b?a)+)b', 396, '72480a695f'),
    # alternatives never taken are dropped (the first would need 11 copies)
    (r'^(?>(?:a|ab|b){0,11})é', 966, '8ed93c3779'),
    (r'^(?>a*b|a+bé|é)a', 300, '1ee482d109'),
    (r'^(?>(?:[ab]|ab)*é)a', 301, '9d9accd236'),
    (r'^(?>(a|ab)*b?)é', 722, '61d06c20d0'),
    (r'^(?>(?:a|bé)|bé?a|bab)é', 201, '2efff5e887'),
    (r'^(?>a|\bab|(?>ab|aé)b|é)b', 242, 'e79e74d815'),
    (r'^(?>(?:a|ab)?b)é', 161, 'dd38fbe8ce'),
    (r'b(?=(?>a|ab))(?!a(?>é|éb)$)', 451, 'b3ac2787af'),             # the ends of lookaheads
    # the most repetitions of a single end, in log2 steps; R+ with no copy
    (r'^(?>[ab]{1,5}b)é', 180, '3589554bb2'),
    (r'^(?>(?:éa|ab){0,300}a)b', 99, 'bd7441e1a5'),
    (r'^(?>(?:a|ab|b)+?b)é', 116, 'cd3ef6b448'),
    (r'(?i)^(?>A|AB)é', 121, '4019bc5b74'),
    (r'(?g)^(?>a|ab)é', 121, '4019bc5b74'),
]

# (pattern, flags, part of the message)
ERRORS = [
    (r'(?>(?:a*|b)*)a', [], 'may match the empty string'),
    (r'(?>(?>(?:ab)?)*)b', [], 'may match the empty string'),   # a body with one end
    (r'(?>(?:a|ab){11}b)', [], 'to be expanded to 11 copies'),
    (r'(?>(?:a|ab){2}b(?:a|ab){2}é)', [], 'to be expanded to 4 copies'),   # in all
    # nested copies: in an expansion, a lookahead, a repetition and a possessive one
    (r'(?>(?:(?:a|ab){2}b){2}é)', ['--max-atomic-group-copies=0'], 'nested copies'),
    (r'(?>(?>(?:a|ab)é)?(?:é|a)b)', [], 'nested copies'),
    (r'(?>(?>(?:a|ab){2}b|é)){3}b', [], 'nested copies'),
    (r'(?>(?:a|ab)é)*+b', [], 'nested copies'),
    (r'(b)(?>(?:a|ab)\1)', [], 'back reference in an atomic group'),
    (r'(?>(?:a|ab)\A{a+b})', [], 'permutation'),
    (r'^(?>(?:a|ab)(?:é|éa)b)', ['--max-atomic-group-size=3'], '--max-atomic-group-size=3'),
]

# What is written: (flags, pattern, output, with <> for the colours).  The matched
# text and the replacement need forms without lookaheads, or of few lengths.
OPTIONS_TEXT = 'ébaébé\nabcé\nab\naab\n'
OPTIONS = [
    (['-o'], r'(?>[ab]*?b)[ac]', 'ba\nabc\n'),
    (['--colors=always'], r'(?>a|ab)b', '<ab>cé\n<ab>\na<ab>\n'),
    (['--replace=<>'], r'(?>[ab]*b)é', 'ébaé<>\n'),
    (['-x'], r'(?>a|ab)', ''),
    (['-x'], r'(?>ab|a)', 'ab\n'),
]


def lines_file(tmp):
    path = os.path.join(tmp, 'lines.txt')
    with open(path, 'w', encoding='utf-8') as f:
        for n in range(1, 7):
            for t in itertools.product('abé', repeat=n):
                f.write(''.join(t) + '\n')
    return path


def summary(output):
    numbers = [l.split(':')[0] for l in output.splitlines()]
    return len(numbers), hashlib.sha1(' '.join(numbers).encode()).hexdigest()[:10]


def write_table(ggrep):
    with tempfile.TemporaryDirectory() as tmp:
        path = lines_file(tmp)
        for pattern, _, _ in CASES:
            run = subprocess.run([ggrep, '-P', '-n', pattern.replace('(?g)', ''), path],
                                 capture_output=True, encoding='utf-8')
            print("    (r'%s', %d, '%s')," % ((pattern,) + summary(run.stdout)))


def main():
    if sys.argv[1] == '--pcre':
        write_table(sys.argv[2] if len(sys.argv) > 2 else 'ggrep')
        return 0
    icgrep = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        path = lines_file(tmp)
        for pattern, count, digest in CASES:
            for mode in MODES:
                case = testcase.case_id('atomic_groups', mode, pattern)
                if not testcase.selected(case):
                    continue
                run = testcase.run(case, [icgrep, '-backend-optimization-level=none', '-n'] + mode + [pattern, path],
                                   capture_output=True, encoding='utf-8')
                if summary(run.stdout) != (count, digest):
                    failures += 1
                    print('FAIL %s %s: want %d lines, got %d\n%s' %
                          (' '.join(mode), pattern, count, summary(run.stdout)[0], run.stderr))
        for pattern, flags, message in ERRORS:
            case = testcase.case_id('atomic_groups', flags, pattern)
            if not testcase.selected(case):
                continue
            run = testcase.run(case, [icgrep] + flags + [pattern, path], capture_output=True, encoding='utf-8')
            if run.returncode < 2 or message not in run.stderr:
                failures += 1
                print('FAIL %s: want the error "%s", got status %d\n%s' % (pattern, message, run.returncode, run.stderr))
        path = os.path.join(tmp, 'options.txt')
        with open(path, 'w', encoding='utf-8') as f:
            f.write(OPTIONS_TEXT)
        for flags, pattern, expected in OPTIONS:
            case = testcase.case_id('atomic_groups', flags, pattern)
            if not testcase.selected(case):
                continue
            run = testcase.run(case, [icgrep] + flags + [pattern, path], capture_output=True, encoding='utf-8')
            output = run.stdout.replace('\x1b[01;31m\x1b[K', '<').replace('\x1b[m', '>')
            if output != expected:
                failures += 1
                print('FAIL %s %s: want %r, got %r\n%s' % (' '.join(flags), pattern, expected, output, run.stderr))
    print('%d failures%s' % (failures, testcase.left_out()))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
