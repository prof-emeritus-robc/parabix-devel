#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Regular expressions in grapheme mode, (?g), matched over grapheme clusters
#  (--grapheme-indexing=cluster), by icgrep:  python3 grapheme_modes_test.py <bin directory>
#
#  The lines are put together from known clusters.  So what is expected is found by Python's re,
#  with no rules for the clusters: each cluster is one character of its input (a code of the
#  Private Use Area for one of several characters), and each case has its pattern for these codes.
#  -ShowPlan tells whether the clusters were indexed, or why not.

import os
import random
import re
import subprocess
import sys
import tempfile
import testcase

#  Clusters.  None begins with a character that extends the one before, and the regional
#  indicators are in pairs.  The ill-formed byte is a character U+FFFD.
CLUSTERS = ["a", "b", "x", "x", "z", " ", "é", "日", "e\u0301", "E\u0301", "a\u0323\u0301", "a\u0323", " \u0301",
            "\U0001F1E8\U0001F1E6", "\U0001F468\u200D\U0001F469\u200D\U0001F467", "\U0001F468\u200D\U0001F469",
            "\U0001F44D\U0001F3FD", "\uAC00\u11A8", "\uDCFF", "\uDCFF\u0301"]
CODES = {c: c if len(c) == 1 else chr(0xE000 + i) for i, c in enumerate(CLUSTERS)}
CODES["\uDCFF"] = "\uFFFD"
CODES["\r"] = "\r"
#  (?g)\bx, where \b is a boundary of the characters: after a cluster that ends with no word
#  character (a mark is one), or at the start of a line.
AT_X = "(?:(?<![^ \r\uFFFD%s])(?=x))" % "".join(c for c in CODES.values() if c in [
    CODES["\U0001F1E8\U0001F1E6"], CODES["\U0001F44D\U0001F3FD"], CODES["\U0001F468\u200D\U0001F469"],
    CODES["\U0001F468\u200D\U0001F469\u200D\U0001F467"]])


def code(text):
    """A Python pattern, with each cluster of several characters replaced by its code."""
    for c in sorted((c for c in CODES if len(c) > 1), key=len, reverse=True):
        text = text.replace(c, CODES[c])
    return text


#  The RE of icgrep, that of Python, the options, the terminators of the lines, and the plan
#  (None: the clusters are indexed).  The options cover the forms of the results (line ends
#  at bytes, counts, files, inverted, context), and the ways to reverse the text.
CASES = [
    ("(?g).x", ".x", ["-n"], "\n", None),
    ("(?g)^.{1,20}$", "^.{1,20}$", ["-n"], "\n", None),
    ("(?g)[^x]{12}", "[^x]{12}", ["-c"], "\n", None),
    ("(?g)^.{12}x", "^.{12}x", ["-n", "-v", "-BlockSize=128"], "\n", None),
    #  Strings of several sets, with prefixes of others, and one that isn't a whole cluster.
    ("(?g)[a\\q{e\\u{301}|a\\u{323}\\u{301}}][^\\q{a\\u{323}|a\\u{323}\\u{301}|\\u{1F468}\\u{200D}\\u{1F469}}]",
     "[ae\u0301a\u0323\u0301][^a\u0323a\u0323\u0301\U0001F468\u200D\U0001F469]", ["-n", "-BlockSize=128"], "\n", None),
    ("(?g)\\u{1F468}\\u{200D}\\u{1F469}", "\U0001F468\u200D\U0001F469", ["-n"], "\0", None),
    ("(?g)(?i:e\\u{301}).?$", "[e\u0301E\u0301].?$", ["-n", "-C1"], "\n", None),
    ("(?g)[\\p{Ll}--[a-c]]+[\\u{FFFD}\\p{Lo}]", "[xzé]+[\uFFFD日]", ["-n", "-unicode-lines"], "\u2028", None),
    ("(?g)^$", "^$", ["-c"], "\n", None),
    ("(?g)\\X{3}(?<=x..)z", ".{3}(?<=x..)z", ["-n", "-segment-size=512", "-thread-num=2"], "\n", None),
    #  Boundaries of the characters, at those of the clusters.
    ("(?g)\\bx", AT_X, ["-n"], "\n", None),
    #  Lookaheads matched by reversal: with a boundary, a lookbehind and the end of the line.
    ("(?g).{3}(?=.{2,4}z)", ".{3}(?=.{2,4}z)", ["-n", "-reversal=region"], "\n", None),
    ("(?g)b(?=\\bx.{1,3}é)", "b(?=%s.{2,4}é)" % AT_X, ["-c", "-reversal=whole"], "\n", None),
    ("(?g) (?=\\bx.{1,3}é)", " (?=%s.{2,4}é)" % AT_X, ["-n", "-reversal=region"], "\n", None),
    ("(?g) (?=\\bx.{1,3}é)", " (?=%s.{2,4}é)" % AT_X, ["-c", "-reversal=whole"], "\n", None),
    ("(?g)z(?!.{2,5}(?<=x.)b$)", "z(?!.{2,5}(?<=x.)b$)", ["-n", "-reversal=whole"], "\n", None),
    #  Those matched over characters, and why.
    ("(?g:.)x", ".x", ["-n"], "\n", "an item outside grapheme mode"),
    ("(?g)zz", "zz", ["-n", "-colors=always"], "\n", "the starts of matches are required"),
]


def lines(rng, count):
    for _ in range(count):
        line = [rng.choice(CLUSTERS) for _ in range(rng.choice([0, 1, 2, 5, 9, 14, 30]))]
        if rng.random() < 0.1:
            line.append("\r")
        yield line


def main():
    icgrep = os.path.join(sys.argv[1], "icgrep")
    failures = run = 0
    with tempfile.TemporaryDirectory() as tmp:
        for regex, python, options, end, reason in CASES:
            case = testcase.case_id("grapheme_modes", options, regex)
            if not testcase.selected(case):
                continue
            run += 1
            text = list(lines(random.Random(1), 400))
            if "-unicode-lines" in options:
                text = [[c for c in line if c != "\r"] for line in text]
            path = os.path.join(tmp, "text")
            text.append(["a", "x"])
            #  (The last line has no terminator.)
            with open(path, "wb") as f:
                f.write(end.join("".join(line) for line in text).encode("utf-8", "surrogateescape"))
            flags = ["--grapheme-indexing=cluster", "-ShowPlan"] + options + (["-z"] if end == "\0" else [])
            proc = testcase.run(case, [icgrep, *flags, regex, path], capture_output=True)
            out = proc.stdout.decode("utf-8", "replace")
            plan = proc.stderr.decode("utf-8", "replace")
            error = None
            codes = ["".join(CODES[c] for c in line) for line in text]
            expected = [i for i, line in enumerate(codes, 1)
                        if bool(re.search(code(python), line, re.S)) != ("-v" in options)]
            if "-c" in options:
                found, expected = [int(out or -1)], [len(expected)]
            else:
                found = [int(n) for n in re.findall(r"(?:^|[%s])(?:\x1b[^m]*m)*(\d+)(?:\x1b[^m]*m)*:" % end, out)]
            indexed = "grapheme cluster indexed\n" in plan.replace("not grapheme cluster indexed", "")
            if proc.returncode > 1:
                error = "exit %d: %s" % (proc.returncode, plan[-300:])
            elif found != expected:
                wrong = sorted(set(found) ^ set(expected))
                error = "%d found, not %d, the first that differ %s" % (len(found), len(expected), wrong[:5])
            elif indexed != (reason is None) or (reason and reason not in plan):
                error = "the plan is not as expected: " + plan[:200]
            if error:
                failures += 1
                print("FAIL %s %s: %s" % (" ".join(options), regex, error))
    print("grapheme_modes_test: %d cases, %d failures" % (run, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
