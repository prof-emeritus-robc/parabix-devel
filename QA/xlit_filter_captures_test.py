#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: rules with captures of a transform applied within a global filter
#  (:: [filter] ; :: transform ;, issue #49): as ICU applies the transform to
#  each run of the filter's characters, a match does not cross a character
#  outside the filter, and a repetition ends with the run, while the contexts
#  match the whole text.  Each case is run with the default plan, and in Unicode
#  and in UTF-8 mode with the plan that matches the rules with the regular
#  expression engine (--capture-strings=0 --apply-shape-groups=0).  The
#  expected outputs are ICU's (uconv -x, with the rules after :: Null ; in the
#  place of the transform).  With --extended-testing, also the cases of the
#  issue, of the CLDR transforms.
#
#  xlit_filter_captures_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

TRANSFORM = """<?xml version="1.0" encoding="UTF-8" ?>
<supplementalData>
<transforms>
<transform source="Case%d" target="Test" direction="forward">
<tRule><![CDATA[
%s
]]></tRule>
</transform>
</transforms>
</supplementalData>
"""

# (filter, rules, input, ICU's output)
CASES = [
    # An insertion after a match, made from its end alone
    ("[^\u02d0]", "(f \u02d0 w? o?) > $1 Q ;",
     "f\u02d0o fo f\u02d0 \u02d0o f\u02d0wo",
     "f\u02d0o fo f\u02d0 \u02d0o f\u02d0wo"),
    # A character deleted, and inserted after another
    ("[^k]", "e+ ([kt]) > $1 e ;",
     "et ek eet tek kek ete",
     "te ek te tek kek tee"),
    # Texts replaced between two captures, which hold a character outside the filter
    ("[^\u135d]", "([rs]) ([jw]? a) \u135d > $1 \u02d0 $2 \u02d0 ;",
     "ra\u135d sja\u135d ra sa\u135dra",
     "ra\u135d sja\u135d ra sa\u135dra"),
    # ... and none
    ("[^k]", "([rs]) ([jw]? a) \u135d > $1 \u02d0 $2 \u02d0 ;",
     "ra\u135d sja\u135d rka\u135d skja\u135d ra",
     "r\u02d0a\u02d0 s\u02d0ja\u02d0 rka\u135d skja\u135d ra"),
    # A repetition that ends with the run
    ("[^b]", "([xy] [ab]*) > $1 1 ;",
     "xab xaab xb yaba xaay",
     "xa1b xaa1b x1b ya1ba xaa1y1"),
    # Matches that may end within others, selected by their walks
    ("[^k]", "([xk] y*) [xyk] > $1 ;",
     "xy xyy xyk kxy xkyy xxy yxyyky",
     "xy xyy xyk kxy xkyy xy yxyyky"),
    # Captures referred to out of order
    ("[^k]", "'#' ([a-k]+) ([0-9]+) ';' > $2 $1 ';' ;",
     "#ab12; #ak12; #kb1; #a1;k #b2k;",
     "12ab; #ak12; #kb1; 1a;k #b2k;"),
    # A context that is a complement, which sees the characters outside the filter
    ("[^k]", "([ab]) } [^kyc] > Q $1 ;",
     "ak ax bky aab ac b",
     "ak Qax bky QaQaQb ac Qb"),
    # ... before the match
    ("[^k]", "[^kyc] { ([ab]) > Q $1 ;",
     "ka xa kba aab cab b",
     "ka xQa kbQa QaQaQb caQb Qb"),
    # A context with repetitions, across characters outside the filter
    ("[^y]", "([dye]+ [dac]) } [^ye]+ y+ > Q $1 ;",
     "ddecty dcty dcy dycty decaty",
     "Qddecty Qdcty dcy dycty Qdecaty"),
]

# The cases of the issue: (filter, CLDR transform, input, ICU's output)
CLDR_CASES = [
    ("[\\u0020.acdefjmo\\u00ed\\u00f0\\u0238\\u0239\\u0254\\u0255\\u0259\\u0268\\u0278\\u027d\\u027e\\u0282\\u0288\\u028a"
     "\\u0290-\\u0292\\u02a3\\u02a6\\u02a8\\u02b7\\u02cc\\u030a\\u031d\\u0325\\u032a\\u0330\\u033c\\u0346\\u03b2\\u1d50]",
     "am-t-am-fonipa", "f\u02d0o", "\u134d\u02d0\u12a6"),
    ("[^\\u135d]", "am-fonipa-t-am", "\u122d\u135d ", "r\u0268\u135d "),
    ("[\\u1031]", "Zawgyi-my", "\u1031\u1010", "\u1031\u1010"),
]

# (Without the fix of #49, each case that fails with some setting of these three
# options fails with one of the last two.)
ENGINE = ["--capture-strings=0", "--apply-shape-groups=0"]
OPTIONS = [[], ENGINE + ["--utf8-mode=0"], ENGINE + ["--utf8-mode=1"]]


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        transforms = os.path.join(tmp, "transforms")
        os.mkdir(transforms)
        cases = []
        for i, (filter, rules, text, want) in enumerate(CASES):
            with open(os.path.join(transforms, "Case%d-Test.xml" % i), "w", encoding="utf-8") as f:
                f.write(TRANSFORM % (i, rules))
            cases.append((filter, "Case%d-Test" % i, ["--transforms-dir=" + transforms], text, want, rules))
        if EXTENDED:
            for filter, name, text, want in CLDR_CASES:
                cases.append((filter, name, [], text, want, name))
        for filter, name, args, text, want, label in cases:
            rules = os.path.join(tmp, "rules.txt")
            with open(rules, "w", encoding="utf-8") as f:
                f.write(":: %s ;\n:: %s ;\n" % (filter, name))
            path = os.path.join(tmp, "input.txt")
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            for options in OPTIONS:
                run = subprocess.run([xlit] + args + options + ["--rules-file=" + rules, path], capture_output=True)
                got = run.stdout.decode("utf-8", "replace")
                if run.returncode != 0 or got != want:
                    failures += 1
                    print("FAIL %s within %s (%s) on %r: exit %d\n  want %r\n  got  %r\n%s"
                          % (label, filter, " ".join(options), text, run.returncode, want, got,
                             run.stderr.decode("utf-8", "replace")[:300]))
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
