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
#  they are tested), and with --reversal=whole (the whole text, in passes before
#  the search, with no limit of length), which must agree; --reversal=auto, the
#  default, is region reversal, and whole-text reversal where a region is too long.  The
#  lines counted (-c) or selected (-n, -v, -m, -C), and the files listed (-l, -L),
#  are also compared, each line in a file of its own: without colors, they are
#  found without reversing the lookaheads back.
#
#  A failure is also written in full (the commands, and all of their output) to a
#  file of its own, <build>/test-failures/reversed_lookahead_test-<time>-<pid>.log,
#  which no later run overwrites, as `ctest --rerun-failed` does LastTest.log.
#
#  reversed_lookahead_test.py <icgrep binary>

import os
import random
import re
import subprocess
import sys
import tempfile
import time
import traceback
from concurrent.futures import ThreadPoolExecutor

import testcase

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
    # back references: exchanged with their captures in the reversed RE, or, in
    # an optional or a repeated part, restated by lookbehinds
    r"x(?=(?:a*b)*([a-c])\1)",
    r"x(?!(?:a*b)*([a-c])\1)",
    r"x(?=(?:a*b)*([a-c])\1*c)",
    r"x(?=(?:a*b)*([a-c])([a-c])(?:\1|d)\2)",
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
    # several, whose windows overlap or adjoin, with different barriers, and
    # a lookbehind that ends at the last position of another's window
    "x?(?=(?:a*b)*c)[ab]?(?=(?:b*a)*x)[ab]*",
    "(?:a(?=(?:a*b)*c)|b(?!(?:b*a)*x$)|c(?=(?<=[bc]c)(?:c*a)*d))",
    "(?:x(?=(?:a*b)*c)|(?=(?<=c)(?:x*a)*b)[xa])",
    # the start of the line within the body, in an alternation, in lookarounds
    # and first: the end of the reversed region
    (r"(?=(?:[a-z]*b ?)*(?<=^|\s)(?:foo|c)).", r"(?=(?:[a-z]*b ?)*(?<!\S)(?:foo|c))."),
    (r"^(?!(?:[a-z]*b ?)*(?<=^|\s)(?:foo|c))", r"^(?!(?:[a-z]*b ?)*(?<!\S)(?:foo|c))"),
    r"(?=(?:a*b)*(?:^|\s|b)c).",
    "(?=(?:a*b)*(?<!^)c).",
    "(?=(?:a*b)*(?=(?:b*a)*(?:x|^c))c).",
    "(?=^(?:a*b)*(?:^|b)c).",
    # lookbehinds of several characters that begin there, and bodies that may
    "(?=(?:a*b)*(?<!^ab)c).",
    "x(?=(?:a*b)*(?<!^xb)c)",
    "x(?=(?:a*b)*(?<=^xb)c)",
    "(?=(?<!^x)(?:a*b)*c)[a-x]",
    "(?!(?:^|x)(?:a*b)*c)[abcx]",
    "(?=(?:^a|b)(?:a*b)*c)[a-x]",
    # a bounded repetition of the lookahead's prefix
    "(?:ab){2}(?=(?:a*b)*c)",
]

# More patterns for the selection of lines (written, or by -c or -l), where the
# lookaheads are not reversed back into the text (see planRegionMatches): what
# follows a lookahead, matched forward, or backward if it has others, and
# alternatives with the same lookahead, with different ones and with none.
LINE_PATTERNS = [
    "x(?=(?:a*b)*c)[ab]*b",
    "x(?=(?:a*b)*c)[ab]*$",
    "x(?=(?:a*b)*c)(?<=ax)[ab]",
    "x(?!(?:a*b)*c)[ad]",
    "(x(?=(?:a*b)*c)[ab]*)",
    r"x\b(?!(?:a*b)*c)",
    "^(?!(?:a*b)*c)",
    "[a-c](?=(?:[abc ]*b)*c)[abc ]*a(?=(?:[abc ]*c)*b)",
    "[a-c](?=(?:[abc ]*b)*c)[abc ]*a(?!(?:[abc ]*c)*b)",
    "x(?=(?:a*b)*c)|a(?=(?:a*b)*c)|bar",
    "x(?!(?:a*b)*c)|b(?=(?:b*a)*x)|dd",
    "x(?=(?:a*b)*c)a|x(?=(?:a*b)*c)b",
    "x(?=(?:a*b)*c)|x(?!(?:a*b)*c)a",
    # nested repetitions, within the lookahead and after it
    "x(?=(?:(?:a*b)+c)+[ab])",
    "x(?=(?:a*b)*c)(?:(?:a+b?)+c)+",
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
# The ways to reverse the text: region and whole-text reversal, with each filter.
WHOLE = tuple("whole-" + f for f in FILTERS)
METHODS = FILTERS + WHOLE


def options(method):
    if method == "auto":
        return []       # (the default)
    if method.startswith("whole-"):
        return ["--reversal=whole", "--reversal-filter=" + method[len("whole-"):]]
    return ["--reversal=region", "--reversal-filter=" + method]


# Texts whose starts and ends, unterminated lines, blocks and lengths matter to
# whole-text reversal, and patterns that refer to these edges: (pattern,
# equivalent in Python).
EDGE_PATTERNS = [
    "x(?=(?:a*b)*c)", "x(?!(?:a*b)*c)", "x(?=(?:a*b)*c$)", "x(?!(?:a*b)*c$)", "x(?=(?:a*b)*[^ab])", "x(?!(?:a*b)*[^ab])",
    "x(?=(?:a*b)*(?:c|$))", "^(?=(?:a*b)*c$)", "(?!(?:a*b)*c)[abcx]", "(?=(?<!b)(?:a*b)*c)[abc]",
    "(?!(?<!b)(?:a*b)*c)[abcx]", (r"(?=\b{g}(?:a*b)*c)[abc]", "(?=(?:a*b)*c)[abc]"),
    (r"x(?=(?:a*b)*c\b{g})", "x(?=(?:a*b)*c)"),
]
EDGE_TEXTS = ["x", "xc", "abc", "abc\n", "\n\n", "xab", "x\nc", "\nxc", "éxabc"] + [
    ("x" + "ab" * 200)[:n - 1] + "c" for n in (64, 127, 128, 129, 256, 257)] + ["xc\nx" + "ab" * 5000 + "c\nxab"]


class FailureLog:
    """Prints the failures, and saves them with the whole output of their runs."""
    def __init__(self, icgrep):
        # The build directory of <build>/bin/icgrep; the temporary directory for
        # an installed icgrep.
        build = os.path.dirname(os.path.dirname(os.path.abspath(icgrep)))
        if not os.path.exists(os.path.join(build, "CMakeCache.txt")):
            build = tempfile.gettempdir()
        self.path = os.path.join(build, "test-failures", "reversed_lookahead_test-%s-%d.log"
                                 % (time.strftime("%Y%m%d-%H%M%S"), os.getpid()))
        self.count = 0

    def save(self, text):
        os.makedirs(os.path.dirname(self.path), exist_ok=True)
        with open(self.path, "a", encoding="utf-8") as f:
            f.write(text)

    def fail(self, message, runs, want=None):
        self.count += 1
        print(message)
        record = ["%s\n%s\nTEST_FLAGS=%s\n" % ("=" * 78, message, os.environ.get("TEST_FLAGS", ""))]
        for run in runs:
            record.append("--- %r\nexit %d\nstdout: %r\nstderr: %r\n" % (run.args, run.returncode, run.stdout, run.stderr))
        if want is not None:
            record.append("--- expected stdout: %r\n" % want)
        self.save("".join(record))


def main():
    log = FailureLog(sys.argv[1])
    try:
        run_tests(sys.argv[1], log)
    except Exception:
        log.save(traceback.format_exc())
        print("The error is saved in " + log.path)
        raise
    if log.count:
        print("The failures are saved in " + log.path)
        sys.exit(1)
    print("reversed_lookahead_test: all tests passed" + testcase.left_out())


# (The same cases run as reversed_lookahead_multiplexed_test, with other $TEST_FLAGS.)
DRIVER = "reversed_lookahead" + os.environ.get("TEST_FLAGS", "")


def case_id(case):
    p, _, name, flags, f, _ = case
    return testcase.case_id(DRIVER, options(f) + flags + [p], name)


def test_line_selection(icgrep, log, tmp, texts, cases):
    # The lines with a match, with no reversal back: each line on its own, in a
    # file, with and without its line break, and followed by another line.
    lines = [l for l in texts["random"].split("\n")[:100] if l] + ["x", "ax", "xc", "xabbc", "xaab", "abx", "xb", "éxc"]
    folder = os.path.join(tmp, "lines")
    os.mkdir(folder)
    files = []
    for i, l in enumerate(lines):
        for k, t in enumerate((l + "\n", l, l + "\n" + lines[i - 1])):
            files.append((os.path.join(folder, "%d-%d" % (i, k)), t.rstrip("\n").split("\n")))
            with open(files[-1][0], "w", encoding="utf-8", newline="") as f:
                f.write(t)
    runs = []       # (case id, label, arguments, expected lines of output or part of the error message)
    names = [f for f, _ in files]

    def written(rx, invert=False, limit=None, context=False):
        out = []
        for f, ls in files:
            found = [n for n, l in enumerate(ls) if (l or len(ls) > 1) and bool(rx.search(l)) != invert][:limit]
            for n, l in enumerate(ls):
                if n in found:
                    out.append("%s:%d:%s" % (f, n + 1, l))
                elif context and (n - 1 in found or n + 1 in found):
                    out.append("%s-%d-%s" % (f, n + 1, l))
        return out

    for i, p in enumerate(PATTERNS + EDGE_PATTERNS + LINE_PATTERNS):
        p, python = p if isinstance(p, tuple) else (p, p)
        rx = re.compile(python)
        counts = [(f, sum(1 for l in ls if rx.search(l)), len(ls)) for f, ls in files]
        # (Each with one of the filters, and some of the outputs, but all of them for the
        # patterns for this.)
        for k, (args, want) in enumerate(((["-c"], ["%s:%d" % (f, n) for f, n, _ in counts]),
                                          (["-c", "-v"], ["%s:%d" % (f, k - n) for f, n, k in counts]),
                                          (["-l"], [f for f, n, _ in counts if n > 0]),
                                          (["-L"], [f for f, n, _ in counts if n == 0]),
                                          (["-n"], written(rx)),
                                          (["-n", "-v"], written(rx, invert=True)),
                                          (["-n", "-m1"], written(rx, limit=1)),
                                          (["-n", "-C1"], written(rx, context=True)),
                                          # (With colors, the matches are needed: the lookaheads
                                          # are reversed back.)
                                          (["-n", "--colors=always"], written(rx)))):
            line_pattern = i >= len(PATTERNS + EDGE_PATTERNS)
            if not line_pattern and k not in (0, (1, 2, 3, 5, 6, 7)[i % 6], 8 if i % 2 == 0 else 0):
                continue
            for f in FILTERS if line_pattern and k == 0 else (FILTERS[(i + k) % 3],):
                flags = options(f) + args + [p]
                runs.append((testcase.case_id(DRIVER, flags, "line files"), p, flags + names, want))
    # The texts above, those with regions longer than the limit among them: the
    # windows are no longer than for the lines written.
    for p, python, name, flags, f, message in cases:
        if name == "random" or f in WHOLE:
            continue
        end = "\0" if "-z" in flags else "\n"
        rx = re.compile(python)
        ls = texts[name].split(end)
        if ls[-1] == "":
            ls.pop()
        count = sum(1 for l in ls if rx.search(l))
        flags = options(f) + flags + ["-c", p]
        runs.append((testcase.case_id(DRIVER, flags, name), p + " in " + name, flags + [os.path.join(tmp, name)],
                     message or [str(count)]))
    # (A pattern may be in two of the lists.)
    runs = [r for r in {r[0]: r for r in runs}.values() if testcase.selected(r[0])]
    def colors(args):
        return [] if "--colors=always" in args else ["--colors=never"]

    with ThreadPoolExecutor(max_workers=3) as pool:
        done = list(pool.map(lambda r: testcase.run(r[0], [icgrep] + colors(r[2]) + r[2], capture_output=True), runs))
    for (_, p, args, want), run in zip(runs, done):
        label = "%s (%s)" % (p, " ".join(a for a in args if a.startswith("-")))
        stderr = run.stderr.decode("utf-8", "replace")
        if isinstance(want, str):
            if run.returncode in (0, 1) or want not in stderr:
                log.fail("FAIL %s: expected an error with %r, got exit %d" % (label, want, run.returncode), [run])
            continue
        # (Without the colors, and the separators of the groups of context lines.)
        got = re.sub("\x1b\\[[0-9;]*[mK]", "", run.stdout.decode("utf-8", "replace")).split("\n")[:-1]
        got = [l for l in got if l != "--"]
        if run.returncode not in (0, 1) or sorted(got) != sorted(want):
            log.fail("FAIL %s: exit %d, not the lines expected: %s" % (label, run.returncode, stderr[:300]), [run], "\n".join(want))


def run_tests(icgrep, log):
    texts = {"random": random_text()}
    # (Without the final line break, and as records of -z.)
    texts["unterminated"] = texts["random"] + "xaabbc"
    texts["records"] = texts["random"].replace("\n", "\0")
    cases = []      # (pattern, equivalent, text, flags, filter, expected error)
    for p in PATTERNS:
        p, python = p if isinstance(p, tuple) else (p, p)
        for f in METHODS:
            cases.append((p, python, "random", [], f, None))
    for p in ("x(?=(?:a*b)*c)", "x(?=(?:a*b)*c$)", "x(?!(?:a*b)*c)", "x(?=(?<=ax)(?:a*b)*c)"):
        for f in METHODS:
            cases.append((p, p, "unterminated", [], f, None))
            cases.append((p, p, "records", ["-z"], f, None))
    for i, (p, t, filters) in enumerate(LONG):
        texts["long%d" % i] = t
        for f in filters + WHOLE:
            cases.append((p, p, "long%d" % i, [], f, None))
    # A lookahead matched by reversal within a lookbehind of another one (for
    # whole-text reversal, by stages of the backward pass): each line has one x.
    texts["nested"] = "x" + "ab" * 900 + "c\nxabd\nabc\nx" + "aab" * 700 + "d\nxabbcab\nabxb\nxc\n"
    for p, python in (("x(?=[abc]*(?<=x(?=(?:a*b)*c)(?:a*b)*)c)", "x(?=(?:a*b)*c)"),
                      ("x(?=[abc]*(?<=x(?!(?:a*b)*d)(?:a*b)*)c)", "x(?=(?:a*b)*c)"),
                      ("x(?![abc]*(?<=x(?=(?:a*b)*c)(?:a*b)*)c)", "x(?!(?:a*b)*c)")):
        for f in WHOLE:
            cases.append((p, python, "nested", [], f, None))
    for i, (p, t, message, filters) in enumerate(REJECTED):
        texts["rejected%d" % i] = t
        for f in filters:
            cases.append((p, p, "rejected%d" % i, [], f, message))
        for f in WHOLE:
            cases.append((p, p, "rejected%d" % i, [], f, None))
        cases.append((p, p, "rejected%d" % i, ["--whole-text-reversal-limit=100"], "whole-none", "--whole-text-reversal-limit"))
        # auto: whole-text reversal in the end, or an error for a text too large.
        cases.append((p, p, "rejected%d" % i, [], "auto", None))
        if "windows" in filters:
            cases.append((p, p, "rejected%d" % i, ["--whole-text-reversal-limit=100"], "auto", message))
    cases.append(("x(?=(?:a*b)*c)", "x(?=(?:a*b)*c)", "random", ["--whole-text-reversal-limit=100"], "auto", None))
    for i, t in enumerate(EDGE_TEXTS):
        texts["edge%d" % i] = t
        for k, p in enumerate(EDGE_PATTERNS):
            if (i + k) % 3 == 0 or i == len(EDGE_TEXTS) - 1:
                p, python = p if isinstance(p, tuple) else (p, p)
                cases.append((p, python, "edge%d" % i, [], WHOLE[(i + k) // 3 % 3], None))
    all_cases = cases
    cases = [c for c in cases if testcase.selected(case_id(c))]
    with tempfile.TemporaryDirectory() as tmp:
        for name, t in texts.items():
            with open(os.path.join(tmp, name), "w", encoding="utf-8", newline="") as f:
                f.write(t)

        def run_case(case):
            p, _, name, flags, f, _ = case
            argv = [icgrep, "--colors=never"] + options(f) + flags + [p, os.path.join(tmp, name)]
            return testcase.run(case_id(case), argv, capture_output=True)

        with ThreadPoolExecutor(max_workers=3) as pool:
            runs = list(pool.map(run_case, cases))
        for (p, python, name, flags, f, message), run in zip(cases, runs):
            label = "%s (%s, %s)" % (p, name, " ".join(options(f)))
            got = run.stdout.decode("utf-8", "replace")
            stderr = run.stderr.decode("utf-8", "replace")
            if message:
                if run.returncode in (0, 1) or message not in stderr:
                    log.fail("FAIL %s: expected an error with %r, got exit %d: %s"
                             % (label, message, run.returncode, stderr[:300]), [run])
                continue
            rx = re.compile(python)
            end = "\0" if "-z" in flags else "\n"
            lines = texts[name].split(end)
            if lines[-1] == "":
                lines.pop()
            want = "".join(l + end for l in lines if rx.search(l))
            if run.returncode not in (0, 1) or got != want:
                log.fail("FAIL %s: exit %d, %d lines, expected %d\n%s"
                         % (label, run.returncode, got.count(end), want.count(end), stderr[:300]), [run], want)
        test_line_selection(icgrep, log, tmp, texts, all_cases)
        # Files searched in several threads, found by a recursive search (whose
        # own pipelines are compiled before those of the RE), and read from a
        # pipe, for the output modes: as with region reversal.
        many = os.path.join(tmp, "many")
        os.mkdir(many)
        rng = random.Random(8)
        lines = texts["random"].split("\n")
        for i in range(24):
            with open(os.path.join(many, "f%d" % i), "w", encoding="utf-8", newline="") as f:
                f.write("\n".join(rng.sample(lines, rng.randrange(0, 200))))
        with open(os.path.join(many, "f0"), "rb") as f:
            piped = f.read()
        for args in (["-r", "-c"], ["-r", "-n"], ["-r", "-l"], ["-c"], ["-n"], ["-o"], ["-v"], ["-m", "3"], ["--colors=always"],
                     ["--replace=Y"]):
            recursive = args[0] == "-r"
            files_case = testcase.case_id(DRIVER, args, "many files, reversal")
            if not testcase.selected(files_case):
                continue
            runs = [testcase.run(files_case, [icgrep, "--reversal=" + m] + args + ["x(?=(?:a*b)*c)"] +
                                   ([many] if recursive else []), input=None if recursive else piped, capture_output=True)
                    for m in ("region", "whole", "auto")]
            if (runs[0].returncode != 0) or any((r.returncode, r.stdout) != (runs[0].returncode, runs[0].stdout) for r in runs):
                log.fail("FAIL %s: --reversal=whole or auto differs from region (exit %d, %d): %s"
                         % (" ".join(args), runs[1].returncode, runs[0].returncode, runs[1].stderr[:300]), runs)
        # With auto, a region too long in some of the files: region reversal is
        # tried first, and the results are those of whole-text reversal, in the
        # order of the files, whatever the number of files searched at a time.
        for i in (3, 11, 23):
            with open(os.path.join(many, "f%d" % i), "a", encoding="utf-8", newline="") as f:
                f.write("\nx" + "ab" * (600 + i) + "c\nxabd\nxaab" + "aab" * 700 + "d\n")
        with open(os.path.join(many, "f3"), "ab") as f:
            f.write(b"\0xabc\n")            # (a binary file, searched on its own)
        paths = [os.path.join(many, "f%d" % i) for i in range(24)]
        for p in ("x(?=(?:a*b)*c)", "x(?!(?:a*b)*c)"):
            for args in (["-r", "-c"], ["-r", "-n"], ["-r", "-l"], ["-r", "-L"], ["-n", "-A1"], ["-h", "-o"], ["-v", "-c"], ["-m", "3"],
                         ["--colors=always"], ["-q"], ["-r", "-n", "--max-task-threads=1"], ["-c", "--binary-files=without-match"],
                         ["-n", "-Unicode-lines"], ["-a", "-n"], ["-a", "-n", "--mmap"]):
                files = [many] if args[0] == "-r" else paths
                files_case = testcase.case_id(DRIVER, args + [p], "many files, auto")
                if not testcase.selected(files_case):
                    continue
                runs = [testcase.run(files_case, [icgrep] + m + args + [p] + files, capture_output=True)
                        for m in (["--reversal=whole"], [])]
                if (runs[0].returncode not in (0, 1)) or any((r.returncode, r.stdout, r.stderr) != (runs[0].returncode, runs[0].stdout, runs[0].stderr) for r in runs):
                    log.fail("FAIL %s %s: --reversal=auto differs from whole (exit %d, %d): %s"
                             % (" ".join(args), p, runs[1].returncode, runs[0].returncode,
                                (runs[1].stderr or runs[0].stderr)[:300]), runs)
        # grepcsv (built with icgrep): fields longer than the region limit, one
        # with line breaks, and records without a match in the column.
        grepcsv = os.path.join(os.path.dirname(icgrep), "grepcsv")
        if os.path.exists(grepcsv):
            rows = ["id,text,other"] + [
                "%d,%s,%s" % (i, f, g) for i, (f, g) in enumerate([
                    ("x" + "ab" * 900 + "c", "q"), ("xab", "xabc"), ("xé" + "ab" * 3, "xc"), ('"xab,c"', "q"), ('"q\nxabbc"', ""),
                    ('"x' + "ab" * 900 + '\nc"', "xc"), ("", ""), ("éxabc", "é"), ("x" + "aab" * 700 + "d", "xabc")])]
            want = [rows[i] for i in (0, 1, 5, 8)]
            path = os.path.join(tmp, "t.csv")
            for final in ("\n", ""):
                with open(path, "w", encoding="utf-8", newline="") as f:
                    f.write("\n".join(rows) + final)
                for flags in ([], ["--reversal=whole"], ["--u21"], ["--reversal-filter=none"], ["--reversal-filter=regions"]):
                    csv_case = testcase.case_id(DRIVER, flags, "grepcsv" + ("" if final else ", no final line break"))
                    if not testcase.selected(csv_case):
                        continue
                    # (Of all the tests, only this case found the error that 0d8286a13 fixed.)
                    pin = "source of a spread that ends within a stride" if flags == ["--u21"] and not final else None
                    run = testcase.run(csv_case, [grepcsv, "--keep-header", "--columns=2",
                                          "--regex=x(?=(?:a*b)*c)"] + flags + [path], pin=pin, capture_output=True)
                    got = run.stdout.decode("utf-8", "replace")
                    if run.returncode != 0 or got.rstrip("\n") != "\n".join(want):
                        log.fail("FAIL grepcsv %s: exit %d, %r %s"
                                 % (" ".join(flags), run.returncode, got[-200:], run.stderr[:300]), [run], "\n".join(want))


if __name__ == "__main__":
    main()
