#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit Name-Any (kernel::NameAnyPipeline): each escape \N{name} replaced by
#  the character named, in UTF-8 mode (the default), in Unicode mode
#  (--utf8-mode=0) and with --lines, with the same results.  Names are matched
#  loosely (UAX #44 LM2: case, whitespace, underscores and medial hyphens
#  ignored), and the output is always a character the name denotes, or the
#  escape unchanged.
#
#  ICU's Name-Any is a comparison, not the specification.  The documented
#  differences (ICU 78, uconv -x Name-Any, leaves these unchanged) are marked
#  "ICU: unchanged":
#   - LM2 loose matching (underscores, no spaces, medial hyphens as spaces);
#   - an algorithmic prefix with a value outside its range, or with leading
#     zeros; any prefix in algorithmic form (FOO-0041), after the Name
#     property (WHITE SMILING-FACE is U+263A, not U+FACE);
#   - the code point labels <private-use-...> and <reserved-...>;
#   - any other label <...-HHHH> (4 to 6 hexadecimal digits), as the code
#     point (ICU reads its own <private use area-...> and <unassigned-...>,
#     the latter only for code points unassigned in its Unicode version);
#   - whitespace (a line break) within a name, but for --lines, where an
#     escape does not span lines;
#   - the name aliases (Name_Alias, all of them: LINE FEED, LF, BYTE ORDER
#     MARK, the corrections of names, ...).
#  Escapes longer than kernel::NameLookupLimit (256 bytes) are left unchanged.
#
#  xlit_name_any_test.py <xlit binary>

import os
import subprocess
import sys
import tempfile

# (input, expected output), each on one line.
CASES = [
    ("\\N{LATIN CAPITAL LETTER A}", "A"),
    ("\\N{latin small letter a}", "a"),
    ("\\N{  LATIN   SMALL LETTER A  }", "a"),
    ("\\N {LATIN SMALL LETTER A}", "a"),
    ("\\N{latin\tsmall letter b}", "b"),
    ("\\N{DIGIT ZERO}", "0"),
    ("\\N{CJK UNIFIED IDEOGRAPH-4E00}", "\u4e00"),
    ("\\N{CJK UNIFIED IDEOGRAPH-4e00}", "\u4e00"),
    ("\\N{HANGUL SYLLABLE GAG}", "\uac01"),
    ("\\N{<control-0009>}", "\t"),
    ("\\N{<CONTROL-0009>}", "\t"),
    ("\\N{<noncharacter-FFFE>}", "\ufffe"),
    ("\\N{BRAILLE PATTERN DOTS-12}", "\u2803"),
    ("\\N{BRAILLE PATTERN DOTS-1234}", "\u280f"),
    ("\\N{HANGUL JUNGSEONG O-E}", "\u1180"),
    ("\\N{HANGUL JUNGSEONG OE}", "\u116c"),
    ("\\N{TANGUT IDEOGRAPH-17000}", "\U00017000"),
    ("\\N{EGYPTIAN HIEROGLYPH-13460}", "\U00013460"),
    ("\\N{EGYPTIAN HIEROGLYPH A001}", "\U00013000"),
    ("\\N{ZERO WIDTH SPACE}", "\u200b"),
    ("\\N{SPACE}\\N{HYPHEN-MINUS}", " -"),
    ("\\N{LATIN SMALL\\N{LATIN SMALL LETTER B}", "\\N{LATIN SMALL" + "b"),
    ("\\N{NO SUCH NAME}", "\\N{NO SUCH NAME}"),
    ("\\N{LATIN SMALL LETTER A", "\\N{LATIN SMALL LETTER A"),
    ("\\N{LATIN SMALL LETTER \u00e0}", "\\N{LATIN SMALL LETTER \u00e0}"),
    ("\\N{CJK UNIFIED IDEOGRAPH-D800}", "\\N{CJK UNIFIED IDEOGRAPH-D800}"),
    ("\\N{<surrogate-D800>}", "\\N{<surrogate-D800>}"),
    ("\\N{FOO-110000}", "\\N{FOO-110000}"),
    ("\\N{" + " " * 256 + "SPACE}", "\\N{" + " " * 256 + "SPACE}"),
    # The documented differences (ICU: unchanged).
    ("\\N{LATIN_SMALL_LETTER_A}", "a"),
    ("\\N{LATINSMALLLETTERA}", "a"),
    ("\\N{latin-small letter-sharp s}", "\u00df"),
    ("\\N{CJK UNIFIED IDEOGRAPH-0041}", "A"),
    ("\\N{CJK UNIFIED IDEOGRAPH-04E00}", "\u4e00"),
    ("\\N{FOO-0041}", "A"),
    ("\\N{EGYPTIAN HIEROGLYPH-A001}", "\U00013000"),
    ("\\N{WHITE SMILING-FACE}", "\u263a"),
    ("\\N{<private-use-E000>}", "\ue000"),
    ("\\N{<reserved-0378>}", "\u0378"),
    ("\\N{< control - 0009 >}", "\t"),
    ("\\N{BYTE ORDER MARK}", "\ufeff"),
    ("\\N{BOM}\\N{zwnbsp}", "\ufeff\ufeff"),
    ("\\N{CHARACTER TABULATION}\\N{HT}\\N{TAB}", "\t\t\t"),
    ("\\N{TIBETAN MARK BKA- SHOG GI MGO RGYAN}", "\u0fd0"),
    ("\\N{LINE FEED}", "\n"),
    ("\\N{end of line}", "\n"),
    # ICU's code point labels (as ICU 78 reads them too), and any other label
    # '<', anything, '-', 4 to 6 hexadecimal digits, '>' (ICU: unchanged, below).
    ("\\N{<private use area-E000>}", "\ue000"),
    ("\\N{<private use area-F0000>}", "\U000f0000"),
    ("\\N{<unassigned-0378>}", "\u0378"),
    ("\\N{<private use area-D800>}", "\\N{<private use area-D800>}"),
    ("\\N{<unassigned-110000>}", "\\N{<unassigned-110000>}"),
    ("\\N{<private use area-41>}", "\\N{<private use area-41>}"),
    ("\\N{<UNASSIGNED-0558>}", "\u0558"),
    # (ICU 79: unchanged, U+0558 being assigned in Unicode 18)
    ("\\N{<any_thing-0041>}", "A"),
    # (ICU: unchanged)
    ("\\N{< some label - 00e9 >}", "\u00e9"),
    # (ICU: unchanged)
]

# Filtered (rules file text, input, expected): an escape is decoded only
# within a run of the filter's characters.
FILTERED = [
    (":: [^x] Name-Any ;\n", "\\N{LATIN SMALL LETTER A}x\\N{SPA x CE}y\\N{SPACE}", "ax\\N{SPA x CE}y "),
]

# A line break within a name: whitespace (ICU: unchanged), but with --lines,
# where the escape would span lines, unchanged.
MULTILINE = ("\\N{DIGIT\nONE}\\N{LATIN SMALL LETTER B}\n", "1b\n", "\\N{DIGIT\nONE}b\n")


def run(xlit, args, text, tmp):
    path = os.path.join(tmp, "input.txt")
    with open(path, "w", encoding="utf-8") as f:
        f.write(text)
    r = subprocess.run([xlit] + args + [path], capture_output=True)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def main():
    xlit = sys.argv[1]
    failures = 0

    def check(label, args, text, want, tmp):
        nonlocal failures
        code, got, err = run(xlit, args, text, tmp)
        if code != 0 or got != want:
            failures += 1
            print("FAIL %s %s:\n  input %r\n  want  %r\n  got   %r\n%s" % (label, " ".join(args), text, want, got, err[-300:]))

    with tempfile.TemporaryDirectory() as tmp:
        text = "".join(c[0] + "\n" for c in CASES)
        want = "".join(c[1] + "\n" for c in CASES)
        for args in (["Name-Any"], ["--utf8-mode=0", "Name-Any"], ["--lines", "Name-Any"]):
            check("cases", args, text, want, tmp)
        for rules, text, want in FILTERED:
            path = os.path.join(tmp, "rules.txt")
            with open(path, "w", encoding="utf-8") as f:
                f.write(rules)
            for mode in ([], ["--utf8-mode=0"]):
                check("filtered", mode + ["--rules-file=" + path], text, want, tmp)
        text, whole, lines = MULTILINE
        for mode in ([], ["--utf8-mode=0"]):
            check("multiline", mode + ["Name-Any"], text, whole, tmp)
        check("multiline", ["--lines", "Name-Any"], text, lines, tmp)
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
