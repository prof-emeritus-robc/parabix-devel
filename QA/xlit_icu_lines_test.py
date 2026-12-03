#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit --lines with the transforms or steps that ICU applies
#  (doc/masked-transforms-plan.md, step 11): in one run, without a pipeline
#  run (or a pipe) for each line.  A transform that ICU applies as a whole
#  (a rules file xlit does not implement), and the built-in ICU
#  applies (Any-BreakInternal), are applied by ICU to each
#  line as a text of its own, in the process (icuLinesRunner, as uconv -x
#  does); a transform with ICU stages has its xlit stages applied once to all
#  the lines (as regions) and its ICU stages line by line.  The expected
#  results are ICU's (each line a text); the plan must say one run.  The
#  built-ins Any-Name and Name-Any, and Thai-Latn, whose Any-BreakInternal is
#  applied by xlit's Thai kernels (doc/thai-break-plan.md), are xlit's own
#  (see NATIVE), each line a region; with --native-thai-break=0, Thai-Latn
#  has its Any-BreakInternal applied by ICU line by line (THAI_ICU).
#  Skipped if xlit is built without ICU.
#
#  xlit_icu_lines_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

# The cases xlit applies itself, not ICU line by line.
NATIVE = {"Any-Name", "Name-Any", "Thai-Latn"}
# (Cases run again with these options, the ICU line by line verdict expected.)
THAI_ICU = ["--native-thai-break=0"]

# (transform name or rules file text, input, expected output)
CASES = [
    ("Any-Name", "a\u00e9\n\n\u4e2d b",
     "\\N{LATIN SMALL LETTER A}\\N{LATIN SMALL LETTER E WITH ACUTE}\n\n"
     "\\N{CJK UNIFIED IDEOGRAPH-4E2D}\\N{SPACE}\\N{LATIN SMALL LETTER B}"),
    ("Name-Any", "\\N{LATIN SMALL LETTER A}x\n\\N{SPACE}\n\\N{GREEK CAPITAL LETTER SIGMA}", "ax\n \n\u03a3"),
    ("Any-BreakInternal", "\u0e01\u0e02\u0e04 \u0e07\u0e08\n\u0e09\u0e0a\n", "\u0e01\u0e02\u0e04 \u0e07\u0e08\n\u0e09\u0e0a\n"),
    ("ab \u2192 | ba ;\nc \u2192 C ;\n", "abc\nca\nab", "baC\nCa\nba"),
]
if EXTENDED:
    CASES += [
        ("Thai-Latn", "\u0e01\u0e02\u0e04 \u0e07\u0e08\nab \u0e09\u0e0a\n\n", "kk\u0304hkh ngc\nab c\u0304hch\n\n"),
        ("Thai-Latn", "\u0e01\u0e02\u0e04 \u0e07\u0e08\nab \u0e09\u0e0a\n\n", "kk\u0304hkh ngc\nab c\u0304hch\n\n", THAI_ICU),
    ]


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        probe = subprocess.run([xlit, "Any-BreakInternal", os.devnull], capture_output=True)
        if probe.returncode != 0:
            print("skipped: xlit is built without ICU")
            return 0
        for case in CASES:
            spec, text, want = case[:3]
            options = case[3] if len(case) > 3 else []
            path = os.path.join(tmp, "input.txt")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            args = []
            if "\u2192" in spec:
                rules = os.path.join(tmp, "rules.txt")
                with open(rules, "w", encoding="utf-8") as f:
                    f.write(spec)
                args.append("--rules-file=" + rules)
            else:
                args.append(spec)
            args = options + args
            plan = subprocess.run([xlit, "--plan", "--lines"] + args, capture_output=True).stdout.decode("utf-8", "replace")
            verdict = [l for l in plan.split("\n") if "region scope" in l]
            icu = spec not in NATIVE or options == THAI_ICU
            if not verdict or "one run" not in verdict[0] or ("ICU line by line" in verdict[0]) != icu:
                failures += 1
                print("FAIL %r: %s" % (spec.split("\n")[0], verdict))
            run = subprocess.run([xlit, "--lines"] + args + [path], capture_output=True)
            got = run.stdout.decode("utf-8", "replace")
            if run.returncode != 0 or got != want:
                failures += 1
                print("FAIL %r:\n  want %r\n  got  %r\n%s" % (spec.split("\n")[0], want, got, run.stderr.decode("utf-8", "replace")[-300:]))
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
