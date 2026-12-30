# ABNF imported from RFCs

This directory holds the ABNF of RFCs, extracted from the plain-text RFCs of
the RFC Editor, or from their v3 XML (Sections `XML`: the
`<sourcecode type="abnf">` blocks, `scripts/ABNF/abnf_xml.py`), by
`scripts/ABNF/import_abnf.py` (whose header comment says how), one file per
RFC: `rfcNNNN.abnf`.  The RFCs and their sections are those of
`scripts/ABNF/sources.txt`; `scripts/ABNF/xml-scan.tsv` records the v3 XML
RFCs scanned for ABNF (`scripts/ABNF/scan_xml_abnf.py`).  Their licence:
`LICENSE.md`.

| File | RFC | Sections | Source | SHA-256 of the source | Retrieved |
|---|---|---|---|---|---|
| `rfc3629.abnf` | 3629 | `4.` | https://www.rfc-editor.org/rfc/rfc3629.txt | `a2a3a39457d30420` | 2026-12-16 |
| `rfc3986.abnf` | 3986 | `Appendix A.` | https://www.rfc-editor.org/rfc/rfc3986.txt | `3102dae4b68cebe4` | 2026-12-16 |
| `rfc3987.abnf` | 3987 | `2.2.` | https://www.rfc-editor.org/rfc/rfc3987.txt | `7cc9e3c4e61ea326` | 2026-12-16 |
| `rfc4647.abnf` | 4647 | `2.1.` | https://www.rfc-editor.org/rfc/rfc4647.txt | `999e4e23ca5b8925` | 2026-12-16 |
| `rfc5234.abnf` | 5234 | `4.` `B.1.` | https://www.rfc-editor.org/rfc/rfc5234.txt | `fc871020f53baa6b` | 2026-12-16 |
| `rfc5322.abnf` | 5322 | `3.2.1.` `3.2.2.` `3.2.3.` `3.2.4.` `3.2.5.` `3.3.` `3.4.` `3.4.1.` `3.5.` `3.6.` `3.6.1.` `3.6.2.` `3.6.3.` `3.6.4.` `3.6.5.` `3.6.6.` `3.6.7.` `3.6.8.` `4.1.` `4.2.` `4.3.` `4.4.` `4.5.` `4.5.1.` `4.5.2.` `4.5.3.` `4.5.4.` `4.5.5.` `4.5.6.` `4.5.7.` `4.5.8.` | https://www.rfc-editor.org/rfc/rfc5322.txt | `cb459acca15a2aa8` | 2026-12-16 |
| `rfc8259.abnf` | 8259 | `2.` `3.` `4.` `5.` `6.` `7.` | https://www.rfc-editor.org/rfc/rfc8259.txt | `61a5378f4255c720` | 2026-12-16 |
| `rfc8657.abnf` | 8657 | XML | https://www.rfc-editor.org/rfc/rfc8657.xml | `0a39255d2dbca537` | 2026-12-25 |
| `rfc8659.abnf` | 8659 | XML | https://www.rfc-editor.org/rfc/rfc8659.xml | `3f894936b92845b9` | 2026-12-25 |
| `rfc8673.abnf` | 8673 | XML | https://www.rfc-editor.org/rfc/rfc8673.xml | `d60155c1edfc471c` | 2026-12-25 |
| `rfc8689.abnf` | 8689 | XML | https://www.rfc-editor.org/rfc/rfc8689.xml | `53e685659d8a2cbd` | 2026-12-25 |
| `rfc8723.abnf` | 8723 | XML | https://www.rfc-editor.org/rfc/rfc8723.xml | `10d623ea4783fd39` | 2026-12-25 |
| `rfc8760.abnf` | 8760 | XML | https://www.rfc-editor.org/rfc/rfc8760.xml | `fe9716c17e7e7af5` | 2026-12-25 |
| `rfc8787.abnf` | 8787 | XML | https://www.rfc-editor.org/rfc/rfc8787.xml | `7d0a7cd1b500ae07` | 2026-12-25 |
| `rfc8794.abnf` | 8794 | XML | https://www.rfc-editor.org/rfc/rfc8794.xml | `e7aeb567e6dce1f7` | 2026-12-25 |
| `rfc8802.abnf` | 8802 | XML | https://www.rfc-editor.org/rfc/rfc8802.xml | `f9a79b4dca02dee3` | 2026-12-25 |
| `rfc8807.abnf` | 8807 | XML | https://www.rfc-editor.org/rfc/rfc8807.xml | `872d24a014d11246` | 2026-12-25 |
| `rfc8827.abnf` | 8827 | XML | https://www.rfc-editor.org/rfc/rfc8827.xml | `e03cd0d888643ad6` | 2026-12-25 |
| `rfc8830.abnf` | 8830 | XML | https://www.rfc-editor.org/rfc/rfc8830.xml | `24b243592538fac3` | 2026-12-25 |
| `rfc8839.abnf` | 8839 | XML | https://www.rfc-editor.org/rfc/rfc8839.xml | `b5a6557af09848f1` | 2026-12-25 |
| `rfc8840.abnf` | 8840 | XML | https://www.rfc-editor.org/rfc/rfc8840.xml | `53422a69390d71e9` | 2026-12-25 |
| `rfc8841.abnf` | 8841 | XML | https://www.rfc-editor.org/rfc/rfc8841.xml | `bebe0c4dc42704c7` | 2026-12-25 |
| `rfc8842.abnf` | 8842 | XML | https://www.rfc-editor.org/rfc/rfc8842.xml | `967e80f7093053ac` | 2026-12-25 |
| `rfc8851.abnf` | 8851 | XML | https://www.rfc-editor.org/rfc/rfc8851.xml | `3f493f632042ea7f` | 2026-12-25 |
| `rfc8853.abnf` | 8853 | XML | https://www.rfc-editor.org/rfc/rfc8853.xml | `b7c7df60d92c2500` | 2026-12-25 |
| `rfc8855.abnf` | 8855 | XML | https://www.rfc-editor.org/rfc/rfc8855.xml | `21b19c5ada88e4fb` | 2026-12-25 |
| `rfc8856.abnf` | 8856 | XML | https://www.rfc-editor.org/rfc/rfc8856.xml | `a9d2131f0247dfbd` | 2026-12-25 |
| `rfc8864.abnf` | 8864 | XML | https://www.rfc-editor.org/rfc/rfc8864.xml | `48ee0caa3a75b6c7` | 2026-12-25 |
| `rfc8866.abnf` | 8866 | XML | https://www.rfc-editor.org/rfc/rfc8866.xml | `b2fde489c070dea6` | 2026-12-25 |
| `rfc8870.abnf` | 8870 | XML | https://www.rfc-editor.org/rfc/rfc8870.xml | `2c423812cb65ebf1` | 2026-12-25 |
| `rfc8876.abnf` | 8876 | XML | https://www.rfc-editor.org/rfc/rfc8876.xml | `eebdcb3f3761bb61` | 2026-12-25 |
| `rfc8888.abnf` | 8888 | XML | https://www.rfc-editor.org/rfc/rfc8888.xml | `15f3dabf1d9ff881` | 2026-12-25 |
| `rfc8894.abnf` | 8894 | XML | https://www.rfc-editor.org/rfc/rfc8894.xml | `a9249d9fa633f272` | 2026-12-25 |
| `rfc8898.abnf` | 8898 | XML | https://www.rfc-editor.org/rfc/rfc8898.xml | `e66fee8fb45fd27f` | 2026-12-25 |
| `rfc8905.abnf` | 8905 | XML | https://www.rfc-editor.org/rfc/rfc8905.xml | `b46ba175ee505a67` | 2026-12-25 |
| `rfc8941.abnf` | 8941 | XML | https://www.rfc-editor.org/rfc/rfc8941.xml | `17fe7f6fc75db9bd` | 2026-12-25 |
| `rfc8942.abnf` | 8942 | XML | https://www.rfc-editor.org/rfc/rfc8942.xml | `5b2fa4a73522bb40` | 2026-12-25 |
| `rfc8959.abnf` | 8959 | XML | https://www.rfc-editor.org/rfc/rfc8959.xml | `2e8b3f3e9019a3fb` | 2026-12-25 |
| `rfc8970.abnf` | 8970 | XML | https://www.rfc-editor.org/rfc/rfc8970.xml | `2f0850ffb8d4ce80` | 2026-12-25 |
| `rfc8977.abnf` | 8977 | XML | https://www.rfc-editor.org/rfc/rfc8977.xml | `251ae1752d7ce7ed` | 2026-12-25 |
| `rfc8984.abnf` | 8984 | XML | https://www.rfc-editor.org/rfc/rfc8984.xml | `cbbaa695ce81f645` | 2026-12-25 |
| `rfc8994.abnf` | 8994 | XML | https://www.rfc-editor.org/rfc/rfc8994.xml | `a94bd497c852780c` | 2026-12-25 |
| `rfc9039.abnf` | 9039 | XML | https://www.rfc-editor.org/rfc/rfc9039.xml | `2a0e8342d6dc8b3a` | 2026-12-25 |
| `rfc9042.abnf` | 9042 | XML | https://www.rfc-editor.org/rfc/rfc9042.xml | `7145546bb3491b21` | 2026-12-25 |
| `rfc9051.abnf` | 9051 | XML | https://www.rfc-editor.org/rfc/rfc9051.xml | `6b1eec11300a5ec7` | 2026-12-25 |
| `rfc9057.abnf` | 9057 | XML | https://www.rfc-editor.org/rfc/rfc9057.xml | `74e5e7b4ffb89202` | 2026-12-25 |
| `rfc9073.abnf` | 9073 | XML | https://www.rfc-editor.org/rfc/rfc9073.xml | `ff7d457fb23d7a71` | 2026-12-25 |
| `rfc9074.abnf` | 9074 | XML | https://www.rfc-editor.org/rfc/rfc9074.xml | `d91e93c684445aeb` | 2026-12-25 |
| `rfc9078.abnf` | 9078 | XML | https://www.rfc-editor.org/rfc/rfc9078.xml | `cf1b6c76e42decb2` | 2026-12-25 |
| `rfc9091.abnf` | 9091 | XML | https://www.rfc-editor.org/rfc/rfc9091.xml | `2d5a49f7286d06f8` | 2026-12-25 |
| `rfc9110.abnf` | 9110 | `Appendix A.` | https://www.rfc-editor.org/rfc/rfc9110.txt | `21c1cdce6ab0e550` | 2026-12-16 |
| `rfc9111.abnf` | 9111 | XML | https://www.rfc-editor.org/rfc/rfc9111.xml | `c45ce3a24ebebfcb` | 2026-12-25 |
| `rfc9112.abnf` | 9112 | XML | https://www.rfc-editor.org/rfc/rfc9112.xml | `ce82219c27237400` | 2026-12-25 |
| `rfc9116.abnf` | 9116 | XML | https://www.rfc-editor.org/rfc/rfc9116.xml | `5e708ae33b96adef` | 2026-12-25 |
| `rfc9163.abnf` | 9163 | XML | https://www.rfc-editor.org/rfc/rfc9163.xml | `224a51579b6cb767` | 2026-12-25 |
| `rfc9165.abnf` | 9165 | XML | https://www.rfc-editor.org/rfc/rfc9165.xml | `2c62cb02f1feb4c4` | 2026-12-25 |
| `rfc9171.abnf` | 9171 | XML | https://www.rfc-editor.org/rfc/rfc9171.xml | `ba8dcfc7826826c6` | 2026-12-25 |
| `rfc9193.abnf` | 9193 | XML | https://www.rfc-editor.org/rfc/rfc9193.xml | `df9eb3323b2b5d29` | 2026-12-25 |
| `rfc9208.abnf` | 9208 | XML | https://www.rfc-editor.org/rfc/rfc9208.xml | `2499ed0d94fcadaa` | 2026-12-25 |
| `rfc9253.abnf` | 9253 | XML | https://www.rfc-editor.org/rfc/rfc9253.xml | `016cf6a7f2e29420` | 2026-12-25 |
| `rfc9254.abnf` | 9254 | XML | https://www.rfc-editor.org/rfc/rfc9254.xml | `6edc92dd180a6b59` | 2026-12-25 |
| `rfc9271.abnf` | 9271 | XML | https://www.rfc-editor.org/rfc/rfc9271.xml | `a085d026e1ab6846` | 2026-12-25 |
| `rfc9309.abnf` | 9309 | XML | https://www.rfc-editor.org/rfc/rfc9309.xml | `3e4fc2c27e1599f6` | 2026-12-25 |
| `rfc9394.abnf` | 9394 | XML | https://www.rfc-editor.org/rfc/rfc9394.xml | `eee721eafeb4600d` | 2026-12-25 |
| `rfc9399.abnf` | 9399 | XML | https://www.rfc-editor.org/rfc/rfc9399.xml | `f3a5b36957b2e143` | 2026-12-25 |
| `rfc9402.abnf` | 9402 | XML | https://www.rfc-editor.org/rfc/rfc9402.xml | `18c01cd5c02e74e7` | 2026-12-25 |
| `rfc9421.abnf` | 9421 | XML | https://www.rfc-editor.org/rfc/rfc9421.xml | `9cd75504ddfab6a7` | 2026-12-25 |
| `rfc9422.abnf` | 9422 | XML | https://www.rfc-editor.org/rfc/rfc9422.xml | `dfdbbb8b1506daed` | 2026-12-25 |
| `rfc9449.abnf` | 9449 | XML | https://www.rfc-editor.org/rfc/rfc9449.xml | `58877de3e8c7a42f` | 2026-12-25 |
| `rfc9460.abnf` | 9460 | XML | https://www.rfc-editor.org/rfc/rfc9460.xml | `a4a6993d192124f2` | 2026-12-25 |
| `rfc9477.abnf` | 9477 | XML | https://www.rfc-editor.org/rfc/rfc9477.xml | `621d8320ae9080fd` | 2026-12-25 |
| `rfc9484.abnf` | 9484 | XML | https://www.rfc-editor.org/rfc/rfc9484.xml | `648fabcc9ec4f3f8` | 2026-12-25 |
| `rfc9485.abnf` | 9485 | XML | https://www.rfc-editor.org/rfc/rfc9485.xml | `dc4971bf552116bb` | 2026-12-25 |
| `rfc9495.abnf` | 9495 | XML | https://www.rfc-editor.org/rfc/rfc9495.xml | `9937a8162c4cf2b1` | 2026-12-25 |
| `rfc9517.abnf` | 9517 | XML | https://www.rfc-editor.org/rfc/rfc9517.xml | `f38cee7772ac8656` | 2026-12-25 |
| `rfc9535.abnf` | 9535 | XML | https://www.rfc-editor.org/rfc/rfc9535.xml | `48a5767c2681bc75` | 2026-12-25 |
| `rfc9553.abnf` | 9553 | XML | https://www.rfc-editor.org/rfc/rfc9553.xml | `fd5be29906e256e5` | 2026-12-25 |
| `rfc9554.abnf` | 9554 | XML | https://www.rfc-editor.org/rfc/rfc9554.xml | `511b784e06073a5a` | 2026-12-25 |
| `rfc9555.abnf` | 9555 | XML | https://www.rfc-editor.org/rfc/rfc9555.xml | `838790083982d061` | 2026-12-25 |
| `rfc9557.abnf` | 9557 | XML | https://www.rfc-editor.org/rfc/rfc9557.xml | `a7254494aa50671c` | 2026-12-25 |
| `rfc9562.abnf` | 9562 | XML | https://www.rfc-editor.org/rfc/rfc9562.xml | `4a8eac005d6f61d8` | 2026-12-25 |
| `rfc9585.abnf` | 9585 | XML | https://www.rfc-editor.org/rfc/rfc9585.xml | `39fa65fe1f500161` | 2026-12-25 |
| `rfc9586.abnf` | 9586 | XML | https://www.rfc-editor.org/rfc/rfc9586.xml | `371c08f0834746a8` | 2026-12-25 |
| `rfc9590.abnf` | 9590 | XML | https://www.rfc-editor.org/rfc/rfc9590.xml | `36d47516a78ed69c` | 2026-12-25 |
| `rfc9627.abnf` | 9627 | XML | https://www.rfc-editor.org/rfc/rfc9627.xml | `6475eabee1aabcf5` | 2026-12-25 |
| `rfc9649.abnf` | 9649 | XML | https://www.rfc-editor.org/rfc/rfc9649.xml | `5c01cff52e28b8d0` | 2026-12-25 |
| `rfc9651.abnf` | 9651 | XML | https://www.rfc-editor.org/rfc/rfc9651.xml | `b8812a558d46b69b` | 2026-12-25 |
| `rfc9676.abnf` | 9676 | XML | https://www.rfc-editor.org/rfc/rfc9676.xml | `deb5595001b1d501` | 2026-12-25 |
| `rfc9682.abnf` | 9682 | XML | https://www.rfc-editor.org/rfc/rfc9682.xml | `0d6de8c06fa7b4df` | 2026-12-25 |
| `rfc9698.abnf` | 9698 | XML | https://www.rfc-editor.org/rfc/rfc9698.xml | `e3fa080501a0fe77` | 2026-12-25 |
| `rfc9711.abnf` | 9711 | XML | https://www.rfc-editor.org/rfc/rfc9711.xml | `ddc9d0869df4429e` | 2026-12-25 |
| `rfc9729.abnf` | 9729 | XML | https://www.rfc-editor.org/rfc/rfc9729.xml | `ee5012ec007745af` | 2026-12-25 |
| `rfc9738.abnf` | 9738 | XML | https://www.rfc-editor.org/rfc/rfc9738.xml | `193a041dc61cb046` | 2026-12-25 |
| `rfc9755.abnf` | 9755 | XML | https://www.rfc-editor.org/rfc/rfc9755.xml | `c96b5472f915ab50` | 2026-12-25 |
| `rfc9758.abnf` | 9758 | XML | https://www.rfc-editor.org/rfc/rfc9758.xml | `ed463b5e514c094c` | 2026-12-25 |
| `rfc9788.abnf` | 9788 | XML | https://www.rfc-editor.org/rfc/rfc9788.xml | `0a10b00a179f0ac7` | 2026-12-25 |
| `rfc9804.abnf` | 9804 | XML | https://www.rfc-editor.org/rfc/rfc9804.xml | `cd9363430f83fc2d` | 2026-12-25 |
| `rfc9828.abnf` | 9828 | XML | https://www.rfc-editor.org/rfc/rfc9828.xml | `69d987a06ea81928` | 2026-12-25 |
| `rfc9839.abnf` | 9839 | XML | https://www.rfc-editor.org/rfc/rfc9839.xml | `82b30fa659e09ea4` | 2026-12-25 |
| `rfc9901.abnf` | 9901 | XML | https://www.rfc-editor.org/rfc/rfc9901.xml | `62b05ee582158a85` | 2026-12-25 |
| `rfc9953.abnf` | 9953 | XML | https://www.rfc-editor.org/rfc/rfc9953.xml | `f29790b175d9d8ba` | 2026-12-25 |
| `rfc9989.abnf` | 9989 | XML | https://www.rfc-editor.org/rfc/rfc9989.xml | `10591841c782e9ff` | 2026-12-25 |
| `rfc9990.abnf` | 9990 | XML | https://www.rfc-editor.org/rfc/rfc9990.xml | `e48115c3ea243517` | 2026-12-25 |
| `rfc9991.abnf` | 9991 | XML | https://www.rfc-editor.org/rfc/rfc9991.xml | `be75c22c8bca6785` | 2026-12-25 |
| `rfc10022.abnf` | 10022 | XML | https://www.rfc-editor.org/rfc/rfc10022.xml | `7a202e7c98c115da` | 2026-12-25 |
| `rfc10023.abnf` | 10023 | XML | https://www.rfc-editor.org/rfc/rfc10023.xml | `8e6ff3fd37c5bd8e` | 2026-12-25 |
| `rfc10034.abnf` | 10034 | XML | https://www.rfc-editor.org/rfc/rfc10034.xml | `e3a29040dbd3ab37` | 2026-12-25 |
| `rfc10050.abnf` | 10050 | XML | https://www.rfc-editor.org/rfc/rfc10050.xml | `be0aa7fadc24826e` | 2026-12-25 |
| `rfc10051.abnf` | 10051 | XML | https://www.rfc-editor.org/rfc/rfc10051.xml | `415505e6e2141746` | 2026-12-25 |
| `rfc10080.abnf` | 10080 | XML | https://www.rfc-editor.org/rfc/rfc10080.xml | `856a9ec064b6bfe2` | 2026-12-25 |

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
