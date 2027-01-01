#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  The grapheme cluster index (see grapheme_index.cpp), for texts put together from
#  known clusters, so that what is expected needs no other implementation of the rules
#  (greptest.xml has the cases of the UCD for the rules themselves).  The texts have:
#    - clusters across the ends of blocks and segments, and longer than a block;
#    - regional indicators in pairs and alone;
#    - region edges within what would be one cluster of the whole text.
#  The index from the 21-bit basis and the one from shared codes are both checked.

import os
import random
import subprocess
import sys
import tempfile

# Items of one or more clusters.  None begins with a character that extends the one
# before, and no regional indicator can be next to one of another item.
ITEMS = [["a"], ["x"], [" "], ["é"], ["日"], ["e\u0301"], ["a\u0323\u0301"],
         ["\U0001F1E8\U0001F1E6", "x"], ["\U0001F1E8\U0001F1E6", "\U0001F1EB\U0001F1F7", "\U0001F1E8", "a"],
         ["\U0001F468\u200D\U0001F469\u200D\U0001F467"], ["\U0001F44D\U0001F3FD"],
         ["\u0915\u094D\u0937\u093F"], ["\u1100\u1161\u11A8"], ["\uAC00\u11A8"], ["\u0600\u0661"]]


def items(rng, count):
    return [cluster for _ in range(count) for cluster in rng.choice(ITEMS)]


def whole(rng):
    """No regions: the text begins with a mark and ends within a run of them."""
    clusters = ["\u0301"] + items(rng, 9000) + ["a" + "\u0301" * 1500] + items(rng, 300)
    clusters += ["\r\n", "\u0301", "\r", "\u0301", "\n", "e\u0301\u0301"]
    return "".join(clusters), index(clusters)


def lines(rng):
    """Lines: a CR before the line feed is a cluster, and the last line has no line feed:
    its follow is the position after the text."""
    clusters = []
    for _ in range(400):
        clusters += rng.choice([[], ["\u0301"]]) + items(rng, rng.randint(0, 30)) + rng.choice([[], ["\r"]]) + ["\n"]
    clusters += ["a", "e\u0301"]
    return "".join(clusters), index(clusters) + [True]


def fields(rng):
    """Fields between [ and ], each beginning with what would extend the [, or the
    regional indicator before it.  What is between the fields isn't checked (None)."""
    text, expected = "", []
    for _ in range(600):
        content = rng.choice([[], ["\u0301"], ["\U0001F1EB\U0001F1F7", "x"]]) + items(rng, rng.randint(0, 12))
        between = rng.choice(["", "\u0301", "\U0001F1E8", "ab"])
        text += between + "[" + "".join(content) + "]"
        expected += [None] * len(between) + [True] + index(content) + [True]
    return text, expected


def index(clusters):
    return [last for c in clusters for last in [False] * (len(c) - 1) + [True]]


CASES = [("none", whole, []), ("lines", lines, ["-BlockSize=128"]), ("fields", fields, ["-segment-size=512"])]


def main():
    binary = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for regions, make, flags in CASES:
            text, expected = make(random.Random(1))
            path = os.path.join(tmp, regions)
            with open(path, "w", encoding="utf-8", newline="") as f:
                f.write(text)
            proc = subprocess.run([binary, "--regions=" + regions, *flags, path], capture_output=True)
            marks = proc.stdout
            error = None
            if proc.returncode != 0:
                error = "exit %d: %s" % (proc.returncode, proc.stderr.decode(errors="replace")[:300])
            elif len(marks) != len(expected):
                error = "%d positions, not %d" % (len(marks), len(expected))
            else:
                wrong = [i for i, e in enumerate(expected) if e is not None and marks[i] != (3 if e else 0)]
                if wrong:
                    i = wrong[0]
                    error = "%d positions are wrong, the first %d (%s): %d, not %s" % (
                        len(wrong), i, ascii(text[max(0, i - 4):i + 4]), marks[i], 3 if expected[i] else 0)
            if error:
                failures += 1
                print("FAIL regions=%s %s: %s" % (regions, " ".join(flags), error))
    print("grapheme_index_test: %d texts, %d failures" % (len(CASES), failures))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
