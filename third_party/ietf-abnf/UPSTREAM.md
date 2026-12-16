# ABNF imported from RFCs

This directory holds the ABNF of RFCs, extracted from the plain-text RFCs of
the RFC Editor by `scripts/ABNF/import_abnf.py` (whose header comment says
how), one file per RFC: `rfcNNNN.abnf`.  The RFCs and their sections are those
of `scripts/ABNF/sources.txt`.

| File | RFC | Sections | Source | SHA-256 of the source | Retrieved |
|---|---|---|---|---|---|
| `rfc3986.abnf` | 3986 | `Appendix A.` | https://www.rfc-editor.org/rfc/rfc3986.txt | `3102dae4b68cebe4` | 2026-12-16 |
| `rfc5234.abnf` | 5234 | `4.` `B.1.` | https://www.rfc-editor.org/rfc/rfc5234.txt | `fc871020f53baa6b` | 2026-12-16 |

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
