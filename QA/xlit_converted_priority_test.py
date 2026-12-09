#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: before contexts matched against the converted text in groups with
#  rules left to priority (ldml::TransformStep::stringPriority and
#  subgroupPriority; doc/xlit.md §5.2, issue #35).  In it-ja and it-am the
#  single-character subgroups yield to string rules (tz [u] → ッツ), and the
#  rules [:^Letter:] { sa → サ and sa → ザ yield to sa } nt[ao] → サ.  The group
#  is applied by one correction kernel with all its rules, the yields tested in
#  the kernel (exactFusedYields): a deleted combining mark or apostrophe is seen
#  through (àsa → アザ, not アサ), and ッ { cia → チャ sees the ッ written by
#  cc → ッ (faccia → ファッチャ).  No warning that a before context is matched
#  against the text itself.  it-am by default; it-ja (8 s to compile cold),
#  and it-ja with --fused-priority=0 (which must fall back with a warning),
#  with --extended-testing.
#  The expected results are ICU's (xlit --use-ICU=.*).
#
#  xlit_converted_priority_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

LINES = ["a\u0300sa", "àsa", "a'sa", "èsè", "pési", "rèsio", "faccia", "goccia", "santo", "sasso", "l'asino", "tzu sssa"]

EXPECTED = {
    "it-am": ["አዛ", "አዛ", "አዛ", "ዔዜ", "ፔዚ", "ሬዚዖ", "ፋቻ", "ጎቻ", "ሣንቶ", "ሣሦ", "ላዚኖ", "ፁ ~ሣ"],
    "it-ja": ["アザ", "アザ", "アザ", "エゼ", "ペジ", "レジオ", "ファッチャ", "ゴッチャ", "サント", "サッソ", "ラジノ", "ッツ・ッ~ッサ"],
}

WARNING = "a before context matched against the text itself"


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        input_path = os.path.join(tmp, "input.txt")
        with open(input_path, "w", encoding="utf-8") as f:
            f.write("".join(line + "\n" for line in LINES))
        runs = [("it-am", [])]
        if EXTENDED:
            runs += [("it-ja", []), ("it-ja", ["--fused-priority=0"])]
        for transform, config in runs:
            what = " ".join([transform] + config)
            r = subprocess.run([xlit, "--use-ICU=0"] + config + [transform, input_path], capture_output=True)
            if r.returncode != 0:
                failures += 1
                print("FAIL %s: exit %d: %s" % (what, r.returncode, r.stderr.decode("utf-8", "replace")[:300]))
                continue
            stderr = r.stderr.decode("utf-8", "replace")
            if config:
                #  (The yields not tested in the kernel: the contexts matched
                #  against the text itself, not silently.)
                if WARNING not in stderr:
                    failures += 1
                    print("FAIL %s: no warning that a before context is matched against the text itself" % what)
                continue
            if WARNING in stderr:
                failures += 1
                print("FAIL %s: %s" % (what, stderr.strip()[:300]))
            got = r.stdout.decode("utf-8").split("\n")
            for line, want, have in zip(LINES, EXPECTED[transform], got):
                if have != want:
                    failures += 1
                    print("FAIL %s: %r gives %r, expected %r" % (what, line, have, want))
    print("xlit_converted_priority_test: %s" % ("%d failures" % failures if failures else "all passed"))
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
