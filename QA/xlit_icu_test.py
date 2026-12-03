#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit --use-ICU (see tools/ldml/icu_transform.h): a transform xlit does
#  not implement (a rules file with a run within its text, in a group with
#  a before context) is applied by ICU by default, and with --use-ICU=0 is an
#  error (exit status 2); a transform xlit implements (Any-Upper) is applied
#  by ICU where --use-ICU matches its name, with the same result.  A stage
#  ICU applies within a global filter (Any-BreakInternal) sees the text around
#  each run, as ICU does: no break after a mark that begins a run after a
#  character outside the filter.  The built-in ICU applies whenever it is
#  called for (Any-BreakInternal) is planned as implementable, unless
#  --use-ICU=0.  Any-Name is built in (UnicodeNamePipeline), with the same
#  result as ICU's, digits named by words; so is Name-Any (NameAnyPipeline),
#  which matches names more loosely than ICU (see xlit_name_any_test.py), as
#  --use-ICU=Name-Any shows.  --use-ICU is only --use-ICU=0 or --use-ICU=<regex>
#  matching a transform of the run (the transform given or a rules file, by name
#  or path, or a transform its rules invoke): a bare --use-ICU (which once took
#  the next argument as its pattern, selecting nothing), an empty or invalid
#  pattern, or one that matches nothing is an argument error (exit status 1).
#  Skipped (passing) if xlit is built without ICU.
#
#  xlit_icu_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile

from xlit_test_mode import EXTENDED

RULES = "a b+ c → X ;\nq { b → Z ;\nb → Y ;\n"
BREAKS = ":: [\u0e01-\u0e5b] ;\n:: Any-BreakInternal ;\n\u0e1e → p ;\n"

# (arguments, input, expected output, or None for exit status 2, or an int for that exit status)
CASES = [
    (["Any-Name"], "a\u00df", "\\N{LATIN SMALL LETTER A}\\N{LATIN SMALL LETTER SHARP S}"),
    (["--use-ICU=0", "Any-Name"], "a\u00df09",
     "\\N{LATIN SMALL LETTER A}\\N{LATIN SMALL LETTER SHARP S}\\N{DIGIT ZERO}\\N{DIGIT NINE}"),
    (["--use-ICU=0", "Name-Any"], "\\N{LATIN SMALL LETTER SHARP S}", "\u00df"),
    (["Name-Any"], "\\N{CJK UNIFIED IDEOGRAPH-0041}", "A"),
    (["--use-ICU=Name-Any", "Name-Any"], "\\N{CJK UNIFIED IDEOGRAPH-0041}", "\\N{CJK UNIFIED IDEOGRAPH-0041}"),
    (["Any-Upper"], "a\u00df", "ASS"),
    (["--use-ICU=Any-Upp.*", "Any-Upper"], "a\u00df", "ASS"),
    (["--rules-file={rules}"], "abbc abd", "X aYd"),
    (["--use-ICU=0", "--rules-file={rules}"], "abbc abd", None),
    (["--plan", "Any-Name"], "", "Any-Name (built-in): implementable\n"
     "  mode: UTF-8\n"),
    (["--plan", "Name-Any"], "", "Name-Any (built-in): implementable\n"
     "  mode: UTF-8\n"),
    (["--use-ICU=0", "--plan", "Any-BreakInternal"], "", None),
    (["Name-Any"], "\\N{LATIN SMALL LETTER SHARP S}", "\u00df"),
    (["--rules-file={breaks}"], "a\u0e35\u0e1e", "a\u0e35p"),
    (["--rules-file={breaks}"], "\u0e35\u0e1e", "\u0e35 p"),
    (["--rules-file={breaks}"], "1\u0e35\u0e1e \u0e35\u0e1e", "1\u0e35p \u0e35 p"),
    (["--use-ICU", "Any-Upper"], "a", 1),
    (["--use-ICU", "--plan", "Any-Upper"], "", 1),
    (["--use-ICU=", "Any-Upper"], "a", 1),
    (["--use-ICU=[", "Any-Upper"], "a", 1),
    (["--use-ICU=Any-Lower", "Any-Upper"], "a", 1),
    (["--use-ICU=Any-Lower", "--rules-file={rules}"], "abbc abd", 1),
    (["--use-ICU=.*rules.txt", "--rules-file={rules}"], "abbc abd", "X aYd"),
    (["--use-ICU=Any-BreakInternal", "--rules-file={breaks}"], "\u0e35\u0e1e", "\u0e35 p"),
]


def main():
    xlit = sys.argv[1]
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        rules = os.path.join(tmp, "rules.txt")
        with open(rules, "w", encoding="utf-8") as f:
            f.write(RULES)
        breaks = os.path.join(tmp, "breaks.txt")
        with open(breaks, "w", encoding="utf-8") as f:
            f.write(BREAKS)
        input = os.path.join(tmp, "input.txt")
        probe = subprocess.run([xlit, "Any-BreakInternal", os.devnull], capture_output=True)
        if b"built without ICU" in probe.stderr:
            print("SKIP: xlit is built without ICU")
            return 0
        for args, text, want in CASES:
            with open(input, "w", encoding="utf-8") as f:
                f.write(text)
            argv = [xlit] + [a.format(rules=rules, breaks=breaks) for a in args] + [input]
            run = subprocess.run(argv, capture_output=True)
            got = run.stdout.decode("utf-8", "replace")
            if isinstance(want, int):
                if run.returncode != want:
                    failures += 1
                    print("FAIL %s: want exit status %d, got %d (%r)" % (" ".join(args), want, run.returncode, got))
            elif want is None:
                if run.returncode != 2:
                    failures += 1
                    print("FAIL %s: want exit status 2, got %d (%r)" % (" ".join(args), run.returncode, got))
            elif run.returncode != 0 or got != want:
                failures += 1
                print("FAIL %s:\n  want %r\n  got  %r\n%s" % (" ".join(args), want, got, run.stderr.decode("utf-8", "replace")))
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
