#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Lookaheads without a forward strategy, matched by reversal of the regions
#  of the text (see ReversedLookaheadNamer and RE_PipelineBuilder::
#  reversedStarts): the lines that icgrep selects, compared with Python's re
#  on random lines.  Lookaheads that reversal does not support, and regions
#  longer than --reverse-region-limit, must be reported as errors.  Each case is
#  run with each --reversal-filter (the text reversed: all of it, the lines that
#  match with these lookaheads relaxed, or the windows from the positions where
#  they are tested), which must agree.
#
#  reversed_lookahead_test.py <icgrep binary>

import os
import random
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

# Each pattern is given to icgrep and to Python, or as (icgrep, Python) where
# Python needs an equivalent.
PATTERNS = [
    "foo(?![a-z]*bar)",
    "x(?=(?:ab|c)+d)",
    "x(?=(?:a*b)*c)",
    "x(?!(?:a*b)*c)",
    "[a-z]+(?=(?:ab)+ )",
    "(?:ab|c)(?=[a-z]*(?:ba|cc)+d)x?",
    "é(?=(?:a|é)*b+c)",
    # a lookbehind of variable length within (matched forward, as it has no
    # forward strategy as a lookahead of the reversed RE), with an equivalent
    # for Python
    ("x(?=[a-c]*(?<=c(?:a*b)*)d)", "x(?=[a-c]*c(?:a*b)*d)"),
    # anchored (the end of the line, in the regions between barriers reversed)
    "x(?=(?:a*b)*c$)",
    "x(?![a-d]*(?:ab|c)+$)",
    # a negative lookbehind within (a negative lookahead of the reversed RE)
    "x(?=(?:a*b)*(?<!a)c)",
    # lookbehinds at the start of a body, which read before the window (one of
    # one character, one of two, and a word boundary)
    "x(?=(?<=ax)(?:a*b)*c)",
    "x(?!(?<!bx)(?:a*b)*c)",
    r"[a-c](?=\b(?: |a*b)*c)",
    # lookbehinds and a boundary after a part that may be empty: they then hold
    # or not by the character before the window
    "x(?=(?:a*b)*(?<=x)c)",
    "x(?=(?:a*b)*(?<=[ax]x)c)",
    "x(?=(?:a*b)*(?<!x)c)",
    "x(?!(?:a*b)*(?<!x)c)",
    (r"x(?=(?:a*b)*\b{g}c)", "x(?=(?:a*b)*c)"),
    # a lookbehind or a boundary first in the repeated part: at the start of a
    # window, it depends on the character before
    "x(?=(?:(?<=[xb])a*b)+c)",
    "x(?=(?:(?<!x)a*b)+c)",
    "x(?=(?:(?<![ab]x)a*b)+c)",
    "x(?!(?:(?<=[xb])a*b)+c)",
    (r"x(?=(?:\b{g}a*b)+c)", "x(?=(?:a*b)+c)"),
    # the lookahead tested before a repeated part, in a repetition, in an
    # alternation, and first in the RE
    "(?:[ab](?=(?:a*b)*c))+x?b",
    "(?:x|ab(?!(?:a*b)*c)|foo)a",
    "(?=(?:a*b)*c)[ab]+",
    # two of them, one tested after the other, and one within a lookahead, a
    # negative lookahead and a lookbehind
    "x(?=(?:a*b)*c)[ab]*b(?!(?:c*a)*d)",
    "a(?=b(?=(?:a*b)*c))",
    "a(?!b(?=(?:a*b)*c))",
    "(?<=x(?!(?:a*b)*c))[a-d]",
    # alternatives with different beginnings, and none
    "x(?=(?:a*b)*c|foo(?:a*b)*d|(?:b*a)*x)",
    "x(?!(?:a*b)*c|bar)",
    "x(?=.*(?:a*b)*c)",
    # anchored
    "^a(?=(?:a*b)*c$)",
    # a bounded repetition of the lookahead's prefix
    "(?:ab){2}(?=(?:a*b)*c)",
]

# Cases with regions longer than the limit, but windows within it (or, with
# --reversal-filter=regions, only in lines that cannot match): (pattern, text,
# the filters that must match as Python does).
_FILL = "yz " * 700
LONG = [
    ("x(?=(?:a*b)*c)", _FILL + "xaabbc" + _FILL + "\nxab\n" + _FILL + "xaab\n", ("none", "regions", "windows")),
    ("x(?=[^x]*(?:a*b)*c$)", _FILL + "xaabc\n" + _FILL + "xabd\nxabc\n", ("windows",)),
    ("q(?![a-z ]*(?:a*b)*cd)", _FILL + "qaabcd\n" + _FILL + "qabd" + "\nqabc\n" + _FILL + "\n", ("windows",)),
    # (the long line does not begin with x: it cannot match)
    ("^x(?=[a-z ]*(?:a*b)*cd)", _FILL + "abcd\nxabcd\nyabcd\nxabd\nxb\n", ("regions", "windows")),
    ("^x(?=[a-z ]*(?:a*b)*cd)", _FILL + "xabcd\nxabcd\nyabcd\n", ("windows",)),
    ("q(?=(?<=zq)[a-z ]*(?:a*b)*cd)", _FILL + "zqabcd\n" + _FILL + "yqabcd\nzqcd\n", ("windows",)),
]

# (pattern, text, part of the error message, the filters that must report it)
REJECTED = [
    ("x(?=(?:a*b)*c)", "x" + "ab" * 800 + "c\n", "reverse-region-limit", ("none", "regions", "windows")),
    ("^x(?=[a-z ]*(?:a*b)*cd)", _FILL + "abcd\nxabcd\n", "reverse-region-limit", ("none",)),
    ("x(?=[a-z ]*(?:a*b)*cd)", "x" + _FILL + "abcd\n", "reverse-region-limit", ("none", "regions", "windows")),
]


def random_text():
    rng = random.Random(7)
    words = ["a", "b", "c", "d", "x", "ab", "ba", "foo", "bar", "é", "cc", "abab"]
    lines = []
    for _ in range(300):
        n = rng.randint(0, 12)
        lines.append("".join(rng.choice(words) + (" " if rng.random() < 0.3 else "") for _ in range(n)))
    return "".join(l + "\n" for l in lines)


FILTERS = ("none", "regions", "windows")


def main():
    icgrep = sys.argv[1]
    texts = {"random": random_text()}
    # (Without the final line break, and as records of -z.)
    texts["unterminated"] = texts["random"] + "xaabbc"
    texts["records"] = texts["random"].replace("\n", "\0")
    cases = []      # (pattern, equivalent, text, flags, filter, expected error)
    for p in PATTERNS:
        p, python = p if isinstance(p, tuple) else (p, p)
        for f in FILTERS:
            cases.append((p, python, "random", [], f, None))
    for p in ("x(?=(?:a*b)*c)", "x(?=(?:a*b)*c$)", "x(?!(?:a*b)*c)", "x(?=(?<=ax)(?:a*b)*c)"):
        for f in FILTERS:
            cases.append((p, p, "unterminated", [], f, None))
            cases.append((p, p, "records", ["-z"], f, None))
    for i, (p, t, filters) in enumerate(LONG):
        texts["long%d" % i] = t
        for f in filters:
            cases.append((p, p, "long%d" % i, [], f, None))
    for i, (p, t, message, filters) in enumerate(REJECTED):
        texts["rejected%d" % i] = t
        for f in filters:
            cases.append((p, p, "rejected%d" % i, [], f, message))
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name, t in texts.items():
            with open(os.path.join(tmp, name), "w", encoding="utf-8", newline="") as f:
                f.write(t)

        def run_case(case):
            p, _, name, flags, f, _ = case
            argv = [icgrep, "--colors=never", "--reversal-filter=" + f] + flags + [p, os.path.join(tmp, name)]
            return subprocess.run(argv, capture_output=True)

        with ThreadPoolExecutor(max_workers=3) as pool:
            runs = list(pool.map(run_case, cases))
        for (p, python, name, flags, f, message), run in zip(cases, runs):
            label = "%s (%s, --reversal-filter=%s)" % (p, name, f)
            got = run.stdout.decode("utf-8", "replace")
            stderr = run.stderr.decode("utf-8", "replace")
            if message:
                if run.returncode in (0, 1) or message not in stderr:
                    failures += 1
                    print("FAIL %s: expected an error with %r, got exit %d: %s"
                          % (label, message, run.returncode, stderr[:300]))
                continue
            rx = re.compile(python)
            end = "\0" if flags else "\n"
            lines = texts[name].split(end)
            if lines[-1] == "":
                lines.pop()
            want = "".join(l + end for l in lines if rx.search(l))
            if run.returncode not in (0, 1) or got != want:
                failures += 1
                print("FAIL %s: exit %d, %d lines, expected %d\n%s"
                      % (label, run.returncode, got.count(end), want.count(end), stderr[:300]))
    if failures:
        print("%d of %d cases failed" % (failures, len(cases)))
        sys.exit(1)
    print("reversed_lookahead_test: all tests passed")


if __name__ == "__main__":
    main()
