#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  The MatchStarts mode of the regular expression engine (see match_starts.cpp),
#  compared with Python's re: within each line, a match starts at the
#  positions p at which re.match(line, p) succeeds (or within the whole
#  text, without match regions).  For a lookbehind of
#  variable length, which Python does not support, the Python pattern is a
#  triple (B, sense, R): a match of (?<=B)R or (?<!B)R starts at p if B does
#  (or does not) match the line up to p and R matches at p.

import os
import random
import re
import subprocess
import sys
import tempfile

TEXT = (
    "the quick brown fox jumps over the lazy dog\n"
    "queue quu qu qxu xabcx abd acd xab abcc abcd\n"
    "singing ringing ing 123abc 45x a@b foo@bar.com\n"
    "café éa éb Ψυχή ab é. done\n"
    "\n"
    "aaab bbbc abcabc xyz abab cc ababx\n"
    "cabd cbabd xcaabbd abd cab@d ab@cd x@y\n"
    "abbc ab abc\n"
    "c q@r abc@d\n"
    "{ab c} {x}{} {q{r} @{a b}\n"
)

# Groups of at most 8 patterns, each run as one pipeline: (Parabix, Python).
GROUPS = [
    [   # fixed length (including zero-width and anchored)
        ("abc", "abc"),
        ("a[bc]d", "a[bc]d"),
        ("(?<=x)ab", "(?<=x)ab"),
        ("ab(?=c)", "ab(?=c)"),
        ("(?=ab)", "(?=ab)"),
        ("^qu", "^qu"),
        ("ab$", "ab$"),
        ("é[ab.]", "é[ab.]"),
    ],
    [   # unique prefix, chains and alternations
        ("q[a-z]*u", "q[a-z]*u"),
        ("(?<=a)q[a-z]*u", "(?<=a)q[a-z]*u"),
        ("[a-z]+ing", "[a-z]+ing"),
        ("b*c", "b*c"),
        ("[0-9]+[a-z]", "[0-9]+[a-z]"),
        ("[a-z]+@[a-z]+", "[a-z]+@[a-z]+"),
        ("abc|x+y", "abc|x+y"),
        ("(?:ab|c)d", "(?:ab|c)d"),
    ],
    [   # unique prefix of fixed length in code units (byte mode), including a
        # 2-byte prefix and a lookbehind; with an alternative without a byte
        # strategy, Unicode indexing
        ("@[a-z]+", "@[a-z]+"),
        ("é[a-z.]+", "é[a-z.]+"),
        ("(?<=o)@[a-z]+", "(?<=o)@[a-z]+"),
        ("@[a-z]*\\.[a-z]+", "@[a-z]*\\.[a-z]+"),
        ("Ψ[α-ω]+", "Ψ[α-ω]+"),
        ("\\{[a-z ]+\\}", "\\{[a-z ]+\\}"),
        ("@[a-z]+|é[a-z]+", "@[a-z]+|é[a-z]+"),
        ("@[a-z]+|q[a-z]*u", "@[a-z]+|q[a-z]*u"),
    ],
    [   # trailing lookaheads of variable length, Unicode, repetitions
        ("ab(?=c+d)", "ab(?=c+d)"),
        ("[a-z](?=[0-9]+[a-z])", "[a-z](?=[0-9]+[a-z])"),
        ("(?:ab)+x", "(?:ab)+x"),
        ("[ΨυχήΑ-ω]+", "[ΨυχήΑ-ω]+"),
        ("é+", "é+"),
        ("a+b", "a+b"),
    ],
    [   # length classes (bounded REs) and nullable suffixes
        ("[ab]{1,3}c", "[ab]{1,3}c"),
        ("a{2,4}", "a{2,4}"),
        ("é?a", "é?a"),
        ("(?:ab|b)c?", "(?:ab|b)c?"),
        ("ab*", "ab*"),
        ("x*", "x*"),
        ("(?:ab)+c*", "(?:ab)+c*"),
        ("b{2,}", "b{2,}"),
    ],
    [   # by reversal (no forward strategy): the regions between the characters
        # the RE cannot match, reversed in place
        ("q[a-z]*(?![a-z]*e)", "q[a-z]*(?![a-z]*e)"),
        ("(?:[a-z]+@)+[a-z]+", "(?:[a-z]+@)+[a-z]+"),
        ("(?:ab|c)+(?![a-z]*x)", "(?:ab|c)+(?![a-z]*x)"),
        ("(?<!x)(?:[a-z]+@)+[a-z]", "(?<!x)(?:[a-z]+@)+[a-z]"),      # extended text (negative lookahead reversed)
        ("(?:é|[a-z])+(?![a-zé]*e)", "(?:é|[a-z])+(?![a-zé]*e)"),
        ("(?:[0-9]+[a-z])+(?![a-z]*c)", "(?:[0-9]+[a-z])+(?![a-z]*c)"),
        # lookbehinds of variable length, matched forward (lookaheads without a
        # forward strategy in the reversed RE)
        ("(?<=c(?:a*b)*)(?:a*b)*d", ("c(?:a*b)*", True, "(?:a*b)*d")),
        ("(?<!c(?:a*b)*)(?:[a-z]+@)+[a-z]", ("c(?:a*b)*", False, "(?:[a-z]+@)+[a-z]")),
    ],
    [   # anchored, by reversal: the anchors of the lines, in the regions between
        # the barriers reversed
        ("(?:a*b)*c$", "(?:a*b)*c$"),
        ("^(?:a*b)*c", "^(?:a*b)*c"),
        ("(?:[a-z]+@)+[a-z]+$", "(?:[a-z]+@)+[a-z]+$"),
        ("^(?:[a-z]+@)+[a-z]", "^(?:[a-z]+@)+[a-z]"),
        ("(?:ab|c)+$", "(?:ab|c)+$"),
        ("^(?:ab|c)+(?![a-z]*x)", "^(?:ab|c)+(?![a-z]*x)"),
    ],
]


# Leading stars, C{lb,} E with E of a strategy of its own (StartsStrategy::
# LeadingStar): starts of E within the runs of C (C and the first characters
# of E not disjoint), several in a run, lower bounds, nested stars, a
# lookbehind, a class with line breaks (a run that ends a line), in byte mode,
# the UTF-8 indexed mode and with Unicode indexing.
LEADING_STAR_TEXT = (
    "xxkbbz xkabcbz kbbz xxk bbz\n"
    "aakabbcbz akakbbz kakbbz kkbbz\n"
    "\u00e9\u00e9xkbbz \u00e9\u00e9kbbz x\u00e9kbbz \u00e9xkbbz\n"
    "qxxkbbz yxykbbz xyxykbbz qkbbz\n"
    "xx\n"
    "kbbz x\n"
    "xkbbz\n"
)

LEADING_STAR_GROUPS = [
    [
        ("x*k(?:a?bc?){2}z", "x*k(?:a?bc?){2}z"),
        ("x+k(?:a?bc?){2}z", "x+k(?:a?bc?){2}z"),
        ("x{2,}k(?:a?bc?){2}z", "x{2,}k(?:a?bc?){2}z"),
        ("[ak]*k(?:a?bc?){2}z", "[ak]*k(?:a?bc?){2}z"),
        ("x*y*k(?:a?bc?){2}z", "x*y*k(?:a?bc?){2}z"),
        ("(?<=q)x*k(?:a?bc?){2}z", "(?<=q)x*k(?:a?bc?){2}z"),
        ("[ka]*(?:kb|kab)bz", "[ka]*(?:kb|kab)bz"),
        ("[^ ]*k(?:a?bc?){2}z", "[^ ]*k(?:a?bc?){2}z"),
    ],
    [
        ("[a-z\u00e9]*k(?:a?bc?){2}z", "[a-z\u00e9]*k(?:a?bc?){2}z"),
        ("\u00e9+k(?:a?bc?){2}z", "\u00e9+k(?:a?bc?){2}z"),
        ("\\w*kbbz", "\\w*kbbz"),
        ("[a-z\u00e9]{2,}kbbz", "[a-z\u00e9]{2,}kbbz"),
        ("\\s*k(?:a?bc?){2}z", "\\s*k(?:a?bc?){2}z"),
    ],
]


# Without match regions (-noregions): the text as a whole, ending without a
# line break, so that a region between barriers ends at the end of the text.
NOREGIONS_TEXT = "xabc xbc\nxac xaac\nzbbc qc xbc"

NOREGIONS_GROUPS = [
    [   # lookaheads by reversal whose reversed REs have negative lookaheads:
        # the reversed text alone extended
        ("x(?=(?:a*b)*(?<!a)c)", "x(?=(?:a*b)*(?<!a)c)"),
        ("[a-z](?=(?:a*b)*(?<!a)c)", "[a-z](?=(?:a*b)*(?<!a)c)"),
        ("x(?=(?:a*b)*c)", "x(?=(?:a*b)*c)"),
    ],
]


# Over grapheme clusters (--grapheme-indexing=cluster), or the characters with an index of the
# clusters (=index, whose starts are at the first characters of clusters, not at the last): the
# starts, and the bytes covered by the matches (-spans).  The text is put together from known clusters,
# and Python matches a code for each: so the patterns for it are of the codes.  Some texts have no
# line regions.
CLUSTER_CODES = {"a": "a", "b": "b", "x": "x", "é": "é", " ": " ", "e\u0301": "E", "a\u0323\u0301": "A",
                 "\U0001F468\u200D\U0001F469": "W", "\U0001F1E8\U0001F1E6": "F", "b" + "\u0301" * 70: "B", "\uDCFF": "?"}
CLUSTER_GROUP = [
    ("(?g).x", ".x"),
    ("(?g)a[^x]{2,3}b", "a[^x]{2,3}b"),                                 # of several lengths
    ("(?g)[e\\q{e\\u{301}|a\\u{323}\\u{301}}]x*", "[EA]x*"),                # a unique prefix
    ("(?g)x(?=.{1,3}b)", "x(?=.{1,3}b)"),                               # a lookahead by reversal
    ("(?g)^[^a]{1,2}", "^[^a]{1,2}"),
    ("(?g)(?<=\\u{1F1E8}\\u{1F1E6}).+x$", "(?<=F).+x$"),
    ("(?g)[a&&b]", "(?!)"),                                             # nothing
    ("(?g)\\bx", "(?:^|(?<=[ WF?]))x"),                                  # a boundary of the characters
]
# The strategies that differ with an index: of a prefix in characters and of ^, a star before the
# rest, lookaheads as chains (of a class with and without the next, and $) and by a pipeline of their
# own (with a boundary), and a boundary after a lookbehind.
INDEX_GROUP = [
    ("(?g)[\\q{e\\u{301}}]a*b", "Ea*b"),
    ("(?g)^.+x", "^.+x"),
    ("(?g)[^b]{2,}b", "[^b]{2,}b"),
    ("(?g)x(?=[^b]*b.$).", "x(?=[^b]*b.$)."),
    ("(?g).(?![ax]*b)", ".(?![ax]*b)"),
    ("(?g)a?(?=.{1,2}\\bx).", "a?(?=.{1,2}(?<=[ WF?])x)."),
    ("(?g)(?<!x)\\B[a-x]{2}", "(?<!x)(?<=[abxéEAB])[abx]{2}"),
    ("(?g)[a&&b]", "(?!)"),
]


def cluster_failures(tool, tmp):
    failures = []
    rng = random.Random(1)
    clusters = list(CLUSTER_CODES)
    text = [[rng.choice(clusters) for _ in range(rng.choice([0, 1, 3, 8, 12]))] for _ in range(300)]
    path = os.path.join(tmp, "clusters.txt")
    cluster, index = "--grapheme-indexing=cluster", "--grapheme-indexing=index"
    for lines, options in [(text, [cluster]), (text, [cluster, "-spans", "-BlockSize=128"]),
                           (text[:12], [cluster, "-spans", "-segment-size=512"]), ([sum(text[:40], [])], [cluster, "-noregions"]),
                           (text, [index, "-BlockSize=128"]), (text, [index, "-spans", "-segment-size=512"]),
                           ([sum(text[:8], [])], [index, "-spans", "-noregions", "-BlockSize=512"])]:
        regions = "-noregions" not in options
        # (Without line regions, no anchors.)
        group = INDEX_GROUP if index in options else CLUSTER_GROUP
        group = group if regions else [c for c in group if not re.search("[$^](?!a|x)", c[0])]
        data = "\n".join("".join(line) for line in lines).encode("utf-8", "surrogateescape") + (b"\n" if regions else b"")
        with open(path, "wb") as f:
            f.write(data)
        args = [tool] + options + [a for p, _ in group for a in ("-e", p)] + [path]
        run = subprocess.run(args, capture_output=True)
        out = run.stdout.split(b"\n", len(group))[-1]
        if run.returncode != 0 or len(out) != len(data):
            failures.append("%s exited with %d, %d bytes\n%s" % (options, run.returncode, len(out), run.stderr.decode()))
            continue
        for i, (parabix, python) in enumerate(group):
            expected = set()
            offset = 0
            at_first = (index in options)
            for line in lines:
                codes = "".join(CLUSTER_CODES[c] for c in line)
                at = [offset]       # the byte position of each cluster, and of the end of the line
                for c in line:
                    at.append(at[-1] + len(c.encode("utf-8", "surrogateescape")))
                offset = at[-1] + 1
                for p in range(len(codes) + 1):
                    if "-spans" not in options:
                        if re.compile(python).match(codes, p):
                            if p == len(codes):
                                expected.add(at[p])
                            elif at_first:
                                expected.add(at[p] + len(line[p][0].encode("utf-8", "surrogateescape")) - 1)
                            else:
                                expected.add(at[p + 1] - 1)
                        continue
                    for q in range(p + 1, len(codes) + 1):
                        if re.compile("(?:%s)(?=.{%d}\\Z)" % (python, len(codes) - q)).match(codes, p):
                            expected.update(range(at[p], at[q]))
            got = {p for p, b in enumerate(out) if b & (1 << i)}
            if got != expected:
                failures.append("%s %s: missing %s, extra %s" % (options, parabix, sorted(expected - got)[:8], sorted(got - expected)[:8]))
    return failures


def reference(pattern, text, unicode_mode, regions=True):
    if isinstance(pattern, tuple):
        behind, sense, rest = pattern
        bx = re.compile("(?:%s)\\Z" % behind)
        rx = re.compile(rest)
        matches = lambda line, p: (bx.search(line[:p]) is not None) == sense and rx.match(line, p)
    else:
        rx = re.compile(pattern)
        matches = lambda line, p: rx.match(line, p)
    data = text.encode("utf-8")
    marks = set()
    offset = 0
    for line in (text.split("\n")[:-1] if regions else [text]):
        positions = []      # byte position of each character, and of the line end
        pos = offset
        for ch in line:
            positions.append(pos)
            pos += len(ch.encode("utf-8"))
        positions.append(pos)
        for p in range(len(line) + 1):
            if matches(line, p):
                if unicode_mode and p < len(line):
                    marks.add(positions[p] + len(line[p].encode("utf-8")) - 1)
                else:
                    marks.add(positions[p])
        offset = pos + 1
    assert offset == len(data) + (0 if regions else 1)
    return marks


def main():
    tool = sys.argv[1]
    with tempfile.TemporaryDirectory() as tmp:
        failures = 0
        runs = ([(group, TEXT, True) for group in GROUPS] +
                [(group, LEADING_STAR_TEXT, True) for group in LEADING_STAR_GROUPS] +
                [(group, NOREGIONS_TEXT, False) for group in NOREGIONS_GROUPS])
        for n, (group, text, regions) in enumerate(runs):
            path = os.path.join(tmp, "input%d.txt" % n)
            with open(path, "w", encoding="utf-8") as f:
                f.write(text)
            args = [tool] + ([] if regions else ["-noregions"])
            for parabix, _ in group:
                args += ["-e", parabix]
            args.append(path)
            run = subprocess.run(args, capture_output=True)
            if run.returncode != 0:
                print("FAIL: %s exited with %d\n%s" % (args, run.returncode, run.stderr.decode()))
                failures += 1
                continue
            out = run.stdout
            modes = []
            for _ in group:
                nl = out.index(b"\n")
                modes.append(out[:nl].decode())
                out = out[nl + 1:]
            for i, (parabix, python) in enumerate(group):
                got = {p for p, b in enumerate(out) if b & (1 << i)}
                expected = reference(python, text, modes[i] == "unicode", regions)
                if got != expected:
                    failures += 1
                    print("FAIL %s (%s): missing %s, extra %s"
                          % (parabix, modes[i], sorted(expected - got), sorted(got - expected)))
        for failure in cluster_failures(tool, tmp):
            failures += 1
            print("FAIL over grapheme clusters: " + failure)
        if failures:
            sys.exit(1)
        print("match_starts_test: all tests passed")


if __name__ == "__main__":
    main()
