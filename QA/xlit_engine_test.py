#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: conversion groups of a single rule applied by the search and replace
#  of the regular expression engine (see engineSearchReplace in xlit.cpp).
#  Each rules file must be planned for the engine (xlit --plan), and its
#  result must be that of Python's re.sub on the whole text (as ICU applies
#  these rules: their matches cannot overlap, and their repetitions match as
#  ICU's possessive ones do), that of xlit's own kernels
#  (--disable-engine-search-replace), and that with the references assembled by
#  rearranging the captures of each match (--capture-replace=rearrange, on the
#  code points: 32-bit code units; references out of order, with a capture of
#  multibyte characters).
#
#  xlit_engine_test.py <xlit binary> [--extended-testing]

import os
import re
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

TEXT = "abx cd abc. abcd #ab-1; #k-23; #-4; cdcd #ké-2;#é-5;\nx#a-9;\n"

# (LDML rule, Python pattern, Python replacement template)
CASES = [
    (r"([a-z]) } [^x] → $1 q ;", r"([a-z])(?!x)", r"\1q"),                 # a capture, adjacent matches
    (r"cd → ;", r"cd", r""),                                                 # a string rule, deleted
    (r"a { bc } [^a-z] → XY ;", r"(?<=a)bc(?![a-z])", r"XY"),               # a string rule with contexts
    (r"\# ([a-z]+) \- ([0-9]) \; → $1 \= $2 ;", r"#([a-z]+)-([0-9]);", r"\1=\2"),   # two captures
    (r"\# ([a-zé]+) \- ([0-9]) \; → $2 \= $1 ;", r"#([a-zé]+)-([0-9]);", r"\2=\1"),  # out of order
]


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        text = os.path.join(tmp, "input.txt")
        with open(text, "w", encoding="utf-8") as f:
            f.write(TEXT)
        argvs = []
        for i, (rule, _, _) in enumerate(CASES):
            rules = os.path.join(tmp, "rules%d.txt" % i)
            with open(rules, "w", encoding="utf-8") as f:
                f.write(rule + "\n")
            argvs.append([xlit, "--plan", "--capture-strings=0", "--rules-file=" + rules])
            argvs.append([xlit, "--capture-strings=0", "--rules-file=" + rules, text])
            argvs.append([xlit, "--capture-strings=0", "--disable-engine-search-replace", "--rules-file=" + rules, text])
            argvs.append([xlit, "--capture-strings=0", "--capture-replace=rearrange", "--rules-file=" + rules, text])
        runs = [subprocess.run(argv, capture_output=True) for argv in argvs]
        for i, (rule, pattern, replacement) in enumerate(CASES):
            plan, engine, kernels, rearranged = runs[4 * i: 4 * i + 4]
            want = re.sub(pattern, replacement, TEXT)
            if b"applied by the search and replace of the regular expression engine" not in plan.stdout:
                failures += 1
                print("FAIL %s: not planned for the engine\n%s" % (rule, plan.stdout.decode("utf-8", "replace")))
            for label, run in (("engine", engine), ("kernels", kernels), ("rearranged", rearranged)):
                got = run.stdout.decode("utf-8", "replace")
                if run.returncode != 0 or got != want:
                    failures += 1
                    print("FAIL %s (%s): exit %d\n  got:      %r\n  expected: %r\n%s"
                          % (rule, label, run.returncode, got, want, run.stderr.decode()[:300]))
    if failures:
        sys.exit(1)
    print("xlit_engine_test: all tests passed")


if __name__ == "__main__":
    main()
