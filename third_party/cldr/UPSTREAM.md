# CLDR data imported from upstream

This directory holds files of the Unicode CLDR repository, at the same paths
as in CLDR (`LICENSE` is the CLDR license, which covers them):

| | |
|---|---|
| Repository | https://github.com/unicode-org/cldr.git |
| Commit | `267bae66b10db620caca6d5df88c1719fc0fd457` (release-49-12-g267bae66b, 2026-11-19) |
| Paths | `LICENSE` `common/README.md` `common/testData/README.md` `common/transforms` `common/testData/transforms` `common/supplemental/likelySubtags.xml` `common/supplemental/supplementalData.xml` `common/main/en.xml`  |
| Files | 678 |

## Branches

- `cldr-upstream` holds only pristine imports, made by
  `scripts/CLDR/import_cldr.sh <cldr-ref> <worktree>`.  Nothing else is ever
  committed to it.
- Development branches merge `cldr-upstream`.  Local changes to these files
  are commits of their own on top (subject prefix `cldr-local:`, one fix per
  commit, naming the CLDR ticket if there is one).

## Protecting cldr-upstream

Two guards keep everything but imports off `cldr-upstream`:

- The GitHub ruleset `CLDRUpstreamProtection` (Settings, Rules, Rulesets)
  rejects every push to the branch, its deletion and force pushes, with no
  bypass.  It is disabled only for the push of an import (see Updating).
- The pre-push hook `scripts/CLDR/pre-push` refuses, before anything is sent,
  a push to `cldr-upstream` of any commit but an import (a single-parent
  commit "Import CLDR ..." that changes only `third_party/cldr`), and the
  deletion or rewinding of the branch.  Install it in each clone, from the
  clone's main checkout (its worktrees share its hooks):

      ln -s "$(git rev-parse --show-toplevel)/scripts/CLDR/pre-push" \
            "$(git rev-parse --git-common-dir)/hooks/pre-push"

  A clone that already has a pre-push hook calls this one from it, passing on
  its arguments and standard input.  The ruleset covers clones without the
  hook, and `git push --no-verify`.

Neither guards a local `cldr-upstream`: a merge onto it shows only when its
push is refused.  Put it back, from another branch, with

    git fetch origin
    git branch -f cldr-upstream origin/cldr-upstream

## Reviewing local changes against CLDR

All local changes:

    git diff cldr-upstream -- :/third_party/cldr

As a patch for a CLDR checkout at the commit above:

    git diff cldr-upstream -- :/third_party/cldr | git -C <cldr> apply -p3

## Updating

    git worktree add ../cldr-upstream-wt cldr-upstream
    scripts/CLDR/import_cldr.sh <cldr-ref> ../cldr-upstream-wt
    git worktree remove ../cldr-upstream-wt
    gh api -X PUT 'repos/{owner}/{repo}/rulesets/29414540' -f enforcement=disabled
    git push origin cldr-upstream
    gh api -X PUT 'repos/{owner}/{repo}/rulesets/29414540' -f enforcement=active
    git merge cldr-upstream

The ruleset can also be switched in the GitHub settings: set the enforcement
status of `CLDRUpstreamProtection` to Disabled, then back to Active.

Conflicts arise only where a local change and an upstream change meet; a local
change that CLDR has adopted disappears from the diff after the merge.
