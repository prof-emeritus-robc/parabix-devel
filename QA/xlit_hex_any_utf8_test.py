#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit Hex-Any/C and Hex-Any/Java in UTF-8 mode (kernel::HexAnyUTF8Decode and
#  HexAnyUTF8Surrogates): the escapes \uXXXX (and \UXXXXXXXX for /C) decoded.
#  The results are those of a model of the transform below, with text with the
#  escapes of any value, in all the values of --utf8-errors the UTF-8 mode
#  implements (abort-on-error is applied in Unicode mode, see below), within a
#  filter, and with --lines; the escapes of the values that are not bad input
#  also equal Unicode mode's (--utf8-mode=0) and ICU's.
#
#  Bad input (a deliberate difference from ICU, see "Planned differences from
#  ICU" in doc/ICU-uconv-CLDR-issues.md): an escape of a value beyond U+10FFFF,
#  and a surrogate not part of a pair (a high one followed at once by a low
#  one), are treated as ill-formed UTF-8 is, by --utf8-errors: replaced by
#  U+FFFD (the default), or dropped.
#
#  xlit_hex_any_utf8_test.py <xlit binary>

import os
import random
import re
import subprocess
import sys
import tempfile

ESC = re.compile(r"\\u[0-9A-Fa-f]{4}|\\U[0-9A-Fa-f]{8}")


def model(text, forms, replace):
    """The text with the escapes decoded, as the transform says."""
    items = []          # (kind, value): text, a surrogate (its value), bad
    pos = 0
    pattern = ESC if forms == "C" else re.compile(r"\\u[0-9A-Fa-f]{4}")
    for m in pattern.finditer(text):
        if m.start() > pos:
            items.append(("text", text[pos:m.start()]))
        value = int(m.group()[2:], 16)
        if value > 0x10FFFF:
            if replace:
                items.append(("text", "\ufffd"))
        elif 0xD800 <= value <= 0xDFFF:
            items.append(("sur", value))
        else:
            items.append(("text", chr(value)))
        pos = m.end()
    if pos < len(text):
        items.append(("text", text[pos:]))
    out = ""
    i = 0
    while i < len(items):
        kind, value = items[i]
        if kind == "text":
            out += value
        elif value < 0xDC00 and i + 1 < len(items) and items[i + 1][0] == "sur" and items[i + 1][1] >= 0xDC00:
            out += chr(0x10000 + ((value - 0xD800) << 10) + (items[i + 1][1] - 0xDC00))
            i += 1
        elif replace:
            out += "\ufffd"
        i += 1
    return out


def run(xlit, args, text, tmp):
    path = os.path.join(tmp, "input.txt")
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    r = subprocess.run([xlit, "-compile-threads=12"] + args + [path], capture_output=True)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def hexs(v, n, rng):
    s = "%0*x" % (n, v)
    return s.upper() if rng.random() < 0.5 else s


def random_line(rng, bad):
    parts = []
    for _ in range(rng.randint(1, 12)):
        k = rng.randint(0, 9)
        if k == 0:
            v = rng.choice([1, 0x41, 0x7F, 0x80, 0x7FF, 0x800, 0xFFFF]) if rng.random() < 0.5 else rng.randint(1, 0xFFFF)
            if not bad and 0xD800 <= v <= 0xDFFF:
                v = 0x4E2D
            parts.append("\\u" + hexs(v, 4, rng))
        elif k == 1:
            v = rng.choice([0x10000, 0x10FFFF, 0xFFFFF]) if rng.random() < 0.3 else rng.randint(0x10000, 0x10FFFF)
            parts.append("\\U" + hexs(v, 8, rng))
        elif k == 2:
            v = rng.randint(1, 0x10FFFF)
            if not bad and 0xD800 <= v <= 0xDFFF:
                v = 0x41
            parts.append("\\U" + hexs(v, 8, rng))
        elif k == 3:
            hi, lo = rng.randint(0xD800, 0xDBFF), rng.randint(0xDC00, 0xDFFF)
            form = rng.choice(["uu", "uU", "Uu", "UU"])
            parts.append(("\\u" + hexs(hi, 4, rng)) if form[0] == "u" else ("\\U" + hexs(hi, 8, rng)))
            parts.append(("\\u" + hexs(lo, 4, rng)) if form[1] == "u" else ("\\U" + hexs(lo, 8, rng)))
        elif k == 4 and bad:
            parts.append("\\U" + hexs(rng.randint(0x110000, 0xFFFFFFFF), 8, rng))
        elif k == 5 and bad:
            v = rng.randint(0xD800, 0xDFFF)
            parts.append("\\u" + hexs(v, 4, rng))
        elif k == 6:
            parts.append(rng.choice(["\\u12-", "\\U1234567-", "\\x41", "\\\\u0041", "\\uZZZZ", "\\", "u0041"]))
        else:
            parts.append(rng.choice(["abc ", "\u00e9", "\u4e2d\u6587", "\U0001f600", " ", "x", "-"]))
    return "".join(parts)


def main():
    xlit = sys.argv[1]
    failures = 0
    rng = random.Random(20261201)

    def check(label, args, text, want, tmp):
        nonlocal failures
        code, got, err = run(xlit, args, text, tmp)
        if code != 0 or got != want:
            failures += 1
            print("FAIL %s %s:\n  input %r\n  want  %r\n  got   %r\n%s" % (label, " ".join(args), text, want, got, err[-300:]))

    with tempfile.TemporaryDirectory() as tmp:
        fixed = [
            ("\\u0041\\u00e9\\u4E2D\\U0001F600", "A\u00e9\u4e2d\U0001f600"),
            ("\\uD83D\\uDE00", "\U0001f600"),
            ("\\uD83D\\U0000DE00", "\U0001f600"),
            ("\\U0000D83D\\U0000DE00", "\U0001f600"),
            ("\\U0010FFFF", "\U0010ffff"),
            ("\\u00411\\U000000411", "A1A1"),
            ("\\\\u0041", "\\A"),
            ("\\u004 \\U0000004 \\uZZZZ \\x0041", "\\u004 \\U0000004 \\uZZZZ \\x0041"),
        ]
        text = "".join(c[0] + "\n" for c in fixed)
        want = "".join(c[1] + "\n" for c in fixed)
        for args in (["Hex-Any/C"], ["--lines", "Hex-Any/C"], ["--utf8-mode=0", "Hex-Any/C"]):
            check("fixed", args, text, want, tmp)
        # Java: only \uXXXX
        check("java", ["Hex-Any/Java"], "\\u0041\\U00000041\\uD83D\\uDE00", "A\\U00000041\U0001f600\n".rstrip("\n"), tmp)
        # Bad input, by --utf8-errors.
        bad = "\\U00110000a\\uD83D b\\uDE00 c\\uD83D\\U00110000\\uDE00 d\\uDE00\\uD83D"
        for errors, replace in (("use-replacement-char", True), ("drop-bad-characters", False)):
            check("bad " + errors, ["--utf8-errors=" + errors, "Hex-Any/C"], bad, model(bad, "C", replace), tmp)
        # Java: a \U escape is text, so the surrogates around one are isolated.
        bad_java = "\\uD83D\\U0000DE00 a\\uDE00 b\\uD83D\\uDE00 c\\U00110000"
        for errors, replace in (("use-replacement-char", True), ("drop-bad-characters", False)):
            want = ("\ufffd" if replace else "") + "\\U0000DE00 a" + ("\ufffd" if replace else "") + \
                " b\U0001f600 c\\U00110000"
            assert want == model(bad_java, "J", replace)
            check("bad java " + errors, ["--utf8-errors=" + errors, "Hex-Any/Java"], bad_java, want, tmp)
        # (In abort-on-error mode, the transform is applied in Unicode mode.)
        # Random lines, by the model, in each mode.
        for errors, replace in (("use-replacement-char", True), ("drop-bad-characters", False)):
            lines = [random_line(rng, True) for _ in range(400)]
            text = "\n".join(lines) + "\n"
            for forms, name in (("C", "Hex-Any/C"), ("J", "Hex-Any/Java")):
                want = "\n".join(model(l, forms, replace) for l in lines) + "\n"
                check("random " + name + " " + errors, ["--utf8-errors=" + errors, name], text, want, tmp)
                check("random lines " + name + " " + errors, ["--lines", "--utf8-errors=" + errors, name], text, want, tmp)
        # Without bad input, as Unicode mode does.
        lines = [random_line(rng, False) for _ in range(400)]
        text = "\n".join(lines) + "\n"
        code, uni, err = run(xlit, ["--utf8-mode=0", "Hex-Any/C"], text, tmp)
        want = "\n".join(model(l, "C", True) for l in lines) + "\n"
        check("random good", ["Hex-Any/C"], text, uni, tmp)
        if uni != want:
            failures += 1
            print("FAIL random good: Unicode mode differs from the model")
        # A filter: an escape is decoded only if all of it is within the filter.
        for rules, text, want in [
            (":: [^x] Hex-Any/C ;\n", "\\u0041x\\u00x1\\U0001F600\\u0042", "Ax\\u00x1\U0001f600B"),
            (":: [^g] Hex-Any/C ;\n", "\\u0041\\ug042\\uD83D\\uDE00\\U00110000", "A\\ug042\U0001f600\ufffd"),
            (":: [^x] Hex-Any/Java ;\n", "\\u0041x\\u00x1\\U0001F600\\u0042\\uD83D\\uDE00",
             "Ax\\u00x1\\U0001F600B\U0001f600"),
        ]:
            path = os.path.join(tmp, "rules.txt")
            with open(path, "w", encoding="utf-8") as f:
                f.write(rules)
            for mode in ([], ["--utf8-mode=0"]):
                if mode and "\\U00110000" in text:
                    continue
                check("filtered", mode + ["--rules-file=" + path], text, want, tmp)
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
