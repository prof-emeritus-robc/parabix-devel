#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: prefix runs that only delete, in UTF-8 mode, followed by a group
#  that reads the runs they deleted, for its blocking marks (ldml::
#  DeletedRunBlockMark): the runs deleted given to the step after them, one
#  position per character (UTF8PipelineBuilder::prefixRunsGroup), through
#  prefix runs with P of several characters, and read by the group in the
#  hybrid, in its texts (by its classes) and its contexts (by the engine on
#  the text decoded).  On characters of 1 to 4 bytes, within a filter and with
#  --lines, and on runs at every offset across a block boundary, the result
#  must be that of Unicode mode (--utf8-mode=0), the masks must hold
#  (--check-utf8-masks), and the prefix runs must be applied in UTF-8 mode
#  (the kernels of the pipeline, as --EnableCycleCounter names them: those of
#  UTF-8 mode, not PrefixRuns of Unicode mode).
#
#  xlit_utf8_deleted_runs_test.py <xlit binary> [--extended-testing]

import os
import re
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

# Two passes: prefix runs that only delete in the pass of a group with blocking
# marks in its texts (it-am's gn [a﷔] → ኛ: here km [o﷔] → X); and two steps of
# them (P of one character, with texts of two characters, then P of several)
# before a context with blocking marks (ja_Latn-ru's \~tsu → | tsu: here
# ~ } л [п﷔] [я﷕] deleted).  A filter (q, outside it, ends a run).
RULES = r"""
:: [^q] ;
([k m з щ 🐱]) \' → | $1 ;
k m o → X ;
з щ ö → Ж ;
🐱 з щ → 𝔸 ;
k → K ; m → M ; з → Z ; щ → W ; o → O ;
:: Null ;
л ü \~ → | л ;
л 🐶 \~ → | л ;
л п я \~ → | л п ;
\~ л п я → | л п я ;
л → L ; п → P ; я → Y ; ü → E ;
"""

TEXT = ("kmo k'mo km'o km''o k'm'o зщö з'щö зщ'ö 🐱зщ 🐱'з'щ'ö 🐱з'щ щ'ö k'' kq'mo km'qo\n"
        "лü~ л🐶~ лпя~ ~лпя лü~лпя лпя~лпя л🐶~~лпя л~пя ~л пя ~лпqя лq~пя лü~~ü~пя\n"
        "k" + "'" * 300 + "mo 🐱" + "'" * 300 + "з'щ\n"
        + "".join("." * n + run + "." for run in ("🐱з'щ'ö", "km''o", "лü~лпя", "л🐶~~лпя") for n in range(140)) + "\n")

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
        out = plan.stdout.decode("utf-8", "replace")
        if (": implementable" not in out or out.count("prefix runs: ") != 3
                or "km [o\ufdd4] → X" not in out or "л [п\ufdd4] [я\ufdd5]" not in out):
            failures += 1
            print("FAIL: not planned with three steps of prefix runs and the blocking marks\n%s" % out)
        first = subprocess.run([xlit, "--EnableCycleCounter", "--rules-file=" + rules, text], capture_output=True)
        kernels = first.stderr.decode("utf-8", "replace")
        marks = set(re.findall(r"UTF8PrefixRunMarks\w*", kernels))
        if first.returncode != 0 or len(marks) != 3 or "SelectorIs" not in kernels or re.search(r"\bPrefixRuns", kernels):
            failures += 1
            print("FAIL: the three steps of prefix runs not all applied in UTF-8 mode (%d)\n%s"
                  % (len(marks), kernels[:2000]))
        for extra in CASES:
            utf8 = subprocess.run([xlit, "--check-utf8-masks"] + extra + ["--rules-file=" + rules, text], capture_output=True)
            unicode = subprocess.run([xlit, "--utf8-mode=0"] + extra + ["--rules-file=" + rules, text], capture_output=True)
            if utf8.returncode != 0 or unicode.returncode != 0 or utf8.stdout != unicode.stdout or not utf8.stdout:
                failures += 1
                print("FAIL %s:\n  UTF-8   %r\n  Unicode %r\n%s" % (" ".join(extra) or "(default)", utf8.stdout[:120],
                                                                   unicode.stdout[:120], utf8.stderr.decode("utf-8", "replace")))
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
