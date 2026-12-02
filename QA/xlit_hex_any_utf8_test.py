#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit Hex-Any and its forms in UTF-8 mode: Hex-Any/C and /Java by
#  kernel::HexAnyUTF8Decode, the other forms and the bare Hex-Any by
#  kernel::HexAnyUTF8Pipeline, then HexAnyUTF8Surrogates: the escapes of each
#  form decoded (\uXXXX, \UXXXXXXXX, \x{...}, U+..., &#x...;, &#...;).
#  The results are those of a model of the transform below, with text with the
#  escapes of any value, in all the values of --utf8-errors the UTF-8 mode
#  implements, abort-on-error included (the text before the first bad input),
#  Unicode mode following --utf8-errors likewise, within a
#  filter, and with --lines; the escapes of the values that are not bad input
#  also equal Unicode mode's (--utf8-mode=0) and ICU's.
#
#  Bad input (a deliberate difference from ICU, see "Planned differences from
#  ICU" in doc/ICU-uconv-CLDR-issues.md): an escape of a value beyond U+10FFFF,
#  and a surrogate not part of a pair (a high one followed at once by a low
#  one), are treated as ill-formed UTF-8 is, by --utf8-errors: replaced by
#  U+FFFD (the default), or dropped.
#
#  xlit_hex_any_utf8_test.py <xlit binary> [--extended-testing]
#      By default the forms other than Java and C through the bare Hex-Any (with
#      U+FFFD); --extended-testing: each form, both --utf8-errors settings,
#      --lines, and Unicode mode on good input.

import os
import random
import re
import subprocess
import sys
import tempfile

ESC = re.compile(r"\\u[0-9A-Fa-f]{4}|\\U[0-9A-Fa-f]{8}")


BS = chr(92)
NL = chr(10)
HEXD = "0123456789abcdefABCDEF"
DECD = "0123456789"
#  The escape forms of the Hex-Any transforms, as kernel::hexEscapeStreams
#  recognizes them: (prefix, digits, least, most, terminator).  Without a
#  terminator and with least < most (the Unicode form), the digits are taken as
#  they come, up to the most.
FORM_SPECS = {
    "Java": [(BS + "u", HEXD, 4, 4, None)],
    "C": [(BS + "u", HEXD, 4, 4, None), (BS + "U", HEXD, 8, 8, None)],
    "Perl": [(BS + "x{", HEXD, 1, 6, "}")],
    "Unicode": [("U+", HEXD, 4, 6, None)],
    "XML": [("&#x", HEXD, 1, 6, ";")],
    "XML10": [("&#", DECD, 1, 7, ";")],
}
FORM_SPECS["All"] = [f for k in ("C", "Perl", "Unicode", "XML", "XML10") for f in FORM_SPECS[k]]
FORM_SPECS["J"] = FORM_SPECS["Java"]


def escape_at(text, i, specs):
    """The escape starting at i: (its end, its value), or None."""
    for prefix, digits, least, most, term in specs:
        if not text.startswith(prefix, i):
            continue
        j = i + len(prefix)
        k = j
        while k < len(text) and text[k] in digits:
            k += 1
        run = k - j
        base = 10 if digits is DECD else 16
        if term is not None:
            if least <= run <= most and k < len(text) and text[k] == term:
                return k + 1, int(text[j:k], base)
        elif run >= least:
            n = min(run, most)
            return j + n, int(text[j:j + n], base)
    return None


def model(text, forms, replace, abort=False):
    """The text with the escapes of the forms decoded, as the transform says;
    with abort, the text before the first bad input (abort-on-error)."""
    specs = FORM_SPECS[forms]
    items = []          # (kind, value): text, a surrogate (its value)
    i = start = 0
    while i < len(text):
        e = escape_at(text, i, specs)
        if e is None:
            i += 1
            continue
        if i > start:
            items.append(("text", text[start:i]))
        end, value = e
        if value > 0x10FFFF:
            if abort:
                items.append(("bad", None))
            elif replace:
                items.append(("text", chr(0xFFFD)))
        elif 0xD800 <= value <= 0xDFFF:
            items.append(("sur", value))
        else:
            items.append(("text", chr(value)))
        i = start = end
    if start < len(text):
        items.append(("text", text[start:]))
    out = ""
    i = 0
    while i < len(items):
        kind, value = items[i]
        if kind == "text":
            out += value
        elif kind == "sur" and value < 0xDC00 and i + 1 < len(items) and items[i + 1][0] == "sur" and items[i + 1][1] >= 0xDC00:
            out += chr(0x10000 + ((value - 0xD800) << 10) + (items[i + 1][1] - 0xDC00))
            i += 1
        elif abort:
            return out
        elif replace:
            out += chr(0xFFFD)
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


def write_escape(rng, form, v):
    """An escape of v in the form (digits in number and case at random), or None."""
    m = len("%x" % v)
    if form == "Java":
        return BS + "u" + hexs(v, 4, rng) if v <= 0xFFFF else None
    if form == "C":
        return BS + "u" + hexs(v, 4, rng) if v <= 0xFFFF and rng.random() < 0.5 else BS + "U" + hexs(v, 8, rng)
    if form == "Perl":
        return None if m > 6 else BS + "x{" + hexs(v, rng.randint(m, 6), rng) + "}"
    if form == "Unicode":
        m = max(m, 4)
        return None if m > 6 else "U+" + hexs(v, rng.randint(m, 6), rng)
    if form == "XML":
        return None if m > 6 else "&#x" + hexs(v, rng.randint(m, 6), rng) + ";"
    d = len(str(v))
    return None if d > 7 else "&#" + str(v).zfill(rng.randint(d, 7)) + ";"


#  Texts that are no escapes; none (nor any escape) begins with a hex digit,
#  which would lengthen an escape of the Unicode form before it.
PLAIN = ["xyz ", chr(0xE9), chr(0x4E2D) + chr(0x6587), chr(0x1F600), " ", "x", "-", "&", BS]
NEAR = [BS + "u12-", BS + "U1234567-", BS + "x{}", BS + "x{1234567}", "&#x;", "&#;", "&#x1234567;", "&#12345678;",
        "U+41 ", "u+0041", BS + "X{41}", "&#X41;", BS + "x{41", "&#x41", "&#65", "U+ 0041"]


def random_form_line(rng, forms, bad):
    names = ["Java", "C", "Perl", "Unicode", "XML", "XML10"] if forms == "All" else [forms]
    parts = []
    for _ in range(rng.randint(1, 12)):
        k = rng.randint(0, 9)
        form = rng.choice(names)
        if k <= 3:
            v = rng.choice([1, 0x41, 0x7F, 0x80, 0x7FF, 0x800, 0xD7FF, 0xE000, 0xFFFF, 0x10000, 0x10FFFF,
                            rng.randint(1, 0x7F), rng.randint(0x80, 0x7FF), rng.randint(0x800, 0xD7FF),
                            rng.randint(0x10000, 0x10FFFF)])
            e = write_escape(rng, form, v)
            if e is None:
                hi, lo = 0xD800 + ((v - 0x10000) >> 10), 0xDC00 + ((v - 0x10000) & 0x3FF)
                e = write_escape(rng, form, hi) + write_escape(rng, rng.choice(names), lo)
            parts.append(e)
        elif k == 4:
            hi, lo = rng.randint(0xD800, 0xDBFF), rng.randint(0xDC00, 0xDFFF)
            parts.append(write_escape(rng, form, hi) + write_escape(rng, rng.choice(names), lo))
        elif k == 5 and bad:
            v = rng.randint(1114112, 9999999) if form == "XML10" else rng.randint(0x110000, 0xFFFFFF)
            e = write_escape(rng, form, v)
            parts.append(e if e is not None else write_escape(rng, form, rng.randint(0xD800, 0xDFFF)))
        elif k == 6 and bad:
            parts.append(write_escape(rng, form, rng.randint(0xD800, 0xDFFF)))
        elif k == 7:
            parts.append(rng.choice(NEAR))
        else:
            parts.append(rng.choice(PLAIN))
    return "".join(parts)


def main():
    xlit = sys.argv[1]
    extended = "--extended-testing" in sys.argv[2:]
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
        # Every form: kernel::HexAnyUTF8Pipeline (Perl, Unicode, XML, XML10, and
        # the bare Hex-Any, Java and C included), by the model; without bad
        # input, Unicode mode the same.
        # By default the bare Hex-Any (all the forms) with U+FFFD; with
        # --extended-testing each form, both settings, --lines, Unicode mode.
        lines = [random_form_line(rng, "All", True) for _ in range(300)]
        text = NL.join(lines) + NL
        check("forms Hex-Any", ["Hex-Any"], text, NL.join(model(l, "All", True) for l in lines) + NL, tmp)
        for forms, name in (("Perl", "Hex-Any/Perl"), ("Unicode", "Hex-Any/Unicode"), ("XML", "Hex-Any/XML"),
                            ("XML10", "Hex-Any/XML10"), ("All", "Hex-Any")) if extended else ():
            for errors, replace in (("use-replacement-char", True), ("drop-bad-characters", False)):
                lines = [random_form_line(rng, forms, True) for _ in range(300)]
                text = NL.join(lines) + NL
                want = NL.join(model(l, forms, replace) for l in lines) + NL
                check("forms " + name + " " + errors, ["--utf8-errors=" + errors, name], text, want, tmp)
                check("forms lines " + name + " " + errors, ["--lines", "--utf8-errors=" + errors, name], text, want, tmp)
            lines = [random_form_line(rng, forms, False) for _ in range(300)]
            text = NL.join(lines) + NL
            want = NL.join(model(l, forms, True) for l in lines) + NL
            check("forms good " + name, [name], text, want, tmp)
            check("forms good " + name, ["--utf8-mode=0", name], text, want, tmp)
            # Unicode mode follows --utf8-errors as UTF-8 mode does.
            for errors, replace in (("use-replacement-char", True), ("drop-bad-characters", False)):
                lines = [random_form_line(rng, forms, True) for _ in range(300)]
                text = NL.join(lines) + NL
                want = NL.join(model(l, forms, replace) for l in lines) + NL
                check("forms unicode-mode " + name + " " + errors, ["--utf8-mode=0", "--utf8-errors=" + errors, name], text, want, tmp)
        # abort-on-error (both modes): the text before the first bad
        # input, an escape beyond 10FFFF or an isolated surrogate, and nothing
        # after it, as for ill-formed UTF-8.
        for forms, name in (("All", "Hex-Any"),) + ((("C", "Hex-Any/C"), ("XML10", "Hex-Any/XML10")) if extended else ()):
            good = [random_form_line(rng, forms, False) for _ in range(100)]
            while True:
                bad = random_form_line(rng, forms, True)
                if model(bad, forms, True, abort=True) != model(bad, forms, True):
                    break
            text = NL.join(good + [bad] + good[:10]) + NL
            want = model(text, forms, True, abort=True)
            check("abort " + name, ["--utf8-errors=abort-on-error", name], text, want, tmp)
            check("abort " + name, ["--utf8-mode=0", "--utf8-errors=abort-on-error", name], text, want, tmp)
        # A filter: an escape is decoded only if all of it is within the filter.
        for rules, text, want in [
            (":: [^x] Hex-Any/C ;\n", "\\u0041x\\u00x1\\U0001F600\\u0042", "Ax\\u00x1\U0001f600B"),
            (":: [^g] Hex-Any/C ;\n", "\\u0041\\ug042\\uD83D\\uDE00\\U00110000", "A\\ug042\U0001f600\ufffd"),
            (":: [^x] Hex-Any/Java ;\n", "\\u0041x\\u00x1\\U0001F600\\u0042\\uD83D\\uDE00",
             "Ax\\u00x1\\U0001F600B\U0001f600"),
        ] + ([
            (":: [^x] Hex-Any/XML10 ;" + NL, "&#65;x&#6x5;&#128512;&#1114112;", "Ax&#6x5;" + chr(0x1F600) + chr(0xFFFD)),
            (":: [^y] Hex-Any ;" + NL, BS + "x{41}yU+0042y&#x43;&#121;" + BS + "x{4y}&#x4y;", "AyByCy" + BS + "x{4y}&#x4y;"),
        ] if extended else []):
            path = os.path.join(tmp, "rules.txt")
            with open(path, "w", encoding="utf-8") as f:
                f.write(rules)
            for mode in ([], ["--utf8-mode=0"]):
                check("filtered", mode + ["--rules-file=" + path], text, want, tmp)
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
