# Grapheme-based indexing in the PXRE engine: working plan

Status: 2027-01-02. Stages 0 to 6 are done, on the branch `grapheme-indexing`. Stage 7 waits for the
measurements (§8). How the modes work now is in [re-modes.md](../re-modes.md) §2.

Today `(?g)` is rewritten into code point matching with `\b{g}` around every item
(`resolveGraphemeMode`, `lib/re/unicode/boundaries.cpp`). This plan adds two modes in
which a position of the RE is a grapheme cluster:

| Mode | Streams | Index | Analogue today |
|---|---|---|---|
| **Cluster indexed** (variant 1) | one position per code point | `GC_index`: the last code point of each cluster | UTF-8 indexed |
| **Cluster mode** (variant 2) | one position per cluster | none needed | Unicode indexed |

## 1. Summary of the design

- **One lowering for both.** Each item of a `(?g)` RE becomes a class of clusters of
  length 1, over a *cluster alphabet* whose codes are computed once, at the last code
  point of each cluster. Variant 1 reads the code streams in place, with the index.
  Variant 2 filters them by the index. The RE compiled is the same.
- **Build variant 2 first.** The engine already accepts a multiplexed source with one
  position per character (`RE_context::encoding`), so it needs few engine changes.
  Variant 1 needs about a dozen tests of "UTF-8 indexed" generalized.
- **The present rewrite stays** for what neither mode can take (§6), and as the
  reference in tests.
- **Fixed first:** CR LF as one cluster, and boundaries at region edges (§3).

## 2. What happens today

### Capability

Checked with icgrep built from `59fff208d` (LLVM 18, x86-64):

| Pattern | Lines (`-c`) | `-o` |
|---|---|---|
| `(?g).` | works | error: no span algorithm |
| `(?g).{3,8}x` | works | error |
| `(?g).{12}x`, `(?g)[^x]{12}`, `(?g)^.{1,20}$` | error: expanded beyond 10 copies | error |
| `(?g)[a-z]{12}`, `(?g)\w{12}` | works | works |

The cause is that `.` and negated classes become `\b{g} . (\B{g} .)* \b{g}`, of unbounded
length. So they have no log₂ repetition, fixed length, length classes or exact span. With
clusters as the unit of length they have all four. `--replace=Z '(?g).'` fails for
the same reason, and would need §7 stage 6.

### Time

Median of 11 warm runs, in ms, one thread, 60 MB of generated text, 2.3 GHz Xeon VM. About 33–40 ms of
each is start-up. *hi* is mostly Devanagari; *mixed* is Devanagari, decomposed French,
emoji and English.

| Pattern (`-c`) | Mode | ascii | hi | mixed |
|---|---|---|---|---|
| `.z` | UTF-8 indexed | 49 | 50 | 48 |
| `(?g).z` | UTF-8 indexed | 69 | 98 | 106 |
| `.z` | Unicode indexed | 56 | 78 | 78 |
| `(?g).z` | Unicode indexed | 70 | 92 | 97 |
| `.{9}(?=.{2,4}z)` | default | 64 | 71 | 69 |
| `(?g).{9}(?=.{2,4}z)` | default | 283 | 191 | 264 |

- **The boundaries are most of the cost of simple patterns.** `.\b{g}z` takes as
  long as `(?g).z`. Both new modes still need the boundaries, so simple patterns will
  not gain much from indexing alone.
- **Boundaries are cheaper over code points:** they add 14–19 ms there, against 20–58 ms over UTF-8 code
  units. Compute the index after the filter to code points.
- **Lookaheads have the most to gain** in time (the last two rows).

### The semantics carry over

I simulated variant 2 by replacing each cluster of several code points in a text with
one private-use character, and matching ordinary code point patterns on it. On 200
random patterns (literals, `.`, classes, negated classes, `\q{…}`, `\p{…}`, alternation,
`* + ? {2} {1,3}`, anchors) over 1,500 lines, it selected exactly the same lines as the present `(?g)`
(the text has no CR, so §3 does not bear on it).
On the same text `-o` worked for `.` and `a.{2,3}b`, which fail today.
It did not work for `.{3,8}x`, a limit that code points have too.

## 3. Prerequisites: CR LF and region edges (done, stage 0)

- **GB3** was subtracted from the breaks of GB4/GB5 only, so GB999 broke between CR and LF.
  It is now an exception to GB999 too. The UCD cases did not show it, as `graphemebreak.py`
  skips those with CR or LF.
- **Region edges.** GB1 and GB2 make `^` and `$` boundaries, but the `\b{g}` and `\b{w}` pipelines were
  not given the match regions, so they applied them to the whole text only. They now have the regions.
  Without this, the CR of a CR LF line would be within a cluster that ends after the line.
- **`^` after other items** matched at every region start (`compileStart` ignored its
  marker). grepcsv compiles the rule of `\b{g}` within the RE, so GB1 made `q\b{g}` select every row.

For the index, with `B` the boundaries so computed (marked at the position after each):

    GC_index = the positions before those of B, and the region follows

The follows are in it so that the filter of variant 2 keeps them.

## 4. The cluster alphabet

A class in grapheme mode is already a `ClusterSet`: code points `S`, strings `I`, all clusters of
several code points (`multi`), and strings excluded `E`. What is missing is a CC for it.

**Codes.** The CCs are in a `cc::ClusterAlphabet`, one for each mapping of surrogates to sets of strings, with surrogates (which no text has) as codes for
clusters of several code points:

| Code | Cluster |
|---|---|
| a scalar value | that one code point |
| U+D800 | several code points, in no string of the RE |
| U+D801 … U+DFFF | the strings that belong to the same classes of the RE, one code for each such set |

- `.` is `Any`. A negated class holds U+D800 through its complement. `(?g)e\u{301}` is a CC of one code.
- Intersection, complement, star normal form, minimization, `getLengthRange`, characteristic
  subexpressions, unique prefixes and lookahead chains then need no changes.
- Surrogates that the user writes (`[\x{D800}]`, `\p{Cs}`) are removed from `S` first.
- Needing more than 2,047 sets is a reason to fall back to the rewrite.

**Computing the codes**, over code points, for a cluster ending at an index position:

    first  = the position after an index position, or the start of the text
    single = GC_index & first
    code   = single ? code of the code point : code of its string set, or of U+D800

Each string set is one RE, `\b{g}(?:s1|s2|…)\b{g}`, compiled by the present engine, so
`\p{RGI_Emoji}` keeps its factoring. The codes are multiplexed
(`cc::MultiplexedAlphabet` of the lowered CCs). Over `--multiplexed-stream-limit`, use the 21
bits with the surrogate codes written in.

**When to lower.** The sets must be final: after properties, ranges, `-U2`, `(?K)` and case.
`resolveGraphemeMode` runs before these. So `prepareRE` keeps the `(?g)` groups on
a second path, and lowers at the end of `resolveModesAndExternalSymbols`. `PreparedRE` then
holds the rewritten RE and, if eligible, the cluster form.

- Under `-i`, a cluster is a sequence of classes (`[eE]\u{301}`). Expand it to strings, up
  to a limit (64, say), or fall back.
- A literal run is divided into clusters by the rules of
  `singleClusterAfterBoundary`, generalized to return the boundaries.

**Zero-width items**

| Item | Treatment |
|---|---|
| `\b{g}` | always true: removed |
| `\B{g}` | holds within a cluster: the RE stays with the rewrite |
| `\b`, `\b{w}`, `\b{script}` | computed over code points, as now, then read where a cluster starts |
| lookarounds | lowered with the rest |
| `^`, `$` | region edges, which are cluster boundaries (§3) |

## 5. The two modes

### Variant 2: cluster mode

Steps in `ensurePrepared`:

1. Transpose, `UTF8_index`, filter to code points, as for Unicode indexing, with the
   partition of both the boundary rule and the code points of the RE.
2. `GC_index`, then the codes.
3. `FilterByMask` of the codes, follows and text mask by `GC_index`, and of
   zero-width externals by the cluster *starts* (the same number of positions).
4. Set the context as for a multiplexed source. The matching runs unchanged.

**Results.** `getU8Index()` returns the cluster index at bytes (`GC_index` spread by
`UTF8_index`), so icgrep's `SpreadByMask` of the matched ends stays one spread. Spans need a
change: `U8Spans` looks ahead at most 3 positions. Spread them by the cluster starts
instead, and fill forward with `MatchStar`, which has no limit of length.

**Reversal** gains most: the codes are reversed by position, and the `\b{g}` streams, which are not
symmetric and are now computed forward, moved and reversed, are gone.

### Variant 1: cluster indexed

- `setIndexingContext(&cc::Unicode, GC_index)`, and `addAlphabet` with the code streams. The RE
  compiler already steps by `IndexedAdvance` for a CC that is not of the code unit alphabet: this is how
  `UnicodePropertyLogic` compiles the boundary rule over UTF-8.
- **Name the code units.** The engine recognizes an indexed mode by *length alphabet Unicode, code units
  UTF-8*. Add an alphabet `cc::ClusterUnits` for code points under a cluster index, so that
  "indexed" becomes *code unit alphabet ≠ length alphabet*. The tests for UTF-8 itself stay. `getLengthRange` of any
  class in `ClusterUnits` is (1, unbounded), which rules out the strategies that count code units.
- **Kernels that assume at most 4 units in a character** need forms without a limit:

| Kernel | Form for clusters |
|---|---|
| `FirstCodeUnits` (looks ahead 3) | `IndexedShiftBack`, then an advance of 1; the first cluster apart |
| `CharacterSpans` (looks ahead 3) | the first units as above, then `MatchStar` to the index |
| `UTF8ClassFill` | its `MatchStar` form has no limit: rename and reuse |
| `IndexedShiftBack`, `IndexedAdvance`, `StartsAtFinalUnits` | as they are |

- **Not in this mode:** reversal, filtered repetitions, starts and spans without a strategy there. These use variant 2, as the UTF-8 indexed mode falls back to Unicode indexing.

**"And others".** Make the index public, as its consumers are not only the RE compiler:

    void GraphemeClusterIndex(PipelineBuilder &, const RE_context & text, StreamSet * Index);   // done
    graphemeClusterCCs()          // the classes to include in a shared partition
    RE_context::clusterIndex      // optional: an index the client already has

Results of variant 1 stay at code points, so a client with a 21-bit source (grepcsv,
xlit) combines them with its own streams without a spread.

### Choosing

`--grapheme-indexing=off|index|cluster|auto`, first `off`. Expected for `auto`, to be
settled by measurement (§8):

- cluster mode for lookaheads without a fixed length, reversal, filtered repetitions, and spans or starts
  not exact with the index;
- otherwise variant 1, which saves a filter and a spread;
- byte mode remains for a `(?g)` RE only if it can be shown to be exact. It is not at present.

## 6. What stays with the rewrite

- **`-U2` and `(?K)`**, for now: their equivalents make sequences that are not marked as literals.
- **Literals under `-i`** with more than 64 case variants, or whose variants are divided into clusters
  differently (U+0345 and iota).
- **Mixed REs**, `(?g:.)a`, or a lookaround outside the mode. A match may then begin or end
  within a cluster, so no length in clusters exists. Variant 1 could take these later.
- **Back-references.** Codes do not identify the text of a cluster.
- **`\X` outside `(?g)`**, for the same reason as mixed REs. An RE whose only consuming items are `\X`
  (`^\X{5,40}$`) can be lowered as if in the mode, which is cheap to add.

`-ShowPlan` names the reason in each case.

## 7. Stages

Each stage is a commit or a few, pushed when its tests pass.

| # | Stage | Done when |
|---|---|---|
| 0 | GB3 and region edges (§3), in the present rewrite. **Done.** | six minimal cases; core tests pass |
| 1 | `GraphemeClusterIndex`, over code points or shared codes. **Done.** | `grapheme_index_test`; the 414 UCD strings of `greptest.xml` also checked once against Python's `regex` |
| 2 | Cluster alphabet and lowering (§4), shown by `-ShowREs`. **Done** (`db4497bf8`). | `cluster_lowering_test`; 638 random patterns, matched in this form by Python's `re`, select the lines that the rewrite does |
| 3 | **Variant 2** for MatchEnds: icgrep `-c`, `-l` and lines. **Done** (`a56d46729`), with `--grapheme-indexing=cluster`, off by default. | `grapheme_modes_test`; `(?g).{12}x` and `(?g)^.{1,20}$` accepted; 470 random patterns on 8 texts select the lines that the rewrite does, but for 7 that are explained below |
| 4 | Variant 2 for spans, starts and reversal: `-o`, colours; grepcsv. **Done** (`77eb88b3f`). | `(?g)a.b` and `(?g)a.{2,3}b` with `-o`; `match_starts_test` and `grapheme_modes_test`, against Python's `re` on the codes of known clusters |
| 5 | `cc::ClusterUnits`, `cc::isIndexed`: refactoring only, no new mode. **Done** (`cbef2ccaa`). | plans, output and exit status unchanged: 540 patterns in 11 settings of icgrep (6 runs beyond memory or time here compared by plan only, 2 not compared), 44 runs of grepcsv, `xlit --plan` for 453 transforms |
| 6 | **Variant 1**: ends, spans, starts; then search and replace at code points. **Done** (`68a163e12`), with `--grapheme-indexing=index`, off by default. | agrees with variant 2 at every position on random patterns; replacements agree with Python's `re` |
| 7 | Measure; choose `auto` and the default; move this into `re-modes.md` §2 and `pxre.md` §6.2 | the decision table of §8 is filled |

Stages 0 and 1 are useful alone. Stage 5 is the main risk to existing behaviour, so it is a separate
commit with no change of output.

**Left by stage 5 for stage 6:** places that still measure a character in UTF-8, as they concern the encoding
or the choice of a UTF-8 mode: `needsCharacterPositions` (which lookaheads get a pipeline of their own),
`nextCodeUnitEnds` and `unicodeIndexedStarts` (`FirstCodeUnits`), and `ensurePrepared`, which makes the index.

**For stage 3:** a zero-width match of the rewrite can be within a cluster (`(?g)\b` between a full stop and a
combining mark); in the new modes, every match begins and ends at a cluster boundary.

**As built at stage 3:**

- The codes of the clusters are always multiplexed: no fallback to 21 bits beyond
  `--multiplexed-stream-limit`. To be measured at stage 7, with REs of many classes.
- The strings of the sets are matched by one kernel along their trie, and not as REs.
- `\b`, `\b{w}` and `\b{script}` are computed from the 21-bit basis of the characters, so these
  REs gain nothing yet.
- Of the 7 patterns that differ, 6 have `\b{script}` at ill-formed input, where the rewrite is wrong
  (in `doc/known-bugs.md`), and one is `(?g)\b`, a zero-width match within a cluster.

Times at stage 3 (60 MB, one thread, `-c`, the least of 11 runs, in ms; "refused" is beyond the repetition limits):

| Pattern | ASCII: rewrite, clusters | Hindi | Mixed |
|---|---|---|---|
| `(?g).x` | 72, 72 | 107, 107 | 113, 115 |
| `(?g)e\u{301}` | 73, 73 | 101, 103 | 113, 118 |
| `(?g)[a-f]{3,8}q` | 78, 74 | 105, 102 | 115, 116 |
| `(?g)\b{w}.z` | 109, 114 | 162, 159 | 187, 188 |
| `(?g).{9}(?=.{2,4}z)` | 327, 135 | 200, 128 | 279, 168 |
| `(?g)^.{1,20}$` | refused, 74 | refused, 104 | refused, 116 |
| `(?g)[^x]{12}` | refused, 79 | refused, 107 | refused, 119 |

**As built at stage 4:**

- Spans are spread to the bytes by the first bytes of the clusters, and filled with a `MatchStar`
  (`codeUnitSpans`).
- Search and replace (`--replace`) is not over clusters: it would assemble its text in characters.
- grepcsv searches the fields without the first quote of each doubled quote, as a quote can share a
  cluster with a mark. It does so over characters too where the RE has boundaries, which was a bug.
- A source of code points (grepcsv `-u21`) is not matched over clusters.
- A fault in the pipeline compiler had to be fixed first: spans lost their first character at the end of
  a block, with full Unicode indexing, in any RE of this kind.

Times with `-o` (60 MB, one thread, the least of 7 runs, in ms; "refused": no exact spans):

| Pattern | ASCII: rewrite, clusters | Hindi | Mixed |
|---|---|---|---|
| `(?g)zz` | 113, 104 | 139, 143 | 154, 157 |
| `(?g)a.b` | refused, 107 | refused, 147 | refused, 161 |
| `(?g)a.{2,3}b` | refused, 114 | refused, 150 | refused, 158 |
| `(?g).{9}(?=.{2,4}z)` | refused, 203 | refused, 179 | refused, 215 |

**As built at stage 6:**

- Where the RE needs reversal, or has no forward starts or exact spans with the index, variant 2 is used, and then
  the rewrite. `-ShowPlan` gives the reason for each.
- The first characters of clusters are found with a filter and a spread, and not with `IndexedShiftBack`, which
  would leave the first cluster apart.
- Every lookahead of more than one cluster is a chain on the characters or has a pipeline of its own over the clusters. The
  latter reads the text filtered by the index, once for all of them.
- A search and replace, and a source of code points (grepcsv `-u21`), use variant 1 or the rewrite, and not variant 2.
- Two faults of the UTF-8 indexed mode were found and fixed: `icgrep --replace` split the first character of a match of `^`
  and more than one character (`éb`, `^.+b$`), and crashed on an RE that matches nothing (`a*+a`).

Times at stage 6 (60 MB, one thread, the least of 9 runs, in ms: rewrite, clusters, index):

| Pattern | ASCII | Hindi | Mixed |
|---|---|---|---|
| `-c '(?g).x'` | 69, 68, 63 | 97, 98, 100 | 106, 111, 112 |
| `-c '(?g)[a-f]{3,8}q'` | 76, 71, 72 | 103, 102, 104 | 114, 116, 121 |
| `-c '(?g)\b{w}.z'` | 104, 112, 109 | 155, 155, 156 | 187, 181, 179 |
| `-c '(?g)a[^x]*x'` | 121, 68, 66 | 122, 104, 101 | 153, 118, 118 |
| `-c '(?g).{9}(?=.{2,4}z)'` | 289, 123, 79 | 192, 125, 111 | 271, 157, 131 |
| `-c '(?g)^.{1,20}$'` | refused, 70, 76 | refused, 102, 106 | refused, 116, 123 |
| `-o '(?g)a.{2,3}b'` | refused, 123, 136 | refused, 156, 165 | refused, 173, 189 |
| `-o '(?g).{9}(?=.{2,4}z)'` | refused, 214, 163 | refused, 180, 171 | refused, 225, 195 |
| `--replace='<$0>' '(?g)a[^zb]b'` | refused, refused, 211 | refused, refused, 249 | refused, refused, 294 |

**For stage 7:** on this machine the two variants are within 7 ms of each other with `-c`, but for lookaheads, where the
index is 14 to 44 ms faster; with `-o`, the clusters are up to 16 ms faster for a span of several lengths.

- **Classes of very many strings are slow in both variants.** With `\p{RGI_Emoji}`, every run takes about 2 s to start,
  against 0.3 s for the rewrite, and compiling the kernels without the object cache 30 s or more, against 7 s. On the mixed
  text, the match takes about twice the time of the rewrite too. Unless this is mended, `auto` has to leave such REs to the rewrite.

**Possible addition at stage 1:** a block of ASCII without CR has a boundary at every
position, so the rule could be skipped by a branch. That bears on the 14–20 ms that boundaries add on
ASCII. It is one more JIT branch to cover, so add it only if measured to pay.

## 8. Tests and measurement

**Tests.** One new test, `grapheme_indexing_test`, as most checks need no oracle: the modes must agree.

- **Core:** a 2-way cover of {rewrite, index, cluster} × {ends, spans, starts, matched lines} ×
  {codes, 21 bits} × {LF lines, CRLF lines, `-z`, csv fields}, one pattern for each construct.
- **Extended:** random patterns, by the method of §2 (clusters replaced by single
  characters). Its expected results are hashed and stored; the oracle is run only on a failure.
- **Data that covers the branches:** a cluster across a block boundary and a segment boundary; one longer than
  64 and than 512 code points; a mark at the start of the text and of a region; odd and even
  runs of regional indicators; GB9c conjuncts; ill-formed UTF-8 before a mark; an unterminated last line.

**Measurement**, by total time in ms on the M3, the i7-7700 and the W-2102, not by percentages: a loss on the slow texts (*hi*, *mixed*) is not
paid for by a gain on ASCII. `QA/grapheme_perf.py` does this, and writes the tables in Markdown:

    python3 QA/grapheme_perf.py build/bin/icgrep > results.md

It times the three ways (`off`, `cluster`, `index`) on ASCII, Hindi and mixed text, checks that their output is the same, and
compares rules for `auto` by their total and by the most that each loses on a case, in ms. On x86-64 it does the
same without AVX-512 and without PDEP. What it has of each kind:

| Group | Shows |
|---|---|
| `simple`: `(?g)z`, `(?g).z` … | the cost of the boundaries and the index alone |
| `repetitions`: `(?g)[^x]{4}z`, `(?g)^.{1,20}$` … | indexed advances against plain ones |
| `lookaheads`: `(?g).{9}(?=.{2,4}z)` … | pipelines of their own, chains, reversal |
| `classes` | more streams of codes to filter |
| `strings`: `(?g)\p{RGI_Emoji}` … | string sets; the time to start has a table of its own |
| `matches`: `-o` with `(?g)a.{2,3}b` … | mapping spans back |
| `replace`: `--replace` | search and replace, by the rewrite and the index |

## 9. Decisions

1. **Region edges as cluster boundaries** (§3): yes (2027-01-01).
2. **Variant 2 before variant 1:** yes (2027-01-01).
3. **Surrogates as cluster codes:** yes (2027-01-01), with a distinct alphabet for each mapping: its digest
   is in its name, and so in those of the kernels. (The first version of this plan had the CCs in `cc::Unicode`.)
4. **Variant 1 over UTF-8 code units** (the cluster index on bytes) is left out. It would save the
   filter to code points, but the boundaries cost more there (§2).
