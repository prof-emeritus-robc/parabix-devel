#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
#  The input-errors standard (doc/command-line-options.md §2.4) in the tools
#  that make their UTF-8 input well-formed: nfd, nfc, nfkd, u8u16, csvcut and
#  csv2json (xlit: xlit_input_errors_test.py).  On random text with ill-formed
#  sequences, with --input-errors=replace, drop and abort, the output is
#  well-formed and equals the tool's work on the input corrected as Python
#  corrects it (each maximal ill-formed subpart U+FFFD, removed, or the text cut
#  before the first): Python's own normalization and UTF-16 for nfd, nfc, nfkd
#  and u8u16, the tool on the corrected input for the CSV tools.  abort reports
#  the offset of the first subpart and exits with status 4, from a file and from
#  the standard input; --report-input-errors and --check-input report the count
#  of subparts and the first offset.
#
#  input_errors_test.py <bin directory> [--extended-testing]
#  (By default: nfd, u8u16, csvcut and csv2json, each mode with one of them,
#  and the options with u8u16, within 5 s with no compiled kernels (nfc takes 4 s
#  to compile); --extended-testing: every tool with every mode, from a file and
#  from the standard input.)

import os
import random
import subprocess
import sys
import tempfile
import unicodedata

TEXT_FRAGMENTS = [b"a", b"z", b" ", b"\n", "é".encode(), "e\u0301".encode(), "Å".encode(), "ﬁ".encode(),
                  "Ǆ".encode(), "각".encode(), "\u1100\u1161\u11a8".encode(), "Привет".encode(), "😀".encode(),
                  "\ufffd".encode()]
BAD = [b"\xff", b"\x80", b"\xbf", b"\xc0\xaf", b"\xc3", b"\xe6\x97", b"\xed\xa0\x80", b"\xe0\x80", b"\xf0\x9f\x98",
       b"\xf4\x90\x80\x80", b"\xf5"]
FIELD_FRAGMENTS = [b"a", b"Bob", b" ", "é".encode(), "Москва".encode(), "😀".encode()]


def random_text(rng, fragments, n):
    return b"".join(rng.choice(BAD) if rng.random() < 0.08 else rng.choice(fragments) for _ in range(n))


def random_csv(rng):
    rows = [b"name,city,note"]
    for _ in range(40):
        rows.append(b",".join(random_text(rng, FIELD_FRAGMENTS, rng.randint(0, 4)) for _ in range(3)))
    return b"\n".join(rows) + b"\n"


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
    return (data if k is None else data[:k]).decode("utf-8")


# tool: (arguments, input kind, output encoding, model of the output for well-formed text, or None: the tool
# on the corrected input)
TOOLS = {
    "nfd": ([], "text", "utf-8", lambda s: unicodedata.normalize("NFD", s).encode()),
    "nfc": ([], "text", "utf-8", lambda s: unicodedata.normalize("NFC", s).encode()),
    "nfkd": ([], "text", "utf-8", lambda s: unicodedata.normalize("NFKD", s).encode()),
    "u8u16": ([], "text", "utf-16-be", lambda s: s.encode("utf-16-be")),
    "csvcut": (["--columns=3,1"], "csv", "utf-8", None),
    "csv2json": ([], "csv", "utf-8", None),
}
DEFAULT = [("nfd", "abort"), ("u8u16", "replace"), ("u8u16", "abort"), ("csvcut", "drop"), ("csv2json", "abort")]


def main():
    bindir = sys.argv[1]
    extended = "--extended-testing" in sys.argv[2:]
    rng = random.Random(7)
    inputs = {"text": random_text(rng, TEXT_FRAGMENTS, 400), "csv": random_csv(rng)}
    failures = 0

    def fail(label, msg):
        nonlocal failures
        failures += 1
        print("FAIL %s: %s" % (label, msg))

    def run(tool, args, stdin=None):
        return subprocess.run([os.path.join(bindir, tool)] + args, capture_output=True, input=stdin)

    cases = [(t, m) for t in TOOLS for m in ("replace", "drop", "abort")] if extended else DEFAULT
    with tempfile.TemporaryDirectory() as tmp:
        paths = {}
        for kind, data in inputs.items():
            paths[kind] = os.path.join(tmp, kind + ".in")
            with open(paths[kind], "wb") as f:
                f.write(data)
        for tool, mode in cases:
            args, kind, encoding, model = TOOLS[tool]
            data = inputs[kind]
            if model is not None:
                want = model(corrected(data, mode))
            else:
                ref = os.path.join(tmp, "%s.%s.ref" % (kind, mode))
                with open(ref, "wb") as f:
                    f.write(corrected(data, mode).encode())
                want = run(tool, args + [ref]).stdout
            message = "ill-formed UTF-8 at byte %d: the input after it is not processed (--input-errors=abort)" % first_error(data)
            for how in (("file", "pipe") if extended or mode == "abort" else ("file",)):
                label = "%s %s %s" % (tool, mode, how)
                fromFile = how == "file"
                r = run(tool, ["--input-errors=" + mode] + args + ([paths[kind]] if fromFile else []),
                        None if fromFile else data)
                err = r.stderr.decode("utf-8", "replace")
                status = 4 if mode == "abort" else 0
                if r.returncode != status:
                    fail(label, "exit status %d, not %d: %s" % (r.returncode, status, err[-300:]))
                    continue
                if mode == "abort":
                    name = paths[kind] if fromFile else "(standard input)"
                    if ("%s: %s: %s" % (tool, name, message)) not in err:
                        fail(label, "no abort report: " + err[-300:])
                try:
                    r.stdout.decode(encoding)
                except UnicodeDecodeError as e:
                    fail(label, "ill-formed output at byte %d" % e.start)
                    continue
                if r.stdout != want:
                    fail(label, "the output differs from the tool's work on the corrected input")

        # --report-input-errors and --check-input (shared by the tools: u8u16, and all with --extended-testing)
        for tool in (TOOLS if extended else ["u8u16"]):
            path = paths[TOOLS[tool][1]]
            data = inputs[TOOLS[tool][1]]
            count = data.decode("utf-8", "replace").count("\ufffd") - corrected(data, "drop").count("\ufffd")
            report = "%d maximal ill-formed UTF-8 subparts, the first at byte %d (%d bytes)" % (count, first_error(data), len(data))
            r = run(tool, ["--report-input-errors"] + TOOLS[tool][0] + [path])
            if r.returncode != 0 or ("%s: %s: %s, replaced by U+FFFD\n" % (tool, path, report)) not in r.stderr.decode("utf-8", "replace"):
                fail(tool + " --report-input-errors", "exit status %d: %s" % (r.returncode, r.stderr[-300:]))
            for label, args, stdin, want, status in (
                    ("file", [path], None, "%s: %s\n" % (path, report), 4),
                    ("standard input", [], data, "(standard input): %s\n" % report, 4)):
                r = run(tool, ["--check-input"] + args, stdin)
                if r.returncode != status or r.stdout.decode("utf-8", "replace") != want:
                    fail("%s --check-input %s" % (tool, label), "exit status %d: %s %s" % (r.returncode, r.stdout[-200:], r.stderr[-200:]))
        clean = os.path.join(tmp, "clean.txt")
        with open(clean, "wb") as f:
            f.write("é\n".encode())
        r = run("nfd", ["--check-input", clean])
        if r.returncode != 0 or r.stdout.decode() != "%s: well-formed UTF-8 (3 bytes)\n" % clean:
            fail("nfd --check-input well-formed", "exit status %d: %s" % (r.returncode, r.stdout))

    print("%d failures" % failures)
    return 1 if failures else 0


if __name__ == "__main__":
    sys.exit(main())
