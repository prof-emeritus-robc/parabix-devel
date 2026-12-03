#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: an NFD step whose characters have no canonical decomposition (its
#  filters, e.g. Thai-Latin's and the Gujarati-X transforms' global filters)
#  applied as the canonical ordering of their marks alone (--nfd-ordering-only:
#  in Unicode mode, the runs of marks sorted by combining class; in UTF-8 mode,
#  the bytes of the runs sorted by the classes of their characters, stably, so
#  that each mark moves as a whole).  The marks must still be reordered: a rule
#  for U+0E01 U+0E38 U+0E48 applies to U+0E01 U+0E48 U+0E38 (ccc 107 before
#  103), and Gujarati-Tamil reads ra, virama, nukta as ra with nukta, virama.
#  The expected results are ICU's (each line a text).
#
#  xlit_nfd_ordering_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

RULES = ":: [\\u0E00-\\u0E7F] ;\n:: NFD ;\n\\u0E01 \\u0E38 \\u0E48 \u2192 X ;\n:: NFC ;\n"

THAI = [("\u0E01\u0E48\u0E38", "X"),
        ("\u0E01\u0E38\u0E48", "X"),
        ("\u0E01\u0E48", "\u0E01\u0E48"),
        ("\u0E02\u0E48\u0E38\u0E01\u0E48\u0E38", "\u0E02\u0E38\u0E48X"),
        ("e\u0301\u0323 \u0E01\u0E48\u0E38", "e\u0301\u0323 X")]    # (outside the filter: unchanged)

GUJARATI_TAMIL = [("\u0AB0\u0ACD\u0ABC", "\u0BB1\u0BCD"),
                  ("\u0AB0\u0ABC\u0ACD", "\u0BB1\u0BCD"),
                  ("\u0A95\u0ACD\u0ABC\u0AB7", "\u0B95\u0BCD\u0BB7")]

ORDERING = "Any-NFD as canonical ordering"


def run(xlit, args, cases, tmp):
    input = os.path.join(tmp, "input.txt")
    with open(input, "w", encoding="utf-8") as f:
        f.write("".join(line + "\n" for line, _ in cases))
    r = subprocess.run([xlit, "--use-ICU=0", "--lines", "--show-normalization-peephole"] + args + [input], capture_output=True)
    label = " ".join(args)
    if r.returncode != 0:
        print("FAIL %s: exit status %d\n%s" % (label, r.returncode, r.stderr.decode("utf-8", "replace")))
        return 1
    failures = 0
    if ORDERING not in r.stderr.decode("utf-8", "replace"):
        failures += 1
        print("FAIL %s: NFD not applied as canonical ordering" % label)
    got = r.stdout.decode("utf-8", "replace").split("\n")
    for i, (line, want) in enumerate(cases):
        if i >= len(got) or got[i] != want:
            failures += 1
            print("FAIL %s, %a:\n  want %a\n  got  %a" % (label, line, want, got[i] if i < len(got) else None))
    return failures


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        rules = os.path.join(tmp, "rules.txt")
        with open(rules, "w", encoding="utf-8") as f:
            f.write(RULES)
        for mode in ("--utf8-mode=1", "--utf8-mode=0"):
            failures += run(xlit, [mode, "--rules-file=" + rules], THAI, tmp)
            failures += run(xlit, [mode, "Gujarati-Tamil"], GUJARATI_TAMIL, tmp)
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
