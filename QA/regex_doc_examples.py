#!/usr/bin/env python3
#
#  Part of the Parabix Project, under the Open Software License 3.0.
#  SPDX-License-Identifier: OSL-3.0
#
# regex_doc_examples.py: check the examples of doc/pxre.md.
#
# Usage: python3 QA/regex_doc_examples.py <icgrep> [--doc FILE] [-v] [-- icgrep options]
#
# Every markdown table of the document whose header is
#     | Pattern | Flags | Text | Result |
# is a list of examples. Code spans hold the pattern and the flags. The text
# is its code spans (the characters as they are) and, between them, code
# points written ⟨U+HHHH⟩ (several in one bracket, separated by spaces:
# ⟨U+1F468 U+200D U+1F469⟩), for characters that cannot be seen or would be
# taken for others; "\|" in a cell is "|". A \u{...} escape inside a code span
# of the text is an error: icgrep does not decode escapes in the text it scans.
# The result is "match", "no match" or "error"; a row marked "*(bug)*" records
# the present behaviour of a known bug, and is reported (not failed) if that
# behaviour changes. Exit status: 0 if every row behaves as recorded, else 1.

import argparse, os, re, subprocess, sys
import testcase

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

TEXT_TOKEN = re.compile("`([^`]*)`|\u27e8(U\\+[0-9A-F]{4,6}(?: U\\+[0-9A-F]{4,6})*)\u27e9|\\s+")

def decode_text(cell, n):
    """The text of a Text cell: its code spans, and the code points of its
    \u27e8U+HHHH ...\u27e9 groups, in order."""
    out, pos = [], 0
    while pos < len(cell):
        m = TEXT_TOKEN.match(cell, pos)
        if not m:
            sys.exit(f"line {n}: the text cell {cell!r} is not code spans and \u27e8U+HHHH\u27e9 code points")
        if m.group(1) is not None:
            if re.search(r"\\u\{[0-9A-Fa-f]+\}", m.group(1)):
                sys.exit(f"line {n}: \\u{{...}} in the text {m.group(1)!r}: write the character, or \u27e8U+HHHH\u27e9 outside the code span")
            out.append(m.group(1))
        elif m.group(2) is not None:
            out.extend(chr(int(u[2:], 16)) for u in m.group(2).split())
        pos = m.end()
    return "".join(out)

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
            rows.append((n, section, code(pat), code(flags).split(), decode_text(text, n), expected, bug))
    return rows

def run(case, icgrep, extra, pat, flags, text):
    cmd = [icgrep] + extra + flags + ["-c", "-e", pat]
    p = testcase.run(case, cmd, input=(text + "\n").encode("utf-8"), capture_output=True, timeout=120)
    err = p.stderr.decode("utf-8", "replace")
    if "ERROR" in err or p.returncode >= 2:
        return "error", err.strip().splitlines()[0] if err.strip() else ""
    count = p.stdout.decode().strip()
    return ("match" if count not in ("", "0") else "no match"), ""

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("icgrep")
    ap.add_argument("--doc", default=os.path.join(os.path.dirname(os.path.abspath(__file__)), "..", "doc", "pxre.md"))
    ap.add_argument("-v", action="store_true", help="list every example")
    ap.add_argument("extra", nargs="*", help="options passed to icgrep (after --)")
    a = ap.parse_args()
    rows = examples(a.doc)
    failures = changed = 0
    for (n, section, pat, flags, text, expected, bug) in rows:
        case = testcase.case_id("regex_doc", a.extra + flags + [pat], text)
        if not testcase.selected(case):
            continue
        got, msg = run(case, a.icgrep, a.extra, pat, flags, text)
        ok = (got == expected)
        tag = "ok" if ok else ("BUG CHANGED" if bug else "FAIL")
        if not ok:
            if bug: changed += 1
            else: failures += 1
        if a.v or not ok:
            print(f"{tag:11} line {n}: {ascii(pat)} {' '.join(flags)} on {ascii(text)}: expected {expected}, got {got}"
                  + (f" ({msg})" if msg and not ok else ""))
    print(f"{len(rows)} examples: {failures} failed, {changed} known bugs behave differently{testcase.left_out()}")
    return 1 if failures or changed else 0

if __name__ == "__main__":
    sys.exit(main())
