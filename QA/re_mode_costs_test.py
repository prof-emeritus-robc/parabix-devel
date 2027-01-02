#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  The choice of the indexing mode of an RE by its estimated cost (doc/re-modes.md §2.1),
#  with the costs of each machine (--re-mode-costs), so that the choices tested do not
#  depend on the one that runs the test:
#   - the mode that -ShowPlan reports, and the same lines selected as with the first mode
#     that can match the RE (--re-mode-costs=none);
#   - the indexed advances of each estimate, compared with those in the program that is
#     made for the RE in that mode (-ShowPablo);
#   - whether byte mode tests the bytes themselves or transposes them (-ShowPablo).
#
#  re_mode_costs_test.py <icgrep binary>

import os
import re
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

MODES = {"byte": "byte", "UTF-8 indexed": "utf8", "Unicode indexed": "unicode"}

# (pattern, flags, costs, the mode chosen)
CASES = [
    # Nothing that another mode may save: the first mode that can match the RE.
    ("ab*c", [], "sse2", "byte"),
    ("é[^x]*c", [], "sse2", "utf8"),
    # Advances indexed by the characters: from a number of them that depends on the machine.
    ("[^#]{3}b", [], "avx2", "utf8"),
    ("[^#]{3}b", [], "arm", "unicode"),
    ("[^#]{3}b", [], "sse2", "unicode"),
    ("[^#]{8}", [], "avx2", "utf8"),
    ("[^#]{40}", [], "avx2", "unicode"),
    ("[^#]{8}", [], "avx512", "unicode"),
    ("[^#]{8}", [], "none", "utf8"),
    (r"\w{3,9}$", [], "avx512", "unicode"),
    # Characters of several code units, which byte mode repeats with no index of them.
    ("[а-п]{5}", [], "avx2", "byte"),
    ("[а-п]{5}", [], "avx512", "byte"),
    ("[а-п]{5}", [], "arm", "unicode"),
    ("[一-龥]{3,50}", [], "avx2", "unicode"),
    # A filtered repetition; and one that is of one form in every mode, so that the first is kept.
    ("[一-龥]{100}", [], "avx512", "unicode"),
    ("(?:b|ac){64,90}", [], "sse2", "byte"),
    # A lookahead with a pipeline of its own in the UTF-8 indexed mode.
    ("a(?=.*b)", [], "avx2", "unicode"),
    # Full Unicode indexing only with multiplexed codes.
    (r"[^#]{8}\b{g}", [], "sse2", "utf8"),
    ("[^#]{8}", ["--re-multiplex=off"], "sse2", "utf8"),
    # Spans: of a fixed length, found a character at a time in the UTF-8 indexed mode; and
    # of a form that has exact spans in one mode only.
    (r"\w{2}b", ["-o"], "avx2", "utf8"),
    ("[^#]{8}", ["-o"], "avx2", "unicode"),
    ("[^#]{8}", ["--colors=always"], "avx2", "unicode"),
    ("[а-п]{20,40}", ["-o"], "avx512", "unicode"),
    ("a.*b", ["-o"], "none", "unicode"),
    # The parts that the spans are found from; the ends of the whole RE only where lines are
    # written too.
    ("[аé]{1,4}x", ["-o"], "arm", "unicode"),
    ("[一-龥]{3,50}", ["-o"], "arm", "utf8"),
    ("[一-龥]{3,50}", ["--colors=always"], "arm", "unicode"),
    # A back reference: in byte mode to the code units of a capture of a fixed length, at a
    # fixed distance; else with Unicode indexing, as where it compares a property.
    (r"([a-z])\1", [], "arm", "byte"),
    (r"(é)x?[б-г]*|([а-п])\2", [], "avx2", "byte"),
    (r"(.)\1", [], "sse2", "unicode"),
    (r"([aé])\1", [], "sse2", "unicode"),
    (r"([a-z])(?:é|b)\1", [], "sse2", "unicode"),
    (r"([a-z])\p{scf=\1}", [], "sse2", "unicode"),
    (r"([a-z])\1", ["-o"], "sse2", "byte"),
    (r"a(?<=([ab])\1)", ["--replace=<>"], "sse2", "unicode"),
    # The options and goals for which the mode is not chosen by cost.
    ("[^#]{8}", ["-UnicodeIndexing"], "sse2", "utf8"),
    ("#[^#]{8}", ["--replace=<>"], "sse2", "utf8"),
]

# The REs whose estimates are compared with their programs: each form of a repetition, from
# the start and after an item, with and without an upper bound, and either side of 64.
# (Of a repetition nested in another, a part that is made twice may be counted once.)
COUNTED = ["a[^#]{9}", "[^#]{2,70}a", r"\w{0,9}é", "[а-п]{6,20}", "[一-龥]{2,90}x", "(?:b|ac){3,9}[^#]{70,}"]
COUNTED = [("-c", p) for p in COUNTED] + [("-o", p) for p in ["[аé]{1,4}x", "[а-п]{6}"]]

# Whether byte mode transposes the bytes: for more tests of code units than --byte-CC-limit,
# though few of code points, and for an item of several code units that is repeated.
TRANSPOSED = [("[а-п]q", False), ("[a-c]{5}", False), ("[一-龥]q", True), ("(?:ab){3}", True)]

TEXT = "".join(line + "\n" for line in [
    "", "abbbc", "é12c", "aabb", "#b", "xyzb", "абвгд", "абвг", "я" * 9, "一二三", "一二" * 50, "一二三四" * 25, "аб一" * 30,
    "b" * 64, "acb" * 32, "bac" * 31 + "x", "a" * 70, "ab cd", "é" * 12, "ab\u0301cdefghij", "word_1", "a#b#c#d",
])


def run(icgrep, args):
    r = subprocess.run([icgrep] + args, capture_output=True)
    return r.returncode, r.stdout, r.stderr.decode(errors="replace")


def choice(icgrep, path, case):
    pattern, flags, costs, _ = case
    status, out, plan = run(icgrep, ["-ShowPlan", "--re-mode-costs=" + costs] + flags + [pattern, path])
    mode = re.search(r"^mode \(goal \w+\): (.*)$", plan, re.M)
    first = run(icgrep, ["--re-mode-costs=none"] + flags + [pattern, path])
    return status, MODES.get(mode[1]) if mode else None, out == first[1]


def count(text, what):
    m = re.search(r"(?:(\d+) |[(, ])" + what + r"s?\b", text)
    return 0 if m is None else int(m[1] or 1)


def counted(icgrep, path, case):
    output, pattern = case
    plan = run(icgrep, ["-ShowPlan", "--re-mode-costs=sse2", output, pattern, path])[2]
    estimates = {}
    used = re.search(r"^mode \(goal \w+\): (.*)$", plan, re.M)
    for m in re.finditer(r"not (.*): it is estimated to cost (\d+ ms/GB \(.*?\)), the mode used (\d+ ms/GB \(.*?\));", plan):
        estimates[MODES[m[1]]] = m[2]
        estimates[MODES[used[1]]] = m[3]
    wrong = [] if estimates else ["%s: no estimates" % pattern]
    for mode, estimate in estimates.items():
        program = run(icgrep, ["-enable-object-cache=false", "-backend-optimization-level=none", "-ShowPablo",
                               "--re-mode=" + mode, output, pattern, path])[2]
        # (Each kernel is printed again after the passes.)
        initial = "".join(re.findall(r"### Initial Pablo AST ###(.*?)(?=###|\Z)", program, re.S))
        advances = [int(a.split(",")[-1]) for a in re.findall(r"IndexedAdvance\((.*)\)", initial)]
        made = (sum(a < 64 for a in advances), sum(a >= 64 for a in advances))
        # ("indexed advances", but not within "long indexed advances")
        estimated = (count(re.sub(r"(\d+ )?long indexed advances?", "", estimate), "indexed advance"),
                     count(estimate, "long indexed advance"))
        if made != estimated:
            wrong.append("%s, %s: estimated %s (short, long), made %s %s" % (pattern, mode, estimated, made, advances))
    return wrong


def transposed(icgrep, path, case):
    pattern, expected = case
    program = run(icgrep, ["-enable-object-cache=false", "-backend-optimization-level=none", "-ShowPablo",
                           "--re-mode=byte", "-c", pattern, path])[2]
    basis = set(re.findall(r"<(i\d+)>\[\d+\] UTF8_basis", program))
    made = {"i1": True, "i8": False}.get(basis.pop()) if len(basis) == 1 else None
    return [] if made == expected else ["%s: bytes transposed: %s, not %s" % (pattern, made, expected)]


def main():
    icgrep = os.path.abspath(sys.argv[1])
    failures = []
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "t")
        with open(path, "w", encoding="utf-8") as f:
            f.write(TEXT)
        with ThreadPoolExecutor(max_workers=3) as pool:
            for case, (status, mode, same) in zip(CASES, pool.map(lambda c: choice(icgrep, path, c), CASES)):
                name = "%s %s--re-mode-costs=%s" % (case[0], "".join(f + " " for f in case[1]), case[2])
                if status not in (0, 1):
                    failures.append("%s: exit %d" % (name, status))
                elif mode != case[3]:
                    failures.append("%s: %s, not %s" % (name, mode, case[3]))
                elif not same:
                    failures.append("%s: other lines than with --re-mode-costs=none" % name)
            for wrong in pool.map(lambda p: counted(icgrep, path, p), COUNTED):
                failures += wrong
            for wrong in pool.map(lambda c: transposed(icgrep, path, c), TRANSPOSED):
                failures += wrong
    for f in failures:
        print("FAIL", f)
    print("re_mode_costs_test: %d choices, %d estimates, %d of bytes, %d failures"
          % (len(CASES), len(COUNTED), len(TRANSPOSED), len(failures)))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
