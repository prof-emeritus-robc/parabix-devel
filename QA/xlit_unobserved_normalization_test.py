#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: normalization steps omitted because their consumers cannot tell
#  their output from their input (--unobserved-normalization, with the
#  normalization peephole; see ldml::TransformStep::normalizationUnobserved
#  and ldml::AnalyzeNormalizationSteps).  For each rule set: whether its NFD
#  is omitted, and the results, which are ICU's (createFromRules, each line
#  a text).  The NFD is kept where a rule sees what it changes: a set at
#  several positions holding a character and all of its NFD (a . matches é
#  as one position, e U+0301 as two), or marks whose order it changes (the
#  rule matches U+05B0 before U+05B4 only after NFD reorders them).
#
#  xlit_unobserved_normalization_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

INPUT = ["\u0574\u05B4\u05B0", "\u0574\u05B0\u05B4", "\u0574\u00E9", "e\u0301\u0574",
         "a\u0301\u0323", "a\u00E9", "a\u0323\u0301b"]

# (rules, NFD omitted, expected results)
CASES = [
    (":: NFD ;\n\\u0574 \u2192 m ;\n:: NFC ;\n", True,
     ["m\u05B0\u05B4", "m\u05B0\u05B4", "m\u00E9", "\u00E9m", "\u1EA1\u0301", "a\u00E9", "\u1EA1\u0301b"]),
    (":: NFD ;\n\\u0574 \\u05B0 \u2192 x ;\n:: NFC ;\n", False,
     ["x\u05B4", "x\u05B4", "\u0574\u00E9", "\u00E9\u0574", "\u1EA1\u0301", "a\u00E9", "\u1EA1\u0301b"]),
    (":: NFD ;\na . \u2192 x ;\n:: NFC ;\n", False,
     ["\u0574\u05B0\u05B4", "\u0574\u05B0\u05B4", "\u0574\u00E9", "\u00E9\u0574", "x\u0301", "x\u0301", "x\u0301b"]),
]

# Armenian-Latin (Latin-Armenian, backward): its NFD is omitted.
ARMENIAN = [("\u0565\u0301\u0582 \u0578\u0582\u0301 \u0578\u0301\u0582", "\u00E9w \u00FA \u00F3w"),
            ("\u0561\u0301\u0323 \u0562\u0323\u0301", "\u1EA1\u0301 \u1E05\u0301"),
            ("\u0587\u0301 \uFB13 \u0574\u0302\u0576", "ev\u0301 \uFB13 m\u0302n")]

OMITTED = "Any-NFD omitted"


def run(xlit, args, lines, tmp):
    input = os.path.join(tmp, "input.txt")
    with open(input, "w", encoding="utf-8") as f:
        f.write("".join(line + "\n" for line in lines))
    r = subprocess.run([xlit, "--use-ICU=0", "--lines", "--show-normalization-peephole"] + args + [input],
                       capture_output=True)
    return r.returncode, r.stdout.decode("utf-8", "replace").split("\n"), r.stderr.decode("utf-8", "replace")


def check(label, status, got, err, omitted, want):
    if status != 0:
        print("FAIL %s: exit status %d\n%s" % (label, status, err))
        return 1
    failures = 0
    if (OMITTED in err) != omitted:
        failures += 1
        print("FAIL %s: NFD %s" % (label, "kept" if omitted else "omitted"))
    for i, w in enumerate(want):
        if i >= len(got) or got[i] != w:
            failures += 1
            print("FAIL %s, line %d:\n  want %a\n  got  %a" % (label, i + 1, w, got[i] if i < len(got) else None))
    return failures


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for rules, omitted, want in CASES:
            path = os.path.join(tmp, "rules.txt")
            with open(path, "w", encoding="utf-8") as f:
                f.write(rules)
            status, got, err = run(xlit, ["--rules-file=" + path], INPUT, tmp)
            failures += check(ascii(rules), status, got, err, omitted, want)
        status, got, err = run(xlit, ["Armenian-Latin"], [i for i, _ in ARMENIAN], tmp)
        failures += check("Armenian-Latin", status, got, err, True, [w for _, w in ARMENIAN])
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
