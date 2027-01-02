#!/usr/bin/env python3
#
# Part of the Parabix Project, under the Open Software License 3.0.
# SPDX-License-Identifier: OSL-3.0
#
# Cases of check_csv (README-csv.md): the pattern file (FieldName or
# FieldName_RE, and Value_RE), the checks of the CSV syntax, of the number of
# fields of each record and of the values, and the options; and random CSV
# texts compared with a reference in Python.
#
# Usage: python3 check_csv_test.py [--flags='...'] [--random=<n>] <bin directory>
#
# Each fixed case gives the pattern file, the input and the arguments, and the
# expected standard output and exit status (1: errors found; 3: a usage error,
# whose message is on the standard error).
#

import argparse
import os
import random
import re
import shlex
import subprocess
import sys
import tempfile

sys.path.insert(0, os.path.join(os.path.dirname(os.path.abspath(__file__)), '..'))
import testcase  # noqa: E402

PATTERNS = ('FieldName,Value_RE\n'
            'id,[0-9]+\n'
            'price,"[0-9]+\\.[0-9]{2}"\n'
            'name,[A-Z][a-z]+( [A-Z][a-z]+)*\n')

ERRORS = ('id,name,price,note\n'
          '1,Ann Lee,3.50,ok\n'
          '2,bob,3.5,"has ""q"""\n'
          'x3,"Cy",10.00,\n'
          '4,Dee,1.00\n'
          '5,Eve,2.00,a,b\n'
          '6,"Fay"x,2.00,z\n'
          '7,Gus,1.25,"unclosed\n'
          '8,Hal,1.00,ok\n')
ERRORS_OUT = ('in.csv:3: field 2 (name): bob does not match Value_RE [A-Z][a-z]+( [A-Z][a-z]+)* (pat.csv:4)\n'
              'in.csv:3: field 3 (price): 3.5 does not match Value_RE [0-9]+\\.[0-9]{2} (pat.csv:3)\n'
              'in.csv:4: field 1 (id): x3 does not match Value_RE [0-9]+ (pat.csv:2)\n'
              'in.csv:5: 3 fields, expected 4\n'
              'in.csv:6: 5 fields, expected 4\n'
              'in.csv:7: field 2 (name): text outside the quotes of a quoted field: "Fay"x\n'
              'in.csv:8: a quoted field is not closed\n')

#  (name, pattern file, input, arguments, expected output, exit status)
CASES = [
    ('errors of each kind', PATTERNS, ERRORS, [], ERRORS_OUT, 1),
    ('no errors', PATTERNS, 'id,name,price\n1,Ann,1.00\n2,"Bo Li",2.50\n', [], '', 0),
    ('CRLF, no final line end', PATTERNS,
     'id,name,price,note\r\n1,Ann,3.50,ok\r\n2,Bob,3.5,x\r\n3,Cy,1.00\r\n4,Di,1.00,"a\r\nb"\r\n5,e,1.00,z', [],
     'in.csv:3: field 3 (price): 3.5 does not match Value_RE [0-9]+\\.[0-9]{2} (pat.csv:3)\n'
     'in.csv:4: 3 fields, expected 4\n'
     'in.csv:7: field 2 (name): e does not match Value_RE [A-Z][a-z]+( [A-Z][a-z]+)* (pat.csv:4)\n', 1),
    ('blank line, quoted line breaks, outer spaces', PATTERNS,
     'id,name,price,note\n1,Ann,3.50,"line1\nline2\nline3"\n\n2,bob,1.00,x\n3,  "Cy" ,1.00,"x"  \n4,"Di",1.00,\n', [],
     'in.csv:5: 1 field, expected 4\n'
     'in.csv:6: field 2 (name): bob does not match Value_RE [A-Z][a-z]+( [A-Z][a-z]+)* (pat.csv:4)\n', 1),
    ('quotes in a Value_RE', 'FieldName,Value_RE\nnote,"say ""[a-z]+"""\n', 'note\n"say ""hi"""\n"say hi"\nsay\n""\n', [],
     'in.csv:3: field 1 (note): "say hi" does not match Value_RE say "[a-z]+" (pat.csv:2)\n'
     'in.csv:4: field 1 (note): say does not match Value_RE say "[a-z]+" (pat.csv:2)\n'
     'in.csv:5: field 1 (note): "" does not match Value_RE say "[a-z]+" (pat.csv:2)\n', 1),
    #  The first row that applies to a column checks it; a name with a line break
    #  is matched by no FieldName_RE.
    ('FieldName_RE, first row applies', 'FieldName_RE,Value_RE\nid|price,[0-9.]+\n.*,\\p{L}*\n',
     'id,name,price,"two\nlines"\n1,\u00c4nne,3.50,ok1\n2,Bob3,x,\n', [],
     'in.csv:4: field 2 (name): Bob3 does not match Value_RE \\p{L}* (pat.csv:3)\n'
     'in.csv:4: field 3 (price): x does not match Value_RE [0-9.]+ (pat.csv:2)\n', 1),
    #  Unicode indexing (.{4} on UTF-8), a lookahead, a multibyte delimiter.
    ('multibyte delimiter, lookahead', 'FieldName,Value_RE\nname,.{4}\nid,(?=[0-9]{2}$)\\d+\n',
     'id\u00a6name\u00a6note\n12\u00a6\u00c4nne\u00a6x\n1\u00a6Bob\u00a6"a\u00a6b"\n33\u00a6\u00c4nn\u00f6\u00a6"x""y"\n'
     '44\u00a6\u00c4nn\u00a6z\u00a6w\n', ['-d', '\u00a6'],
     'in.csv:3: field 1 (id): 1 does not match Value_RE (?=[0-9]{2}$)\\d+ (pat.csv:3)\n'
     'in.csv:3: field 2 (name): Bob does not match Value_RE .{4} (pat.csv:2)\n'
     'in.csv:5: 4 fields, expected 3\n', 1),
    ('multibyte quote', 'FieldName,Value_RE\nb,x\u00ab?y\n', 'a,b\n1,\u00abx\u00ab\u00aby\u00ab\n2,\u00abxy\u00ab z\n', ['-q', '\u00ab'],
     'in.csv:3: field 2 (b): text outside the quotes of a quoted field: \u00abxy\u00ab z\n', 1),
    ('tabs, --headers', 'FieldName,Value_RE\nid,[0-9]{2}\n', '12\tx\n1\ty\n', ['-t', '--headers=id,name'],
     'in.csv:2: field 1 (id): 1 does not match Value_RE [0-9]{2} (pat.csv:2)\n', 1),
    ('--max-errors', 'FieldName,Value_RE\nid,[0-9]{2}\n', 'id\n1\n2\n3\n44\n5\n', ['--max-errors=2'],
     'in.csv:2: field 1 (id): 1 does not match Value_RE [0-9]{2} (pat.csv:2)\n'
     'in.csv:3: field 1 (id): 2 does not match Value_RE [0-9]{2} (pat.csv:2)\n'
     'in.csv: 2 more errors (--max-errors=2)\n', 1),
    ('header only', PATTERNS, 'id,name\n', [], '', 0),
    ('empty input', PATTERNS, '', [], 'in.csv: no header line\n', 1),
    ('malformed header', 'FieldName,Value_RE\nb,[0-9]\n', '"a"x,b\n1,2\n', [],
     'in.csv:1: field 1 ("a"x): text outside the quotes of a quoted field: "a"x\n', 1),
    ('no patterns apply', 'FieldName,Value_RE\nzz,[0-9]\n', 'a,b\n1,2\n3\n', [], 'in.csv:3: 1 field, expected 2\n', 1),
    # Usage errors.
    ('bad pattern header', 'Name,Value_RE\na,b\n', 'a\n1\n', [], None, 3),
    ('pattern row of 3 fields', 'FieldName,Value_RE\na,b,c\n', 'a\n1\n', [], None, 3),
    ('bad Value_RE', 'FieldName,Value_RE\na,[0-9\n', 'a\n1\n', [], None, 3),
    ('bad FieldName_RE', 'FieldName_RE,Value_RE\n(a,x\n', 'a\n1\n', [], None, 3),
]


def run_check(bindir, flags, tmp, case_tag, patterns, text, args):
    pat = os.path.join(tmp, 'pat.csv')
    with open(pat, 'w', encoding='utf-8', newline='') as f:
        f.write(patterns)
    inp = os.path.join(tmp, 'in.csv')
    with open(inp, 'w', encoding='utf-8', newline='') as f:
        f.write(text)
    cmd = [os.path.join(bindir, 'check_csv')] + flags + ['--patterns=pat.csv'] + args + ['in.csv']
    case = testcase.case_id('check_csv', flags + args, case_tag)
    if not testcase.selected(case):
        return None
    return testcase.run(case, cmd, cwd=tmp, stdout=subprocess.PIPE, stderr=subprocess.PIPE)


#
# The reference: the rules of README-csv.md for the random texts below (comma
# and double quote, spaces as the outer spaces, LF or CRLF line ends).
#
RANDOM_PATTERNS = ('FieldName,Value_RE\n'
                   'n,[0-9]+\n'
                   'w,"[a-z ]*"\n'
                   'q,"(a|b)+""?"\n')
RANDOM_RES = {'n': '[0-9]+', 'w': '[a-z ]*', 'q': '(a|b)+"?'}
RANDOM_HEADER = ['n', 'w', 'q', 'free']


def shown(s):
    t = s.replace('\n', '\\n').replace('\r', '\\r')
    if len(t.encode('utf-8')) > 60:
        t = t.encode('utf-8')[:60].decode('utf-8', 'ignore') + '...'
    return t


def reference(text):
    """The expected report of check_csv --max-errors=0 for text, with RANDOM_PATTERNS."""
    N = len(RANDOM_HEADER)
    errors = []     # (offset, message)
    line_of = lambda pos: text.count('\n', 0, pos) + 1
    # The records: (start, end (of the line end, or len), the field spans).
    pos = 0
    records = []
    unclosed = None
    while pos < len(text):
        start = pos
        fields = []
        fstart = pos
        in_q = False
        i = pos
        while True:
            if i >= len(text):
                if in_q:
                    unclosed = open_at
                fields.append((fstart, i))
                end = i
                break
            c = text[i]
            if in_q:
                if c == '"':
                    if i + 1 < len(text) and text[i + 1] == '"':
                        i += 2
                        continue
                    in_q = False
                i += 1
            elif c == '"':
                in_q = True
                open_at = i + 1
                i += 1
            elif c == ',':
                fields.append((fstart, i))
                fstart = i + 1
                i += 1
            elif c == '\n':
                fields.append((fstart, i))
                end = i
                i += 1
                break
            else:
                i += 1
        records.append((start, end, fields))
        pos = i
    for r, (start, end, fields) in enumerate(records):
        last = (r == len(records) - 1)
        rec_unclosed = last and unclosed is not None
        bad = False
        if rec_unclosed:
            bad = True
            if len(fields) > N:
                errors.append((fields[N][0], '%d fields, expected %d' % (len(fields), N)))
            errors.append((unclosed, 'a quoted field is not closed'))
            continue
        if len(fields) < N:
            bad = True
            errors.append((end, '%d field%s, expected %d' % (len(fields), '' if len(fields) == 1 else 's', N)))
        elif len(fields) > N:
            bad = True
            errors.append((fields[N][0], '%d fields, expected %d' % (len(fields), N)))
        for k, (fs, fe) in enumerate(fields):
            raw = text[fs:fe]
            if raw.endswith('\r'):
                raw = raw[:-1]
            stripped = raw.strip(' ')
            if re.fullmatch(r'"(?:[^"]|"")*"', stripped, re.S):
                data = stripped[1:-1].replace('""', '"')
            elif '"' in raw:
                if len(fields) > N and k == N:
                    continue        # at the start of the extra fields
                if (len(fields) < N) and fs == end:
                    continue
                col = ('field %d (%s): ' % (k + 1, RANDOM_HEADER[k])) if k < N else ''
                errors.append((fs, col + 'text outside the quotes of a quoted field: ' + shown(stripped)))
                continue
            else:
                data = raw
            if r == 0 or bad or k >= N or RANDOM_HEADER[k] not in RANDOM_RES:
                continue
            if not re.fullmatch(RANDOM_RES[RANDOM_HEADER[k]], data):
                name = RANDOM_HEADER[k]
                errors.append((fs, 'field %d (%s): %s does not match Value_RE %s (pat.csv:%d)' %
                               (k + 1, name, shown(raw.strip(' ')), RANDOM_RES[name], 2 + list(RANDOM_RES).index(name))))
    errors.sort(key=lambda e: e[0])
    return ''.join('in.csv:%d: %s\n' % (line_of(o), m) for o, m in errors)


def random_field(rng, col):
    k = rng.random()
    if k < 0.05:
        return ''
    if k < 0.1:
        return rng.choice(['"a"x', 'x"b"', '"a" "b"', ' "c"d'])     # malformed
    if col == 'n':
        v = rng.choice(['1', '23', '456', 'x', '7 ', '', '0012'])
    elif col == 'w':
        v = rng.choice(['abd', 'a b', 'Abd', 'a,b', 'x1', ''])
    elif col == 'q':
        v = rng.choice(['ab', 'ba"', 'a"', 'c', 'ab""', 'b'])
    else:
        v = rng.choice(['free', 'two\nlines', 'x,y', 'q"q', ''])
    needs = any(c in v for c in ',"\n') or rng.random() < 0.3
    if needs:
        q = '"' + v.replace('"', '""') + '"'
        if rng.random() < 0.2:
            q = ' ' * rng.randint(1, 2) + q + ' ' * rng.randint(0, 2)
        return q
    if '"' in v:
        return '"' + v.replace('"', '""') + '"'
    return v


def random_text(rng):
    N = len(RANDOM_HEADER)
    lines = [','.join(RANDOM_HEADER)]
    for _ in range(rng.randint(1, 12)):
        if rng.random() < 0.05:
            lines.append('')
            continue
        n = N
        k = rng.random()
        if k < 0.1:
            n = rng.randint(1, N - 1)
        elif k < 0.2:
            n = N + rng.randint(1, 2)
        lines.append(','.join(random_field(rng, RANDOM_HEADER[c] if c < N else 'free') for c in range(n)))
    eol = '\r\n' if rng.random() < 0.3 else '\n'
    text = eol.join(lines)
    if rng.random() < 0.7:
        text += eol
    elif rng.random() < 0.3:
        text += eol + '1,abd,ab,"unclosed' + rng.choice(['', '\nmore'])
    return text


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('bindir')
    ap.add_argument('--flags', default='')
    ap.add_argument('--random', type=int, default=40, help='the number of random texts')
    args = ap.parse_args()
    args.bindir = os.path.abspath(args.bindir)
    flags = shlex.split(args.flags)
    failures = 0
    with tempfile.TemporaryDirectory() as tmp:
        for name, patterns, text, targs, expected, status in CASES:
            r = run_check(args.bindir, flags, tmp, name, patterns, text, targs)
            if r is None:
                continue
            out = r.stdout.decode('utf-8', 'replace')
            ok = (r.returncode == status) and (expected is None or out == expected)
            if status == 3:
                ok = ok and r.stderr.decode('utf-8', 'replace').startswith('check_csv: ')
            if not ok:
                failures += 1
                print('FAIL %s: exit %d\n--- expected\n%s--- got\n%s%s' %
                      (name, r.returncode, expected, out, r.stderr.decode('utf-8', 'replace')))
        # The standard input (a pipe, and "-"), and --mmap.
        for fname, content in (('pat.csv', PATTERNS), ('in.csv', ERRORS)):
            with open(os.path.join(tmp, fname), 'w', encoding='utf-8', newline='') as f:
                f.write(content)
        for tag, extra, stdin in (('pipe', [], True), ('dash', ['-'], True), ('mmap', ['--mmap', 'in.csv'], False)):
            case = testcase.case_id('check_csv', flags + extra, 'input ' + tag)
            if not testcase.selected(case):
                continue
            cmd = [os.path.join(args.bindir, 'check_csv')] + flags + ['--patterns=pat.csv'] + extra
            r = testcase.run(case, cmd, cwd=tmp, input=ERRORS.encode() if stdin else None,
                             stdout=subprocess.PIPE, stderr=subprocess.PIPE)
            expected = ERRORS_OUT.replace('in.csv', '<stdin>') if stdin else ERRORS_OUT
            if r.returncode != 1 or r.stdout.decode() != expected:
                failures += 1
                print('FAIL input %s: exit %d\n%s%s' % (tag, r.returncode, r.stdout.decode(), r.stderr.decode()))
        # The random texts, seeded, in one run each (the kernels are cached after the first).
        rng = random.Random(1)
        for t in range(args.random):
            text = random_text(rng)
            r = run_check(args.bindir, flags, tmp, 'random %d' % t, RANDOM_PATTERNS, text, ['--max-errors=0'])
            if r is None:
                continue
            expected = reference(text)
            out = r.stdout.decode('utf-8', 'replace')
            if out != expected or r.returncode != (1 if expected else 0):
                failures += 1
                print('FAIL random %d: exit %d\n--- input\n%r\n--- expected\n%s--- got\n%s%s' %
                      (t, r.returncode, text, expected, out, r.stderr.decode('utf-8', 'replace')))
    if failures:
        print('check_csv_test: %d failures' % failures)
        return 1
    print('check_csv_test: all cases passed')
    return 0


if __name__ == '__main__':
    sys.exit(main())
