#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: the ends of the runs of a global filter (see ldml::MoveTextAnchors),
#  as ICU matches them: each stage of a compound transform with a global filter
#  transforms each run of filtered characters as a text of its own, so a set
#  of the text with the end of the text ([$], [^c]) also matches nothing at
#  the end of a run, where the after context is a character outside the filter
#  (ldml::FilterRunEndMark), as am_Ethi-d0_Morse deletes the space after the
#  last character of a run.  The text of a rule ends with the run, but its
#  after context does not: a later rule ordered after an earlier one without
#  an after context (ldml::DisambiguateOrder, a } b [^c] for abc) applies
#  where the earlier one's text meets the end of a run (as Hira-Latn
#  transforms デ before ィ outside its filter).  The expected results are
#  ICU's (createFromRules, each line a text).
#
#  xlit_filter_run_end_test.py <xlit binary> [--extended-testing]

import os
import re
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

# The implementations of a group whose rules match characters outside the
# filter only: the default, UTF-8 mode, without DivCode, and in four threads.
OUTSIDE = [[], ["--utf8-mode"], ["--divcode-groups=0"], ["-thread-num=4", "-segment-size=1"]]

# Those of rules with captures: the default, as string rules, and as regular
# expressions, in mixed modes (not in the hybrid, whose engine is not given the
# run ends: issue #51), and wholly in Unicode mode.
CAPTURES = [[], ["--capture-strings=0"], ["--capture-strings=0", "--mixed-modes=0"], ["--capture-strings=0", "--utf8-mode=0"]]

# Those of a transform within the filter of another: as shape groups, too.
NESTED = [[], ["--apply-shape-groups=0"], ["--utf8-mode=0", "--apply-shape-groups=0"]]

XML = """<?xml version="1.0" encoding="UTF-8" ?>
<supplementalData><transforms><transform source="%s" target="%s" direction="forward"><tRule><![CDATA[
%s]]></tRule></transform></transforms></supplementalData>
"""

# (rules, [(line, expected result)], [configurations], the rules of the transform
# TestRun-... that they apply)
GROUPS = [
    # Filtered runs before a Null stage: [$] at the end of a run
    (":: [a-z] ;\n:: Null ;\nb a [$] \u2192 X ;\n",
     [('ba', 'X'), ('ba1', 'X1'), ('bab', 'bab'), ('ba1ba', 'X1X')]),
    # A complement contains the end of a run
    (":: [a-z] ;\n:: Null ;\nb [^c] \u2192 X ;\n",
     [('b', 'X'), ('b1', 'X1'), ('bc', 'bc'), ('bd', 'X'), ('b1b', 'X1X'), ('b11', 'X11')]),
    # The rule in the first stage
    (":: [a-z] ;\nb a [$] \u2192 X ;\n:: Null ;\n",
     [('ba', 'X'), ('ba1', 'X1')]),
    # An after context of a complement
    (":: [a-z] ;\n:: Null ;\nx } [^c] \u2192 X ;\n",
     [('x', 'X'), ('xc', 'xc'), ('x1', 'X1'), ('xd', 'Xd'), ('x1c', 'X1c')]),
    # A capture of a complement revisited
    (":: [a-z] ;\n:: Null ;\n$nd = [^c] ;\n^ q ($nd) \u2192 | W $1 ;\nW \u2192 U ;\n",
     [('q', 'U'), ('qa', 'Ua'), ('q1', 'U1'), ('qc', 'qc'), ('qa1', 'Ua1')], CAPTURES),
    # The text of an earlier rule ends with the run: the negated set of the
    # later rule's order (a } b [^c]) also matches at the end of a run
    (":: [ab] ;\n:: Lower ;\nabc → X ;\na → A ;\nb → B ;\n",
     [('abc', 'ABc'), ('ab', 'AB'), ('xabcx', 'xABcx'), ('abd', 'ABd'), ('abC', 'ABC'), ('ab1abc', 'AB1ABc')]),
    # As Hira-Latn (Katakana-Latin): ディ with ィ outside the filter
    (":: [デ] ;\n:: NFD ;\nディ → di ;\nデ → de ;\n",
     [('ディ', 'deィ'), ('デ', 'de'), ('aディb', 'adeィb'), ('デデ', 'dede')]),
    # An earlier rule's after context sees beyond the run: not at its end
    (":: [ab] ;\n:: Lower ;\nab } c → X ;\na → A ;\nb → B ;\n",
     [('abc', 'Xc'), ('ab', 'AB'), ('abd', 'ABd'), ('xabcx', 'xXcx')]),
    # A later rule whose after context sees a character outside the filter
    # that only an earlier rule's text has: there, beyond the run, the
    # earlier rule fails (a } [c outside the filter])
    (":: [ab] ;\n:: Lower ;\nac \u2192 X ;\na } c \u2192 Y ;\na \u2192 A ;\n",
     [('ac', 'Yc'), ('ad', 'Ad'), ('a', 'A'), ('bac', 'bYc'), ('acc', 'Ycc'), ('aC', 'AC'), ('Ac', 'Ac')], OUTSIDE),
    # The same, a string rule (ab } [c outside the filter])
    (":: [ab] ;\n:: Lower ;\nabc \u2192 X ;\nab } c \u2192 Y ;\nab \u2192 Z ;\n",
     [('abc', 'Yc'), ('abd', 'Zd'), ('ab', 'Z'), ('xabcx', 'xYcx'), ('abcc', 'Ycc'), ('abab', 'ZZ')], OUTSIDE),
    # As am_Ethi-d0_Morse: a space before the end of a run deleted
    (":: [a-z\\u0020\\-] ;\n:: Null ;\na \u2192 a ;\n:: Null ;\n([b\\-]) \\u0020 [$] \u2192 $1 ;\n",
     [('b ', 'b'), ('b 1', 'b1'), ('b b', 'b b'), ('- 1x', '-1x'), ('b', 'b'), ('- ', '-'), ('b  1', 'b  1')], CAPTURES),
    # Two rules that both match at the end of a run, the later one by its after context
    # or text, which there does not see that the earlier one's matches: once the
    # results of both were written (3 for 1 and 2)
    (":: [^a] ;\n:: Null ;\nx [^k] > 1 ;\nx } [abk] > 2 ;\n",
     [('x', '1'), ('xa', '1a'), ('xk', '2k'), ('xb', '1'), ('xaxa', '1a1a')], OUTSIDE),
    # ... of strings
    (":: [^a] ;\n:: Null ;\nx y [^k] > 1 ;\nx y b > 2 ;\nx y > 3 ;\nx > 4 ;\n",
     [('xyb', '1'), ('xy', '1'), ('xya', '1a'), ('xyk', '3k'), ('xa', '4a'), ('xk', '4k'), ('xybk', '1k'), ('xyba', '1a')], OUTSIDE),
    # ... of captures (bytes that are not UTF-8)
    (":: [^a] ;\n:: Null ;\nx (y b) [^bk] > $1 ;\n([xy] y) [ab] > Q $1 34 ;\n",
     [('xyb', 'yb'), ('xybak', 'ybak'), ('xybc', 'yb'), ('yyb', 'Qyy34'), ('xyak', 'xyak')], CAPTURES),
    # ... the earlier one by an after context, the later at the end of the run
    (":: [^ay] ;\n:: Null ;\nc } [ybk] > 23 ;\n[cb] [^ca] > 456 ;\n",
     [('c', '456'), ('cy', '23y'), ('ca', '456a'), ('cb', '23456'), ('bca', 'b456a'), ('bcy', 'b23y'), ('ck', '23k')], OUTSIDE),
    # ... the earlier one only after some characters
    (":: [^k] ;\n:: Null ;\n[^bx] { y [^y] > 1 ;\ny > 2 ;\n",
     [('y', '1'), ('yk', '1k'), ('xyk', 'x2k'), ('ayk', 'a1k'), ('byk', 'b2k'), ('aya', 'a1'), ('xya', 'x2a')], OUTSIDE),
    # A dot at the end of a run (as byn_Latn-byn_Ethi/Xaleget)
    (":: [^a…] ;\n:: Null ;\n'.' ([0-9….]) > '.' $1 ;\n'.' ([^0-9.]) > Q $1 ;\n",
     [('x.', 'xQ'), ('x.a', 'xQa'), ('x.5', 'x.5'), ('x..', 'x..'), ('x.b', 'xQb'), ('x.…', 'xQ…')], CAPTURES),
    # Optional and repeated texts end with the run: the plan's contexts that stand
    # for what may not follow them do not see beyond it
    (":: [^k] ;\n:: Null ;\na [kb]? > X ;\n",
     [('ak', 'Xk'), ('ab', 'X'), ('a', 'X'), ('akab', 'XkX'), ('ac', 'Xc')], OUTSIDE),
    # ... one that an earlier rule's after context sees there
    (":: [^k] ;\n:: Null ;\na } k > Y ;\na [bc]? > Z ;\n",
     [('ak', 'Yk'), ('ab', 'Z'), ('aak', 'ZYk'), ('a', 'Z'), ('ad', 'Zd')], OUTSIDE),
    # ... strings
    (":: [^b] ;\n:: Null ;\n[c{ck}{cab}] > X ;\n",
     [('cab', 'Xab'), ('ca', 'Xa'), ('ck', 'X'), ('cb', 'Xb'), ('cacb', 'XaXb')], OUTSIDE),
    # Each of several complements that end a text matches at the end of a run
    (":: [^k] ;\n:: Null ;\na [^b] [^c] > X ;\n",
     [('a', 'X'), ('ak', 'Xk'), ('ad', 'X'), ('ab', 'ab'), ('adc', 'adc'), ('add', 'X')], OUTSIDE),
    # ... in a segment of several items, at the end of the text, too
    (":: [^k] ;\n:: Null ;\n(c [^b] [^a]) > $1 2 ;\n",
     [('c', 'c2'), ('ck', 'c2k'), ('cd', 'cd2'), ('cdd', 'cdd2'), ('cda', 'cda'), ('cb', 'cb')], CAPTURES),
    # The same of the rules of a transform applied within the filter
    (":: [^k] ;\n:: TestRun-Outer ;\n",
     [('ak', 'Xk'), ('ab', 'X'), ('ck', 'c2k'), ('cb', 'cb'), ('eek', 'eek'), ('eet', 'te'), ('et', 'te')], NESTED,
     "a [kb]? > X ;\n(c [^b]) > $1 2 ;\ne+ ([kt]) > $1 e ;\n"),
    # ... the text of an earlier rule with an after context ends with the run, too
    (":: [^a] ;\n:: TestRun-Earlier ;\n",
     [('cca', 'Za'), ('ccab', 'Zab'), ('cc', 'Z'), ('ccd', 'Zd')], NESTED, "c c a } b > X ;\nc c > Z ;\n"),
    # ... a run within a text, whose rule is split in order (SplitMiddleRuns)
    (":: [^a] ;\n:: TestRun-Middle ;\n",
     [('caba', 'caba'), ('ckkba', 'Xa'), ('ckb', 'ckb')], NESTED, "c [ak]+ [bc] } a > X ;\n"),
    # ... the pieces of a rule, split where the text of an earlier one may go on with a
    # character that may be outside: apart, or the plan has to ignore the filter
    (":: [^k] ;\n:: TestRun-Apart ;\n",
     [('ak', 'Xk'), ('aak', 'XXk'), ('aka', 'XkX'), ('ab', 'Z'), ('aab', 'Z'), ('kbb', 'kbb')], NESTED,
     "(k) b } b > $1 3 ;\na+ [bk] > Z ;\n[a{ab}] > X ;\n"),
    # ... with a rule that applies outside only ([^c] after the optional a)
    (":: [^b] ;\n:: TestRun-Beyond ;\n",
     [('kb', 'Xb'), ('ka', 'X'), ('kab', 'Xb'), ('kc', 'XX'), ('acb', 'aXb')], NESTED,
     "[ck] [ab]? > X ;\nk [ac]? } [^c] > X ;\n"),
    # ... beyond the optional end of a text with captures
    (":: [^c] ;\n:: TestRun-Captures ;\n",
     [('kc', 'k1c'), ('bbc', 'b1b1c'), ('ka', 'k1'), ('kkd', 'k1k1d')], NESTED,
     "[bk]+ c > X ;\n([bk]) [ac]? > $1 1 ;\n"),
    # ... an earlier rule whose context sees a character outside, after a run
    (":: [^a] ;\n:: TestRun-Seen ;\n",
     [('bbbka', 'Ya'), ('bbbk', 'b3bk'), ('kbba', 'k3ba')], NESTED,
     "[bk] b+ k } a > Y ;\n([bk]) [bc]? } b > $1 3 ;\n"),
    # ... an earlier rule that also matches at the run's end, by the sets of a plan
    (":: [^b] ;\n:: TestRun-Both ;\n",
     [('ab', 'Zb'), ('cb', 'Yb'), ('kb', 'Zb'), ('aab', 'YZb'), ('cc', 'YY')], NESTED,
     "[ak] [^a] [^b] > Z ;\nb { [bc] [bk]? >  ;\n[ac] b? > Y ;\n"),
    # ... by a string that does not follow there
    (":: [^b] ;\n:: TestRun-String ;\n",
     [('ab', 'a3b'), ('aab', 'a3a3b'), ('ac', 'a3c')], NESTED,
     "([a{ab}])  > $1 3 ;\n[ab] [^a] [^k] >  ;\n[ck] b+ a > Y ;\n"),
    # ... or of a step's filter
    (":: [^k] TestRun-Step ;\n",
     [('ak', 'Xk'), ('a', 'X'), ('aba', 'XbX')], NESTED, "a k? > X ;\n"),
]
if EXTENDED:
    GROUPS += [
        # As Hira-Latn: ビ } $small_y → b | '~' ; with the small vowel outside
        # the filter, where ~ュ → yu (composed: ビュ → byu) does not apply
        (":: [\u30D3\u30C7\u30B8] ;\n:: Katakana-Latin ;\n",
         [('\u30D3\u30E5', 'b~\u30E5'), ('\u30C7\u30A3', 'de\u30A3'), ('\u30B8\u30A7', 'ji\u30A7'), ('\u30D3', 'bi'),
          ('\u30D3\u30E5\u30D3\u30E5', 'b~\u30E5b~\u30E5'), ('a\u30D3\u30E3b', 'ab~\u30E3b'), ('\u30D3\u30B9', 'bi\u30B9')]),
    ]


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for group in GROUPS:
            rules_text, cases = group[0], group[1]
            configs = group[2] if len(group) > 2 else [[]]
            rules = os.path.join(tmp, "rules.txt")
            with open(rules, "w", encoding="utf-8") as f:
                f.write(rules_text)
            options = []
            if len(group) > 3:
                name = re.search(r"TestRun-(\w+)", rules_text)
                with open(os.path.join(tmp, name.group(0) + ".xml"), "w", encoding="utf-8") as f:
                    f.write(XML % ("TestRun", name.group(1), group[3]))
                options = ["--transforms-dir=" + tmp]
            input = os.path.join(tmp, "input.txt")
            with open(input, "w", encoding="utf-8") as f:
                f.write("".join(line + "\n" for line, _ in cases))
            for config in configs:
                run = subprocess.run([xlit] + options + config + ["--lines", "--rules-file=" + rules, input], capture_output=True)
                if run.returncode != 0:
                    failures += 1
                    print("FAIL %r %s: exit status %d\n%s" % (rules_text, " ".join(config), run.returncode,
                                                              run.stderr.decode("utf-8", "replace")))
                    continue
                got = run.stdout.decode("utf-8", "replace").split("\n")
                for i, (line, want) in enumerate(cases):
                    if i >= len(got) or got[i] != want:
                        failures += 1
                        print("FAIL %r with %r %s:\n  want %r\n  got  %r" % (line, rules_text, " ".join(config), want,
                                                                           got[i] if i < len(got) else None))
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
