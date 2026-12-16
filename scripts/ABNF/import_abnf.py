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


UPSTREAM = '''# ABNF imported from RFCs

This directory holds the ABNF of RFCs, extracted from the plain-text RFCs of
the RFC Editor by `scripts/ABNF/import_abnf.py` (whose header comment says
how), one file per RFC: `rfcNNNN.abnf`.  The RFCs and their sections are those
of `scripts/ABNF/sources.txt`.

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
    # The rows of UPSTREAM.md: kept for the RFCs not imported now.
    upstream = os.path.join(dest, 'UPSTREAM.md')
    rows = {}
    if os.path.exists(upstream):
        with open(upstream) as f:
            for line in f:
                m = re.match(r'^\| `rfc(\d+)\.abnf` \|', line)
                if m:
                    rows[m.group(1)] = line.rstrip('\n')
    for n in numbers:
        text = fetch(n)
        sha = hashlib.sha256(text.encode('utf-8')).hexdigest()
        out = []
        for heading in sources[n]:
            out.append(f'; RFC {n}, section {heading}')
            out.extend(extract_section(text, heading, n))
            out.append('')
        with open(os.path.join(dest, f'rfc{n}.abnf'), 'w') as f:
            f.write('\n'.join(out))
        sections = ' '.join(f'`{h}`' for h in sources[n])
        rows[n] = f'| `rfc{n}.abnf` | {n} | {sections} | {URL.format(n)} | `{sha[:16]}` | {today} |'
    with open(upstream, 'w') as f:
        f.write(UPSTREAM.format(rows='\n'.join(rows[k] for k in sorted(rows, key=int))))
    subprocess.run(['git', '-C', wt, 'add', '--', DEST], check=True)
    message = 'Import IETF ABNF: ' + ', '.join(f'RFC {n} ({" ".join(sources[n])})' for n in numbers)
    subprocess.run(['git', '-C', wt, 'commit', '-q', '-m', message], check=True)
    print(message)


if __name__ == '__main__':
    main()
