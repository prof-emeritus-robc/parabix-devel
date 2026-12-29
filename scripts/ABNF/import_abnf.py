#!/usr/bin/env python3
#
#  import_abnf.py <worktree> [rfc-number ...]
#
#  Imports the ABNF of RFCs into third_party/ietf-abnf of <worktree>, which
#  must be a checkout of the branch abnf-upstream, and commits it there.  The
#  RFCs and their sections are those of scripts/ABNF/sources.txt (by default
#  all of them; or the RFC numbers given).
#
#  abnf-upstream holds only pristine imports: no local changes are ever
#  committed to it.  Development branches merge it, and local fixes (errata)
#  are commits of their own on top, subject prefix "abnf-local:", so that
#      git diff abnf-upstream -- :/third_party/ietf-abnf
#  shows every local change (doc/abnf-grammars.md §1.2).
#
#  Extraction from the plain-text RFC (https://www.rfc-editor.org/rfc/rfcN.txt):
#  each section runs from its heading (a line in column 0 beginning with the
#  heading given) to the next heading in column 0.  Page headers and footers
#  and form feeds are removed.  The ABNF begins at the first line that begins
#  a rule (a rule name, then = or =/); lines indented less than that line are
#  prose and are removed; the rest is dedented by that line's indentation.
#  A rule continues on lines that begin with white space (RFC 5234, section
#  3.1), so a dedented line in column 0 that neither begins a rule nor is a
#  comment begins prose (a note, a paragraph between groups of rules), which
#  is removed up to the next rule.  Runs of blank lines become one.
#
#  Extraction from the v3 XML RFC (https://www.rfc-editor.org/rfc/rfcN.xml),
#  for an RFC whose line of sources.txt gives the word xml in place of
#  headings, optionally followed by headings to restrict it to those sections:
#  the <sourcecode type="abnf"> (and <artwork type="abnf">) blocks, as
#  abnf_xml.py's header comment says.  scripts/ABNF/scan_xml_abnf.py finds the
#  RFCs whose v3 XML holds ABNF and adds them to sources.txt.
#
#  With $ABNF_CACHE set to a directory, the RFCs are read from it, and those
#  not there yet are fetched into it (as scan_xml_abnf.py --cache does).
#
#  Licence (third_party/ietf-abnf/LICENSE.md, written from LICENSE below):
#  each RFC is subject to the copyright policy in force when it was published.
#  The script finds it from the RFC's date and copyright statement, and begins
#  each file with the notice that policy requires on extracted material:
#      RFC 2026 (October 1996 to January 2004): the RFC's Full Copyright
#          Statement, which allows derivative works that assist in its
#          implementation if they include it;
#      RFC 3667, RFC 3978 (and RFC 4748) (February 2004 to October 2008):
#          the abbreviated notice of their Section 5.6;
#      Trust Legal Provisions 5.0 (from April 2015): the legend of its
#          Section 6.d (Revised BSD License) and the attribution of 4.d.
#  It stops at an RFC whose terms it does not handle: one published before
#  RFC 2026, under the Trust Legal Provisions 1.0 to 4.0 (November 2008 to
#  March 2015), or one carrying a derivative-works limitation.
#
#  Typical use, from the development checkout:
#      git worktree add ../abnf-upstream-wt abnf-upstream
#      scripts/ABNF/import_abnf.py ../abnf-upstream-wt
#      git worktree remove ../abnf-upstream-wt
#      gh api -X PUT 'repos/{owner}/{repo}/rulesets/29752305' -f enforcement=disabled
#      git push origin abnf-upstream
#      gh api -X PUT 'repos/{owner}/{repo}/rulesets/29752305' -f enforcement=active
#      git merge abnf-upstream
#
#  The GitHub ruleset ABNFUpstreamProtection (id 29752305) and the pre-push
#  hook scripts/CLDR/pre-push keep everything but these imports off
#  abnf-upstream (see "Protecting abnf-upstream" in
#  third_party/ietf-abnf/UPSTREAM.md, written from UPSTREAM below).

import datetime
import hashlib
import os
import re
import shlex
import subprocess
import sys
import time
import urllib.request

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import abnf_xml

DEST = 'third_party/ietf-abnf'
URL = 'https://www.rfc-editor.org/rfc/rfc{}.txt'
SOURCES = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'sources.txt')

PAGE_LINE = re.compile(r'^(RFC \d+ .*|.*\[Page \d+\])\s*$')
RULE_START = re.compile(r'^(\s*)[A-Za-z][A-Za-z0-9-]*\s*=')


def read_sources():
    """The RFCs and their headings; a line that begins with white space
    continues the headings of the line before."""
    sources = {}
    last = None
    with open(SOURCES) as f:
        for line in f:
            continued = line[:1].isspace()
            line = line.split('#', 1)[0].strip()
            if not line:
                continue
            fields = shlex.split(line)
            if continued:
                if last is None:
                    sys.exit(f'error: {SOURCES}: a continuation line before the first RFC')
                sources[last].extend(fields)
            else:
                last = fields[0]
                sources[last] = fields[1:]
    return sources


USER_AGENT = 'parabix-abnf-import/1.0 (+https://github.com/prof-emeritus-robc/parabix-devel)'


def fetch_url(url, cache=None, delay=1.0):
    """The bytes of url, from the cache directory if it is there (fetched
    into it if not), waiting delay seconds after each fetch."""
    if cache is None:
        cache = os.environ.get('ABNF_CACHE')
    path = os.path.join(cache, url.rsplit('/', 1)[-1]) if cache else None
    if path and os.path.exists(path):
        with open(path, 'rb') as f:
            return f.read()
    request = urllib.request.Request(url, headers={'User-Agent': USER_AGENT})
    with urllib.request.urlopen(request, timeout=60) as response:
        data = response.read()
    if path:
        os.makedirs(cache, exist_ok=True)
        with open(path + '.part', 'wb') as f:
            f.write(data)
        os.replace(path + '.part', path)
    time.sleep(delay)
    return data


def fetch(number):
    return fetch_url(URL.format(number)).decode('utf-8')


def tlp5_notice(year, number):
    """The notice of a file extracted from an RFC under the Trust Legal
    Provisions 5.0: the legend of Section 6.d and the attribution of 4.d."""
    return [f'; Copyright (c) {year} IETF Trust and the persons identified as authors of',
            '; the code.  All rights reserved.',
            ';',
            '; Redistribution and use in source and binary forms, with or without',
            '; modification, is permitted pursuant to, and subject to the license terms',
            '; contained in, the Revised BSD License set forth in Section 4.c of the IETF',
            "; Trust's Legal Provisions Relating to IETF Documents",
            '; (https://trustee.ietf.org/license-info).',
            ';',
            f'; This code was derived from IETF RFC {number}.  Please reproduce this note if',
            '; possible.',
            '; (The legend of Section 6.d and the attribution of Section 4.d of the Trust',
            '; Legal Provisions 5.0; see LICENSE.md.)']


MONTHS = ['January', 'February', 'March', 'April', 'May', 'June', 'July',
          'August', 'September', 'October', 'November', 'December']
PUBLISHED = re.compile(r'\b(' + '|'.join(MONTHS) + r')\s+(\d{4})\s*$')
COPYRIGHT = re.compile(r'Copyright \(C\) (The Internet Society|The IETF Trust) \((\d{4})\)')


def copyright_terms(text, number):
    """The terms of the RFC: its publication date, its copyright statement,
    the version of BCP 78 then in force, and the abbreviated notice of that
    version's Section 5.6 for material extracted from it."""
    published = None
    for line in text.split('\n')[:30]:
        m = PUBLISHED.search(line)
        if m:
            published = (int(m.group(2)), MONTHS.index(m.group(1)) + 1, f'{m.group(1)} {m.group(2)}')
            break
    if published is None:
        sys.exit(f'error: RFC {number}: no date of publication found')
    # The limitation stands in the Status of this Memo, on the first page.
    first_page = '\n'.join(text.split('\n')[:80])
    if re.search(r'may not be modified,\s+and\s+derivative\s+works', first_page):
        sys.exit(f'error: RFC {number} carries a derivative-works limitation')
    ym = published[:2]
    if ym < (1996, 10):
        sys.exit(f'error: RFC {number} ({published[2]}) predates RFC 2026; its terms are not handled')
    if (2008, 11) <= ym <= (2015, 3):
        sys.exit(f'error: RFC {number} ({published[2]}) is under the Trust Legal Provisions 1.0 to 4.0 '
                 '(or 5.0, from 25 March 2015); their terms are not handled')
    if ym > (2015, 3):
        m = re.search(r'Copyright \(c\) (\d{4}) IETF Trust and the persons identified as the', text)
        if m is None:
            sys.exit(f'error: RFC {number}: no Trust Legal Provisions copyright notice found')
        year = m.group(1)
        pre5378 = re.search(r'This document may contain material from IETF Documents or IETF\s+'
                            r'Contributions published or made publicly available before November\s+10, 2008',
                            text) is not None
        notice = tlp5_notice(year, number)
        return {'published': published[2], 'statement': f'Copyright (c) {year} IETF Trust and the authors',
                'policy': 'Trust Legal Provisions 5.0' + (' (pre-5378 material disclaimer)' if pre5378 else ''),
                'notice': notice}
    m = COPYRIGHT.search(text)
    if m is None:
        sys.exit(f'error: RFC {number}: no BCP 78 copyright statement found')
    holder, year = m.group(1), m.group(2)
    if ym < (2004, 2):
        # RFC 2026, Section 10.4(C): the Full Copyright Statement, which allows
        # derivative works that assist in the implementation if they include
        # "the above copyright notice and this paragraph".
        lines = text.split('\n')
        start = next((i for i, l in enumerate(lines) if re.match(r'^(\d+\.\s+)?Full Copyright Statement\s*$', l)), None)
        if start is None:
            sys.exit(f'error: RFC {number}: no Full Copyright Statement found')
        statement = []
        for line in lines[start + 1:]:
            line = line.replace('\f', '').rstrip()
            if line and not line[0].isspace():
                if PAGE_LINE.match(line):
                    continue
                break
            if line or (statement and statement[-1] != ''):
                statement.append(line.strip())
        while statement and statement[-1] == '':
            statement.pop()
        if not statement or not statement[0].startswith('Copyright (C) The Internet Society'):
            sys.exit(f'error: RFC {number}: the Full Copyright Statement is not as expected')
        notice = [f'; The Full Copyright Statement of RFC {number}:', ';']
        notice += [('; ' + l) if l else ';' for l in statement]
        notice += [';', '; (Included as RFC 2026, Section 10.4(C), requires; see LICENSE.md.)']
        return {'published': published[2], 'statement': f'Copyright (C) {holder} ({year})',
                'policy': 'RFC 2026', 'notice': notice}
    if ym < (2005, 3):
        policy = 'RFC 3667'
    elif ym < (2006, 10):
        policy = 'RFC 3978'
    else:
        policy = 'RFC 3978, as updated by RFC 4748'
    notice = [f'; Copyright (C) {holder} {year}.  This version of this ABNF grammar is part of',
              f'; RFC {number}; see the RFC itself for full legal notices.',
              f'; (The abbreviated notice of BCP 78 ({policy}), Section 5.6; see LICENSE.md.)']
    return {'published': published[2], 'statement': f'Copyright (C) {holder} ({year})',
            'policy': policy, 'notice': notice}


def extract_section(text, heading, number):
    lines = [l.replace('\f', '') for l in text.split('\n')]
    start = None
    for i, line in enumerate(lines):
        if line.startswith(heading + ' '):
            start = i + 1
            break
    if start is None:
        sys.exit(f'error: RFC {number} has no section heading "{heading}"')
    body = []
    for line in lines[start:]:
        if line and not line[0].isspace():
            if PAGE_LINE.match(line):
                continue
            break
        body.append(line.rstrip())
    first = next((i for i, l in enumerate(body) if RULE_START.match(l)), None)
    if first is None:
        sys.exit(f'error: RFC {number} section "{heading}" has no ABNF rule')
    indent = len(RULE_START.match(body[first]).group(1))
    abnf = []
    prose = False
    for line in body[first:]:
        if not line.strip():
            if abnf and abnf[-1] != '':
                abnf.append('')
        elif len(line) - len(line.lstrip()) >= indent:
            line = line[indent:]
            if not line[0].isspace():
                prose = not (RULE_START.match(line) or line.startswith(';'))
            if not prose:
                abnf.append(line)
    while abnf and abnf[-1] == '':
        abnf.pop()
    return abnf


LICENSE = '''# Licence of the ABNF extracted from RFCs

The files `rfcNNNN.abnf` of this directory are extracts of RFCs: their ABNF,
with page breaks, prose and indentation removed, or their ABNF blocks
(`scripts/ABNF/import_abnf.py`).
Parabix's own licence (OSL-3.0) does not apply to them: their terms are those
of the IETF for code included in its documents, as below.  This file records
the basis on which they are distributed, with its sources; it is not legal
advice.

## ABNF is a Code Component

The IETF's copyright policies distinguish the code included in IETF
documents, which may be extracted and used outside the IETF, from their text.
The IETF Trust's list of Code Components ("Code Components 3.0", 23 April
2009, https://trustee.ietf.org/documents/trust-legal-provisions/code-components-list-3/)
names "ABNF definitions" among them.

## Terms

An RFC remains subject to the copyright policy in force when it was published
(Trust Legal Provisions 5.0, Section 2.c,
https://trustee.ietf.org/documents/trust-legal-provisions/tlp-5/), as its own
copyright notice says ("subject to the rights, licenses and restrictions
contained in BCP 78", or "subject to BCP 78 and the IETF Trust's Legal
Provisions Relating to IETF Documents ... in effect on the date of
publication").  Each file begins with the notice its policy requires.

| File | RFC | Published | Copyright | Policy then |
|---|---|---|---|---|
{rows}

### RFC 2026 (October 1996 to January 2004)

Section 10.4(C) of RFC 2026 (BCP 9) puts a Full Copyright Statement in each
RFC, which allows "derivative works that comment on or otherwise explain it
or assist in its implementation" to be "prepared, copied, published and
distributed, in whole or in part, without restriction of any kind, provided
that the above copyright notice and this paragraph are included on all such
copies and derivative works".  A grammar for matching the text it defines
assists in its implementation; the file begins with the RFC's Full Copyright
Statement.

### RFC 3667, RFC 3978 and RFC 4748 (February 2004 to October 2008)

- **The grant.**  Section 3.3(a)(E) of RFC 3667 (BCP 78 from February 2004)
  and of RFC 3978 (from March 2005, updated by RFC 4748 from October 2006)
  grants, for "any executable code or code fragments that are included in any
  IETF Document", the right "to extract, copy, publish, display, distribute,
  modify and incorporate into other works, for any purpose (and not limited
  to use within the IETF Standards Process)", subject to the notices of
  Section 5.  The contributors grant it to the ISOC and the IETF (RFC 3667,
  RFC 3978), and to the IETF Trust and the IETF (RFC 4748, Section 2.2).
- **The notices.**  Section 5.6 of RFC 3667 and RFC 3978 lets "MIB modules,
  PIB modules and similar material commonly extracted from IETF Documents"
  carry an abbreviated notice in place of the full notices of Section 5
  ("For other types of components than 'MIB', substitute 'MIB module' with
  an appropriate identifier"); RFC 4748, Section 2.8, names the IETF Trust in
  it in place of the Internet Society.  The file begins with that notice, for
  an "ABNF grammar", with the year and holder of the RFC's own copyright
  statement.

### Trust Legal Provisions 5.0 (from 25 March 2015)

Section 4.c licenses Code Components under the Revised BSD License (the BSD
License of Section 4.c, compatible with the template
https://opensource.org/licenses/BSD-3-Clause).  Section 4.e requires
redistributions to include the licence text or the legend of Section 6.d;
Section 4.d asks for attribution ("This code was derived from IETF RFC
[number].  Please reproduce this note if possible.").  The file begins with
both.  The copyright notice of RFCs of 2015 to 2021 says "Simplified BSD
License": the Trust corrected the name to "Revised BSD License" in 2021 (TLP
5.0, preamble), the licence text unchanged.

The Trust Legal Provisions 1.0 to 4.0 (November 2008 to March 2015) are not
handled yet: the import stops at an RFC under them.

### Derivative-works limitations

An RFC may carry a notice that forbids modified versions (RFC 3667 and RFC
3978, Section 5.2; Trust Legal Provisions, Section 6.c).  The import stops
at one that does, on its first page.

## Open points

- **Who the grant of RFC 3667 and RFC 3978 is to.**  Their Section 3.3(a)(E)
  grant is made by the contributors to the ISOC, the IETF Trust and the IETF;
  they do not state it as a licence to everyone.  That anyone may use the
  code rests on the IETF Trust's reading, in its FAQ
  (https://trustee.ietf.org/about/faq/, "Can I use code that is included in
  IETF Documents in my software?"): code of documents published from March
  2005 to 10 November 2008 "can be used, copied, distributed and modified in
  any manner under the license grant contained in 3.3.a.E"; before March
  2005, "Code Components and textual portions of IETF Documents and
  Contributions were not differentiated", and there were "essentially no
  restrictions on re-use or modification of Code Components" without a
  derivative-works limitation.  The FAQ does not mention RFC 3667 (February
  2004), whose Section 3.3(a)(E) already made the grant above.
- **Material older than 10 November 2008 in later RFCs.**  An RFC marked
  "(pre-5378 material disclaimer)" in the table says that it "may contain
  material from IETF Documents or IETF Contributions published or made
  publicly available before November 10, 2008", whose owners "may not have
  granted the IETF Trust the right to allow modifications of such material
  outside the IETF Standards Process".  Its ABNF may come from such a
  document (RFC 8259's from RFC 4627, of July 2006).  Code of that period was
  licensed for modification by Section 3.3(a)(E) above, which the
  disclaimer does not mention.
- **Confirmation.**  The responsibilities of the IETF Trust have passed to
  the IETF Intellectual Property Management Corporation
  (https://trustee.ietf.org/), which could confirm these readings.
'''


UPSTREAM = '''# ABNF imported from RFCs

This directory holds the ABNF of RFCs, extracted from the plain-text RFCs of
the RFC Editor, or from their v3 XML (Sections `XML`: the
`<sourcecode type="abnf">` blocks, `scripts/ABNF/abnf_xml.py`), by
`scripts/ABNF/import_abnf.py` (whose header comment says how), one file per
RFC: `rfcNNNN.abnf`.  The RFCs and their sections are those of
`scripts/ABNF/sources.txt`; `scripts/ABNF/xml-scan.tsv` records the v3 XML
RFCs scanned for ABNF (`scripts/ABNF/scan_xml_abnf.py`).  Their licence:
`LICENSE.md`.

| File | RFC | Sections | Source | SHA-256 of the source (first 16 hex digits) | Retrieved |
|---|---|---|---|---|---|
{rows}

## Branches

- `abnf-upstream` holds only pristine imports, made by
  `scripts/ABNF/import_abnf.py <worktree>`.  Nothing else is ever committed
  to it.
- Development branches merge `abnf-upstream`.  Local changes to these files
  (verified errata, chiefly) are commits of their own on top (subject prefix
  `abnf-local:`, one fix per commit, naming the erratum).  The grammars'
  manifests (`rfcNNNN.manifest`: alphabet, imports) are written on the
  development branches, not imported.

All local changes:

    git diff abnf-upstream -- :/third_party/ietf-abnf

## Protecting abnf-upstream

Two guards keep everything but imports off `abnf-upstream`:

- The GitHub ruleset `ABNFUpstreamProtection` (id 29752305; Settings, Rules,
  Rulesets) rejects every push to the branch, its deletion and force pushes,
  with no bypass.  It is disabled only for the push of an import (see
  Updating).
- The pre-push hook `scripts/CLDR/pre-push` (which guards `cldr-upstream`
  too) refuses, before anything is sent, a push to `abnf-upstream` of any
  commit but an import (a single-parent commit "Import IETF ABNF: ..." that
  changes only `third_party/ietf-abnf`), and the deletion or rewinding of
  the branch.  Install it in each clone, from the clone's main checkout (its
  worktrees share its hooks):

      ln -s "$(git rev-parse --show-toplevel)/scripts/CLDR/pre-push" \\
            "$(git rev-parse --git-common-dir)/hooks/pre-push"

  The hook run is the file as it is in the branch checked out.  The ruleset
  covers clones without the hook, and `git push --no-verify`.

Neither guards a local `abnf-upstream`: a merge onto it shows only when its
push is refused.  Put it back, from another branch, with

    git fetch origin
    git branch -f abnf-upstream origin/abnf-upstream

## Updating

    git worktree add ../abnf-upstream-wt abnf-upstream
    scripts/ABNF/import_abnf.py ../abnf-upstream-wt [rfc-number ...]
    git worktree remove ../abnf-upstream-wt
    gh api -X PUT 'repos/{{owner}}/{{repo}}/rulesets/29752305' -f enforcement=disabled
    git push origin abnf-upstream
    gh api -X PUT 'repos/{{owner}}/{{repo}}/rulesets/29752305' -f enforcement=active
    git merge abnf-upstream

New RFCs are added to `scripts/ABNF/sources.txt` first, on the development
branch.
'''


def main():
    if len(sys.argv) < 2:
        sys.exit(f'usage: {sys.argv[0]} <worktree on branch abnf-upstream> [rfc-number ...]')
    wt = os.path.abspath(sys.argv[1])
    branch = subprocess.run(['git', '-C', wt, 'branch', '--show-current'],
                            capture_output=True, text=True, check=True).stdout.strip()
    if branch != 'abnf-upstream':
        sys.exit(f"error: {wt} is on branch '{branch}', not abnf-upstream")
    status = subprocess.run(['git', '-C', wt, 'status', '--porcelain', '--', DEST],
                            capture_output=True, text=True, check=True).stdout
    if status:
        sys.exit(f'error: {wt}/{DEST} has uncommitted changes')
    sources = read_sources()
    numbers = sys.argv[2:] or list(sources)
    for n in numbers:
        if n not in sources:
            sys.exit(f'error: RFC {n} is not in {SOURCES}')
    dest = os.path.join(wt, DEST)
    os.makedirs(dest, exist_ok=True)
    today = datetime.date.today().isoformat()
    # The rows of UPSTREAM.md and LICENSE.md: kept for the RFCs not imported now.
    def read_rows(path):
        rows = {}
        if os.path.exists(path):
            with open(path) as f:
                for line in f:
                    m = re.match(r'^\| `rfc(\d+)\.abnf` \|', line)
                    if m:
                        rows[m.group(1)] = line.rstrip('\n')
        return rows
    upstream = os.path.join(dest, 'UPSTREAM.md')
    licence = os.path.join(dest, 'LICENSE.md')
    rows = read_rows(upstream)
    licence_rows = read_rows(licence)
    for n in numbers:
        if sources[n][:1] == ['xml']:
            url = abnf_xml.URL.format(n)
            data = fetch_url(url)
            sha = hashlib.sha256(data).hexdigest()
            try:
                root = abnf_xml.parse(data)
                terms = abnf_xml.copyright_terms(root, n, tlp5_notice)
                abnf, _ = abnf_xml.extract(root, n, sources[n][1:])
            except abnf_xml.ExtractError as e:
                sys.exit(f'error: RFC {n}: {e}')
            out = terms['notice'] + [''] + abnf + ['']
            sections = 'XML' + ''.join(f' `{h}`' for h in sources[n][1:])
        else:
            url = URL.format(n)
            text = fetch(n)
            sha = hashlib.sha256(text.encode('utf-8')).hexdigest()
            terms = copyright_terms(text, n)
            out = terms['notice'] + ['']
            for heading in sources[n]:
                out.append(f'; RFC {n}, section {heading}')
                out.extend(extract_section(text, heading, n))
                out.append('')
            sections = ' '.join(f'`{h}`' for h in sources[n])
        with open(os.path.join(dest, f'rfc{n}.abnf'), 'w') as f:
            f.write('\n'.join(out))
        rows[n] = f'| `rfc{n}.abnf` | {n} | {sections} | {url} | `{sha[:16]}` | {today} |'
        licence_rows[n] = (f'| `rfc{n}.abnf` | {n} | {terms["published"]} | {terms["statement"]} | '
                           f'{terms["policy"]} |')
    with open(upstream, 'w') as f:
        f.write(UPSTREAM.format(rows='\n'.join(rows[k] for k in sorted(rows, key=int))))
    with open(licence, 'w') as f:
        f.write(LICENSE.format(rows='\n'.join(licence_rows[k] for k in sorted(licence_rows, key=int))))
    subprocess.run(['git', '-C', wt, 'add', '--', DEST], check=True)
    def described(n):
        return 'XML' + ''.join(' ' + h for h in sources[n][1:]) if sources[n][:1] == ['xml'] else ' '.join(sources[n])
    message = 'Import IETF ABNF: ' + ', '.join(f'RFC {n} ({described(n)})' for n in numbers)
    if len(message) > 200:
        message = (f'Import IETF ABNF: {len(numbers)} RFCs\n\n' +
                   '\n'.join(f'RFC {n} ({described(n)})' for n in numbers))
    subprocess.run(['git', '-C', wt, 'commit', '-q', '-m', message], check=True)
    print(message)


if __name__ == '__main__':
    main()
