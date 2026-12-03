#!/usr/bin/env python3
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit's Any-BreakInternal within a filter of Thai's scope, by its own Thai
#  kernels (kernel.unicode.thai, doc/thai-break-plan.md), against the
#  reference model of ICU4C's results (QA/thai_break_ref.py): the rules
#
#      ::[[:Thai:] ก-ฺเ-๛]; ::Any-BreakInternal;
#
#  (Thai-Latin's filter and break step) applied by xlit to the edge cases and
#  random texts of QA/thai_break_check.py, in UTF-8 mode, in Unicode mode
#  (--utf8-errors=abort-on-error) and with --lines, without ICU; and the
#  thai_break tool of the same build directory, if it is built.  The plan
#  must apply the step by the Thai kernels.  The model itself is checked
#  against ICU by QA/thai_break_check.py.
#
#  xlit_thai_break_test.py <xlit binary> [--extended-testing] [--corpus FILE]...
#  (--extended-testing: 20,000 random lines rather than 1,000; --corpus: more
#  lines, e.g. Thai text.)

import argparse
import os
import subprocess
import sys
import tempfile
import unicodedata

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import thai_break_check  # noqa: E402
import thai_break_ref  # noqa: E402

RULES = thai_break_check.RULES


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('xlit')
    ap.add_argument('--extended-testing', action='store_true')
    ap.add_argument('--corpus', action='append', default=[])
    args = ap.parse_args()
    breaker = thai_break_ref.ThaiBreaker()
    inputs = [unicodedata.normalize('NFD', l) for l in thai_break_check.EDGE_CASES]
    inputs += thai_break_check.random_lines(breaker, 20000 if args.extended_testing else 1000, 3)
    for path in args.corpus:
        with open(path, encoding='utf-8') as f:
            inputs += [unicodedata.normalize('NFD', l.rstrip('\r\n')) for l in f if l.strip()]
    want = ''.join(breaker.transliterate(l) + '\n' for l in inputs)
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        text = os.path.join(tmp, 'input.txt')
        with open(text, 'w', encoding='utf-8', newline='') as f:
            f.write(''.join(l + '\n' for l in inputs))
        rules = os.path.join(tmp, 'rules.txt')
        with open(rules, 'w', encoding='utf-8') as f:
            f.write(RULES)
        plan = subprocess.run([args.xlit, '--plan', '--rules-file=' + rules], capture_output=True).stdout.decode('utf-8', 'replace')
        if "(by xlit's Thai kernels)" not in plan:
            failures += 1
            print("FAIL: the plan does not apply Any-BreakInternal by xlit's Thai kernels:\n" + plan)
        runs = [('UTF-8 mode', [args.xlit, '--use-ICU=0', '--rules-file=' + rules, text]),
                ('Unicode mode', [args.xlit, '--use-ICU=0', '--utf8-errors=abort-on-error', '--rules-file=' + rules, text]),
                ('--lines', [args.xlit, '--use-ICU=0', '--lines', '--rules-file=' + rules, text])]
        tool = os.path.join(os.path.dirname(os.path.abspath(args.xlit)), 'thai_break')
        if os.path.exists(tool):
            runs.append(('thai_break', [tool, text]))
        for name, cmd in runs:
            run = subprocess.run(cmd, capture_output=True)
            got = run.stdout.decode('utf-8', 'replace')
            if run.returncode != 0 or got != want:
                failures += 1
                print('FAIL %s (exit %d): %s' % (name, run.returncode, run.stderr.decode('utf-8', 'replace')[-300:]))
                for i, (g, w) in enumerate(zip(got.split('\n'), want.split('\n'))):
                    if g != w:
                        print('  line %d: %s\n    want %s\n    got  %s' % (i + 1, ascii(inputs[i]), w.replace(' ', '·'),
                                                                     g.replace(' ', '·')))
                        break
    print('%d lines, %d failures' % (len(inputs), failures))
    return 1 if failures else 0


if __name__ == '__main__':
    sys.exit(main())
