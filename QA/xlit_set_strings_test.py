#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: sets with strings (doc/xlit.md §2), in small groups of rules, each
#  run on its own:
#    - differences and intersections of sets with strings, with their strings
#      exactly (the operations of re::SetWithStrings), as texts to replace;
#    - a later rule whose strings begin with others of the same set
#      ({abcd}, {abcdefg}), expanded by ExpandFiniteTexts into rules whose
#      after contexts exclude the longer strings by alternatives, ordered after
#      an earlier rule overlapping them ({abcdefgh}): DisambiguateOrder takes
#      the after context path by path (as [:Basic_Emoji:] → B ;
#      [:RGI_Emoji_ZWJ_Sequence:] → Z ;);
#    - an after context of strings of one length and of others (one lookahead
#      per length, as for '(' } [:RGI_Emoji_Flag_Sequence:]);
#    - a set with strings and properties in the entity plan
#      (--entity-groups=1: a string set of its value).
#  The expected results are ICU's (uconv -x with the fix of ICU-22413, each
#  line a text).
#
#  xlit_set_strings_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

# (rules, [(line, expected result)], xlit options)
GROUPS = [
    ("[[a{ab}{bc}]-[{bc}]] → X ;",
     [("ab", "X"), ("a", "X"), ("bc", "bc"), ("abc", "Xc"), ("cab", "cX")]),
    ("[[a-c{ab}{ca}]&[{ab}b]] → Y ;",
     [("ab", "Y"), ("b", "Y"), ("ca", "ca"), ("c", "c"), ("abca", "Yca")]),
    ("[[a-c{ab}]&[b-z]] → Z ;",
     [("ab", "aZ"), ("abc", "aZZ"), ("cab", "ZaZ"), ("a", "a")]),
    ("[{abcdefgh} x] → B ;\n[{abcd}{abcdefg}{xy}] → Z ;",
     [("abcd", "Z"), ("abcde", "Ze"), ("abcdef", "Zef"), ("abcdefg", "Z"), ("abcdefgh", "B"),
      ("abcdefgi", "Zi"), ("abcdx", "ZB"), ("xy", "By"), ("x", "B"), ("abcdabcdefgh", "ZB")]),
    ("q } [{ab}{cd}{efg}{h}] → F ;",
     [("qab", "Fab"), ("qcd", "Fcd"), ("qefg", "Fefg"), ("qef", "qef"), ("qh", "Fh"), ("qx", "qx"), ("q", "q")]),
    ("[[:Lu:]{ch}{xy}] → X ; [ab] → Y ; c → Z ; [[:Nd:]-[5]{55}] → N ;",
     [("chAbcxyQ", "XXYZXX"), ("x y", "x y"), ("5 55 7", "5 N N"), ("é É", "é X")],
     ["--entity-groups=1"]),
]


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for group in GROUPS:
            rules_text, cases = group[0], group[1]
            options = group[2] if len(group) > 2 else []
            rules = os.path.join(tmp, "rules.txt")
            with open(rules, "w", encoding="utf-8") as f:
                f.write(rules_text + "\n")
            input = os.path.join(tmp, "input.txt")
            with open(input, "w", encoding="utf-8") as f:
                f.write("".join(line + "\n" for line, _ in cases))
            run = subprocess.run([xlit, "--lines", *options, "--rules-file=" + rules, input], capture_output=True)
            if run.returncode != 0:
                failures += 1
                print("FAIL %r: exit status %d\n%s" % (rules_text, run.returncode, run.stderr.decode("utf-8", "replace")))
                continue
            got = run.stdout.decode("utf-8", "replace").split("\n")
            for i, (line, want) in enumerate(cases):
                if i >= len(got) or got[i] != want:
                    failures += 1
                    print("FAIL %r on %r:\n  want %r\n  got  %r" % (rules_text, line, want, got[i] if i < len(got) else None))
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
