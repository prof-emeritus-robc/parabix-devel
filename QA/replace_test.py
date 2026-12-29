#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  icgrep --replace (the search and replace of the regular expression engine),
#  compared with Python's re: each line with a match, with re.sub applied (the
#  Python replacement is a template, with \1 for a capture).  The
#  search patterns accepted are those whose replaced matches do not depend on
#  the matching conventions, for which Python's agree.  Patterns that are not
#  supported must be reported as errors.  Each case runs in the mode the
#  engine chooses (on UTF-8 code units, where the captures are found by a
#  forward walk) and with full Unicode indexing (-UnicodeIndexing
#  -UnicodeBasisMode), where the references of some cases must be assembled
#  by sorting each match (-ShowPlan): copies of captured text, other orders,
#  captures within others, and $0 (the whole match).  (On UTF-8 code units,
#  the captures moved back by rotation are also sorted.)
#
#  replace_test.py <icgrep binary>

import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

import testcase

TEXT = (
    "the cat sat on the mat\n"
    "no match here\n"
    "catcat concat 123 de45f\n"
    "café crème brûlée naïve\n"
    "foo@bar.com and x@y\n"
    "ababa abcd cdab\n"
    "\n"
    "a@ b@c @@x @ab@\n"
    "@. a@. @b. #ab12; #9; #x7;\n"
    "ab12; x9z77; abc1;; 7a7; q1a22;b3; é5é12; a1-bc; zz9q12-ab; x7a3; a7;b8;cd9;é1;2;\n"
    "last line without a line break cat"
)

# (icgrep pattern, icgrep replacement, Python pattern, Python replacement template)
CASES = [
    ("cat", "DOG", "cat", "DOG"),
    ("at", "", "at", ""),
    ("é", "E", "é", "E"),
    ("cat", "ü✓", "cat", "ü✓"),
    ("cr[eè]me", "cream", "cr[eè]me", "cream"),
    ("[a-z]+@", "<at>", "[a-z]+@", "<at>"),
    ("\\d+(?!\\d)", "$$#", "[0-9]+(?![0-9])", "$#"),
    ("[a-z]+(?![a-z])", "W", "[a-z]+(?![a-z])", "W"),
    ("ab|cd", "\\x{2192}", "ab|cd", "→"),
    ("e+$", "E", "e+$", "E"),
    ("@[a-z]*(?![a-z])", "AT", "@[a-z]*(?![a-z])", "AT"),      # adjacent matches, one of one character
    # References to captures (kept in place, in their order).
    ("([a-z]+)@", "<$1>", "([a-z]+)@", "<\\1>"),
    ("([a-z]+)@([a-z]+)\\.", "[$1|$2]", "([a-z]+)@([a-z]+)\\.", "[\\1|\\2]"),
    ("([a-zé]+)@([a-zè]+)\\.", "$1/$2", "([a-zé]+)@([a-zè]+)\\.", "\\1/\\2"),
    ("(c)a(t)", "$1-$2", "(c)a(t)", "\\1-\\2"),
    ("([a-z]*)@", "{$1}", "([a-z]*)@", "{\\1}"),
    ("@([a-z]*)(?![a-z])", "<$1>", "@([a-z]*)(?![a-z])", "<\\1>"),
    ("([a-z]*)@([a-z]*)\\.", "x$1y$2z", "([a-z]*)@([a-z]*)\\.", "x\\1y\\2z"),
    ("#([a-z0-9]*)([0-9]);", "$1.${2}", "#([a-z0-9]*)([0-9]);", "\\1.\\2"),
    ("c(a)(t)", "$1$1", "c(a)(t)", "\\1\\1"),
    ("([a-z])(?![x])", "${1}q", "([a-z])(?![x])", "\\1q"),       # adjacent matches, each a capture
    # Boundaries found by a walk back from the end of the match.
    ("([a-z0-9]*[a-z])\\d+;", "<$1>", "([a-z0-9]*[a-z])[0-9]+;", "<\\1>"),
    ("([a-z0-9]*[a-z])[0-9]+;", "{$1}", "([a-z0-9]*[a-z])[0-9]+;", "{\\1}"),      # on UTF-8 code units
    ("x[a-z0-9]*([a-z]\\d+);", "[$1]", "x[a-z0-9]*([a-z][0-9]+);", "[\\1]"),
    ("([a-z0-9]*[a-z])(\\d+)-([a-z]+);", "$1.$2.$3", "([a-z0-9]*[a-z])([0-9]+)-([a-z]+);", "\\1.\\2.\\3"),
    ("([a-z0-9é]*é)\\d+;", "<$1>", "([a-z0-9é]*é)[0-9]+;", "<\\1>"),
    # Branch reset groups: the alternatives number their captures alike.  (Python's
    # re has no branch reset: its replacement takes the groups of the alternative
    # matched, see reset.)
    ("(?|(a)(b)|(c)(d))", "[$1|$2]", "(?:(a)(b)|(c)(d))", lambda m: "[%s|%s]" % reset(m, 2)),
    ("(?|([a-z]+)@|#([a-z0-9]+);)", "<$1>", "(?:([a-z]+)@|#([a-z0-9]+);)", lambda m: "<%s>" % reset(m, 1)),
    ("(?|(é)([0-9]+)|([a-z]{2})([0-9]+));", "<$1|$2>",
     "(?:(é)([0-9]+)|([a-z]{2})([0-9]+));", lambda m: "<%s|%s>" % reset(m, 2)),
    # Captures of fixed lengths moved back (rotated over the captures before them).
    ("([a-z]+)@([a-z])$", "$2$1", "([a-z]+)@([a-z])$", "\\2\\1"),                    # carried multiplexed
    ("([a-z]+)([0-9]);", "$2$1", "([a-z]+)([0-9]);", "\\2\\1"),                      # to the start of the match
    ("([a-z]+)([0-9]);", "<$2|$1>", "([a-z]+)([0-9]);", "<\\2|\\1>"),                 # adjacent matches, with pieces
    ("([a-z]*)([0-9])", "<$2|$1>", "([a-z]*)([0-9])", "<\\2|\\1>"),                   # the capture passed may be empty
    ("(f)([a-z]+)@([a-z]{3})\\.", "$1$3$2.", "(f)([a-z]+)@([a-z]{3})\\.", "\\1\\3\\2."),  # three characters
    ("#([a-z0-9]*)([0-9]{2});", "$2/$1", "#([a-z0-9]*)([0-9]{2});", "\\2/\\1"),      # two characters
    ("#([a-z0-9]*)([^ #a-z0-9])", "$2$1", "#([a-z0-9]*)([^ #a-z0-9])", "\\2\\1"),    # the basis carried
    ("#([a-z0-9]*)([0-9]);", "$2-$1", "#([a-z0-9]*)([0-9]);", "\\2-\\1"),
    ("([0-9])([a-z]+)([0-9]);", "$1$3$2;", "([0-9])([a-z]+)([0-9]);", "\\1\\3\\2;"),
    ("(?|(a)([0-9]+)|(é)([0-9]))([;-])", "$1$3$2", "(?:(a)([0-9]+)|(é)([0-9]))([;-])",
     lambda m: "%s%s%s" % (reset(m, 2)[0], m.group(5), reset(m, 2)[1])),
    # Assembled by sorting each match (see SORTED): copies, other orders,
    # captures within others, the whole match.
    ('([a-z]+)@([a-z]+)\\.', '$2$1', '([a-z]+)@([a-z]+)\\.', '\\2\\1'),
    ('([a-z]+)@', '$1$1', '([a-z]+)@', '\\1\\1'),
    ('([a-z])([0-9])', '<$1$1|$2>', '([a-z])([0-9])', '<\\1\\1|\\2>'),
    ('([a-z])([0-9])', '[$2|$1|$2]', '([a-z])([0-9])', '[\\2|\\1|\\2]'),
    ('(([a-z])[0-9])', '$2-$1', '(([a-z])[0-9])', '\\2-\\1'),    # a capture within another
    ('(([a-z])[a-z]*)@', '$1$2', '(([a-z])[a-z]*)@', '\\1\\2'),
    ('(([a-z]+)([0-9]+));', '$3$2:$1', '(([a-z]+)([0-9]+));', '\\3\\2:\\1'),
    ('[0-9]', '<$0>', '[0-9]', '<\\g<0>>'),
    ('[a-zé]+@', '$0$0', '[a-zé]+@', '\\g<0>\\g<0>'),
    ('#([a-z0-9]*);', '${0}=$1', '#([a-z0-9]*);', '\\g<0>=\\1'),
    ('(?<=a)[0-9]', '<$0$0>', '(?<=a)[0-9]', '<\\g<0>\\g<0>>'),
    ('(?<![a-z])([a-z]+)([st])$', '$2-$1$2', '(?<![a-z])([a-z]+)([st])$', '\\2-\\1\\2'),     # at the end of the text
    ('@([a-z]+)(?![a-z])', '$1@$1', '@([a-z]+)(?![a-z])', '\\1@\\1'),
    ('(é)([0-9]+);', '${2}x${1}y$2', '(é)([0-9]+);', '\\2x\\1y\\2'),
    ('([a-z0-9]*[a-z])(\\d+)-([a-z]+);', '$3.$1.$2.$0', '([a-z0-9]*[a-z])([0-9]+)-([a-z]+);', '\\3.\\1.\\2.\\g<0>'),    # by reversal
]
SORTED_CASES = 15

# The cases whose references are assembled by sorting each match.
SORTED = {(c[0], c[1]) for c in CASES[-SORTED_CASES:]}

# Captures of variable lengths moved back by a region move (the region from
# the start of the destination to the start of the capture moved, of at most
# 64 characters, moved after it), with full Unicode indexing in either run.
REGION_MOVES = [
    ("#([a-z]{1,3})([0-9]+);", "$2$1"),
    ("#([a-z]{1,3})([0-9]+);", "<$2|$1>"),
    ("#([a-z]{1,2})([0-9])([a-z0-9]+);", "$1$3$2"),
    ("#([a-z]{1,2})([0-9])([a-z0-9]+);", "[$1:$3:$2]"),
    ("#([a-z]{1,2})([0-9])([a-z0-9]+);", "$3$1$2"),
]
# Captures within lookarounds, which the replacement does not refer to: they are
# counted in the numbers of the others.
CASES += [("([a-z]+)@(?=([a-z]))", "<$1>", "([a-z]+)@(?=([a-z]))", "<\\1>"),
          ("(?<=(#))([a-z])([0-9])", "$2.$3", "(?<=(#))([a-z])([0-9])", "\\2.\\3")]
CASES += [(p, r, p, re.sub(r"\$(\d)", r"\\\1", r)) for (p, r) in REGION_MOVES]
REGION = set(REGION_MOVES)
# The cases assembled by sorting with --capture-replace=sort: all with
# references (but those of captures folded into literals).
SORT_FORCED = ({(c[0], c[1]) for c in CASES[[c[0] for c in CASES].index("([a-z]+)@"):]}
               - {("(c)a(t)", "$1-$2"), ("c(a)(t)", "$1$1")})
# The cases rearranged with --capture-replace=rearrange: references to
# distinct, nonempty captures not within one another (not those that may be
# empty, copies, the whole match, nesting).
REARRANGED = {
    ("([a-z]+)@(?=([a-z]))", "<$1>"), ("(?<=(#))([a-z])([0-9])", "$2.$3"),
    ("([a-z0-9]*[a-z])[0-9]+;", "{$1}"), ("([a-z]+)([0-9]);", "<$2|$1>"),
    ("([a-z]+)@", "<$1>"), ("([a-z]+)@([a-z]+)\\.", "[$1|$2]"), ("([a-zé]+)@([a-zè]+)\\.", "$1/$2"),
    ("([a-z])(?![x])", "${1}q"), ("([a-z0-9]*[a-z])\\d+;", "<$1>"), ("x[a-z0-9]*([a-z]\\d+);", "[$1]"),
    ("([a-z0-9]*[a-z])(\\d+)-([a-z]+);", "$1.$2.$3"), ("([a-z0-9é]*é)\\d+;", "<$1>"), ("(?|(a)(b)|(c)(d))", "[$1|$2]"),
    ("(?|([a-z]+)@|#([a-z0-9]+);)", "<$1>"), ("(?|(é)([0-9]+)|([a-z]{2})([0-9]+));", "<$1|$2>"),
    ("([a-z]+)@([a-z])$", "$2$1"), ("([a-z]+)([0-9]);", "$2$1"), ("(f)([a-z]+)@([a-z]{3})\\.", "$1$3$2."),
    ("([0-9])([a-z]+)([0-9]);", "$1$3$2;"), ("(?|(a)([0-9]+)|(é)([0-9]))([;-])", "$1$3$2"),
    ("([a-z]+)@([a-z]+)\\.", "$2$1"), ("#([a-z]{1,3})([0-9]+);", "$2$1"), ("#([a-z]{1,3})([0-9]+);", "<$2|$1>"),
    ("#([a-z]{1,2})([0-9])([a-z0-9]+);", "$1$3$2"), ("#([a-z]{1,2})([0-9])([a-z0-9]+);", "[$1:$3:$2]"),
    ("#([a-z]{1,2})([0-9])([a-z0-9]+);", "$3$1$2"),
}
# Cases on UTF-8 code units (byte mode or the UTF-8 indexed mode), with their
# references (a forward walk).
ON_UTF8 = {("([a-z0-9]*[a-z])[0-9]+;", "{$1}"), ("(c)a(t)", "$1-$2"), ("([a-z])([0-9])", "<$1$1|$2>"), ("([a-z])([0-9])", "[$2|$1|$2]"),
           ("(([a-z])[0-9])", "$2-$1"), ("[0-9]", "<$0>"), ("(é)([0-9]+);", "${2}x${1}y$2")}


def reset(m, n):
    """The n groups of the alternative matched by m (of alternatives of n groups each)."""
    groups = m.groups()
    for k in range(0, len(groups), n):
        if groups[k] is not None:
            return tuple(groups[k:k + n])
    return (None,) * n

# (icgrep pattern, icgrep replacement, a part of the expected error)
REJECTED = [
    ("\\d+", "N", "may end within another"),
    ("ab|abc", "X", "may end within another"),
    ("x*", "X", "empty string"),
    ("([a-z]+)([0-9]{2})(?![0-9])", "$2$1", "may end within another"),
    ("(a)b", "$2", "No capture 2"),
    # (A lookaround is a scope of its own.)
    ("a(?=(b))", "$1", "Capture 1 is within a lookaround"),
    ("(?<=(a))(b)", "${1}$2", "Capture 1 is within a lookaround"),
    ("(a)(?!(?:b(c)))", "\\2", "Capture 2 is within a lookaround"),
    ("(?:(a)|b)c", "$1", "no unique binding"),
    ("(?|(a)|b)c", "$1", "no unique binding"),
    ("(?|([a-z]+)([a-z]+)@|(#)([0-9]);)", "$1", "is not found"),
    ("([a-z])+@", "$1", "no unique binding"),
    ("#([a-z0-9]*)([0-9]+);", "$1", "is not found"),
    ("([a-z0-9]*[a-z])[a-z0-9]+;", "$1", "is not found"),     # not maximal backward either
    ("cat", "a\\nb", "line break"),
]


def expected(pattern, replacement):
    rx = re.compile(pattern)
    lines = []
    for line in TEXT.split("\n"):
        if rx.search(line):
            lines.append(rx.sub(replacement, line))
    return "".join(l + "\n" for l in lines)


def expected_lines(pattern, replacement, lines):
    rx = re.compile(pattern)
    return "".join(rx.sub(replacement, l) + "\n" for l in lines if rx.search(l))


def main():
    icgrep = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "input.txt")
        with open(path, "w", encoding="utf-8") as f:
            f.write(TEXT)
        # The runs of icgrep, three at a time.
        # (None for a case that is not selected.)
        def run_all(argvs):
            def run(argv):
                case = testcase.case_id("replace", argv[1:-1])
                return testcase.run(case, argv, capture_output=True) if testcase.selected(case) else None
            with ThreadPoolExecutor(max_workers=3) as pool:
                return list(pool.map(run, argvs))
        FULL = ["-UnicodeIndexing", "-UnicodeBasisMode"]
        runs = run_all([[icgrep, "--colors=never", "-ShowPlan"] + mode + ["--replace=" + c[1], c[0], path]
                        for mode in ([], FULL) for c in CASES])
        # The strategies chosen by --capture-replace (sort, rearrange), where
        # they apply: the same results.  Rearranged: the references to
        # distinct, nonempty captures not within one another.
        for strategy, marker, cases in (("sort", "assembled by sorting each match", SORT_FORCED),
                                        ("rearrange", "by rearranging the captures", REARRANGED)):
            forced = run_all([[icgrep, "--colors=never", "-ShowPlan", "--capture-replace=" + strategy] + mode +
                              ["--replace=" + c[1], c[0], path] for mode in ([], FULL) for c in CASES])
            for k, run in enumerate(forced):
                if run is None:
                    continue
                pattern, replacement, py_pattern, py_replacement = CASES[k % len(CASES)]
                got = run.stdout.decode("utf-8", "replace")
                plan = run.stderr.decode("utf-8", "replace")
                where = "--capture-replace=%s%s" % (strategy, " (full Unicode indexing)" if k >= len(CASES) else "")
                if (marker in plan) != ((pattern, replacement) in cases):
                    failures += 1
                    print("FAIL s/%s/%s/ %s: %s" % (pattern, replacement, where,
                                                     "not applied" if (pattern, replacement) in cases else "applied"))
                if run.returncode not in (0, 1) or got != expected(py_pattern, py_replacement):
                    failures += 1
                    print("FAIL s/%s/%s/ %s: exit %d\n  got:      %r\n  expected: %r\n%s"
                          % (pattern, replacement, where, run.returncode, got, expected(py_pattern, py_replacement),
                             plan[-300:]))
        for k, run in enumerate(runs):
            if run is None:
                continue
            full = k >= len(CASES)
            pattern, replacement, py_pattern, py_replacement = CASES[k % len(CASES)]
            got = run.stdout.decode("utf-8", "replace")
            want = expected(py_pattern, py_replacement)
            plan = run.stderr.decode("utf-8", "replace")
            if ((pattern, replacement) in REGION) and (("a region move" not in plan)
                                                       or ("mode (goal SearchReplace): Unicode indexed" not in plan)):
                failures += 1
                print("FAIL s/%s/%s/: not a region move with full Unicode indexing" % (pattern, replacement))
            if full and (("references: assembled by sorting each match" in plan) != ((pattern, replacement) in SORTED)):
                failures += 1
                print("FAIL s/%s/%s/: %s by sorting" % (pattern, replacement,
                                                         "not" if (pattern, replacement) in SORTED else "unexpectedly"))
            if not full and ((pattern, replacement) in ON_UTF8) and ("mode (goal SearchReplace): Unicode indexed" in plan):
                failures += 1
                print("FAIL s/%s/%s/: Unicode indexed" % (pattern, replacement))
            if run.returncode not in (0, 1) or got != want:
                failures += 1
                print("FAIL s/%s/%s/%s: exit %d\n  got:      %r\n  expected: %r\n%s"
                      % (pattern, replacement, " (full Unicode indexing)" if full else "", run.returncode, got, want,
                         run.stderr.decode()[-300:]))
        runs = run_all([[icgrep, "--replace=" + r[1], r[0], path] for r in REJECTED])
        for (pattern, replacement, message), run in zip(REJECTED, runs):
            if run is None:
                continue
            if run.returncode in (0, 1) or message not in run.stderr.decode("utf-8", "replace"):
                failures += 1
                print("FAIL s/%s/%s/: expected an error with %r, got exit %d: %s"
                      % (pattern, replacement, message, run.returncode, run.stderr.decode()[:300]))
        # Captures moved back over long distances (across blocks and segments).
        long_path = os.path.join(tmp, "long.txt")
        long_lines = ["#" + "ab1" * k + "4; #x" + "c2" * (k // 3) + "!" for k in (0, 1, 21, 22, 700, 5000, 30000)]
        long_lines += ["#a1b" + "7" * k + "-" + "é" * (k // 2) + "z;b" + "5" * k + ";#q9-w;" for k in (1, 63, 64, 1000, 5000, 70000)]
        with open(long_path, "w", encoding="utf-8") as f:
            f.write("\n".join(long_lines) + "\n")
        for argv, (py_pattern, py_replacement) in [
                (["--replace=$2-$1", "#([a-z0-9]*)([0-9]);"], ("#([a-z0-9]*)([0-9]);", "\\2-\\1")),
                (["--replace=$2$1", "#([a-z0-9]*)([^ #a-z0-9])"], ("#([a-z0-9]*)([^ #a-z0-9])", "\\2\\1")),
                (["--replace=$1<$0>$1", "#([a-z0-9]*)[0-9];"], ("#([a-z0-9]*)[0-9];", "\\1<\\g<0>>\\1")),
                (["--replace=$2$1$2", "#([a-z0-9]*)([0-9]);"], ("#([a-z0-9]*)([0-9]);", "\\2\\1\\2")),
                # (Walks back over runs of a class of any length.)
                (["--replace=<$1>", "([a-z0-9]*[a-z])\\d+;"], ("([a-z0-9]*[a-z])[0-9]+;", "<\\1>")),
                (["--replace=$1.$2.$3", "#([a-z0-9]*[a-z])(\\d+)-([a-zé]+);"],
                 ("#([a-z0-9]*[a-z])([0-9]+)-([a-zé]+);", "\\1.\\2.\\3")),
                (["--replace=$2$1", "#([a-z])([a-z0-9]*[0-9])!"], ("#([a-z])([a-z0-9]*[0-9])!", "\\2\\1"))]:   # a region move
            # (Python takes a minute and a half for one of them.)
            want = testcase.stored("replace_test.json", "long lines: %s -> %s" % (py_pattern, py_replacement),
                                   expected_lines, py_pattern, py_replacement, long_lines)
            for extra in ([], ["-segment-size=2"], FULL):
                case = testcase.case_id("replace", argv + extra, "long lines")
                if not testcase.selected(case):
                    continue
                run = testcase.run(case, [icgrep, "--colors=never"] + argv + [long_path] + extra, capture_output=True)
                output = run.stdout.decode("utf-8", "replace")
                if not want.matches(output):
                    failures += 1
                    print("FAIL long lines %s %s: exit %d %s\n%s" % (argv, extra, run.returncode, run.stderr.decode()[:300], want.difference(output)))
        # Line numbers and file names (one file at a time).
        run = testcase.run(testcase.case_id("replace", ["-n", "-H"], "two files"),
                           [icgrep, "--colors=never", "-n", "-H", "--replace=Q", "cat", path, path],
                           pin="always run", capture_output=True)
        lines = run.stdout.decode("utf-8").split("\n")
        want = [path + ":1:the Q sat on the mat", path + ":3:QQ conQ 123 de45f",
                path + ":11:last line without a line break Q"]
        if lines[:3] != want or lines[3:6] != want:
            failures += 1
            print("FAIL -n -H: got %r" % lines)
    if failures:
        sys.exit(1)
    print("replace_test: all tests passed" + testcase.left_out())


if __name__ == "__main__":
    main()
