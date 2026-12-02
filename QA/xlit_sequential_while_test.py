#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: a whole group whose string matches are selected sequentially (two-way
#  or cyclic overlaps, TransformStep::sequentialSelection), with string rules
#  whose before contexts are matched against the converted text, selected in
#  the correction kernel's While loop (FusedRulesConfig::sequential;
#  doc/round-replacement.md step 6) instead of staged
#  rounds of matching, LeftmostMatches and applying kernels.  The loop is exact
#  at any chain length: chains of conversions longer than the rounds, also
#  across blocks.  The expected results are ICU's (createFromRules, each line
#  a text; those with runs also ICU4J's).  The staged rounds (removed in
#  step 4) failed the chains of 9 or more.  String rules with runs (of a set) are decided in
#  the loop as well (doc/round-replacement.md, remaining rounds, step 2).
#
#  xlit_sequential_while_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

GROUPS = [
    # Two-way overlaps (bc, cb), a longer rule over both, and a converted
    # context that a rule's own result continues ([aQ] { bc).
    ("x \u2192 a ;\n[aQ] { bc \u2192 Q ;\ncb \u2192 R ;\nbcb \u2192 S ;\n",
     [("x" + "bc" * 3, "aQQQ"),
      ("x" + "bc" * 9, "a" + "Q" * 9),
      ("x" + "bc" * 15, "a" + "Q" * 15),
      ("x" + "bc" * 12 + "b", "a" + "Q" * 12 + "b"),
      ("cb" * 5 + "xbcbcb", "RRRRRaQQb"),
      ("xbcbc abcb xcbcb bcbcbc", "aQQ aQb aRR SRc"),
      ("x" + "bc" * 700 + "b", "a" + "Q" * 700 + "b")]),
    # A cycle of three rules (pq, qr, rp), with a converted chain before it.
    ("x \u2192 a ;\n[aT] { st \u2192 T ;\npq \u2192 P ;\nqr \u2192 Q ;\nrp \u2192 R ;\n",
     [("xpqrpqrp", "aPRQp"),
      ("xststst" + "pqr" * 5, "aTTTPRQPRQPr"),
      ("qrpqrpq", "QPRq"),
      ("x" + "st" * 11 + "rpq", "a" + "T" * 11 + "Rq"),
      ("rpqx" + "st" * 10 + "pq", "Rqa" + "T" * 10 + "P"),
      ("x" + "st" * 700 + "pqr", "a" + "T" * 700 + "Pr")]),
    # A string rule with a run (bc+: the run of c deleted), decided in the loop
    # with a converted context, and a rule beginning within its run (cd).
    ("x \u2192 a ;\n[aQ] { bc+ \u2192 Q ;\ncd \u2192 R ;\n",
     [("xbccd", "aQd"),
      ("ybccd", "ybcR"),
      ("x" + "bc" * 12, "a" + "Q" * 12),
      ("x" + "bc" * 12 + "cd", "a" + "Q" * 12 + "d"),
      ("y" + "bc" * 3 + "cd", "ybcbcbcR"),
      ("x" + "bc" * 11 + "bd", "a" + "Q" * 11 + "bd"),
      ("xb" + "c" * 3000 + "d", "aQd"),
      ("yb" + "c" * 3000 + "d", "yb" + "c" * 2999 + "R"),
      ("x" + "bcc" * 700 + "cd", "a" + "Q" * 700 + "d")]),
    # A run over the rule's own first set (s+), its candidates within its own
    # runs, and a rule beginning within them (st), also where the run crosses
    # a block boundary: the positions known clear of the runs are carried
    # into the next block.
    ("x \u2192 a ;\n[aS] { s+ \u2192 S ;\nst \u2192 T ;\nt \u2192 ;\n",
     [("xssss", "aS"),
      ("ysss", "ysss"),
      ("x" + "sst" * 12, "a" + "S" * 12),
      ("y" + "sst" * 3, "ysTsTsT"),
      ("x" + "st" * 12 + "s", "a" + "S" * 13),
      ("x" + "s" * 3000 + "t" + "s" * 5, "aSS"),
      ("y" + "s" * 3000 + "t" + "s" * 5, "y" + "s" * 2999 + "T" + "s" * 5),
      ("x" + "sst" * 700 + "st", "a" + "S" * 701),
      ("yt" + "st" * 11, "y" + "T" * 11)]
     + [("y" + "s" * n + "t", "y" + "s" * (n - 1) + "T") for n in (126, 127, 128, 129, 130, 255, 256, 257)]),
    # A rule overlapping itself (...), decided after the loop (a consumer, see
    # loopConsumers: no rule staying in the loop may begin within it), in the
    # loop of its own: chains of its matches across block boundaries.  The
    # candidates after a boundary are decided only from the covers carried
    # from the previous block, which reach them after the rules have read them
    # in the first iteration: those covers count as progress, or the loop ended
    # there and the rest of the chain did not apply (Any-Publishing on long
    # runs of dots or hyphens).
    ("[^0-9] { 7\\/8 } [^0-9] \u2192 \u215e ;\n'...' \u2192 \u2026 ;\n",
     [("x7/8y", "x\u215ey")]
     + [("a" * k + "." * n, "a" * k + "\u2026" * (n // 3) + "." * (n % 3))
        for k in (0, 120, 125, 126, 127, 128) for n in (6, 12, 13, 14)]
     + [("." * 1000, "\u2026" * 333 + ".")]),
    # A single rule overlapping itself (... of three characters, selected
    # sequentially), not eligible for DivCode (which applied every candidate:
    # a run of n dots made one match, of invalid UTF-8 with \u2026).
    ("'...' \u2192 \u2026 ;\n",
     [("." * n, "\u2026" * (n // 3) + "." * (n % 3)) for n in range(1, 13)]
     + [("x....y", "x\u2026.y"), ("a" * 120 + "." * 12, "a" * 120 + "\u2026" * 4)]),
]

CONFIGS = [[], ["-thread-num=4", "-segment-size=1"]] + ([["-thread-num=1"]] if EXTENDED else [])


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        rules = os.path.join(tmp, "rules.txt")
        input = os.path.join(tmp, "input.txt")
        for rules_text, cases in GROUPS:
            with open(rules, "w", encoding="utf-8") as f:
                f.write(rules_text)
            with open(input, "w", encoding="utf-8") as f:
                f.write("".join(line + "\n" for line, _ in cases))
            for config in CONFIGS:
                run = subprocess.run([xlit, "--use-ICU=0"] + config + ["--lines", "--rules-file=" + rules, input],
                                     capture_output=True)
                if run.returncode != 0:
                    failures += 1
                    print("FAIL %r %s: exit status %d\n%s" % (rules_text, " ".join(config), run.returncode,
                                                              run.stderr.decode("utf-8", "replace")))
                    continue
                got = run.stdout.decode("utf-8", "replace").split("\n")
                for i, (line, want) in enumerate(cases):
                    if i >= len(got) or got[i] != want:
                        failures += 1
                        print("FAIL %r %s with %r:\n  want %r\n  got  %r"
                              % (rules_text, " ".join(config), line[:40], want[:60], got[i][:60] if i < len(got) else None))
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
