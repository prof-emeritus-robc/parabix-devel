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
#  An NFD step whose characters include few with a decomposition (--small-nfd,
#  the Indic script filters: 5 for Bengali-Latin) is those decompositions, by
#  a character map, then the canonical ordering; only where no step before it
#  has changed the text (Hiragana-Latin's NFD, not Katakana-Latin's after
#  Hiragana-Katakana has written パ for ぱ).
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

BENGALI_LATIN = [("\u09CB", "\u0314\u014D"),
                 ("\u09C7\u09BE", "\u0314\u014D"),
                 ("\u0995\u09CB", "k\u014D"),
                 ("\u0995\u09C7\u09BE", "k\u014D"),
                 ("\u0995\u09BC\u09CD", "q"),
                 ("\u0995\u09CD\u09BC", "q"),
                 ("\u09DC", "\u1E5Ba"),
                 ("\u09A1\u09BC", "\u1E5Ba"),
                 ("\u09AF\u09BC\u09BE", "\u1E8F\u0101")]

HIRAGANA_LATIN = [("\u3071", "pa"),
                  ("\u306F\u309A", "ha\u309A"),     # (U+309A is outside the filter)
                  ("\u3071\u3074", "papi")]

ORDERING = "Any-NFD as canonical ordering"
DECOMPOSITIONS = "decompositions and canonical ordering"


def run(xlit, args, cases, tmp, message=ORDERING):
    input = os.path.join(tmp, "input.txt")
    with open(input, "w", encoding="utf-8") as f:
        f.write("".join(line + "\n" for line, _ in cases))
    r = subprocess.run([xlit, "--use-ICU=0", "--lines", "--show-normalization-peephole"] + args + [input], capture_output=True)
    label = " ".join(args)
    if r.returncode != 0:
        print("FAIL %s: exit status %d\n%s" % (label, r.returncode, r.stderr.decode("utf-8", "replace")))
        return 1
    failures = 0
    if message not in r.stderr.decode("utf-8", "replace"):
        failures += 1
        print("FAIL %s: NFD not applied as %s" % (label, message))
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
            failures += run(xlit, [mode, "Bengali-Latin"], BENGALI_LATIN, tmp, DECOMPOSITIONS)
            failures += run(xlit, [mode, "Hiragana-Latin"], HIRAGANA_LATIN, tmp, DECOMPOSITIONS)
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
