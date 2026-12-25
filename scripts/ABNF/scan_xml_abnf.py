#!/usr/bin/env python3
#
#  scan_xml_abnf.py [--from N] [--to N] [--index FILE] [--cache DIR]
#                   [--delay SECONDS] [--abnf-re PATH] [--no-sources] [rfc ...]
#
#  Finds the RFCs published in the v3 XML format whose XML holds ABNF
#  (<sourcecode type="abnf"> or type="abnf9110", abnf_xml.py), records the outcome for each in
#  scripts/ABNF/xml-scan.tsv, and adds each RFC with ABNF to
#  scripts/ABNF/sources.txt as "N xml" (unless it is there already, or
#  --no-sources), for import_abnf.py to import on abnf-upstream.  Run it on a
#  development branch (doc/abnf-grammars.md §1.2):
#
#      scripts/ABNF/scan_xml_abnf.py --cache ../rfc-xml --abnf-re build/bin/abnf_re
#      git worktree add ../abnf-upstream-wt abnf-upstream
#      ABNF_CACHE=../rfc-xml scripts/ABNF/import_abnf.py ../abnf-upstream-wt $(scripts/ABNF/scan_xml_abnf.py --list)
#
#  The RFCs scanned are those of the RFC Editor's index
#  (https://www.rfc-editor.org/rfc-index.xml, or --index FILE) that list the
#  XML format, or are numbered 8650 or above, within --from and --to; or the
#  RFC numbers given.  Each XML is fetched once (into --cache DIR, read from
#  there on later runs), with --delay seconds (default 1) between fetches.
#  With --abnf-re, each grammar is checked with abnf_re: whether it loads, and
#  how many of its rules are unavailable.
#
#  --list prints the RFCs of xml-scan.tsv with ABNF, and does nothing else.
#
#  Outcomes: abnf (imported), no-abnf (the XML has no ABNF block, or its
#  blocks define no rule), not-v3, no-xml (none published: HTTP 404),
#  refused (its terms: a derivative-works limitation), error (fetch or parse).

import argparse
import os
import re
import subprocess
import sys
import tempfile
import urllib.error
import xml.etree.ElementTree as ET

HERE = os.path.dirname(os.path.abspath(__file__))
sys.path.insert(0, HERE)
import abnf_xml
import import_abnf

INDEX_URL = 'https://www.rfc-editor.org/rfc-index.xml'
SCAN = os.path.join(HERE, 'xml-scan.tsv')
COLUMNS = ['rfc', 'outcome', 'blocks', 'list-blocks', 'rules', 'duplicates', 'conflicts', 'collected',
           'grammar', 'rules-unavailable', 'detail']
FIRST_V3 = 8650


def candidates(index_data, lo, hi):
    """The RFC numbers of the index that list the XML format, or are numbered
    FIRST_V3 or above, between lo and hi."""
    root = ET.fromstring(index_data)
    numbers = []
    for entry in root.iter():
        if abnf_xml.local(entry.tag) != 'rfc-entry':
            continue
        doc = next((c for c in entry if abnf_xml.local(c.tag) == 'doc-id'), None)
        if doc is None or not re.fullmatch(r'RFC\d+', (doc.text or '').strip()):
            continue
        n = int(doc.text.strip()[3:])
        formats = {(f.text or '').strip().upper() for f in entry.iter() if abnf_xml.local(f.tag) == 'file-format'}
        if ('XML' in formats or n >= FIRST_V3) and lo <= n <= hi:
            numbers.append(n)
    return sorted(set(numbers))


def check_grammar(abnf_re, number, lines):
    """Whether the grammar loads with abnf_re ('loads' or 'error: ...'), and
    the number of its rules that are unavailable."""
    with tempfile.TemporaryDirectory() as d:
        path = os.path.join(d, f'rfc{number}.abnf')
        with open(path, 'w') as f:
            f.write('\n'.join(lines) + '\n')
        r = subprocess.run([abnf_re, path], capture_output=True, text=True, timeout=120)
    if r.returncode != 0:
        msg = ' '.join((r.stderr or r.stdout).replace(path + ':', 'line ').split())
        return 'error: ' + msg[:300], ''
    m = re.search(r'^# \S+: (\d+) rules, (\d+) unavailable$', r.stdout, re.M)
    return 'loads', m.group(2) if m else ''


def read_scan():
    rows = {}
    if os.path.exists(SCAN):
        with open(SCAN) as f:
            for line in f:
                if line.startswith('#') or line.startswith('rfc\t') or not line.strip():
                    continue
                fields = line.rstrip('\n').split('\t')
                rows[int(fields[0])] = dict(zip(COLUMNS, fields + [''] * (len(COLUMNS) - len(fields))))
    return rows


def write_scan(rows):
    with open(SCAN, 'w') as f:
        f.write('# The v3 XML RFCs scanned for ABNF by scripts/ABNF/scan_xml_abnf.py '
                '(outcomes: its header comment).\n')
        f.write('\t'.join(COLUMNS) + '\n')
        for n in sorted(rows):
            f.write('\t'.join(str(rows[n].get(c, '')).replace('\t', ' ') for c in COLUMNS) + '\n')


def scan_one(n, cache, delay, abnf_re):
    row = {'rfc': n}
    url = abnf_xml.URL.format(n)
    try:
        data = import_abnf.fetch_url(url, cache, delay)
    except urllib.error.HTTPError as e:
        row.update(outcome='no-xml' if e.code == 404 else 'error', detail=f'HTTP {e.code}')
        return row
    except Exception as e:
        row.update(outcome='error', detail=f'fetch: {e}')
        return row
    try:
        root = abnf_xml.parse(data)
    except abnf_xml.ExtractError as e:
        row.update(outcome='not-v3' if 'not a v3' in str(e) else 'error', detail=str(e))
        return row
    try:
        lines, summary = abnf_xml.extract(root, n)
    except abnf_xml.ExtractError as e:
        row.update(outcome='no-abnf', detail=str(e))
        return row
    try:
        terms = abnf_xml.copyright_terms(root, n, import_abnf.tlp5_notice)
    except abnf_xml.ExtractError as e:
        row.update(outcome='refused', detail=str(e))
        return row
    row.update(outcome='abnf', blocks=summary['blocks'], rules=summary['rules'],
               **{'list-blocks': summary['list-blocks']},
               duplicates=summary['duplicates'], conflicts=summary['conflicts'],
               collected=summary['collected'] or '', detail=terms['policy'])
    if abnf_re:
        row['grammar'], row['rules-unavailable'] = check_grammar(abnf_re, n, terms['notice'] + [''] + lines)
    return row


def add_sources(numbers):
    sources = import_abnf.read_sources()
    new = [n for n in numbers if str(n) not in sources]
    if not new:
        return 0
    with open(import_abnf.SOURCES) as f:
        text = f.read()
    marker = '# From the v3 XML: all the ABNF of the RFC (scripts/ABNF/scan_xml_abnf.py).\n'
    if marker not in text:
        text = text.rstrip('\n') + '\n' + marker
    text = text.rstrip('\n') + '\n' + ''.join(f'{n}\txml\n' for n in new)
    with open(import_abnf.SOURCES, 'w') as f:
        f.write(text)
    return len(new)


def main():
    ap = argparse.ArgumentParser(description='Scan v3 XML RFCs for ABNF (see the header comment).')
    ap.add_argument('rfcs', nargs='*', type=int)
    ap.add_argument('--from', dest='lo', type=int, default=0)
    ap.add_argument('--to', dest='hi', type=int, default=10 ** 6)
    ap.add_argument('--index')
    ap.add_argument('--cache')
    ap.add_argument('--delay', type=float, default=1.0)
    ap.add_argument('--abnf-re')
    ap.add_argument('--no-sources', action='store_true')
    ap.add_argument('--list', action='store_true')
    args = ap.parse_args()
    rows = read_scan()
    if args.list:
        print(' '.join(str(n) for n in sorted(rows) if rows[n]['outcome'] == 'abnf'))
        return
    if args.rfcs:
        numbers = args.rfcs
    else:
        if args.index:
            with open(args.index, 'rb') as f:
                index = f.read()
        else:
            index = import_abnf.fetch_url(INDEX_URL, None, args.delay)
        numbers = candidates(index, args.lo, args.hi)
    counts = {}
    for i, n in enumerate(numbers):
        row = scan_one(n, args.cache, args.delay, args.abnf_re)
        rows[n] = row
        counts[row['outcome']] = counts.get(row['outcome'], 0) + 1
        print(f'[{i + 1}/{len(numbers)}] RFC {n}: {row["outcome"]}'
              + (f' ({row.get("detail")})' if row['outcome'] != 'abnf' else
                 f' ({row["rules"]} rules{", " + row["grammar"] if row.get("grammar") else ""})'),
              file=sys.stderr)
        if (i + 1) % 50 == 0:
            write_scan(rows)
    write_scan(rows)
    added = 0 if args.no_sources else add_sources(sorted(n for n in rows if rows[n]['outcome'] == 'abnf'))
    print(', '.join(f'{k}: {v}' for k, v in sorted(counts.items())) + f'; {added} added to sources.txt')


if __name__ == '__main__':
    main()
