#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  xlit Any-Hex and its forms in UTF-8 mode (UTF8PipelineBuilder::hexEscapes,
#  on the pipelines of kernel/util/hex_convert with UTF8) and in Unicode mode
#  (--utf8-mode=0), against a model of the escapes: the text, of characters of
#  every UTF-8 length and the edges of the escapes' lengths (digit counts,
#  the planes, the surrogate pairs of Java), as a whole, with --lines, under
#  filters (with --check-utf8-masks) and in a chain of two filtered steps, and
#  an empty text.  Unicode mode is checked under filters and in the chain
#  only with --extended-testing (its masked pipelines are not specific to Any-Hex).
#
#      By default Any-Hex/Java, the bare Any-Hex and Any-Hex/XML10; with
#      --extended-testing also Any-Hex/Unicode, /C, /XML and /Perl.
#
#  xlit_any_hex_utf8_test.py <xlit binary> [--extended-testing]

import os
import random
import subprocess
import sys
import tempfile

BS = chr(92)  # the backslash


def java(c):
    v = ord(c)
    if v < 0x10000:
        return BS + "u%04X" % v
    v -= 0x10000
    return BS + "u%04X" % (0xD800 + (v >> 10)) + BS + "u%04X" % (0xDC00 + (v & 0x3FF))


FORMS = {
    "Java": java,
    "XML10": lambda c: "&#%d;" % ord(c),
    "Unicode": lambda c: "U+%04X" % ord(c),
    "C": lambda c: (BS + "u%04X" if ord(c) < 0x10000 else BS + "U%08X") % ord(c),
    "XML": lambda c: "&#x%X;" % ord(c),
    "Perl": lambda c: BS + "x{%X}" % ord(c),
}

EDGES = [1, 9, 10, 0x41, 99, 100, 0x7F, 0x80, 999, 1000, 0x7FF, 0x800, 0xFFF, 0x1000, 9999, 10000, 0xD7FF, 0xE000,
         0xFFFD, 0xFFFF, 0x10000, 99999, 100000, 0x1F600, 0xFFFFF, 0x100000, 999999, 1000000, 0x10FFFF]


def random_char(rnd):
    r = rnd.random()
    if r < 0.4:
        return chr(rnd.randint(0x20, 0x7E))
    if r < 0.6:
        return chr(rnd.randint(0x80, 0x7FF))
    if r < 0.8:
        while True:
            v = rnd.randint(0x800, 0xFFFF)
            if not 0xD800 <= v <= 0xDFFF:
                return chr(v)
    return chr(rnd.randint(0x10000, 0x10FFFF))


def model(text, escape, inside=lambda c: True):
    return "".join(escape(c) if inside(c) else c for c in text)


def run(xlit, args, text, tmp):
    path = os.path.join(tmp, "input.txt")
    with open(path, "w", encoding="utf-8", newline="") as f:
        f.write(text)
    r = subprocess.run([xlit, "-compile-threads=12"] + args + [path], capture_output=True)
    return r.returncode, r.stdout.decode("utf-8", "replace"), r.stderr.decode("utf-8", "replace")


def main():
    xlit = sys.argv[1]
    extended = "--extended-testing" in sys.argv[2:]
    rnd = random.Random(11)
    lines = ["".join(map(chr, EDGES))] + ["".join(random_char(rnd) for _ in range(rnd.randint(0, 30)))
                                          for _ in range(200)]
    text = "\n".join(lines) + "\n"
    failures = 0

    def check(label, args, input_text, want, tmp):
        nonlocal failures
        code, out, err = run(xlit, args, input_text, tmp)
        if code != 0 or out != want:
            failures += 1
            at = next((i for i in range(min(len(out), len(want))) if out[i] != want[i]), min(len(out), len(want)))
            print("FAIL %s: exit status %d, output differs at %d: got %s, want %s\n%s"
                  % (label, code, at, ascii(out[at:at + 40]), ascii(want[at:at + 40]), err[-400:]))

    def rules_file(name, rules, tmp):
        path = os.path.join(tmp, name + ".rules")
        with open(path, "w", encoding="utf-8") as f:
            f.write(rules)
        return path

    names = [("Java", "Any-Hex/Java"), ("Java", "Any-Hex"), ("XML10", "Any-Hex/XML10")]
    if extended:
        names += [(f, "Any-Hex/" + f) for f in ("Unicode", "C", "XML", "Perl")]
    with tempfile.TemporaryDirectory() as tmp:
        for form, name in names:
            escape = FORMS[form]
            check(name, [name], text, model(text, escape), tmp)
            check(name + " --utf8-mode=0", ["--utf8-mode=0", name], text, model(text, escape), tmp)
            check(name + " empty", [name], "", "", tmp)
        for form, name in names[:1] + names[2:3]:
            escape = FORMS[form]
            # --lines: the line feeds (of the edges too) are kept.
            want = "\n".join(model(l, escape) for l in text.split("\n"))
            check(name + " --lines", ["--lines", name], text, want, tmp)
            # A filter: all but the ASCII letters, and the characters of 2 and 4 bytes.
            for filt, inside in (("[^a-zA-Z]", lambda c: not ("a" <= c <= "z" or "A" <= c <= "Z")),
                                 ("[" + BS + "u0080-" + BS + "u07FF" + BS + "U00010000-" + BS + "U0010FFFF]",
                                  lambda c: 0x80 <= ord(c) <= 0x7FF or ord(c) >= 0x10000)):
                rp = rules_file("filter", ":: %s %s ;\n" % (filt, name), tmp)
                for mode in ([], ["--utf8-mode=0"]) if extended else ([],):
                    check("%s %s %s" % (name, filt, " ".join(mode)), mode + ["--check-utf8-masks", "--rules-file=" + rp],
                          text, model(text, escape, inside), tmp)
        # A chain: the supplementary characters as Java escapes (ASCII), then the
        # Greek and Coptic block's characters as XML10.
        rp = rules_file("chain", ":: [" + BS + "U00010000-" + BS + "U0010FFFF] Any-Hex/Java ;\n"
                                 ":: [" + BS + "u0370-" + BS + "u03FF] Any-Hex/XML10 ;\n", tmp)
        greek_text = text + "".join(map(chr, range(0x0370, 0x0400))) + "\n"
        want = model(model(greek_text, java, lambda c: ord(c) >= 0x10000), FORMS["XML10"],
                     lambda c: 0x370 <= ord(c) <= 0x3FF)
        for mode in ([], ["--utf8-mode=0"]) if extended else ([],):
            check("chain " + " ".join(mode), mode + ["--check-utf8-masks", "--rules-file=" + rp], greek_text, want, tmp)
    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
