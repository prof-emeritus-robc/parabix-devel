# Any-BreakInternal for Thai by bitstreams: implementation plan

Status: plan, 2026-12-03. Nothing below is implemented.

## 1. Scope

`Any-BreakInternal` is ICU's `BreakTransliterator`: it inserts a space at
word boundaries. Among the CLDR transforms only `Thai-Latin.xml` uses it:

```
::[[:Thai:] ก-ฺเ-๛];  ::NFD;  ::Thai-ThaiSemi;  ::Any-BreakInternal;
::Thai-ThaiLogical;  ::ThaiLogical-Latin;  ::NFC;
```

xlit now runs this stage by ICU (`isICUBuiltIn`, `tools/ldml/xlit.cpp`), so
Thai-Latin runs in three stages and only with ICU (`--plan`: "steps 1-2
UTF-8; steps 3-4 Unicode (the built-in Any-BreakInternal); steps 5-6 UTF-8").
The goal is a native, bitstream-based stage that gives ICU's output exactly,
within Thai-Latin's global filter. `Any-BreakInternal` used anywhere else (by
name, or on non-Thai text) stays with ICU.

The references are ICU4C `common/dictbe.cpp` (`ThaiBreakEngine`),
`common/dictionarydata.cpp` (`BytesDictionaryMatcher::matches`),
`common/rbbi_cache.cpp` (`DictionaryCache::populateDictionary`),
`i18n/brktrans.cpp` and `data/brkitr/rules/word.txt`, and the word list
`data/brkitr/dictionaries/thaidict.txt` (vendored in `third_party/icu`).
The word list, `dictbe.cpp` and `word.txt` are identical in ICU 77.1 and
ICU main `b674817ec61e`, so uconv 77.1, ICU4C 78.3 (xlit's `--use-ICU`) and
ICU4J 78.3 are all valid references.

## 2. What ICU does, exactly

### 2.1 The transliterator

`BreakTransliterator::handleTransliterate` runs a word `BreakIterator` over
the **whole text** (not only the filtered run it is called for). It inserts
U+0020 at each boundary b with `offsets.start ≤ b < offsets.limit`, b > 0,
where the characters on both sides of b are letters or marks (gc L or M).

Within Thai-Latin's filter, every Thai letter or mark is LineBreak=SA, and
the other Thai characters (digits, ฿, ๏, ๚, ๛) are neither L nor M. So the
spaces inserted are:

- (a) the dictionary breaks within each range of Thai SA characters (§2.3);
- (b) a rule boundary between a run's leading marks and its first letter,
  where the marks do not join what precedes them (§2.2);
- (c) a rule boundary at the start of a Thai SA run that begins with a letter
  preceded by an L or M character it does not join with (`漢ภาษา`).

A boundary at the end of a filtered run is never used (b < limit), and the
characters that follow a Thai SA run in the filter are not L or M.

### 2.2 Rule boundaries and dictionary ranges

In ICU's `word.txt`, Thai SA letters are `$ALetterPlus` (ALetter less CJK,
plus Complex_Context less Extend and Control). Thai marks are `$Extend`, and
attach to what precedes them (WB4). So a Thai SA run has no rule boundary
inside it except possibly one between leading marks and the first letter.

A letter at position F (the first non-mark of the run) **joins** backward
when the last character before F that is not Extend, Format or ZWJ is
ALetterPlus, Hebrew_Letter, Numeric or ExtendNumLet (WB5, WB10, WB13b).
Otherwise (start of text, space, punctuation, CJK, ...) there is a rule
boundary at F.

`populateDictionary` hands each maximal run of dictionary characters within
a rule segment to the engine of its first character. The Thai engine's
`findBreaks` extends it over `[[:Thai:]&[:LineBreak=SA:]]`. So a Thai
dictionary **range** [S, E) is:

- a maximal Thai SA run, if its first letter joins backward (S is the first
  character, leading marks included);
- otherwise the run from F on (the leading marks are a range of their own,
  which never gets breaks).

### 2.3 `divideUpDictionaryRange`

The engine returns breaks only for ranges of **at least 5** code points
(`utext_moveIndex32(THAI_MIN_WORD_SPAN = 4) >= rangeEnd` means none). Its
loop depends only on the current position p, so it defines a successor
function. The breaks are the path S → succ(S) → … up to E, and a final
break at E is dropped.

Notation, for positions in [S, E):

- C(p): the lengths of the dictionary words that start at p and end at or
  before E (`dict->matches`, limited to 20; the Thai list nests at most 5
  words at a position).
- W(q) = C(q) ≠ ∅; kmax(q) = max C(q).
- Good(q) = W(q) ∧ (q + kmax(q) = E ∨ ∃ j ∈ C(q): W(q + j)).
- LP3(q): ICU's `longestPrefix() ≥ THAI_PREFIX_COMBINE_THRESHOLD (3)`.
  `matches` counts the character that fails to match, and stops at a word
  with no extension (`USTRINGTRIE_FINAL_VALUE`) or at E. So LP3(q) holds
  exactly when t[q..q+2) is a prefix of some word of length ≥ 3 and q + 2 < E:
  a 2-character test, not a 3-character one.
- Mark: `[[:Thai:]&[:LineBreak=SA:]&[:M:]]` (plus U+0020, which never occurs
  in a range).
- EndWord: Thai SA less U+0E31 and U+0E40..U+0E44. BeginWord: U+0E01..U+0E2E,
  U+0E40..U+0E44.
- Suffix: ฯ U+0E2F (PAIYANNOI), ๆ U+0E46 (MAIYAMOK).

succ(p):

1. **Selection.** Sel(p) = 0 if C(p) = ∅. Otherwise:
   - kmax(p) if p + kmax(p) = E;
   - else the longest k ∈ C(p) with Good(p + k);
   - else the **shortest** k ∈ C(p) with W(p + k) (`markCurrent` is called on
     each candidate, longest first, that a word follows);
   - else kmax(p).

   e1 = p + Sel(p).
2. **Resync.** If e1 < E, Sel(p) < 3 (`THAI_ROOT_COMBINE_THRESHOLD`),
   ¬W(e1), and (Sel(p) = 0 ∨ ¬LP3(e1)): e2 = the least x > e1 with x = E or
   (EndWord(t[x−1]) ∧ BeginWord(t[x]) ∧ W(x)). Otherwise e2 = e1.
3. **Marks.** e3 = e2 advanced over Mark characters, not past E.
4. **Suffixes.** If e3 < E and ¬W(e3):
   - if t[e3] = ฯ and t[e3−1] ∉ {ฯ, ๆ}: take the ฯ, then also a following ๆ;
   - if t[e3] = ๆ and t[e3−1] ≠ ๆ: take the ๆ.

   (After a ฯ that is not taken, a ๆ is not looked at.) e4 is the result,
   and is a break.

uconv confirms these cases: `กกกก` (4 characters) gets no break and `กกกกก`
gives `กก·กกก`; `เด็กๆ·เล่น·กัน`; `ภาษา·ไทยๆ·ๆ`; `ภาษา·ไทยฯ·ฯ`; `ฯลฯ·ภาษา·ไทย`;
`ก·ั่·งก·งการ` (marks after a space); `ั่·กงการ·กงจักร` (marks at the start
of the text); `abcภาษา·ไทย` (Latin joins); `漢·ภาษา·ไทย` (CJK does not).

## 3. Design

The stage works in UTF-8 mode. It indexes each character at its first byte,
and every Thai character is 3 bytes (E0 B8 xx, E0 B9 xx), so k characters
within a range are 3k bytes: `Advance`/`Lookahead` by 3k. A 7-bit Thai code
(the low bits of the code point less U+0E00) is read from the second and
third bytes.

### 3.1 Kernels

1. **ThaiClasses** (Pablo): Thai SA, Mark, EndWord, BeginWord, ฯ, ๆ, the
   7-bit code; the WB join classes (ALetterPlus, Hebrew_Letter, Numeric,
   ExtendNumLet, Extend/Format/ZWJ, as in `word.txt`) and L/M for the
   neighbours of a run. Output:
   - the range starts S (with the leading-mark split of §2.2) and ends E (the
     first byte after a range);
   - the valid starts (ranges of ≥ 5 characters: S ∧ ¬Lookahead(E, 3j) for
     j = 1..4);
   - the rule breaks of §2.1 (b) and (c).
2. **ThaiDictionary**: for each position, the streams D_k (k = 2..20: a word
   of length k starts here and ends ≤ E) and Ext2 (t[q..q+2) is a prefix of a
   word of length ≥ 3). The dictionary is the one part that is not bitwise:
   see §3.2.
3. **ThaiSegment** (Pablo): the equations of §2.3 as streams:
   - W = ∨ D_k, kmax by priority (D_k ∧ ¬∨_{j>k} D_j), Good with
     Lookahead(W, 3j) and Lookahead(E, 3k);
   - mutually exclusive selection streams Sel_k (k = 0, 2..20);
   - Resync(p), evaluated at p by looking ahead 3·Sel;
   - Stop = (Advance(EndWord, 3) ∧ BeginWord ∧ W) ∨ E;
   - the mark and suffix steps.

   Lookahead reaches at most 40 characters (120 bytes) ahead.

   The path is computed as the closure R = S ∪ succ(R), by a Pablo `While`
   whose variable only accumulates. succ of a set of positions is the union
   of the successors of its members, because each step distributes over
   union:
   - `Advance` of `R ∧ Sel_k` by 3k;
   - `ScanTo(Advance(·, 3), Stop)` for the resync;
   - `ScanThru` over the bytes of mark characters;
   - the suffix steps, which are local.

   (`ScanThru` by addition also gives the right result with several markers
   in one run.) An accumulating loop variable is the form whose carries are
   kept across blocks: a loop that recomputes its variable loses the carries
   coming in from the previous block. The number
   of iterations is the longest path in a block, about 256 / 4 positions.

   Breaks = R ∧ ¬S ∧ ¬E.
4. **Insertion**: a space before each position of Breaks ∪ RuleBreaks, with
   xlit's existing UTF-8 insertion kernels (as in `UTF8PipelineBuilder`'s
   insertions).

### 3.2 The dictionary: why a lookup kernel

The obvious bitstream form is a trie of `Advance(parent, 3) ∧ char` streams,
or an alternation of the words compiled as a regular expression. Neither is
practical:

- The Thai trie has 72,022 nodes (depth 1: 46, 2: 1,012, 3: 7,275, 4: 15,029,
  5: 16,153, …, 20: 4). That is at least 144k Pablo statements. Kernels in
  the tens of thousands of statements have taken tens of seconds to compile
  cold (doc/ldml-divcode-plan.md), against the 5 s cold limit for xlit tests.
- Through the RE compiler, icgrep with the first 200 words as an alternation
  takes 1.7 s cold (0.04 s warm), and with 2,000 words it does not finish in
  110 s. (`icgrep -f` with 28 or more patterns fails outright; see §6.)

So **ThaiDictionary** is a lookup kernel, like Name-Any's `NameLookupDecoder`.
A bitstream prefilter marks the possible word starts: BeginWord or ฯ (two
words begin with ฯ: `ฯพณฯ`, `ฯลฯ`), a valid 2-prefix, and at least 2
characters before E. Ext2 is bitwise as well: 988 2-prefixes, grouped by
first character. At each marked position, the kernel walks a compact trie
(about 72k nodes, built from `thaidict.txt` at startup, or generated at build
time) from the node of the 2-prefix, and sets the bits of D_k. Each position
costs a few trie steps. The kernel name encodes a hash of the word list (the
object cache keys on names).

A pure-bitstream dictionary remains an experiment for later (§5, step 6).

## 4. xlit integration

- `RulePipelineBuilder::builtIn("Any-BreakInternal")`: native when the stage
  is applied under a filter whose L/M characters are all Thai SA (Thai-Latin's
  global filter). Otherwise it is ICU as now (`isICUBuiltIn` becomes
  conditional on the scope).
- Plan printing (`--plan`: "(native, Thai)"), `nfd_status.h`, `regionScope`
  (`--lines`: Thai ranges never cross a line end), and single-character
  evaluation (identity).
- Thai-Latin then runs entirely in UTF-8 mode and without ICU
  (`--use-ICU=0`).
- The dictionary is found as the CLDR data is: `$PARABIX_ICU_DIR`, else
  `third_party/icu` of the source tree.

## 5. Steps

0. **Data.** Commit `third_party/icu` (the dictionaries, LICENSE,
   UPSTREAM.md). Whether it gets a pristine `icu-upstream` branch like
   `cldr-upstream` is to be decided.
1. **Reference model** (Python, `QA/`): a direct port of §2 (ranges, rule
   boundaries, `divideUpDictionaryRange`, the transliterator's L/M test).
   Check it against uconv (`-x Any-BreakInternal`, `-x Thai-Latin`), ICU4J
   (`ICU4JRun NAME`) and ICU4C (`xlit --use-ICU`) on:
   - the edge cases of §2.3, NFD reordering of marks, and Thai next to Latin,
     CJK, Lao and digits;
   - random concatenations of dictionary words, with injected typos and
     unknown syllables (the resync paths);
   - real Thai text (a corpus is needed).
2. **Equation model**: the per-position equations of §2.3–3.1 (Sel, Good,
   Resync, Stop, closure) in Python over whole strings, checked equal to the
   port. This validates the bitstream formulation before any kernel is
   written.
3. **Kernels**: ThaiClasses, ThaiDictionary, ThaiSegment, insertion, each
   with a kernel test against the equation model (`tests/`).
4. **xlit**: §4, with self-test cases (≤ 5 s cold, ≤ 1 s warm), and a QA
   comparison of Thai-Latin, native vs `--use-ICU`, on the corpora of step 1.
5. **Documentation**: doc/ldml-xlit-coverage.md, and any ICU behaviour worth
   noting in doc/ICU-uconv-CLDR-issues.md (the 2-character "prefix of 3"; a
   suffix after ฯ read past the range end).
6. **Later**: the pure-bitstream dictionary (split by 2-prefix, If-nested),
   if compile time allows; a scalar path follower as an alternative to the
   `While`; Lao, Khmer and Burmese, whose engines are the same algorithm with
   other constants and sets (`LaoBreakEngine` is nearly identical).

## 6. Found on the way

`icgrep -f FILE` fails when FILE has 28 or more patterns, with "icgrep ERROR:
SmallVector unable to grow. Requested capacity (4294967296) is larger than
maximum value for size type (4294967295)". 27 patterns work, and the same
40 words given as one alternation work. This happens with
`/usr/local/bin/icgrep` and `build22/bin/icgrep`. It is not specific to Thai:
it was reproduced with 28 random words over `a`–`h`.

## 7. Decisions (2026-12-03)

1. The dictionary is a lookup kernel (§3.2); a pure-bitstream trie is only a
   later experiment.
2. The path is a Pablo `While` closure (§3.1).
3. `third_party/icu` is committed directly on the development branch.
4. Corpus: pythainlp/thai-wiki-dataset-v3 (Hugging Face, CC BY-SA 3.0, 196,533
   Wikipedia articles).

## 8. Status of step 1 (2026-12-03)

`QA/thai_break_ref.py` is the reference model, a port of §2. It reads the
UCD 16 files in `scripts/UCD/UCD-16.0.0` and `thaidict.txt`, and has an
`--icu4j` mode. `QA/thai_break_check.py` applies `::[[:Thai:] ก-ฺเ-๛];
::Any-BreakInternal;` with ICU4C 78 (xlit `--use-ICU`, the rules as the only
transform of a CLDR directory of their own) and with ICU4J 78.3
(`ICU4JRun RULES`), and compares the outputs with the model's.

| test texts | lines | model vs ICU4C 78 | model `--icu4j` vs ICU4J | ICU4C vs ICU4J |
|---|---|---|---|---|
| edge cases + 3,000 random (seed 1) | 3,061 | 0 | 0 | 393 |
| edge cases + 20,000 random (seed 7) | 20,061 | 0 | 0 | 2,453 |
| edge cases + 14,093 Thai lines of 600 Wikipedia articles | 14,154 | 0 | 0 | 632 |

The Wikipedia lines are from 600 articles at offsets 0, 30000, 70000,
110000, 150000 and 190000 of the dataset (rows API). The run over them took
17 s.

Found on the way:

- **ICU4C and ICU4J differ.**
  - ICU4J's `BreakTransliterator` gives its break iterator only the filtered
    run (`ReplaceableCharacterIterator(text, start, limit)`). So the start of
    every run is a boundary, and a space follows any letter before Thai:
    `abc·ภาษา`, where ICU4C gives `abcภาษา`.
  - ICU4J's `ThaiBreakEngine` divides ranges of 4 code points
    (`rangeEnd - rangeStart < THAI_MIN_WORD_SPAN`), where ICU4C needs 5:
    `กกกก` → `กก·กก`.
  - The native implementation follows ICU4C, as planned.
- **uconv 77.1 differs from ICU4C 78.** uconv omits the boundary after some
  CJK dictionary words: `かなภาษา`, `かなabc`, `ひ·ら·が·なภาษา`. ICU4C 78's
  word break iterator and its transliterator both have it: `かな·ภาษา`, and
  so does ICU4J's break iterator. It has not been determined whether this
  comes from ICU 77 or from how uconv drives the transliterator. uconv is
  therefore not the reference for this stage; ICU4C 78 is.
- §2 holds as written. The model's ICU4C mode applies it without exception
  (rule boundaries at run starts only, the leading-mark split, ranges of at
  least 5, LP3 as a 2-character test).

## 9. Status of step 2 (2026-12-03)

`QA/thai_break_equations.py` states §2.3 and §3.1 as bitstream equations and
executes them in Python:
- **Representation:** a line is its UTF-8 bytes, and a stream is an integer
  with one bit per byte, plus the position after the text, for range ends.
  Characters are marked at their first bytes, and Thai characters are 3k
  bytes for k characters.
- **Operations:** only Advance, Lookahead, And/Or/Not, ScanThru, ScanTo,
  MatchStar and the accumulating While closure are used.
- **Not bitwise:** only the character classes (the CC compiler's part) and
  the dictionary streams D_k and Ext2 (the lookup kernel's part).

Its insertions equal the reference model's on every test set:

| test texts | lines | differ |
|---|---|---|
| edge cases + 3,000 random (seed 1) | 3,061 | 0 |
| edge cases + 20,000 random (seed 1) | 20,061 | 0 |
| edge cases + 20,000 random (seed 7) + the 14,093 Wikipedia lines | 34,154 | 0 |

Each of these deliberate errors in the equations is detected by the check
(3,061 lines):

| error | lines that differ |
|---|---|
| longest instead of shortest word followed by a word | 71 |
| LP3 without its end-of-range test | 7 |
| no ฯ/ๆ step | 169 |
| ranges of 4 divided | 18 |
| no mark step | 313 |
| no rule boundaries (every run joined) | 2,373 |
| resync stop without W | 768 |

Formulations the kernels take from it:

- **Joining.** Whether a run joins what precedes it is computed forward,
  with no backward scan. `join_reach = MatchStar(next_char(JoinBase), ExFm)`,
  together with the same from a MidLetter/MidNumLet/Single_Quote character
  that follows an AHLetter. It marks every character from the one after a
  joining base through the Extend/Format/ZWJ characters that follow it. So
  it holds at a run's first character exactly when it holds at the run's
  first letter.
  - range start = (run start ∧ join_reach) ∨ (first letter ∧ ¬join_reach);
  - rule break = first letter ∧ ¬join_reach;
  - the leading marks of a run that does not join =
    MatchStar(run start ∧ ¬join_reach, SA∧ExFm bytes) ∧ SA ∧ ¬first letter.
- **Selection.** It is 19 length classes. kmax_k = D_k ∧ ¬∨_{j>k} D_j; the
  "longest k with Good" and "shortest k with W" priorities are running Ors
  over k. Resync(p) = Sel_0 ∨ (Sel_2 ∧ Lookahead(¬E ∧ ¬W ∧ ¬LP3, 6)), with
  LP3 = Ext2 ∧ ¬Lookahead(E, 6).
- **The step succ(R).**
  1. Advance(R ∧ Sel_k ∧ ¬Resync, 3k) for each k;
  2. ScanTo(Advance(resync positions, 3), Stop);
  3. ScanThru over the mark bytes of the ranges;
  4. the ฯ/ๆ step, with Advance by 3 and the previous character from
     Advance(suffix, 3).
- **Closure.** R = valid starts; repeat N = succ(R) ∧ ¬E, R ∨= N until N ⊆ R.
  Breaks = R ∧ ¬valid starts. Insertions = (breaks ∨ rule breaks) ∧ L/M after
  ∧ next_char(L/M).

While iterations: in the Wikipedia sample (4.4 MB, 17,220 blocks of 256
bytes), a block has on average 16.1 breaks (p50 16, p90 21, p99 24, at most
29). A block's path, which is the number of While iterations, is no longer
than its count of breaks.

## 10. Status of step 3 (2026-12-03)

Module `kernel.unicode.thai` (`include/kernel/unicode/thai/thai_break.h`,
`lib/kernel/unicode/thai/thai_break.cpp`):

- **`ThaiBreakClassCCs`**: the 12 classes (`enum ThaiClass`), computed by one
  `CharClassesKernel` in LookAhead mode, which marks first bytes. They are
  built from Parabix's UCD (version 18; ICU 78 uses 17, which differs only
  in characters assigned since).
- **`ThaiDictionaryKernel`**: the lookup kernel, a MultiBlockKernel calling
  `parabix_thai_dictionary`. It reads the bytes with LookAhead(60) and walks
  a trie of `thaidict.txt`, loaded once, at each Thai word character. Its
  stream set has 21 streams: W, Ext2, and D_2..D_20 as streams 2..20.
- **`ThaiGoodKernel`** (Pablo): Good, a separate kernel so that the segment
  kernel can look ahead in it.
- **`ThaiSegmentKernel`** (Pablo): the equations of §9, with the path as a
  `While` loop over `pending`/`accum` Vars that only accumulate, as in the RE
  compiler's star loop. Its inputs have LookAhead(60).
- **`ThaiBreakPositions`, `ThaiBreakPipeline`**: the insertion of spaces by
  `UnitInsertionSpreadMask`, `SpreadByMask` and a fill kernel (0x20).
- The word list is found at `$PARABIX_ICU_DIR`, else the source tree's
  `third_party/icu` (`PARABIX_SOURCE_ICU_DIR`).

The test tool `thai_break` (`tools/ldml/thai_break.cpp`) writes its input
with the spaces inserted. `QA/thai_break_check.py --native bin/thai_break
[--no-icu]` compares it with the reference model. The equality with the model
was tested end to end rather than with per-kernel tests in `tests/`, as the
model and the equations (step 2) already pin down every intermediate
stream.

| test texts | lines | native vs model |
|---|---|---|
| edge cases + 3,000 random (seed 1) | 3,061 | 0 |
| edge cases + 20,000 random (seed 7) + the 14,093 Wikipedia lines | 34,154 | 0 |
| edge cases + 2 lines of 300 joined Wikipedia lines (248 kB, 12,220 and 6,775 insertions) | 63 | 0 |

Every output was identical, as bytes, under -segment-size=1, 2, 3 and 16
and -thread-num=1 and 4. The whole 4.4 MB Wikipedia sample also equals the
model's output.

Times, with -thread-num=4 on the 4.4 MB sample and its output checked:

| run | time |
|---|---|
| cold, with a new cache salt, all kernels compiled | 0.71 s |
| warm | 0.05 s |

One bug was found on the way. The trie's child lookup returned
`f == end ? -1 : f->second` (an int and a uint32_t), so a missing child came
back as 4294967295 rather than -1, and the walk read past its arrays. Its
results then varied between runs.

## 11. Status of step 4 (2026-12-03)

xlit (`tools/ldml/xlit.cpp`) applies Any-BreakInternal by the Thai kernels
where a step invokes it within a filter of Thai's scope.

- **The decision.** `nativeThaiBreak(registry, step, a)` holds when the
  step's own filter, within the filter of the transform `a` whose step it is,
  passes `kernel::ThaiBreakScope`: every Thai word character and no other
  letter or mark. Option `--native-thai-break` (default on).
- **Planning.** These use the predicate:
  - `modeOf` and `utf8StepProblem`: the step is UTF-8 capable;
  - `invokesICUBuiltIn`, now with the analysis whose step it is, and both
    `byICU` sites: no ICU stage;
  - `analyzeRules`: not "unimplemented" without ICU;
  - `regionScope`: supported with `--lines`, in one run;
  - `printPlan`: "(by xlit's Thai kernels)".
- **Building.** `UTF8PipelineBuilder` and `RulePipelineBuilder` set
  `mNativeThaiBreak` from the same predicate for the step they apply, and
  `builtIn("Any-BreakInternal")` then applies `thaiBreak`.
  - In UTF-8 mode, the text's bytes go through `ThaiBreakPositions` and
    `ThaiBreakInsertSpaces`.
  - In Unicode mode, the text is encoded in UTF-8; the positions found at
    the first bytes (`UTF8FirstBytes`) are filtered to the codepoints, and
    the spaces are inserted in the 21-bit text.
  - The spaces are inserted outside the masks (`PositionMap::Inserted::Out`):
    ICU applies the later steps to the runs of the filter, which a space ends.
- Any-BreakInternal by name, or under other filters, is still applied by ICU.

Thai-Latin's plan: "transform Any-BreakInternal (by xlit's Thai kernels)",
"mode: mixed: steps 1-3 UTF-8; step 4 mixed (Thai-ThaiLogical); steps 5-6
UTF-8" (formerly steps 3-4 a Unicode segment around the ICU step).

Thai-Latin on 4,061 lines (the edge cases, 3,000 random lines, the first
1,000 Wikipedia lines; 765 kB): the outputs were byte-identical in every run
compared with the ICU step (`--native-thai-break=0`):

| run | time |
|---|---|
| native, UTF-8 mode | 0.18 s |
| with the ICU step | 27.6 s |
| `--mixed-modes=0` (wholly Unicode mode) | identical |
| `--utf8-errors=abort-on-error` | identical |
| `--lines` | identical, also against the ICU step with `--lines` |
| `--use-ICU=0` | identical |

The ICU step is slow on long lines: ICU4C's BreakTransliterator runs its
break iterator over the whole text for each filtered run. A run on the whole
5.8 MB test file did not finish in 10 minutes.

Tests:
- **`QA/xlit_thai_break_test.py`** (ctest `xlit_thai_break_test`): the rules
  `::[[:Thai:] ก-ฺเ-๛]; ::Any-BreakInternal;` applied by xlit without ICU, in
  UTF-8 mode, Unicode mode and with `--lines`, and by `thai_break`, all
  against the reference model, on the edge cases and 1,000 random lines
  (20,000 with `--extended-testing`; `--corpus FILE` for more). It checks the
  plan too. It takes 1.44 s cold (a new object cache directory) and 0.32 s
  warm.
- **`QA/xlit_icu_lines_test.py`**: Thai-Latn is now native; its ICU line by
  line verdict is checked with `--native-thai-break=0`.

Documents: doc/ICU-uconv-CLDR-issues.md (the ICU4C/ICU4J Thai entry: its
cause, the uconv 77.1 difference, xlit's native step);
doc/ldml-xlit-coverage.md (an update note; the table's Thai-Latn rows predate
it).

## 12. Status of step 5 (2026-12-03)

- **doc/ICU-uconv-CLDR-issues.md**, "Built-in transforms that CLDR uses are
  not defined": the details of ICU4C's Thai segmentation that an
  implementation must reproduce, though the names in ICU's code suggest
  otherwise:
  - spaces only between letters or marks;
  - no division of runs of 4 characters;
  - the 2-character "prefix of 3" test;
  - the shortest candidate followed by a word, in the fallback;
  - ฯ and ๆ, including the read past the range end, which cannot change a
    result.
- **The same doc's ICU4C/ICU4J Thai entry**: the causes, the uconv 77.1
  difference, and xlit's native step (step 4).
- **doc/ldml-xlit-coverage.md**: the update note of step 4.

Not done: the coverage table's Thai-Latn rows still show the ICU step and
its times. Updating them means rerunning the coverage survey (xlit's
performance runs), which is left for the next survey.

Remaining: step 6 (later). The candidates are:
- the pure-bitstream dictionary;
- Lao, Khmer and Burmese, by the same engine with other constants and sets;
- Any-BreakInternal under other filters or by name, which needs ICU's
  rule-based word boundaries for all scripts.
