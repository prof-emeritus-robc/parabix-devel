#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  Regions reversed in place (kernel::RegionReversal, see region_reversal.cpp),
#  compared with Python: each maximal run of characters other than barriers
#  (line breaks, unless -noregions, and the characters given by -b) reversed.
#  Regions longer than --reverse-region-limit must be reported as errors, or
#  (-truncate) have only their final limit characters reversed, the characters
#  before them becoming U+0000.

import os
import random
import subprocess
import sys
import tempfile
from concurrent.futures import ThreadPoolExecutor

SHORT = (
    "the cat sat on the mat\n"
    "café crème, brûlée; naïve\n"
    "\n"
    "ψ@ω. 日本語のテキスト 𝔘𝔫𝔦𝔠𝔬𝔡𝔢\n"
    "a\n"
    "no final line break"
)


def long_text():
    # Lines of up to 900 characters (many blocks, regions across the strides
    # and segments of the pipeline), with words of up to 30 characters.
    rng = random.Random(9)
    alphabet = "abcdefghijklmnopqrstuvwxyzéψ日𝔘"
    lines = []
    for _ in range(400):
        words, n = [], rng.randint(0, 900)
        while sum(len(w) + 1 for w in words) < n:
            words.append("".join(rng.choice(alphabet) for _ in range(rng.randint(1, 30))))
        lines.append(" ".join(words)[:n])
    return "\n".join(lines) + "\n"


def expected(text, barriers, truncate=None):
    out, region = [], []
    def flush():
        if truncate is not None and len(region) > truncate:
            out.extend("\0" * (len(region) - truncate))
            out.extend(reversed(region[len(region) - truncate:]))
        else:
            out.extend(reversed(region))
    for c in text:
        if c in barriers:
            flush()
            region = []
            out.append(c)
        else:
            region.append(c)
    flush()
    return "".join(out)


def overlong_text():
    # Regions of up to 20000 characters (across segments), and short ones.
    rng = random.Random(5)
    alphabet = "abcdefghijklmnopqrstuvwxyzéψ日𝔘"
    lines = []
    for n in (20000, 3, 1001, 1000, 999, 0, 5000, 2047, 2048, 7):
        lines.append("".join(rng.choice(alphabet) for _ in range(n)))
    return "\n".join(lines)


def main():
    binary = sys.argv[1]
    texts = {"short": SHORT, "long": long_text(), "toolong": "x" * 1200 + "\nab\n", "overlong": overlong_text()}
    # (text, -b, -noregions, limit, an expected error[, -truncate])
    cases = [
        ("short", "", False, None, None),
        ("short", " ,;", False, None, None),
        ("short", " ", True, None, None),
        ("long", "", False, None, None),
        ("long", " ", False, 40, None),
        ("long", " ", True, 64, None),        # words joined across line breaks
        # Regions of a few characters, of up to 12 or so reversed together, among
        # longer ones, and limits on them.
        ("long", " aeinrst", False, None, None),
        ("long", " abcdefghijklmnop", True, None, None),
        ("long", " bdfhjlnprtvxz", False, 64, None),
        ("long", " abcdefghijklmnop", True, 3, "reverse-region-limit"),
        ("long", " abcdefghijklmnop", True, 3, None, True),
        ("long", " aeinrst", False, 5, None, True),
        ("toolong", "", False, None, "reverse-region-limit"),
        ("toolong", "", False, 1200, None),
        ("long", "", False, 500, "reverse-region-limit"),
        ("toolong", "", False, None, None, True),
        ("long", "", False, 500, None, True),
        ("long", " ", True, 64, None, True),
        ("overlong", "", False, None, None, True),
        ("overlong", "", False, 300, None, True),
        ("overlong", "", False, 1500, None, True),
    ]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        paths = {}
        for name, text in texts.items():
            paths[name] = os.path.join(tmp, name + ".txt")
            with open(paths[name], "w", encoding="utf-8") as f:
                f.write(text)
        argvs = []
        for name, b, noregions, limit, _, *truncate in cases:
            argv = [binary, paths[name]]
            if truncate:
                argv.append("-truncate")
            if b:
                argv.append("-b=" + b)
            if noregions:
                argv.append("-noregions")
            if limit is not None:
                argv.append("--reverse-region-limit=%d" % limit)
            argvs.append(argv)
        with ThreadPoolExecutor(max_workers=3) as pool:
            runs = list(pool.map(lambda argv: subprocess.run(argv, capture_output=True), argvs))
        for (name, b, noregions, limit, error, *truncate), run in zip(cases, runs):
            label = "%s -b=%r%s limit %s%s" % (name, b, " -noregions" if noregions else "", limit,
                                                " -truncate" if truncate else "")
            if error:
                if run.returncode == 0 or error not in run.stderr.decode("utf-8", "replace"):
                    failures += 1
                    print("FAIL %s: expected an error with %r, got exit %d" % (label, error, run.returncode))
                continue
            barriers = set(b) | (set() if noregions else {"\n"})
            want = expected(texts[name], barriers, (1000 if limit is None else limit) if truncate else None)
            got = run.stdout.decode("utf-8", "replace")
            if run.returncode != 0 or got != want:
                failures += 1
                i = next((k for k in range(min(len(got), len(want))) if got[k] != want[k]), min(len(got), len(want)))
                print("FAIL %s: exit %d, first difference at character %d: got %r, expected %r\n%s"
                      % (label, run.returncode, i, got[i:i + 20], want[i:i + 20], run.stderr.decode()[:300]))
    if failures:
        sys.exit(1)
    print("region_reversal_test: all tests passed")


if __name__ == "__main__":
    main()
