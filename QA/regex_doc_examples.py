#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# regex_doc_examples.py: check the examples of doc/parabix-regex.md.
#
# Usage: python3 QA/regex_doc_examples.py <icgrep> [--doc FILE] [-v] [-- icgrep options]
#
# Every markdown table of the document whose header is
#     | Pattern | Flags | Text | Result |
# is a list of examples. Code spans hold the pattern, the flags and the text;
# in the text, \u{H...} is a code point and \t a tab; "\|" in a cell is "|".
# The result is "match", "no match" or "error"; a row marked "*(bug)*" records
# the present behaviour of a known bug, and is reported (not failed) if that
# behaviour changes. Exit status: 0 if every row behaves as recorded, else 1.

import argparse, os, re, subprocess, sys

HEADER = ["Pattern", "Flags", "Text", "Result"]

def split_row(line):
    cells, cur, i = [], "", 0
    line = line.strip()
    if line.startswith("|"): line = line[1:]
    if line.endswith("|") and not line.endswith("\\|"): line = line[:-1]
    while i < len(line):
        if line[i] == "\\" and i + 1 < len(line) and line[i + 1] == "|":
            cur += "|"; i += 2; continue
        if line[i] == "|":
            cells.append(cur.strip()); cur = ""; i += 1; continue
        cur += line[i]; i += 1
    cells.append(cur.strip())
    return cells

def code(cell):
    m = re.fullmatch(r"`(.*)`", cell)
    return m.group(1) if m else cell

def decode_text(s):
    s = re.sub(r"\\u\{([0-9A-Fa-f]+)\}", lambda m: chr(int(m.group(1), 16)), s)
    return s.replace("\\t", "\t")

def examples(path):
    rows, in_table, section = [], False, ""
    with open(path, encoding="utf-8") as f:
        for n, line in enumerate(f, 1):
            if line.startswith("#"):
                section = line.strip("# \n")
            if not line.lstrip().startswith("|"):
                in_table = False; continue
            cells = split_row(line)
            if cells == HEADER:
                in_table = True; continue
            if not in_table or set(line.strip()) <= set("|-: "):
                continue
            pat, flags, text, result = [cells[i] if i < len(cells) else "" for i in range(4)]
            bug = "(bug)" in result
            expected = re.sub(r"\*?\(bug\)\*?", "", result).strip()
            rows.append((n, section, code(pat), code(flags).split(), decode_text(code(text)), expected, bug))
    return rows

def run(icgrep, extra, pat, flags, text):
    cmd = [icgrep] + extra + flags + ["-c", "-e", pat]
    p = subprocess.run(cmd, input=(text + "\n").encode("utf-8"), capture_output=True, timeout=120)
    err = p.stderr.decode("utf-8", "replace")
    if "ERROR" in err or p.returncode >= 2:
        return "error", err.strip().splitlines()[0] if err.strip() else ""
    count = p.stdout.decode().strip()
    return ("match" if count not in ("", "0") else "no match"), ""

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("icgrep")
    ap.add_argument("--doc", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "doc", "parabix-regex.md"))
    ap.add_argument("-v", action="store_true", help="list every example")
    ap.add_argument("extra", nargs="*", help="options passed to icgrep (after --)")
    a = ap.parse_args()
    rows = examples(a.doc)
    failures = changed = 0
    for (n, section, pat, flags, text, expected, bug) in rows:
        got, msg = run(a.icgrep, a.extra, pat, flags, text)
        ok = (got == expected)
        tag = "ok" if ok else ("BUG CHANGED" if bug else "FAIL")
        if not ok:
            if bug: changed += 1
            else: failures += 1
        if a.v or not ok:
            print(f"{tag:11} line {n}: {ascii(pat)} {' '.join(flags)} on {ascii(text)}: expected {expected}, got {got}"
                  + (f" ({msg})" if msg and not ok else ""))
    print(f"{len(rows)} examples: {failures} failed, {changed} known bugs behave differently")
    return 1 if failures or changed else 0

if __name__ == "__main__":
    sys.exit(main())
