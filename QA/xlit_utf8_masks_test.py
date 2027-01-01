#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: the UTF-8 mask convention (doc/xlit.md §4):
#  in UTF-8 mode, every mask gives all the bytes of a character the same bit.
#  The output must equal Unicode mode's (--utf8-mode=0).  The cases change the masks in each way
#  UTF-8 mode does: a filter's mask (utf8Mask), character maps that change the
#  number of bytes (1 to 2, 2 to 1, 1 to 4, one character to two) before and
#  after a capture rule applied in a Unicode segment (the masks decoded and
#  spread back), and a DivCode group of string rules on the bytes, with
#  characters of one to four bytes outside the filter, as a text and with
#  --lines (the regions' mask), and Any-Remove deleting characters of two and
#  four bytes within a filter.
#
#  xlit_utf8_masks_test.py <xlit binary> [--extended-testing]

import os
import random
import subprocess
import sys
import tempfile

RULES = {
    # Character maps in UTF-8 mode on both sides of a capture rule in a Unicode segment
    # (a capture rule that is not a string rule: MultipleCaptureMultipleReplacement, in Unicode mode)
    "segment": ":: [abcéxß] ;\nc → ç ;\né → e ;\nx → \\U0001D535 ;\nß → ss ;\n:: Null ;\n([ab]) ç ([ab]) → $2 ç $1 ;\n"
               ":: Null ;\nç → c ;\nb → \\U0001D535 ;\n",
    "divcode": ":: [abcü] ;\nab → X ;\nbc } a → Y ;\nü → u ;\n",
    # Any-Remove (UTF8PipelineBuilder::remove) within a filter, then a character map
    "remove": ":: [abcéü中😀] ;\n:: [é😀] Remove ;\nü → u ;\nb → 中 ;\n",
}
ALPHABET = "aéxßbcüq中😀 "


def main():
    xlit = sys.argv[1]
    rnd = random.Random(5)
    text = "\n".join("".join(rnd.choice(ALPHABET) for _ in range(rnd.randint(0, 30))) for _ in range(60)) + "\n"
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        path = os.path.join(tmp, "input.txt")
        with open(path, "w", encoding="utf-8") as f:
            f.write(text)
        for name, rules in RULES.items():
            rp = os.path.join(tmp, name + ".rules")
            with open(rp, "w", encoding="utf-8") as f:
                f.write(rules)
            for lines in ([], ["--lines"]):
                args = lines + ["--rules-file=" + rp, path]
                utf8 = subprocess.run([xlit] + args, capture_output=True)
                label = name + (" --lines" if lines else "")
                unicode = subprocess.run([xlit, "--utf8-mode=0"] + args, capture_output=True)
                if utf8.returncode != 0 or unicode.returncode != 0:
                    failures += 1
                    print("FAIL %s: exit status %d (Unicode mode %d)\n%s"
                          % (label, utf8.returncode, unicode.returncode, utf8.stderr.decode("utf-8", "replace")[-600:]))
                elif utf8.stdout != unicode.stdout:
                    failures += 1
                    print("FAIL %s: the output differs from Unicode mode's" % label)
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
