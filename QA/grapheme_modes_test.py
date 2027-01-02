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
#  -ShowPlan tells whether the clusters were indexed, or why not.  With -o and --colors, the text
#  covered by the matches is compared.  The last cases are of grepcsv, whose fields have
#  doubled quotes: tests/match_starts_test.py has more on the starts and spans.
#
#  With --grapheme-indexing=index, the same over the characters with an index of the clusters, and
#  the search and replace (--replace), whose text is put together in characters.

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
    #  The text matched.
    ("(?g)x[^x]{1,2}[a\\q{a\\u{323}}]", "x[^x]{1,2}[aa\u0323]", ["-on"], "\n", None),
    ("(?g)[\\q{a\\u{323}\\u{301}|e\\u{301}}]+.?$", "[a\u0323\u0301e\u0301]+.?$", ["-on", "-BlockSize=128"], "\0", None),
    ("(?g) .(?=.{2,4}z)", " .(?=.{2,4}z)", ["-on", "-segment-size=512", "-reversal=whole"], "\n", None),
    ("(?g).b", ".b", ["-n", "-colors=always"], "\n", None),
]

#  Over the characters with an index of the clusters.
INDEX = "--grapheme-indexing=index"
INDEXED = "Unicode, with an index of the grapheme clusters"
CASES += [(regex, python, [INDEX] + options, end, reason) for regex, python, options, end, reason in [
    #  (A bounded repetition by the log2 form, and one of two clusters; star and alternation.)
    ("(?g)^.{12}x", "^.{12}x", ["-n", "-v", "-BlockSize=128"], "\n", None),
    ("(?g)(?:x.|[^x]b)+[^x]{3,8}$", "(?:x.|[^x]b)+[^x]{3,8}$", ["-n", "-unicode-lines"], "\u2028", None),
    #  Lookaheads: with a boundary, of several lengths, and of one cluster; negated, in a small segment.
    ("(?g)b(?=\\bx.{1,3}é)", "b(?=%s.{2,4}é)" % AT_X, ["-c"], "\n", None),
    ("(?g)z(?!.{2,3}b)[^\\q{e\\u{301}}](?!a)", "z(?!.{2,3}b)[^e\u0301](?!a)", ["-on", "-segment-size=512", "-thread-num=2"], "\n", None),
    #  The text matched: of several lengths, after a prefix, and with colors.
    ("(?g)x[^x]{1,2}[a\\q{a\\u{323}}]", "x[^x]{1,2}[aa\u0323]", ["-on"], "\n", None),
    ("(?g)[\\q{a\\u{323}\\u{301}|e\\u{301}}]+.?$", "[a\u0323\u0301e\u0301]+.?$", ["-on", "-BlockSize=128"], "\0", None),
    ("(?g).b", ".b", ["-n", "-colors=always"], "\n", None),
    #  A lookahead by reversal, over the clusters.
    ("(?g)z(?=(?:x.)*b)", "z(?=(?:x.)*b)", ["-n"], "\n", "not " + INDEXED + ": "),
]]

#  Search and replace, over the characters with an index: the RE, that of Python, the replacement (the
#  numbers are of captures), the options, and how the references are assembled.
REPLACE_CASES = [
    ("(?g)^([^b]+)b", "^([^b]+)b", [1, "é\u0301"], ["-BlockSize=128"], "the captures kept in place"),
    ("(?g)(x[^xb\\q{e\\u{301}}])([^xb\\q{e\\u{301}}]+)[b\\q{e\\u{301}}]", "(x[^xbe\u0301])([^xbe\u0301]+)[be\u0301]", ["<", 2, "|", 1, ">"],
     ["-capture-replace=sort"], "assembled by sorting each match"),
    ("(?g)(x[^xb\\q{e\\u{301}}])([^xb\\q{e\\u{301}}]+)[b\\q{e\\u{301}}]", "(x[^xbe\u0301])([^xbe\u0301]+)[be\u0301]", ["<", 2, "|", 1, ">"],
     ["-capture-replace=rearrange", "-segment-size=512"], "assembled by rearranging the captures"),
    ("(?g)[^b]{2}b(?=x|$)", "[^b]{2}b(?=x|$)", ["[", 0, "]"], [], "assembled by sorting each match"),
]

#  grepcsv: the RE, that of Python, and the options (-x: of the whole field; -u21: a source of code points).
CSV_CASES = [
    ("(?g)^.{2}\"", "^.{2}\"", []),
    ("(?g)[^a]{1,3}\\u{22}\\u{301}", "[^a]{1,3}\"\u0301", ["-x"]),
    ("(?g)[\\q{e\\u{301}|\\u{600}\\u{22}}].(?=.{1,3}x)", "[e\u0301\u0600\"].(?=.{1,3}x)", ["-reversal=whole", "-segment-size=512"]),
    ("(?g)[^a]{1,3}\\u{22}\\u{301}", "[^a]{1,3}\"\u0301", ["-x", INDEX]),
    ("(?g)[^a]{1,3}\\u{22}\\u{301}", "[^a]{1,3}\"\u0301", [INDEX, "-u21"]),
]


def covered(python, line):
    """The parts of a line (as codes) covered by the matches: the longest of each start may not
    be all of them, so each end is tried."""
    marks = [False] * len(line)
    for q in range(1, len(line) + 1):
        ends_here = re.compile("(?:%s)(?=.{%d}\\Z)" % (python, len(line) - q), re.S)
        for p in range(q):
            if ends_here.match(line, p):
                marks[p:q] = [True] * (q - p)
    parts = []
    for i, c in enumerate(line):
        if marks[i]:
            if i and marks[i - 1]:
                parts[-1] += c
            else:
                parts.append(c)
    return parts


def csv_failures(grepcsv, tmp):
    failures = run = 0
    clusters = ["a", "x", "é", " ", "e\u0301", '"', '"\u0301', '\u0600"', "\uAC00\u11A8", ","]
    codes = {c: c if len(c) == 1 else chr(0xE000 + i) for i, c in enumerate(clusters)}
    rng = random.Random(1)
    fields = [[rng.choice(clusters) for _ in range(rng.choice([0, 1, 2, 4, 7]))] for _ in range(800)]
    records = [(n, field) for n, field in enumerate(fields) if "\u0600" not in "".join(field)[-1:]]
    path = os.path.join(tmp, "fields.csv")
    rows = ['%d,"%s"\n' % (n, "".join(field).replace('"', '""')) for n, field in records]
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write("n,text\n" + "".join(rows))
    for regex, python, options in CSV_CASES:
        case = testcase.case_id("grapheme_modes_csv", options, regex)
        if not testcase.selected(case):
            continue
        run += 1
        for c in sorted((c for c in codes if len(c) > 1), key=len, reverse=True):
            python = python.replace(c, codes[c])
        search = re.compile("^(?:%s)$" % python if "-x" in options else python).search
        expected = "".join(row for row, (_, field) in zip(rows, records) if search("".join(codes[c] for c in field)))
        proc = testcase.run(case, [grepcsv, "--columns=text", *([] if INDEX in options else ["--grapheme-indexing=cluster"]), *options, "--regex=" + regex, path],
                            capture_output=True)
        out = proc.stdout.decode("utf-8", "replace")
        if out != expected:
            failures += 1
            print("FAIL grepcsv %s %s: %d records, not %d %s" % (" ".join(options), regex, out.count("\n"), expected.count("\n"),
                                                               proc.stderr.decode("utf-8", "replace")[-300:]))
    return run, failures


def replace_failures(icgrep, tmp):
    failures = run = 0
    texts = {code: cluster for cluster, code in CODES.items()}
    text = [[c for c in line if "\uDCFF" not in c] for line in lines(random.Random(2), 300)]
    path = os.path.join(tmp, "replaced")
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write("\n".join("".join(line) for line in text))
    for regex, python, replacement, options, references in REPLACE_CASES:
        written = "".join("${%d}" % r if isinstance(r, int) else r for r in replacement)
        case = testcase.case_id("grapheme_modes_replace", options, regex + " " + written)
        if not testcase.selected(case):
            continue
        run += 1
        expected = ""
        for line in text:
            out, count = re.subn(code(python), lambda m: "".join(m.group(r) if isinstance(r, int) else r for r in replacement),
                                 "".join(CODES[c] for c in line), flags=re.S)
            if count:
                expected += "".join(texts.get(c, c) for c in out) + "\n"
        proc = testcase.run(case, [icgrep, INDEX, "-ShowPlan", "-backend-optimization-level=none", *options,
                                   "--replace=" + written, regex, path], capture_output=True)
        out = proc.stdout.decode("utf-8", "replace")
        plan = proc.stderr.decode("utf-8", "replace")
        if (out != expected) or (INDEXED + "\n" not in plan) or (references not in plan):
            failures += 1
            wrong = [(a, b) for a, b in zip(out.split("\n"), expected.split("\n")) if a != b][:2]
            print("FAIL %s --replace=%s %s: exit %d, %s %s" % (" ".join(options), written, regex, proc.returncode, ascii(wrong), plan[-300:]))
    return run, failures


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
        for n, (regex, python, options, end, reason) in enumerate(CASES):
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
            flags = ([] if INDEX in options else ["--grapheme-indexing=cluster"]) + ["-ShowPlan"] + options + (["-z"] if end == "\0" else [])
            if n % 3:
                flags.append("-backend-optimization-level=none")    # (compiled in less time)
            proc = testcase.run(case, [icgrep, *flags, regex, path], capture_output=True)
            out = proc.stdout.decode("utf-8", "replace")
            plan = proc.stderr.decode("utf-8", "replace")
            error = None
            codes = ["".join(CODES[c] for c in line) for line in text]
            shown = None
            if any(o.startswith(("-on", "-colors")) for o in options):
                #  (The ill-formed bytes as U+FFFD, as decoded above.)
                texts = {code: cluster.replace("\uDCFF", "\uFFFD") for cluster, code in CODES.items()}
                shown = [(i, "".join(texts[c] for c in part)) for i, line in enumerate(codes, 1)
                         for part in covered(code(python), line)]
            expected = [i for i, line in enumerate(codes, 1)
                        if bool(re.search(code(python), line, re.S)) != ("-v" in options)]
            if "-c" in options:
                found, expected = [int(out or -1)], [len(expected)]
            else:
                found = [int(n) for n in re.findall(r"(?:^|[%s])(?:\x1b[^m]*m)*(\d+)(?:\x1b[^m]*m)*:" % end, out)]
                if "-on" in options:
                    found = [(int(n), t) for n, t in re.findall(r"(?:^|(?<=%s))(\d+):([^%s]*)" % (end, end), out)]
                    expected = shown
                elif shown is not None:
                    found = re.findall("\x1b\\[01;31m(?:\x1b\\[K)?([^\x1b]*)\x1b", out)
                    expected = [t for _, t in shown]
            mode = INDEXED if INDEX in options else "grapheme cluster indexed"
            indexed = re.search(r"^mode \(goal \w+\): %s$" % mode, plan, re.M) is not None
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
        cases, failed = csv_failures(os.path.join(sys.argv[1], "grepcsv"), tmp)
        run += cases
        failures += failed
        cases, failed = replace_failures(icgrep, tmp)
        run += cases
        failures += failed
    print("grapheme_modes_test: %d cases, %d failures" % (run, failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
