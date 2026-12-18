# ABNF imported from RFCs

This directory holds the ABNF of RFCs, extracted from the plain-text RFCs of
the RFC Editor by `scripts/ABNF/import_abnf.py` (whose header comment says
how), one file per RFC: `rfcNNNN.abnf`.  The RFCs and their sections are those
of `scripts/ABNF/sources.txt`.  Their licence: `LICENSE.md`.

| File | RFC | Sections | Source | SHA-256 of the source | Retrieved |
|---|---|---|---|---|---|
| `rfc3629.abnf` | 3629 | `4.` | https://www.rfc-editor.org/rfc/rfc3629.txt | `a2a3a39457d30420` | 2026-12-16 |
| `rfc3986.abnf` | 3986 | `Appendix A.` | https://www.rfc-editor.org/rfc/rfc3986.txt | `3102dae4b68cebe4` | 2026-12-16 |
| `rfc3987.abnf` | 3987 | `2.2.` | https://www.rfc-editor.org/rfc/rfc3987.txt | `7cc9e3c4e61ea326` | 2026-12-16 |
| `rfc4647.abnf` | 4647 | `2.1.` | https://www.rfc-editor.org/rfc/rfc4647.txt | `999e4e23ca5b8925` | 2026-12-16 |
| `rfc5234.abnf` | 5234 | `4.` `B.1.` | https://www.rfc-editor.org/rfc/rfc5234.txt | `fc871020f53baa6b` | 2026-12-16 |
| `rfc5322.abnf` | 5322 | `3.2.1.` `3.2.2.` `3.2.3.` `3.2.4.` `3.2.5.` `3.3.` `3.4.` `3.4.1.` `3.5.` `3.6.` `3.6.1.` `3.6.2.` `3.6.3.` `3.6.4.` `3.6.5.` `3.6.6.` `3.6.7.` `3.6.8.` `4.1.` `4.2.` `4.3.` `4.4.` `4.5.` `4.5.1.` `4.5.2.` `4.5.3.` `4.5.4.` `4.5.5.` `4.5.6.` `4.5.7.` `4.5.8.` | https://www.rfc-editor.org/rfc/rfc5322.txt | `cb459acca15a2aa8` | 2026-12-16 |
| `rfc8259.abnf` | 8259 | `2.` `3.` `4.` `5.` `6.` `7.` | https://www.rfc-editor.org/rfc/rfc8259.txt | `61a5378f4255c720` | 2026-12-16 |
| `rfc9110.abnf` | 9110 | `Appendix A.` | https://www.rfc-editor.org/rfc/rfc9110.txt | `21c1cdce6ab0e550` | 2026-12-16 |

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

      ln -s "$(git rev-parse --show-toplevel)/scripts/CLDR/pre-push" \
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
    gh api -X PUT 'repos/{owner}/{repo}/rulesets/29752305' -f enforcement=disabled
    git push origin abnf-upstream
    gh api -X PUT 'repos/{owner}/{repo}/rulesets/29752305' -f enforcement=active
    git merge abnf-upstream

New RFCs are added to `scripts/ABNF/sources.txt` first, on the development
branch.
