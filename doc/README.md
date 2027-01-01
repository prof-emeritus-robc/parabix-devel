# Parabix documentation

## For users

| Document | Contents |
|---|---|
| [../README-icgrep.md](../README-icgrep.md) | icgrep, the regular expression search tool |
| [../README-xlit.md](../README-xlit.md) | xlit, the CLDR transforms |
| [../README-csv.md](../README-csv.md) | The CSV tools |
| [../README-transcoding.md](../README-transcoding.md) | The transcoders and normalizers |
| [../README-utilities.md](../README-utilities.md) | `wcount`, `hexlines` |
| [using-the-tools.md](using-the-tools.md) | Input and output conventions shared by the tools; the object cache |
| [install.md](install.md) | Installing: tool sets, for all users, the system-wide cache, packages |
| [command-line-reference.md](command-line-reference.md) | Every option of every tool (generated) |
| [ICU-uconv-CLDR-issues.md](ICU-uconv-CLDR-issues.md) | Where ICU, uconv and the CLDR data differ from the rules, and xlit's intended differences from ICU |
| [xlit-ICU-comparison.md](xlit-ICU-comparison.md) | xlit against ICU4C, ICU4J and uconv on every transform: outputs and speed |
| [pxre.md](pxre.md) | PXRE, the Parabix regular expression syntax and its meaning: classical constructs, lookarounds, references, Unicode (UTS #18 conformance), the PXRE extensions, the design choices and limitations, and the guarantee against exponential matching |
| [known-bugs.md](known-bugs.md) | Open bugs, each with a reproduction |

## For developers

Summaries of how the code works, the choices behind it and the open work. Code
comments cite their sections (`doc/xlit.md §5.2`).

| Document | Contents |
|---|---|
| [re-modes.md](re-modes.md) | The regular expression engine: indexing modes, strategies, known gaps |
| [pablo.md](pablo.md) | Pablo: `While` loops and their carries, how to write a loop that is correct across blocks, and possible extensions |
| [abnf-grammars.md](abnf-grammars.md) | The ABNF grammars of RFCs as named regular expressions: the data, the translation, `abnf_re` |
| [normalization.md](normalization.md) | NFD, NFKD and NFC, and normalization within a mask |
| [xlit.md](xlit.md) | How xlit turns a CLDR transform into a pipeline |
| [xlit-revisits.md](xlit-revisits.md) | xlit's revisit rules (`X → A \| B`) |
| [filter-by-mask.md](filter-by-mask.md) | FilterByMask: filtering streams by a mask, its modes and how they are chosen |
| [spread-by-mask.md](spread-by-mask.md) | SpreadByMask and MergeByMask: spreading and merging streams by a mask, their modes and how they are chosen |
| [command-line-options.md](command-line-options.md) | How the tools' options are defined, organized and shown |
| [coverage.md](coverage.md) | Measuring what each test case covers, in the C++ sources and in the generated code |
| [research_tools.md](research_tools.md) | The research tools in `research/tools` |
| [working/](working/) | Plans for work under way |

Retired plans are kept at the git tag `doc-archive-2026-12`.

Other documents sit beside their code: the minimal regression cases
([../QA/minimal/README.md](../QA/minimal/README.md)), the combinatorial tests of xlit
([../QA/xlit_combinatorial/README.md](../QA/xlit_combinatorial/README.md)), the
tokenizer ([../research/tools/lex/README.md](../research/tools/lex/README.md)) and the
study of icgrep on the ReDoS examples ([../QA/ReDoS/README.md](../QA/ReDoS/README.md)).
