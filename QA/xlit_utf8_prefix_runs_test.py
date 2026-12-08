#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: prefix runs in UTF-8 mode (UTF8PipelineBuilder::prefixRunsGroup),
#  each run P S^n rotated to S^n P on the bytes and each S replaced by its A
#  by selectors.  On characters P and S of 1 to 4 bytes, sets P and S of
#  mixed lengths, texts S of one to three characters, P of several
#  characters (only deleting, nothing reading the runs deleted), several families with
#  the same S, replacements longer, shorter and empty, within a filter and
#  with --lines, on runs longer than a block, and on runs at every offset
#  across a block boundary, the result must be that of Unicode mode (--utf8-mode=0), the
#  masks must hold (--check-utf8-masks), and the UTF-8 kernels must be the
#  ones applied (their Pablo code, with the object cache off).  With
#  --utf8-prefix-runs (the default, given explicitly).
#
#  xlit_utf8_prefix_runs_test.py <xlit binary> [--extended-testing]

import os
import re
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

LONG = 700

# One rules file: P of 1 to 4 bytes (a family of mixed lengths, and families
# of 3 bytes with the same S and different A), S of 1, 2, 3 and 4 bytes (a set
# of mixed lengths), A of zero to two characters; a filter (q, outside it,
# ends a run); a second step of prefix runs; a third with texts S of two and
# three characters (Khmr-Latn/UNGEGN's â ្ក → k | â), sets of mixed lengths
# among them, and a run class of three families; a fourth with P of several
# characters (ja_Latn-ru's tsu~ → | ts), of 2 to 4 bytes.
RULES = r"""
:: [^q] ;
([a é ह 😀]) \~ → xy | $1 ;
([ሀ-ሇ]) ፟ → h𝔹 | $1 ;
([ለ-ሏ]) ፟ → l | $1 ;
([b]) [ß ፟ 𝔸] → | $1 ;
a → A ; é → E ; ሀ → ha ; ለ → la ;
:: Null ;
([cᎠ]) \- → ΩΩ | $1 ;
([d]) \- → | $1 ;
:: Null ;
([âô]) ្ [កខ] → kh | $1 ;
([âô]) ្ [គឃ] → | $1 ;
([eg]) \- [ß ፡] → XY | $1 ;
([ጀ]) \- [ß ፡] → Q | $1 ;
([😀]) \- [ß ፡] → | $1 ;
([f]) [ß ፡] 😁 \~ → 𝔸ñ | $1 ;
:: Null ;
ц ш у \~ → | ц ш ;
ጸ 😀 é ፟ [\~ ß] → | ጸ 😀 é ;
"""

TEXT = ("a~~ é~ ह~~~ 😀~ b~ ሀ፟፟ለ፟ ሁ፟a ሇ፟፟፟ b𝔸ß፟b c-- Ꭰ-d- -c\n"
        "x~ ~a ሀ ፟ለ c-x d--d a~q~ ሀ፟q፟ c-q-\n"
        "😀" + "~" * LONG + "a" + "ሀ" + "፟" * LONG + "\n"
        "b" + "𝔸ß፟" * LONG + "Ꭰ" + "-" * LONG + "\n"
        "â្កô្ខ្គ â្ ô្x e-ß-፡ ጀ-፡ g-ß-x f፡😁~ß😁~ f፡😁\n"
        "цшу~ шу~ цу~ цшу ጸ😀é፟~፟ß 😀é፟~ ጸé፟~\n"
        "ô" + "្ក្គ" * LONG + "e" + "-፡-ß" * LONG + "\n"
        + "".join("." * n + run + "." for run in ("ሀ፟፟", "ô្ខ្គ", "ጀ-ß-፡", "f፡😁~ß😁~", "цшу~~", "ጸ😀é፟~፟ß") for n in range(140)) + "\n")

CASES = [[], ["--lines"]]


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        rules = os.path.join(tmp, "rules.txt")
        with open(rules, "w", encoding="utf-8") as f:
            f.write(RULES)
        text = os.path.join(tmp, "input.txt")
        with open(text, "w", encoding="utf-8") as f:
            f.write(TEXT)
        plan = subprocess.run([xlit, "--plan", "--rules-file=" + rules], capture_output=True)
        if b": implementable" not in plan.stdout or plan.stdout.count(b"prefix runs: ") != 4:
            failures += 1
            print("FAIL: not planned with four steps of prefix runs\n%s" % plan.stdout.decode("utf-8", "replace"))
        pablo = os.path.join(tmp, "pablo.txt")
        first = subprocess.run([xlit, "--utf8-prefix-runs", "--enable-object-cache=0", "--ShowPablo=" + pablo, "--rules-file=" + rules, text],
                               capture_output=True)
        code = open(pablo, encoding="utf-8", errors="replace").read() if os.path.exists(pablo) else ""
        marks = set(re.findall(r"UTF8PrefixRunMarks\w*", code))
        if first.returncode != 0 or len(marks) != 4 or "UTF8PrefixRunRotate" not in code:
            failures += 1
            print("FAIL: the four steps of prefix runs not all applied in UTF-8 mode (%d)\n%s"
                  % (len(marks), first.stderr.decode("utf-8", "replace")))
        for extra in CASES:
            utf8 = subprocess.run([xlit, "--utf8-prefix-runs", "--check-utf8-masks"] + extra + ["--rules-file=" + rules, text], capture_output=True)
            unicode = subprocess.run([xlit, "--utf8-mode=0"] + extra + ["--rules-file=" + rules, text], capture_output=True)
            if utf8.returncode != 0 or unicode.returncode != 0 or utf8.stdout != unicode.stdout or not utf8.stdout:
                failures += 1
                print("FAIL %s:\n  UTF-8   %r\n  Unicode %r\n%s" % (" ".join(extra) or "(default)", utf8.stdout[:120],
                                                                   unicode.stdout[:120], utf8.stderr.decode("utf-8", "replace")))
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
