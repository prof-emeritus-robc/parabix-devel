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
#  shows every local change (doc/working/rfc-grammars.md, decision 7).
#
#  Extraction from the plain-text RFC (https://www.rfc-editor.org/rfc/rfcN.txt):
#  each section runs from its heading (a line in column 0 beginning with the
#  heading given) to the next heading in column 0.  Page headers and footers
#  and form feeds are removed.  The ABNF begins at the first line that begins
#  a rule (a rule name, then = or =/); lines indented less than that line are
#  prose and are removed; the rest is dedented by that line's indentation,
#  and runs of blank lines become one.
#
#  Licence (third_party/ietf-abnf/LICENSE.md, written from LICENSE below):
#  each RFC is subject to the copyright policy in force when it was published.
#  The script finds it from the RFC's date and copyright statement, and begins
#  each file with the abbreviated notice that policy requires on extracted
#  material.  It stops at an RFC whose terms it does not know: one published
#  before RFC 3667 (February 2004) or after RFC 3978 (from November 2008, the
#  Trust Legal Provisions, whose legend for Code Components is still to be
#  added here), or one carrying a derivative-works limitation.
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
import urllib.request

DEST = 'third_party/ietf-abnf'
URL = 'https://www.rfc-editor.org/rfc/rfc{}.txt'
SOURCES = os.path.join(os.path.dirname(os.path.abspath(__file__)), 'sources.txt')

PAGE_LINE = re.compile(r'^(RFC \d+ .*|.*\[Page \d+\])\s*$')
RULE_START = re.compile(r'^(\s*)[A-Za-z][A-Za-z0-9-]*\s*=')


def read_sources():
    sources = {}
    with open(SOURCES) as f:
        for line in f:
            line = line.split('#', 1)[0].strip()
            if not line:
                continue
            fields = shlex.split(line)
            sources[fields[0]] = fields[1:]
    return sources


def fetch(number):
    with urllib.request.urlopen(URL.format(number)) as response:
        return response.read().decode('utf-8')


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
    if re.search(r'Copyright \(c\) \d{4} IETF Trust and the persons identified', text) or published[:2] >= (2008, 11):
        sys.exit(f'error: RFC {number} ({published[2]}) is under the Trust Legal Provisions; '
                 'the legend of their Section 6.d for Code Components is not added by this script yet')
    if published[:2] < (2004, 2):
        sys.exit(f'error: RFC {number} ({published[2]}) predates RFC 3667 (BCP 78); its terms are not handled')
    m = COPYRIGHT.search(text)
    if m is None:
        sys.exit(f'error: RFC {number}: no BCP 78 copyright statement found')
    holder, year = m.group(1), m.group(2)
    if published[:2] < (2005, 3):
        policy = 'RFC 3667'
    elif published[:2] < (2006, 10):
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
    for line in body[first:]:
        if not line.strip():
            if abnf and abnf[-1] != '':
                abnf.append('')
        elif len(line) - len(line.lstrip()) >= indent:
            abnf.append(line[indent:])
    while abnf and abnf[-1] == '':
        abnf.pop()
    return abnf


LICENSE = '''# Licence of the ABNF extracted from RFCs

The files `rfcNNNN.abnf` of this directory are extracts of RFCs: their ABNF,
with page breaks, prose and indentation removed (`scripts/ABNF/import_abnf.py`).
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
https://trustee.ietf.org/documents/trust-legal-provisions/tlp-5/).  Its own
copyright statement says so: "This document is subject to the rights, licenses
and restrictions contained in BCP 78".

| File | RFC | Published | Copyright statement | BCP 78 then |
|---|---|---|---|---|
{rows}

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
  it in place of the Internet Society.  Each file begins with that notice,
  for an "ABNF grammar", with the year and holder of the RFC's own copyright
  statement.
- **No limitation.**  None of these RFCs carries the derivative-works
  limitation of Section 5.2 (the import stops at one that does).
- **Attribution.**  Each file names its RFC and the sections extracted, and
  `UPSTREAM.md` its source.
- **Later RFCs.**  RFCs published from 10 November 2008 are under the Trust
  Legal Provisions: their Code Components are licensed under the Revised BSD
  License (Section 4.c), and carry the legend of Section 6.d or the licence
  text (Section 4.e).  None is imported yet; the import script stops at one
  until it adds that legend.

## Open point

The grant of Section 3.3(a)(E) is made by the contributors to the ISOC, the
IETF Trust and the IETF; RFC 3667 and RFC 3978 do not state it as a licence
to everyone.  That anyone may use the code rests on the IETF Trust's reading,
in its FAQ (https://trustee.ietf.org/about/faq/, "Can I use code that is
included in IETF Documents in my software?"):

- code of documents published from March 2005 to 10 November 2008 (RFC 5234)
  "can be used, copied, distributed and modified in any manner under the
  license grant contained in 3.3.a.E";
- before March 2005 (RFC 3986), "Code Components and textual portions of IETF
  Documents and Contributions were not differentiated", and there were
  "essentially no restrictions on re-use or modification of Code Components"
  without a derivative-works limitation.  The FAQ does not mention RFC 3667
  (February 2004), whose Section 3.3(a)(E) already made the grant above.

The responsibilities of the IETF Trust have passed to the IETF Intellectual
Property Management Corporation (https://trustee.ietf.org/), which could
confirm this reading.
'''


UPSTREAM = '''# ABNF imported from RFCs

This directory holds the ABNF of RFCs, extracted from the plain-text RFCs of
the RFC Editor by `scripts/ABNF/import_abnf.py` (whose header comment says
how), one file per RFC: `rfcNNNN.abnf`.  The RFCs and their sections are those
of `scripts/ABNF/sources.txt`.  Their licence: `LICENSE.md`.

| File | RFC | Sections | Source | SHA-256 of the source | Retrieved |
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
        text = fetch(n)
        sha = hashlib.sha256(text.encode('utf-8')).hexdigest()
        terms = copyright_terms(text, n)
        out = terms['notice'] + ['']
        for heading in sources[n]:
            out.append(f'; RFC {n}, section {heading}')
            out.extend(extract_section(text, heading, n))
            out.append('')
        with open(os.path.join(dest, f'rfc{n}.abnf'), 'w') as f:
            f.write('\n'.join(out))
        sections = ' '.join(f'`{h}`' for h in sources[n])
        rows[n] = f'| `rfc{n}.abnf` | {n} | {sections} | {URL.format(n)} | `{sha[:16]}` | {today} |'
        licence_rows[n] = (f'| `rfc{n}.abnf` | {n} | {terms["published"]} | {terms["statement"]} | '
                           f'{terms["policy"]} |')
    with open(upstream, 'w') as f:
        f.write(UPSTREAM.format(rows='\n'.join(rows[k] for k in sorted(rows, key=int))))
    with open(licence, 'w') as f:
        f.write(LICENSE.format(rows='\n'.join(licence_rows[k] for k in sorted(licence_rows, key=int))))
    subprocess.run(['git', '-C', wt, 'add', '--', DEST], check=True)
    message = 'Import IETF ABNF: ' + ', '.join(f'RFC {n} ({" ".join(sources[n])})' for n in numbers)
    subprocess.run(['git', '-C', wt, 'commit', '-q', '-m', message], check=True)
    print(message)


if __name__ == '__main__':
    main()
