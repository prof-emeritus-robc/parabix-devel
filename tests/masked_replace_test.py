#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  A search and replace within a text mask on UTF-8 (see masked_replace.cpp):
#  in byte mode, where the text mask applies to the code units of whole
#  characters, compared with full Unicode indexing (-force-unicode-indexing),
#  and, for patterns without lookarounds, with Python's re.sub applied to each
#  run of the characters of the mask (each line, with -lines): the text of a
#  match lies within the mask, while the contexts of a pattern see the whole
#  text.

import os
import random
import re
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "QA"))
import testcase

# Patterns of byte mode, with a replacement; lookarounds (contexts) last.
PATTERNS = [
    ("ab", "<>"),
    ("éx", "#"),
    ("ж3|é", "_"),
    ("xé|ab", "X"),
    ("ab(?!b)", ""),
    ("ééж", "=="),
    ("(?:ab|é)x", "["),
    ("(?<=é)x", "!"),
    ("a(?=b)", "A"),
    ("b(?!a)", "B"),
    ("(?<![a-z])ж", "J"),
    ("(?<=\\|)ab(?=é)", "+"),
]
# Patterns of the UTF-8 indexed mode, which the engine does not support within
# a text mask (exit 2, "the UTF-8 indexed mode, within a text mask").
REFUSED = ["ab+(?!b)"]
# The text masks (one character each), excluding characters of one and of
# several code units.
MASKS = ["[^|]", "[^é]", "[^ж3]", "[abxé ]", "[^ ]"]
ALPHABET = "abxé|ж3 "


def text():
    rnd = random.Random(7)
    lines = []
    for n in range(300):
        lines.append("".join(rnd.choice(ALPHABET) for _ in range(rnd.randint(0, 40))))
    return "\n".join(lines) + "\n" + "abéxж|ab"      # no line feed at the end


def reference(pattern, replacement, mask, data, lines):
    in_mask = re.compile(mask)
    pieces = data.split("\n") if lines else [data]
    out = []
    for piece in pieces:
        result, run = "", ""
        for ch in piece + "\0":
            if ch != "\0" and in_mask.fullmatch(ch):
                run += ch
                continue
            result += re.sub(pattern, replacement, run) + (ch if ch != "\0" else "")
            run = ""
        out.append(result)
    return "\n".join(out)


def main():
    binary = sys.argv[1]
    # (With -lines, also a text ending with a line feed.  With full Unicode
    # indexing, the index made with the line breaks has a character after an
    # unterminated last line, once written as U+0000.)
    texts = {False: text(), True: text()}
    failures = 0
    cases = 0
    with tempfile.TemporaryDirectory() as tmp:
        paths = {}
        for lines, data in texts.items():
            paths[lines] = os.path.join(tmp, "input%d.txt" % lines)
            with open(paths[lines], "w", encoding="utf-8") as f:
                f.write(data)
        for pattern, replacement in PATTERNS:
            for mask in MASKS:
                for lines, terminated in ((False, False), (True, False), (True, True)):
                    data = texts[lines] + ("\n" if terminated else "")
                    path = paths[lines] + (".lf" if terminated else "")
                    if terminated and not os.path.exists(path):
                        with open(path, "w", encoding="utf-8") as f:
                            f.write(data)
                    args = ["-e", pattern, "-r", replacement, "-mask", mask] + (["-lines"] if lines else [])
                    case = testcase.case_id("masked_replace", args, "terminated" if terminated else "")
                    if not testcase.selected(case):
                        continue
                    own = testcase.run(case, [binary] + args + [path], capture_output=True)
                    full = testcase.run(case, [binary, "-force-unicode-indexing"] + args + [path], capture_output=True)
                    cases += 1
                    what = "%r -r %r -mask %r%s" % (pattern, replacement, mask, " -lines" if lines else "")
                    mode = own.stderr.decode().splitlines()[0] if own.stderr else ""
                    if own.returncode != 0 or full.returncode != 0:
                        failures += 1
                        print("FAIL %s: exit %d / %d: %s %s" % (what, own.returncode, full.returncode,
                                                               own.stderr.decode()[:300], full.stderr.decode()[:300]))
                        continue
                    if mode != "mode: byte":
                        failures += 1
                        print("FAIL %s: not in byte mode (%s)" % (what, mode))
                        continue
                    if own.stdout != full.stdout:
                        failures += 1
                        print("FAIL %s: byte mode and full Unicode indexing differ" % what)
                        continue
                    if "(?" in pattern:
                        continue
                    want = reference(pattern, replacement, mask, data, lines).encode("utf-8")
                    if own.stdout != want:
                        failures += 1
                        got = own.stdout
                        i = next((k for k in range(min(len(got), len(want))) if got[k] != want[k]), min(len(got), len(want)))
                        print("FAIL %s: differs from re.sub at byte %d: got %r, expected %r"
                              % (what, i, got[max(0, i - 20):i + 20], want[max(0, i - 20):i + 20]))
        for pattern in REFUSED:
            case = testcase.case_id("masked_replace", ["-e", pattern], "refused")
            if not testcase.selected(case):
                continue
            run = testcase.run(case, [binary, "-e", pattern, "-mask", "[^|]", paths[False]], capture_output=True)
            cases += 1
            if run.returncode != 2 or b"the UTF-8 indexed mode, within a text mask" not in run.stderr:
                failures += 1
                print("FAIL %r: not refused in the UTF-8 indexed mode: exit %d %s"
                      % (pattern, run.returncode, run.stderr.decode()[:300]))
    if failures:
        print("masked_replace_test: %d of %d cases failed" % (failures, cases))
        sys.exit(1)
    print("masked_replace_test: all %d cases passed%s" % (cases, testcase.left_out()))


if __name__ == "__main__":
    main()
