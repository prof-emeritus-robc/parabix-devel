#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit: ill-formed UTF-8 input (doc/xlit.md §1, §9).  On each path by which xlit
#  applies a transform (a UTF-8 rule pipeline, a direct normalization pipeline,
#  Unicode mode, ICU; with --extended-testing also mixed modes, --lines, the
#  staged and filtered runners), with --input-errors=replace, drop and abort, the
#  output is well-formed and equals the transform of the input corrected as
#  Python corrects it (maximal subparts replaced by U+FFFD, removed, or the text
#  cut before the first).  abort reports the offset of the first subpart and
#  exits with status 4; --report-input-errors reports the count and the first
#  offset; --check-input checks a file or the standard input without a
#  transform.
#
#  xlit_input_errors_test.py <xlit binary> [--extended-testing]

import os
import subprocess
import sys
import tempfile
import unicodedata

BS = chr(92)

# (label, transform, flags, model: the transform of well-formed text in Python, or None:
#  xlit itself on the corrected input)
CASES = [
    ("UTF-8 rules", "Any-Null", [], lambda s: s),
    ("direct", "Any-NFD", [], lambda s: unicodedata.normalize("NFD", s)),
    ("Unicode mode", "Any-Null", ["--utf8-mode=0"], lambda s: s),
    ("ICU", "Any-Null", ["--use-ICU=.*"], lambda s: s),
]
EXTENDED = [
    ("UTF-8 rules", "Cyrillic-Latin", [], None),
    ("direct", "Any-NFC", [], lambda s: unicodedata.normalize("NFC", s)),
    ("UTF-8 rules", "Any-Lower", [], None),
    ("UTF-8 rules", "Hex-Any", [], None),
    ("UTF-8 rules", "Name-Any", [], None),
    ("mixed", "Greek-Latin", [], None),
    ("mixed", "Thai-Latin", [], None),
    ("Unicode first", "ConjoiningJamo-Latin", [], None),
    ("--lines", "Cyrillic-Latin", ["--lines"], None),
    ("--lines", "Any-NFD", ["--lines"], lambda s: unicodedata.normalize("NFD", s)),
    ("Unicode mode", "Greek-Latin", ["--mixed-modes=0"], None),
    ("ICU", "Any-BreakInternal", [], None),
    ("ICU", "Cyrillic-Latin", ["--use-ICU=.*"], None),
    ("staged", "Thai-Latin", ["--native-thai-break=0"], None),
]


def text():
    good = [
        "Привет мир. Γειά σου κόσμε. Café ﬁ ß Å e" + chr(0x301) + ".",
        "สวัสดีครับ ภาษาไทย. " + chr(0x1100) + chr(0x1161) + chr(0x11A8) + " 한국어.",
        BS + "u0041" + BS + "u00E9 " + BS + "N{LATIN SMALL LETTER E WITH ACUTE}.",
        "ΣΟΦΟΣ σοφος. Москва, Россия.",
    ]
    b = [g.encode() for g in good]
    out = b[0] + b"\n"                                   # the first line is well-formed
    out += b[1][:9] + b"\xff" + b[1][9:] + b"\n"         # between Thai characters
    out += "При".encode() + b"\xd0" + "вет".encode() + b" e" + b"\xe2\x82" + chr(0x301).encode() + b"\n"  # truncated; before a mark
    out += b[2] + b"\xed\xa0\x80\xc0\xaf" + b"\n"        # a surrogate, an overlong form
    out += b[3] + b"\x80\xbf" + b"\n"                    # lone continuation bytes
    out += "Σοφ".encode() + b"\xf4\x90\x80\x80" + "ός".encode() + b"\n"  # above 10FFFF, within a word
    out += b"end" + b"\xf0\x9f\x98"                      # truncated at the end
    return out


def first_error(data):
    try:
        data.decode("utf-8")
        return None
    except UnicodeDecodeError as e:
        return e.start


def corrected(data, mode):
    if mode == "replace":
        return data.decode("utf-8", "replace")
    if mode == "drop":
        return data.decode("utf-8", "ignore")
    k = first_error(data)
    return data[:k].decode("utf-8") if k is not None else data.decode("utf-8")


def main():
    xlit = sys.argv[1]
    extended = "--extended-testing" in sys.argv[2:]
    data = text()
    first = first_error(data)
    count = data.decode("utf-8", "replace").count(chr(0xFFFD))
    failures = 0

    def fail(label, msg):
        nonlocal failures
        failures += 1
        print("FAIL %s: %s" % (label, msg))

    def run(args, stdin=None):
        return subprocess.run([xlit] + args, capture_output=True, input=stdin)

    with tempfile.TemporaryDirectory() as tmp:
        src = os.path.join(tmp, "input.txt")
        with open(src, "wb") as f:
            f.write(data)
        refs = {}
        for mode in ("replace", "drop", "abort"):
            refs[mode] = os.path.join(tmp, "corrected-%s.txt" % mode)
            with open(refs[mode], "w", encoding="utf-8") as f:
                f.write(corrected(data, mode))
        abortMessage = "ill-formed UTF-8 at byte %d: the input after it is not processed (--input-errors=abort)" % first

        for label, transform, flags, model in CASES + (EXTENDED if extended else []):
            for mode in ("replace", "drop", "abort"):
                name = "%s %s %s %s" % (label, transform, " ".join(flags), mode)
                r = run(flags + ["--input-errors=" + mode, transform, src])
                err = r.stderr.decode("utf-8", "replace")
                want_status = 4 if mode == "abort" else 0
                if r.returncode != want_status:
                    fail(name, "exit status %d, not %d\n%s" % (r.returncode, want_status, err[-400:]))
                    continue
                if mode == "abort" and abortMessage not in err:
                    fail(name, "no abort report: " + err[-400:])
                try:
                    r.stdout.decode("utf-8")
                except UnicodeDecodeError as e:
                    fail(name, "ill-formed output at byte %d" % e.start)
                    continue
                if model is not None:
                    want = model(corrected(data, mode)).encode()
                else:
                    want = run(flags + [transform, refs[mode]]).stdout
                if r.stdout != want:
                    fail(name, "the output differs from the transform of the corrected input")

        # abort from the standard input: the same report, named (standard input)
        r = run(["--input-errors=abort", "Any-Null"], stdin=data)
        if r.returncode != 4 or r.stdout != corrected(data, "abort").encode() or \
                ("(standard input): " + abortMessage) not in r.stderr.decode("utf-8", "replace"):
            fail("abort from the standard input", "exit status %d: %s" % (r.returncode, r.stderr[-300:]))

        # --report-input-errors
        report = "%d maximal ill-formed UTF-8 subparts, the first at byte %d (%d bytes)" % (count, first, len(data))
        for mode, suffix, status in (("replace", ", replaced by U+FFFD", 0), ("drop", ", dropped", 0), ("abort", "", 4)):
            r = run(["--report-input-errors", "--input-errors=" + mode, "Any-Null", src])
            err = r.stderr.decode("utf-8", "replace")
            if r.returncode != status or (src + ": " + report + suffix + "\n") not in err:
                fail("--report-input-errors " + mode, "exit status %d: %s" % (r.returncode, err[-400:]))
        r = run(["--report-input-errors", "Any-Null", refs["replace"]])
        size = os.path.getsize(refs["replace"])
        if r.returncode != 0 or ("well-formed UTF-8 (%d bytes)" % size) not in r.stderr.decode("utf-8", "replace"):
            fail("--report-input-errors well-formed", r.stderr[-300:])

        # --check-input: a file, the standard input, a well-formed file
        for label, args, stdin, want, status in (
                ("file", [src], None, src + ": " + report + "\n", 4),
                ("standard input", [], data, "(standard input): " + report + "\n", 4),
                ("well-formed", [refs["replace"]], None, refs["replace"] + ": well-formed UTF-8 (%d bytes)\n" % size, 0)):
            r = run(["--check-input"] + args, stdin=stdin)
            if r.returncode != status or r.stdout.decode("utf-8", "replace") != want:
                fail("--check-input " + label, "exit status %d: %s %s" % (r.returncode, r.stdout[-300:], r.stderr[-300:]))

    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
