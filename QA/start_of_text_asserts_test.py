#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Lookahead chains (a repeated class followed by the rest of the pattern) with
#  -EnableAsserts, where the rest matches at the beginning of the text: its
#  position there has no earlier index position to be shifted back to, and is
#  not needed (see IndexedShiftBack::FirstMarker).  The result must be the
#  expected one, without an assertion failure.
#
#  start_of_text_asserts_test.py <bin directory>

import os
import subprocess
import sys
import tempfile

MYANMAR = ("$umedial = [\u103b-\u103e];\n"
           "($umedial*) ([\u1031]+) ($umedial*) \u2192 $1 $3 $2;\n")

# (xlit rules, text, expected)
XLIT = [
    ("(a+) (b+) > $2 $1;\n", "bcd\n", "bcd\n"),
    ("(a+) (b+) > $2 $1;\n", "baabc\n", "bbaac\n"),
    (MYANMAR, "abc\n", "abc\n"),
    (MYANMAR, "\u103c\u1031\u1031\u103e\n\u1031\u103e\n", "\u103c\u103e\u1031\u1031\n\u103e\u1031\n"),
]

# (icgrep flags, regular expression, text, expected)
ICGREP = [
    ([], "x(?=a*b)", "bxab\nbxa\n", "bxab\n"),
    ([], "x(?=\u00e9*b)", "bx\u00e9b\nbx\u00e9\n", "bx\u00e9b\n"),
]


def main():
    bin_dir = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        rules = os.path.join(tmp, "rules.txt")
        text = os.path.join(tmp, "input.txt")

        def write(path, contents):
            with open(path, "w", encoding="utf-8") as f:
                f.write(contents)

        def check(label, argv, want):
            run = subprocess.run(argv, capture_output=True)
            got = run.stdout.decode("utf-8", "replace")
            if run.returncode != 0 or got != want:
                print("FAIL %s: exit %d\n  got:      %r\n  expected: %r\n%s"
                      % (label, run.returncode, got, want, run.stderr.decode("utf-8", "replace")[:300]))
                return 1
            return 0

        for r, t, want in XLIT:
            write(rules, r)
            write(text, t)
            failures += check("xlit %r on %r" % (r, t),
                              [os.path.join(bin_dir, "xlit"), "-EnableAsserts", "--rules-file=" + rules, text], want)
        for flags, regex, t, want in ICGREP:
            write(text, t)
            failures += check("icgrep %s %r on %r" % (" ".join(flags), regex, t),
                              [os.path.join(bin_dir, "icgrep"), "-EnableAsserts"] + flags + [regex, text], want)
    if failures:
        sys.exit(1)


if __name__ == "__main__":
    main()
