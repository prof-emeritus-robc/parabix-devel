# xlit: CLDR transforms on bit streams

`xlit` (`tools/ldml/xlit.cpp`; formerly `tconv`) applies the transforms of the
Unicode CLDR (UTS #35 Part 2, the `<tRule>` rules in `third_party/cldr/common/
transforms`) and the built-in transforms they use, as Parabix pipelines. It
gives ICU's results (ICU's matching is the de facto semantics where UTS #35 is
silent), with the deliberate exceptions listed in
[ICU-uconv-CLDR-issues.md](ICU-uconv-CLDR-issues.md) ("Planned differences").

This document describes how a transform becomes a pipeline: the analyses of the
rules (`lib/ldml`), the modes, the masks, the ways a conversion group is applied,
and the mechanisms for the rule shapes that need their own kernels. The revisit
rules (`X → A | B`) have a document of their own, [xlit-revisits.md](xlit-revisits.md);
normalization is in [normalization.md](normalization.md).

## 1. Using it

```
xlit [options] <transform> [input]       # a transform by name (ID, alias or BCP 47 ID)
xlit --rules-file=FILE [input]            # a rules file (plain tRule text)
xlit --plan <transform>                   # how it would be implemented, then exit
xlit --kernel-counts <transform>          # the pipeline built, not compiled: groups, rules, kernels
xlit --lines <transform> [input]          # each line a text of its own (as the CLDR test data)
```

- The transform directory is `--transforms-dir`, else `$PARABIX_CLDR_DIR/common/
  transforms`, else the CLDR data installed with xlit (`share/parabix/cldr`,
  found relative to the program; in a build tree, `<build>/share/parabix/cldr`
  is a link to `third_party/cldr`), else `third_party/cldr/common/transforms`
  of the source tree. `xlit --version` names it and its CLDR release (from
  `UPSTREAM.md`), with the versions of xlit and LLVM. xlit's version is
  that of Parabix (`project()` in the top `CMakeLists.txt`).
- Names are resolved by the registry (`ldml::TransformRegistry::resolve`): IDs,
  aliases, and BCP 47 transform IDs with their field values made canonical
  (registered aliases replaced by their names, a `d0`/`s0` field before `-t-`
  read as if it followed it), and a script name for any other of the same script.
- A name none of these finds falls back (`--name-fallback`, default `spec`), on
  the command line and in `::` references alike (UTS #35 Part 2, Inheritance).
  Each side's chain: `Any` or a solitary `und` is `Any`; a script, or a special
  identifier of the registry (`Lower`, `Pinyin`, `InterIndic`), is itself; the
  English name of a language (CLDR's `common/main/en.xml`, without `alt` or
  `menu` attributes and of ASCII letters and spaces: `Russian` is `ru`,
  `British English` is `en_GB`) stands for its locale, a script's name taking
  precedence (`Greek` is `Grek`, not `el`); a locale is maximized by likely subtags, then tried as `L_S_R`, its parent
  locales (`es_MX`: `es_419`; never root), `L_S`, `L_R` and `L`, with its
  variant subtags (`FONIPA`) and then without them, then its maximized script
  and the language's other scripts (primary, then secondary), a combined script
  followed by its parts (`Jpan`: `Hrkt`, `Kana`, `Hira`, `Hani`; `Kore`: `Hang`,
  `Hani`).  The ladder: the variant outermost (with it, then without), then the
  target's chain, then the source's; a candidate whose source and target are
  the same is skipped, and each is looked up as written.  A BCP 47 ID that
  misses is read as `S-T/V` first (`ru-Latn-t-ru-RU-m0-bgn`:
  `ru_RU-ru_Latn/BGN`).  `--name-fallback=icu` follows ICU 79.1's
  `TransliteratorRegistry::find`: the variant tried once as written, then
  dropped; each locale side itself, then its script as `uscript_getCode` gives
  it (`ja`: `Kana`, `ko`: `Hang`, `zh`: `Hani`); `el-Latin` is
  `Greek-Latin/UNGEGN` (ICU's `el.txt`).  The locale data are generated into
  `lib/ldml/locale_data.cpp` by `scripts/CLDR/gen_locale_data.py` from
  `third_party/cldr/common/supplemental`.  A run that uses a name found by
  fallback says so on stderr, once for each name; `--plan` labels it
  `ru-Latn → Cyrl-Latn (fallback)`; `--explain-name` lists the candidates.
  The icu mode has no English names, as ICU 79.1.
  Not done: `Any-<script>` (ICU's
  script-run transform, which `und-Latn` would need), and implicit pivots.
  Tests: `QA/xlit_name_fallback_test.py`.
- A transform xlit does not implement is reported (exit status 2), with the
  problems of its plan (`--plan`). To compare with ICU, apply ICU4C to the rules
  of the same directory with `tools/ldml/ICU4CRun.cpp` (as `tools/ldml/
  xlit_survey.py` does). When comparing revisit rules with ICU, warm the
  transliterator up: ICU places the cursor of a literal result differently on
  its first application.
- Reports: `--revisit-report`, `--shape-groups`, `--divcode-report`,
  `--entity-report`, `--class-layer-report`, `--fused-statement-report`
  (one JSON object or line per group or kernel).
- Ill-formed UTF-8 follows `--input-errors` on every path, before any step:
  each maximal ill-formed subpart (Unicode Standard §3.9) is replaced by U+FFFD
  (`replace`, the default), removed (`drop`), or ends the text (`abort`: the text
  before it is transformed, its offset reported, exit status 4).  The output is
  well-formed UTF-8.  `--report-input-errors` reports the count of subparts and
  the offset of the first on the standard error; `xlit --check-input [<file>]`
  reports them without a transform (exit status 0, or 4).  The other exit
  statuses: 1 usage, input or output, 2 not implemented.  How each path repairs: §9.

## 2. From rules to a plan

The `ldml` library parses the rules (`include/ldml/transform_rules.h`) and
restates the rules of one direction as forward rules (`ExtractForwardRules`,
`ExtractReverseBackwardRules`). Then, in order, passes rewrite rule shapes that
the plan cannot take as they are into shapes it can, each giving ICU's result:

| pass | what it does |
|---|---|
| `RewriteBreathingMarks` (`--breathing-marks`) | Latin-Greek's rough and smooth breathing families restated without revisits, in groups of their own before the rest |
| `MarkRunMoves` | `([vowels]) ّ → ّ \| $1` (a mark written, a vowel revisited through a run of shaddas) replaced by marks and moves |
| `ExpandFunctionCalls` | `&T($k)` on a capture of single characters: one rule per value of T over the capture's characters (case maps are left to `--case-map-marks`) |
| `EnumerateRepeatedCaptures` | a result referring twice to a captured character (`(C) ː → $1 $1`): one rule per character |
| `ComposeRevisits` | revisit rules replaced by rules without a cursor ([xlit-revisits.md](xlit-revisits.md)) |
| `RemoveUnreferencedCaptures`, capture simplification | captures the result never refers to, trivial and nullable captures (`--disable-capture-simplification`) |
| `ExpandFiniteTexts` | optional items, bounded repetitions and sets with strings in a text: one rule per way it matches possessively |
| `MoveTextAnchors` | `^` and `$` in a text become contexts; each of the last sets with the text boundary (`a [^b] [^c]`; also in a segment) matches the end of the text (or of a filtered run: `FilterRunEndMark`) |
| `SplitLeadingRuns` | `R{n,} T → C` split so that the leading characters are deleted where ICU applies the rule at the first position it matches |
| `DisambiguateOrder` | rules made exclusive by contexts, so that no two match at the same position and "the earliest rule wins" holds without ordering at run time |
| `AnalyzeNormalizationSteps`, `RemoveUnreachableRules` | a normalization step omitted where the next normalizes again or the rules after it cannot tell (`--normalization-peephole`, `--unobserved-normalization`); rules that cannot match after a normalization dropped (`--remove-unreachable-rules`) |

Sets with strings have the value of `re::SetWithStrings` (union, `&`, `-` on
the strings too; a complement drops them), shared with icgrep
([re-modes.md](re-modes.md) §9), and `CharSetAnalysis::valueOf` gives it. The properties
of strings of Unicode Emoji 18.0 (`[:RGI_Emoji:]`, `\p{Basic_Emoji}`, …, as in
ICU since 70) are parsed as a Name defined by the property's set with strings,
as a variable is, and printed as `[:rgiemoji:]`. The texts and contexts of
differences and intersections are expanded with their strings exactly
(`Expander::alternatives`). Where the strings of a later rule begin with others
of its set, `ExpandFiniteTexts` writes their after contexts as alternatives
excluding the longer strings; `DisambiguateOrder` takes such a context path by
path (a set with `[$]` ending a path as two paths), and splits a single set
of up to 4,096 members (64 for the product of several) into rules for its
strings. An after context of many strings is one lookahead for each length of
its strings (`AssertionStandardizer`), not one for each string.

ICU's matching, which the passes and the kernels follow:

- **Possessive.** Quantifiers and optional items take what they can and never
  give it back; a set with strings takes its longest member.
- **The earliest rule wins** at the cursor, among the rules whose text and
  contexts match there.
- **Before contexts see the converted text** (the text left of the cursor, which
  ICU has already converted): through deleted characters, the last characters of
  longer results, and the results of earlier rules, so chains propagate
  (`a { b → a ; a { c → C` turns `abbbc` into `aaaaC`). After contexts see the
  input.
- **Filters.** A filtered transform is applied to each run of the filter's
  characters; contexts see the whole text; the end of a run matches a set with
  the text boundary.

`ldml::planTransform` then makes the plan: a sequence of **steps**, each a
transform step (`:: X ;`, a built-in or another rule-defined transform, applied
recursively, optionally filtered) or a **conversion group** (the conversion rules
between two `::` steps). A group holds:

- **subgroups**: single-character rules with the same contexts, mapping
  characters to strings;
- **string rules**: fixed-length texts of two or more characters, possibly with
  runs (`h h+ → h`: the fixed items, then the longest run of a set, deleted),
  kept characters, or a fixed after part;
- **insertion rules** (`A { } C → S`);
- **capture rules**: SingleCaptureDoubleReplacement (`A (B) C → D $1 E`) and
  MultipleCaptureMultipleReplacement rules (`T0 (B1) T1 … (Bk) Tk → R0 $1 R1 …`,
  with fixed Ti and Ri and the references in order), and captures out of order;
- **deferred rules** (rules copying a capture of their before context, as
  Kana-Latn's iteration marks).

A group of more than `--split-components` rules (512) is split into its
independent components. `--only-group=N` applies one group alone.

## 3. Modes

- **Unicode mode:** the text is decoded to the 21 bits of its code points (one
  position per character), the steps are applied, and the result is encoded.
- **UTF-8 mode:** the steps are applied to the 8 basis bits of the code units
  (one position per byte), without decoding.

**Mixed modes** (`--mixed-modes`, default on). A transform is a sequence of
segments, each in UTF-8 or Unicode mode, through the transforms it invokes. A
step is in UTF-8 mode where it can be (`utf8StepProblem`, which `--plan` reports
as the reason for each Unicode segment). Once the text has switched to Unicode
mode, it goes back to UTF-8 only where all the rest of the work is in UTF-8
mode, so a transform switches at most once each way. A switch decodes (`U21_Of`)
or encodes, and maps the mask stack: a character's bit is that of its code
units on decoding, spread over them on encoding. `--utf8-mode=0` uses Unicode
mode throughout. `--plan` labels a transform `UTF-8`, `mixed` (with the
segments) or `Unicode`.

What runs on code units:

- **Character maps** (`kernel::UTF8_CharMapPipeline`, `include/kernel/unicode/
  utf8_charmap.h`): a map from sets of characters to strings. Each character
  keeps in place as many bytes as its replacement has, changed by XOR; surplus
  bytes are deleted, and the extra bytes of a longer replacement (its *tails*,
  numbered) are inserted after the character and written from their numbers. A
  map of same-length replacements on well-formed text is two kernels: classes
  and in-place changes. Contexts on such maps are matched by the regular
  expression engine on the bytes; `RE_Plan` (`planRE`) tells xlit, without
  building a pipeline, the mode the engine would use and where its marks fall.
- **DivCode groups** and the **class layer** (§5.4, §5.3) on the bytes.
- **The hybrid** (`--hybrid-groups`, default on) for the string-rule groups the
  other plans cannot take: decisions in character space, text in byte space. The
  classes the fused kernels need are computed on the bytes, marked at each
  character's final byte and compressed by `UTF8_index` to one position per
  character; only the bits of their multiplexed codes are compressed
  (`cc::MultiplexedAlphabet`, `FusedRulesConfig::classCodes`). A group whose estimate of
  its classes (`hybridClassEstimate`: the square root of its string rules times
  its distinct sets, of texts and contexts, and subgroups) is above
  `--hybrid-decoded-classes` (default 46) has them computed on its text decoded
  instead, once for the group (`bytesU21`): compressing each class to the
  characters costs more than decoding the text for a group of many. By the
  cycles of the hybrid's 206 transforms with every group decoded, groups of up
  to 12 classes lose 2-6%, those of more than 48 gain 4-15% (up to 49%); the
  estimate is above 46 for every group of more than 48 and for 4 of the 73 of
  up to 12 (each losing at most 2.3%). (The survey of the rule as implemented
  is to be completed on a quieter machine.) The fused kernels
  write a **selector** per position (the id of the UTF-8 string the position
  becomes, `FusedRulesConfig::absolute`) instead of XOR changes, and the
  selectors are spread back to the first bytes and applied on the bytes
  (`UTF8_SelectorPipeline`). A kept captured character with text around it is a
  selector with `UTF8_SelectorKept`. That mark and the plans' kept and deleted
  marks (`ldml::StringRuleKept`, `StringRuleDeleted`) are surrogates, which rule
  text cannot hold (the parser joins an escaped surrogate pair and refuses a lone
  surrogate): a noncharacter would be taken for a mark, as Han-Latin/Names'
  `$startOfHanMarker` (U+FDD1) once was. A rule replacing a character by itself writes
  no selector (an XOR of 0 in Unicode mode, but a selector would combine with
  another rule's).
- **Built-ins** on bytes: the normalizations (Any-FCD and Any-FCC included), case maps (Any-Lower, Any-Upper,
  Any-CaseFold, Any-Title), Hex and Name transforms, Any-Remove, Thai word
  breaks. Any-Title decides its positions in character space, as the hybrid
  does: the word boundaries by the engine with Unicode indexing, the Cased class
  compressed by its index, `TitlecasePositions` spread back to the final bytes;
  then the `tc` and `lc` character maps where they apply, the second's
  positions kept in step with the first's changes as a tracked stream.
- **Prefix runs** (`--utf8-prefix-runs`, default on, see §11; [xlit-revisits.md](xlit-revisits.md))
  rotate-then-convert: each run `P S^n` becomes
  `S^n P` with the same bytes (no position inserted or deleted, so the masks
  are unchanged), then each text S becomes its A by selectors (A at its first
  character, the others deleted). P is split by the UTF-8 length k of its
  characters, so that the rotation is a fixed shift, and each text S into
  variants whose sets have characters of one length, so that each set is at
  a fixed byte offset (`utf8TextVariants`). `UTF8PrefixRunMarks` finds the
  matches of the texts by lookaheads at those offsets and the runs as
  `PrefixRuns` does (`MatchStar` over the bytes within matches, up to a match
  end not followed by another), carries P's k bytes to the run's end and the
  bits of the family's number along the run; `UTF8PrefixRunRotate` shifts the
  bytes of S back by k (`Lookahead`) and writes P's bytes at the end. The
  runs start at P's first byte: an advance inside the kernel's If from a block
  in which the If does not hold would be lost. P of several characters
  (`tsu~ → | ts`) is its last character where the others (literal characters
  of known lengths) precede it, by advances on the bytes. Prefix runs that only
  delete give the runs they deleted to the step that reads them, for its
  blocking marks (the first step after them other than Any-Null and prefix
  runs, whose own deleted runs carry them, `AfterDeletedCarried`), one
  position per character, as in Unicode mode: the characters deleted are those
  with the selector of "", compressed by the UTF-8 index. That step is applied
  by the hybrid (not the character map, DivCode or its entity plan), whose
  classes are already one position per character (`NotAfterDeletedRuns`); its
  patterns that read the runs deleted are matched by the engine on the text
  decoded (`bytesU21`, once for the group), as the engine takes the externals
  of its client only on a source of Unicode. Prefix runs whose reader needs a
  Unicode segment stay in one with it (`utf8PrefixRunProblem`).

Still in Unicode segments: capture rules whose captures are reversed or moved,
capture sets whose spans the engine cannot give exactly on the bytes, contexts
that read xlit's own marks, insertion rules, characters of several subgroups,
prefix runs that only delete before a step reading the runs they deleted
that is not in UTF-8 mode, single-character rules with before contexts on the converted text
or not sequences of sets, deferred rules and transforms applied by shape
groups. The design chosen for moving them (decisions in character space,
text in byte space) is the hybrid's; the alternatives were DivCode for each
problem (a new decision-tree feature each time) or the fused kernels on code
units (about 1.8 times the work for non-Latin scripts, where the switches cost
about 14% of a segment).

## 4. Masks: filters and `--lines`

A transform applies to part of a text in two ways, kept apart:

- **Application mask:** the positions where it applies; each run of 1 bits is
  applied as a run.
- **Context scope:**
  - **text scope** (filters, as ICU): contexts see the whole text, including the
    characters outside the mask; anchors are the text's; the end of a run matches
    an after context's boundary set;
  - **region scope** (`--lines`, function arguments): each run is a text of its
    own, and contexts and anchors stop at its edges.

`TransformMasks` (in both pipeline builders) is a stack of `TransformMask`s,
the filters in effect intersected with the outer ones. Every stage that inserts
or deletes positions returns a `kernel::PositionMap` (deletions, and insertions
whose positions inherit the mask of the position before or after, `InheritNext`),
and the stack is kept in step by `kernel::PositionMapper`; mapped streams are
cached. Properties of the masks:

- **Run ends** (`TransformMasks::runEnds`): the positions outside the innermost
  mask, ORed into the classes of sets with `FilterRunEndMark` (`WithRunEnds`),
  and the engine's `xlitFilterRunEnd` external. A set that excludes the mark but
  not the noncharacter after it (`marksFilterRunInside`: a later rule's, where an
  earlier rule matches at the end of a run) is the complement: its class has none
  of those positions (`xlitFilterRunInside`). `DisambiguateOrder` and
  `RuleOverlapAnalysis` tell the characters after a text within the run from
  those outside the filter; only characters that are not of the filter may be
  there (`RuleOverlapAnalysis::setFilter`), and only those that `reachableChars`
  finds within, so that most sets need no mark.
- **Rules within the filter of another transform** (`:: [f] ; :: X ;`, `:: [f] X ;`):
  the texts of the rules of X end with the runs of f, which the plan of X alone
  does not know. Where its rules then differ, the step applies an entry "X (within a
  filter ...)" (`TransformRegistry::withinFilterEntry`, `TransformAnalyzer::planWithinFilter`),
  analyzed with the characters of the filters in effect: only the others may be outside,
  while the steps before may write any within a run. If that plan is not implementable,
  `--plan` says that X is planned as without the filter. X's own filter alone does not divide the text into runs, as in ICU.
- **Matches of the engine** (`RulePipelineBuilder::restrictToFilter`): the
  matches of rules with captures are within the runs of the innermost filter
  (`TransformMasks::filter`), by the engine's text mask
  (`RE_context::textMask`); where the engine does not support it for a pattern,
  by match regions (a pattern without contexts), or by intersecting the sets of
  the text with the filter as an external (`xlitInFilter`, on the decoded text);
  where it supports neither (some contexts of repetitions), only the walks of the
  matches are.
  A context that is a complement is given in positive form
  (`withPositiveContexts`), as the mask also restricts negative lookarounds. The
  walks of the matches read their classes within the filter.
- **Insertion eligibility** (`TransformMask::insertBefore`): within a filter, an
  insertion rule inserts only before a filtered character, as ICU's compound
  transforms do; the filter of a transform of one conversion group does not
  restrict it.
- **Regions.** A region is a run of 1 bits with at least one position outside
  the mask between any two. With `--lines` the separators are line feeds;
  where an analysis takes the separator to be a line feed (`groupLineBound`)
  and it is not, a line feed is inserted at each edge and deleted afterwards
  (`pushRegions`, `popRegions`). `--region-separators=<hex,…>` (hidden) sets
  other separators, for testing that region scope relies only on the mask.
- **UTF-8 convention:** every byte of a character has the character's bit, and
  regions start at a first byte (`utf8Mask`, from a class in LookAhead mode).

Components honour both scopes: the class and property kernels (a `StreamMask`,
`+MaskZ`/`+MaskP` in their names, and an If skipping blocks without mask bits);
the fused kernels and correction kernels (an item at distance d holds only if
every position between it and the match is in the region, otherwise as beyond
the end of a text); DivCode; the regular expression engine (region starts and
follows, `RE_context::matchStarts`/`matchFollows`, which confine matches,
lookarounds and anchors; adjacent regions are not separated); normalization
within a mask ([normalization.md](normalization.md) §5); case maps; prefix runs,
deferred rules, mark run edits, chain and front-letter revisits; Hex-Any,
Any-CaseFold. With `--lines`, every transform is applied to all the lines in
one run.

## 5. Applying a conversion group

### 5.1 The regular plan: fused rule kernels

A group is applied by a few fused Pablo kernels (`FusedRules`), each for a chunk
of the string rules or the subgroups:

- **Matching.** A match is anchored at its first character, so spans, coverage
  and changes follow by `Advance`. A rule is the AND of classes: its text and
  after context by `Lookahead`, its before context by `Advance`. Negated sets also
  hold beyond the text.
- **Contexts.** Fixed sequences of sets (99.8% of string rules, 98.5% of
  single-character rules) are matched in the kernel. Optional items, bounded
  repetitions and alternatives of different lengths are expanded into fixed
  alternatives, possessively (`ContextExpansion`, up to 32 alternatives).
  Unbounded repetitions and the rest are matched by the regular expression
  engine, whose matches are an input of the kernel; an after context the kernel
  cannot match, with a before context it can, comes from the engine as one
  stream per distinct after context (`--after-streams`).
- **Classes** come from class kernels, not from the fused kernel (compiling
  `[^[:nd:]]` inside it made it far too large): one `CharClassesKernel` per
  chunk, each Unicode property by a kernel of its own shared across transforms
  (`--ucd-property-kernels`), or the bits of a multiplexed code (the hybrid) or of
  the Div32 code (the class layer).
- **Chunks.** String rules are grouped by (text length, result length); small
  buckets join a neighbour; at most 256 rules (64 subgroups) per chunk. Each
  kernel ORs its results into those of the kernels before it.
- **Multiplexed mappings.** A subgroup mapping more than 2,048 characters (Han-Latin:
  44,666 characters to 1,395 readings) numbers its mappings and computes the
  number of each character as 11 class bits, in `--mux-class-kernels` kernels
  (3) of their own; the changes are sets of numbers compiled over these bits.
- **Selection of overlapping string matches.** No two rules of a group match at
  the same position (`DisambiguateOrder`). Where a rule may match within another's
  text (`StringRuleOverlaps`), the matches that apply are those ICU, scanning
  from the left, would take: one-way overlaps by stages in topological order (a
  match applies unless it begins within an applied match of an earlier stage);
  self-overlapping two-character rules by parity; otherwise (two-way overlaps,
  cycles, longer self-overlaps, runs) sequentially from the left, by
  `LeftmostMatches`, a scalar kernel that scans 64 positions at a time, or in the
  correction kernel's While loop (§5.2). The overlaps (`RuleOverlapAnalysis`) are
  decided on automata of the rules, except for literal rules (texts that are
  sequences of sets, no before contexts, after contexts that are sequences of
  sets, the last of which may be the text boundary), compared item by item;
  rules whose texts are strings of single characters are paired by their
  strings (prefixes), not by their shared characters. A word list such as
  Amharic-Amharic/Geminate (7,718 string rules) is analyzed in about 0.2 s.
- **Single-character rules** apply outside the applied string matches and within
  the filter.
- **Changes.** For each position of a result: at offset 0 the XOR bits that change
  the character, beyond it the bits of the positions inserted after it. Deleted
  positions hold a deletion mark (U+D800, which decoded UTF-8 never has); the
  positions to insert are counted from the rules that apply, made by
  `InsertionSpreadMask`, the changes spread and applied by XOR, and the deletion
  marks deleted.
- **Kernel names** carry a hash of their content (rules, classes, options), so no
  two configurations share object-cache entries.

### 5.2 Before contexts on the converted text: correction kernels

`convertedContextMatters` flags a before context whose group may change what it
sees: a conversion changing whether a character is in an item's set, a
deletion, or (for items beyond the adjacent one) a change of length. Such rules
are decided in a **correction kernel**, after the other rules of the group,
from their results, by a Pablo `While` loop that is exact at any chain length
(`--correction-kernels`, default on; 0 matches the contexts against the text
itself):

- **State that only accumulates.** For each item of the before contexts, the
  positions where the j-th last converted character before a position is known
  to be in its set (K1) and known not to be (K0); for each rule, the positions
  where it is known to apply and known not to. A context reads K1, a negated one
  K0, never ¬K1, so every stream only gains bits.
- **The converted text.** Known once the rules at a position are decided: its
  length (0 if deleted) and its characters. Going back from a position uses
  `Advance`, looks through deleted positions (`MatchStar`), and handles the text
  start.
- **Each iteration** decides the positions whose items have become known (the
  frontier). The loop iterates as long as the longest chain within a block, and
  not at all in blocks without one.
- **String rules** decided in the loop (`loopStringRules`): the converted ones,
  and transitively every string rule one of them precedes in the overlap order,
  or whose first character may lie within one's text (`mayBeginWithin`). A rule is
  decided at the first position of each match, from the matches that may cover
  that position. A group selected sequentially goes to the loop as a whole where
  it fits `--whole-group-rules` (512); over `--staged-chunk-rules` (256), its
  static rules are matched in chunks outside the kernel.
- **Consumers** (`--fused-loop-consumers`): a rule whose outcomes settle every
  item the same way is decided once, after the loop, from the final state. With
  `--fused-loop-split`, the kernel is a loop kernel (state out as `LoopState`)
  and a post kernel, which can have LocalCarries and so run on concurrent
  segments.
- **Relevant classes and static values** (`--fused-loop-relevant-classes`;
  `relevantClasses`, `staticItemValues`). A character is *always changed* where
  a converted subgroup mapping it is a candidate (`alwaysChanged`) if, for each
  character that may follow it, the before contexts of these subgroups, with
  those of the insertion rules that may insert before it, match every converted
  text. Each insertion's text must also match a subgroup's context, since the
  contexts see the inserted text. The contexts are compared as fixed sequences
  of sets, including the text start. If every outcome of such a character
  (`conversionOutcomes`) gives an item at a distance the same value, that value
  is set before the loop, at those candidates. It is a constant, or the same
  item further back for outcomes shorter than the distance. A character deleted
  by every outcome is known deleted there. The loop takes these values, not the
  ones it settles from the base outcome, which leaves the character unchanged
  until a converted subgroup applies. An item's value then leaves out each class
  of converted subgroups whose characters have static values, or whose other
  outcomes all give the value the base gives. The other outcomes are the
  group's, and the character unchanged unless a subgroup without contexts or
  yields always maps it. The deletions leave out classes the same way
  (`deletionClasses`), and the loop decides only the classes some item value
  or the deletions still read.

  ConjoiningJamo-Latin: 93 of 1,581 (class, item, distance) remain. The loop
  goes from 16,291 statements to 6,913, and from 5.8 to 4.7 iterations per
  stride. The run takes 0.40 s instead of 0.68 s with 3 threads, and 0.52 s
  instead of 0.77 s with 1. Hang-Latn and Jamo-Latn gain 15–25%. No other
  transform's kernels change. The remaining iterations come from the items at
  distances 2 and 3, whose values pass through `K` one distance per iteration.
- **Finite-state scan** (`--fused-loop-scan`, off by default, a prototype): a
  correction kernel whose final state is small becomes four kernels with no
  While loop. The state before a position (`ScanStates`) is the items of the
  converted character before it, which needs every item at depth 1. It also
  holds the rest of a match applied before the position, classed by the
  outcomes of its remaining offsets: deleted, the position's own character, or a
  constant. The items of the character before are kept only while every
  remaining offset is deleted.
  1. A transition kernel (`loopPart` 4) gives, at each position, the code of the
     state after it for each state before it. It builds the loop body once for
     each item vector with K constant and no match pending. The pending states'
     transitions are fixed when the kernel is built, except for the "own
     character" outcome.
  2. `kernel::BlockPrefixMaps` composes these maps within each block, in
     log₂(block width) doubling steps (LocalCarries).
  3. `kernel::BlockEntryScan`, the only serial kernel, carries the state from
     block to block.
  4. `ScanStateDecode` restates the state as `LoopState`, and a given-state
     kernel (`loopPart` 3; checked alone with `--fused-loop-given-state`) decides
     every rule once from it. Consumers it decides as a post kernel does.

  It is limited to kernels with no consumers, run items, rule runs, insertion
  rules or static classes. On QA/xlit/TestData it applies to the Latin-Hangul
  kernel of cs-ko, cs_FONIPA-ko, Latn-Jamo, Latn-Hang and Latin-ConjoiningJamo
  (13 states, 4 code bits) and to blt-blt_FONIPA (2 states), with the same
  outputs. With 4 threads, cs-ko takes 0.65 s instead of 2.91 s in UTF-8 mode
  (cs_FONIPA-ko removes the spaces, so the loop's iterations follow whole
  lines), Latin-ConjoiningJamo 0.25 s instead of 0.67 s, Latn-Jamo 0.40 s
  instead of 0.75 s and Latn-Hang 0.62 s instead of 0.78 s. The composition
  costs about states² × code bits per step: before the states whose items are
  overwritten were merged, 21 states (5 bits) made it as costly as the loop on
  inputs of short words.
- **Rule Ifs** (`--fused-rule-ifs`): each string rule decided in the loop within an
  If on its candidates, its cover setup too.
- **Insertion rules** in such a group insert after the converted text of their
  character, and the group's before contexts see the insertion.
- **Rules left to priority** (`TransformStep::stringPriority`,
  `subgroupPriority`: a rule or subgroup that applies only where earlier rules
  do not match at the same position, as in it-ja and it-am) stay in the kernel:
  it tests the earlier rules as `FusedYield`s against the text not yet
  converted. That is exact only if their before contexts cannot match
  differently in the converted text (`exactFusedYields`, with
  `--fused-priority`). Otherwise the yielding rule's context is matched against
  the text itself, and both the pipeline and `--plan` warn (issue #35).

Why a `While` loop works here: a Pablo `Advance` inside a loop takes the
previous block's carry only in the first iteration, so a loop is correct across
blocks only if its Vars accumulate (the known-in/known-out form); a loop that
recomputes its state loses the carry-in ([pablo.md](pablo.md) §1). Fixed rounds, the earlier
implementation, were always run and wrong for chains longer than the rounds.

### 5.3 The class layer

`--class-layer` (default on) gives a fused kernel with many rules over many
blocks its classes as a **Div32 code**: the pseudo-code point
`(code << 5) | (cp & 31)`, where code i + 1 numbers the i-th 32-character block
holding the characters of the kernel's sets (a set, or its complement, within 16
blocks; larger sets and properties are external streams), and 0 any other
character. Every set is an ordinary class over these bits. The rules are decided
in **leaves**, an If on the block of their first characters
(`classLayerCriterion`: 20 or more rules in 4 or more leaves, none with more than
half), and, in a leaf with 8 or more string rules, in Ifs on the first character
(`--class-layer-char-ifs`). Before contexts and text boundaries are built outside
the Ifs (an Advance inside an If must depend on its condition); after contexts,
texts and results inside. Correction kernels are layered too, with their static
matching and cover setup in the leaves. `--class-layer-check` (debugging)
compares each class with the multiplexed code at every position.

The gain is where blocks are rare and leaves many: the CJK conversions
(Hant-Hans, Hans-Hant: up to 129 leaves) and the Ethiopic geminate transforms.
Where the rules' first characters occur in every block of text (und_FONIPA-ar's
vowels), level-1 Ifs skip little; the character Ifs and rule Ifs do the work.

### 5.4 DivCode

A **DivCode** group (`--divcode-groups`, default on; `ldml::planDivCodeGroup`,
`include/ldml/divcode_plan.h`) is applied by a few kernels built on the class
layer's code (`kernel::DivCodeKernel`, `include/kernel/unicode/divcode.h`;
`--divcode-shift=5`, div32):

- the **code** kernel depends only on the block list, so groups with the same
  alphabet share one compiled kernel (`Div32Code_x3_x21_x22_U21`, or a hash);
- a **Count** kernel (only where some rule expands) computes the matches of the
  expanding rules and the insertion BixNum; the basis, the code, the external
  classes and the masks are spread once;
- a **Translate** kernel: an If-hierarchy on the code bits, each rule in the
  leaf of its first character, its later positions and after items by
  `Lookahead`, its before item computed outside the Ifs; accumulators per
  (offset, target class) for the upper bits and per (offset, low bit) for the
  low bits, so `(A ⊕ B) << s` is shared; one hierarchy pass per stage of one-way
  overlaps, with the cover of the earlier stages between passes; the output
  `basis ⊕ Changed` and the deleted positions;
- a **Converted** kernel for before contexts on the converted text: the dependent
  positions classified as consumers (every outcome settles the items the same
  way) or propagating; the `While` loop only over the propagating ones (none in a
  third of the groups); then one pass of the converted rules. String rules with
  such contexts are taken in **families** (the rules with the same text) that
  cover their text: where the text matches, some rule of the family applies, so
  the match is certain and only its result depends on the converted text
  (`--divcode-families`).

In UTF-8 mode the code is at the first byte and the low bits at the last (each
block has one UTF-8 length, since the length boundaries are multiples of 64),
offsets count bytes, and a set position of mixed lengths is excluded.

`--divcode-report` gives each group's eligibility or its problems (two-way and
self overlaps, a converted rule that may begin within another's text, kept
characters, contexts that are not fixed sequences of sets, runs, captures,
non-covering families, …). An ineligible group goes to the regular plan, which
the class layer now also reaches, so the two paths converge.

The alphabet takes the blocks of the text sets as they are, while a context set
is taken by its complement where that spans fewer blocks. A text such as
`[^[:sc=Cher:]…]` (und_FONIPA-chr) thus spans some 35,000 blocks, beyond the 10
code bits. Taking text sets by their positive form as well, with the negation
applied by the kernels using the code (a code-0 leaf, and the blocks of the
positive form less its characters), would make such groups fit. It is not done:
of the 202 CLDR groups the report covers, only two are rejected for their
alphabet (und_FONIPA-chr group 4, fa-fa_FONIPA group 3), and both have other
problems (runs; cyclic overlaps and contexts). Results from code 0 other than
deletion would also need the target written whole, as the XOR technique needs
the source block, and in UTF-8 mode code 0 mixes lengths.

### 5.5 Entity groups

The regular plan expands every variable and set with strings into its members
(und_FONIPA-ar: about 70 source rules become 440 string rules and 100
subgroups, and a correction kernel of 55,111 Pablo statements). An **entity
plan** (`ldml::planEntityGroups`, `include/ldml/entity_plan.h`;
`--entity-groups`) keeps the rules as written and computes each named entity once:

- each Unicode property by its shared property kernel;
- the group's pure sets and literal characters in one class kernel (by the class
  layer's code where its criterion holds);
- each **set with strings** by a `kernel::StringSetKernel`
  (`include/kernel/unicode/string_set.h`): one stream per length k, marking where
  the longest member matching there (forward) or ending there (backward, for
  before contexts) has length k. Starts and ends are derived; with lengths a
  consumer moves by bounded Advances and Lookaheads, so kernels keep
  LocalCarries;
- unions of string sets, and complements and intersections of pure sets and
  properties, derived in the consumer. A set with both strings and properties
  (`[[:Lu:]{ch}]`) is a string set of its value, the properties as their code
  points.

The group's logic (`EntityMatch`) matches each rule at its start through these
streams (items possessive, so one path and one length), gives priority by rule
order (no order disambiguation), resolves before contexts on the converted text
by a closed form where the analysis proves it exact, else by a `While` loop over
the cursors with at most 64 states (the classes of the last k converted
characters), and selects matches at cursors. Rules are placed in leaves by the
blocks of their first sets, each leaf an If (`--entity-rule-ifs`).

**When it applies.** By default (`--entity-groups` unset), a group the plan
accepts is applied by it only where a **selection rule** picks it: with P the
rules of the group's plan, S its source rules and nF the FusedRules kernels of
its regular plan, nF ≥ 8 and P ≤ 1000, or P/S ≥ 1.25 and P ≥ 100. The rule
comes from the run times of 242 groups at 1 and 4 threads; it picks the groups
the entity plan makes at least 1.5 times faster, with few errors. A regular plan
with many fused kernels, or rules multiplied by planning, is what the entity
plan improves on; for a small group by DivCode or a character map, its fixed
cost loses. `--entity-groups=1` applies every accepted group, `=0` none;
`--entity-groups-trace` gives the figures. A group's entity plan is made only
when it is needed: a group the rule rejects by its counts alone (P > 1000 and
P/S < 1.25) is not planned.

### 5.6 Shape groups

A **shape group** plan (`include/ldml/shape_groups.h`, `--apply-shape-groups`,
default on) applies a group as search-and-replace passes of the regular
expression engine, one per shape of the rules' results: the rules of one shape
are a branch-reset alternation, function calls are deferred as marks before
their arguments and mapped at the end, single-character literal rules form one
character-map pass, order between shapes is kept by guards (`(?<!…)`) and pass
order, and before contexts read the converted text through a closure over the
deleted characters. Each **segment** (the groups between two `::` rules) uses
whichever plan builds fewer kernels (counted in a pipeline that is built, not
compiled), where both plans have the same transform rules and no filters. Within
a filter, the filter is the engine's text mask (`RE_context::textMask`): a match
lies within the filter while its contexts see the whole text. In UTF-8 mode a
pass runs in byte mode within a filter where the engine prepares it so, and
otherwise with full Unicode indexing (`ShapeStep::preparedInFilter`); outside
filters, in the mode the engine chooses. A transform the
regular plan cannot implement is applied by its shape groups if they are
implementable. `--shape-groups` prints the plan.

### 5.7 The order of choice

For each conversion group, the first plan that applies:

- **Unicode mode** (`RulePipelineBuilder`): the entity plan (by the selection
  rule; not after deleted runs, nor with prefix runs, deferred rules, capture
  replacements, insertion rules or revisit mechanisms in the group), DivCode, an
  insertion-only group, the regular expression engine's search and replace
  (outside filters; `--disable-engine-search-replace` turns it off), a
  context-free character mapping within a filter (`localCharacterMapping`), and
  the regular plan (with the class layer where its criterion holds).
- **UTF-8 mode** (`UTF8PipelineBuilder`): the entity plan as a hybrid group
  (`entityHybridGroup`), a character map, DivCode (not for a group whose contexts
  must be bounded by the regions), the regular expression engine's search and
  replace on the code units (not with blocking marks; contexts bounded by the
  regions by the engine's match regions; within a filter or the regions, with
  the active mask as its text mask, where the engine accepts it: byte mode or
  full Unicode indexing, and no text boundary `[$]`, which there is the
  boundary of a run or an unterminated last region; `EngineSource`), and
  the hybrid; a group none of them takes puts its step in a Unicode segment.
  The engine prepares a group in its own mode (byte mode, the UTF-8 indexed
  mode, or full Unicode indexing, which references to captures need only where
  a capture is moved back by a rotation).

The engine takes a group of a single string rule or MultipleCaptureMultipleReplacement
rule; with captures referred to out of order (reversed or moved sets), the
result as written (`writtenOrder`, `writtenResults`), whose references the
engine assembles by sorting each match ([re-modes.md](re-modes.md) §6), in place
of `SwapBack` and `MoveRegions` (or, with `--capture-replace=rearrange`, by
rearranging the captures of each match, within filters too). xlit asks the
engine for its result in the form the next step takes (`searchReplaceCodeUnitsPipeline`:
UTF-8 basis bits for the last of a run of passes on the codepoints in UTF-8
mode, so the engine encodes it). Where the engine makes the bytes of UTF-8 of
its result as well (rearranged references), `pairBytes` records them as the
result's other form (`BytesOf`, and `UTF8_Of` for codepoints): an engine group
whose result is the output then writes the output bytes itself, and the
kernels of the forms no kernel reads are removed from the pipeline.
`--plan` names the strategy of an engine group with references ("references
assembled by in place | rotation | sorting | rearrangement", with the UTF-8
mode's where it differs; `re::referencesStrategy`). Of the 425 CLDR transforms
(2026-12), four have such a group: Han-Latin/Names, cy-cy_FONIPA and
vec-vec_FONIPA in place, Thai-ThaiLogical by rotation; all four may be
rearranged. On their 20 MB corpora (4 threads, outputs identical), in place
and rotation were the fastest, rearrangement within 1–4% of them (equal for
Thai-ThaiLogical in UTF-8 mode), and sorting up to 1.9× slower (Thai-ThaiLogical
in UTF-8 mode). The default (`auto`) is unchanged.

Shape groups are chosen per segment, by kernel count, before any of these.

## 6. Rule shapes with kernels of their own

| shape | mechanism |
|---|---|
| **Prefix runs** `(P) S → A \| $1` | a family of rules turning each run `P S…S` into `A…A P`, split into a group of its own and applied by `PrefixRuns` (`MatchStar` over the run, P's bits carried to its end, A written at P and at each S; longer A by insertion and selectors, `PrefixRunFill`); see [xlit-revisits.md](xlit-revisits.md) |
| **Runs** `h h+ → h` | the fixed items, then the longest run of a set, deleted by `MatchStar` within the mask; selected sequentially or in the correction loop |
| **SingleCaptureDoubleReplacement** `A (B) C → D $1 E` | B in place; A replaced at the start of each match and C at its end; the engine gives spans and ends, B possessive |
| **MultipleCaptureMultipleReplacement** sets | the rules' starts by their first characters, by the engine (`MatchStarts`, exact starts), or by the walk of their possessive branches (`WalkBranchStarts`); selected with string rules in `LeftmostMatches` where they may overlap; captures of finitely many lengths expanded; with `--capture-strings`, those whose captures are fixed sequences of sets become string rules keeping the characters of their captures (`StringRule::kept`); variants differing in one character merged (`--capture-variants`) |
| **Captures out of order** | planned with the captures in order, then `SwapBack` (two of fixed length) or `MoveRegions` (variable length) moves the regions, marked and kept in step; where a region may have more than 64 positions (the most that `RunIndex` numbers), those that do are moved by a sort instead (`LongRegions`, `SeqRunSort`) |
| **Captures of before contexts copied** (deferred rules) | `P (C) { T } A → R $1`: positions they may write reserved once after each trigger; then applied in one pass, as ICU does, by `DeferredApply` (a kernel copying 64-bit words without a matched trigger whole, calling the matcher `DeferredSequential` at the others: at each trigger the first rule whose text and after context the engine matched and whose before context, matched right to left possessively, matches the text converted so far), exact for chains of any length, adjacent (`カヽヾヽヾ`) or through other characters (`ンヽアヽ` → `nnana`); before contexts other than sequences of sets, repetitions of sets, `$` and a leading negated set fall back to rounds over the converted text (`--deferred-rule-rounds`, 8; `DeferredPlan`, `DeferredRuns`); `--plan` says which |
| **Insertion rules** `A { } C → S` | the first insertion rule at a position, where no earlier rule may apply; alone by the engine, else in the correction kernel; in a group with string rules, folded into the rules whose results end with a character of A; a rule that would let an insertion rule match again is rejected (ICU inserts repeatedly) |
| **Chain revisits**, **mark run edits**, **front-letter revisits** | kernels of their own (`ChainRevisits`, `MarkRunEdits`, front-letter placeholders); see [xlit-revisits.md](xlit-revisits.md) |
| **Function calls** `&Any-Lower($1)` | case maps at the positions marked, after the group (`--case-map-marks`); others expanded per character |

## 7. Built-in transforms

| built-in | how |
|---|---|
| Any-NFD, Any-NFKD, Any-NFC, Any-NFKC | the normalization library, focused, UTF-8 or 21-bit, within masks ([normalization.md](normalization.md)) |
| Any-FCD | NFD of the regions failing the FCD test (`FCD_U8_RegionMask` on the code units, `FCD_RegionMask` on the code points), the rest as it is; masked NFD without the Hangul stages ([normalization.md](normalization.md) §3) |
| Any-FCC | NFD, then one NFC pipeline whose long compositions are of contiguous characters only ([normalization.md](normalization.md) §4): on the code units `FCC_Bytes` (the work decoded, composed, encoded in slots), on the code points `FCC_U21`; with `--u21-nfc=0`, NFC in passes over the starters and the characters after them |
| Any-Lower, Any-Upper, Any-CaseFold | the `lc`, `uc`, `cf` string mappings, with Final_Sigma for Lower; in UTF-8 mode, character maps of the characters that change (`fullCaseMap`) |
| Any-Title | Unicode toTitlecase (Chapter 3, R3) with UAX #29 word boundaries, not ICU's words ([ICU-uconv-CLDR-issues.md](ICU-uconv-CLDR-issues.md)); UTF-8 or 21-bit, within masks |
| Any-Null | identity |
| Any-Remove | the characters within the filter deleted (all of them without one); on the code units or code points, the complement of the active mask kept (`FilterByMask`) |
| Any-Hex and its forms (Java, C, Perl, Unicode, XML, XML10) | `UnicodeHexPipeline`, `JavaHexPipeline`, `XMLDecimalPipeline`, … |
| Hex-Any and its forms | the escapes of each form decoded; on bytes (`HexAnyUTF8Decode`, `HexAnyUTF8Pipeline`) or code points (`HexAnyPipeline`) |
| Any-Name, Name-Any | in UTF-8 mode: names written by `NameWriterKernel`s (`include/kernel/unicode/naming.h`); names read by `include/kernel/unicode/names/name_any.h` (letter, hex and Hangul names decoded in place, the rest looked up), loosely (UAX #44), with all name aliases and code point labels of any form |
| Any-BreakInternal | Thai word breaks by bit streams within a filter of Thai's scope (§8); anywhere else, not implemented |

## 8. Thai word breaks

Thai-Latin's `::Any-BreakInternal ;` (ICU's `BreakTransliterator`) inserts a space
at each word boundary inside its global filter. xlit applies it natively
where the step's filter passes
`kernel::ThaiBreakScope` (every Thai word character and no other letter or mark),
in UTF-8 mode, with ICU4C's results (`kernel.unicode.thai`):

- **Classes** (`ThaiBreakClasses`, at first bytes): Thai word characters and
  marks, the word-break join classes of ICU's `word.txt`, letters and marks, and
  ICU's begin- and end-of-word sets; from them, the dictionary ranges (maximal
  runs of Thai SA characters, split after leading marks that do not join
  backward), the ranges of at least 5 characters, and the rule boundaries.
- **`ThaiDictionaryKernel`:** a lookup kernel, not bit streams. The Thai trie has 72,022
  nodes, far too many Pablo statements to compile in seconds, and an alternation
  of the words through the RE compiler does not finish at 2,000 words. A
  bit-stream prefilter marks the possible word starts; at each, the kernel walks
  a compact trie built from `third_party/icu`'s `thaidict.txt` and sets D_k (a
  word of length k starts here and ends in the range), and the 2-character
  "prefix of 3" stream.
- **`ThaiGoodKernel`, `ThaiSegmentKernel`** (Pablo): ICU's
  `divideUpDictionaryRange` as stream equations:
  selection, resync, marks and the ฯ/ๆ suffixes give a successor function;
  the breaks are the path from each range start, computed as the closure
  R = S ∪ succ(R) by a `While` loop whose variable only accumulates.
- **Insertion** of a space before each break (`ThaiBreakPositions`,
  `ThaiBreakInsertSpaces`), outside the masks (ICU applies the
  later steps to the runs of the filter, which a space ends).

### ICU4C's algorithm

The references are ICU4C `common/dictbe.cpp` (`ThaiBreakEngine`),
`common/dictionarydata.cpp` (`BytesDictionaryMatcher::matches`),
`common/rbbi_cache.cpp` (`DictionaryCache::populateDictionary`),
`i18n/brktrans.cpp` and `data/brkitr/rules/word.txt`, and the word list
`data/brkitr/dictionaries/thaidict.txt` (vendored in `third_party/icu`). The
word list, `dictbe.cpp` and `word.txt` are identical in ICU 77.1 and ICU main
`b674817ec61e`, so uconv 77.1, ICU4C 78.3 and ICU4J 78.3 are all references
(ICU4J's port divides runs of 4, so it differs).

#### The transliterator

`BreakTransliterator::handleTransliterate` runs a word `BreakIterator` over
the **whole text** (not only the filtered run it is called for). It inserts
U+0020 at each boundary b with `offsets.start ≤ b < offsets.limit`, b > 0,
where the characters on both sides of b are letters or marks (gc L or M).

Within Thai-Latin's filter, every Thai letter or mark is LineBreak=SA, and
the other Thai characters (digits, ฿, ๏, ๚, ๛) are neither L nor M. So the
spaces inserted are:

- (a) the dictionary breaks within each range of Thai SA characters (below);
- (b) a rule boundary between a run's leading marks and its first letter,
  where the marks do not join what precedes them (below);
- (c) a rule boundary at the start of a Thai SA run that begins with a letter
  preceded by an L or M character it does not join with (`漢ภาษา`).

A boundary at the end of a filtered run is never used (b < limit), and the
characters that follow a Thai SA run in the filter are not L or M.

#### Rule boundaries and dictionary ranges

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

#### `divideUpDictionaryRange`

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

The exact ICU4C behaviour these reproduce (spaces only between letters or marks,
no division of runs of 4, the 2-character prefix test, the shortest candidate
followed by a word in the fallback, and the suffix rules) is in
[ICU-uconv-CLDR-issues.md](ICU-uconv-CLDR-issues.md). `QA/thai_break_ref.py` is a
reference model checked against ICU, and `QA/thai_break_equations.py` the
equations checked against the model. On 4,061 lines the native step equals the
ICU step and takes 0.18 s against 27.6 s.

## 9. Design decisions

- **ICU's results, rule by rule.** Every rewrite and kernel is checked against
  ICU's `createFromRules` on the same rules (also ICU4J), on random rule sets and
  text, not only on the CLDR test data.
- **Rewrite rules at compile time** rather than emulate ICU's cursor at run time:
  revisits are composed, function calls expanded, contexts disambiguated, so the
  kernels see only shapes they apply in parallel.
- **Loops accumulate.** Every Pablo `While` in xlit (correction kernels, DivCode's
  Converted kernel, entity states, deferred plans, Thai paths) keeps state that
  only gains bits.
- **Separate kernels** for separate concerns (classes, properties, matching,
  application, loop and post), so that state-free parts run on concurrent segments
  and kernels are shared across groups and transforms.
- **Kernel names encode content** (a hash of rules, classes, options), so the object
  cache never serves one configuration's code to another.
- **Structural criteria** (rule counts, blocks, leaves) decide between plans, not
  single-configuration timings; measured run times calibrate a criterion (the
  entity selection rule) but do not gate a technique.
- **Decisions in character space, text in byte space** for UTF-8 mode (the
  hybrid), one mechanism for every component.
- **One switch to Unicode mode** per transform, and back only for the rest.
- **One repair of ill-formed input, at the entry** (§1), so that everything after
  it assumes well-formed UTF-8:
  - pipelines (the UTF-8 rule pipelines, the direct Any-NFD/NFKD/NFC/NFKC/Upper/
    CaseFold pipelines, Unicode mode through `unicodeModeInput`) start from
    `wellFormedBasis`.  `replace` in UTF-8 mode is a scan of the basis bit streams
    (`ScanSpanReplaceKernel`, via `kernel::WellFormedUTF8Scan`): the text between
    the subparts is copied in one piece (a memcpy of whole blocks while the output
    is aligned with the input, shifted words after the first subpart), and EF BF
    BD written for each subpart; about a third of the cycles of the
    filter-and-spread repair (`kernel::WellFormedUTF8`, `--repair-by-scan=0`) on
    well-formed text and up to about 1% ill-formed bytes, more above (10%: 2.5
    times).  `drop` is the filter (`FilterByMask` of the basis bits, one kernel
    that copies strides with nothing to delete while the output is aligned and
    extracts only the blocks with bits to delete); the scan (hidden
    `-utf8-drop-by-scan-kernel`) takes about half its cycles up to 0.1%
    ill-formed bytes, as many at 1%, 4.5 times as many at 10%.  `abort` truncates
    the stream set at the first subpart, so it runs in UTF-8 mode too.
  - the runners that hand the text to ICU or split it in C++ (whole-ICU, staged,
    filtered) repair it first by `kernel::RepairUTF8` (`repairedInput`): ICU's
    `fromUTF8` would substitute U+FFFD whatever the mode, and the filtered runner
    copies the text outside its runs as it is.
  - the RE engine is told its input is well-formed (`RE_ModeOptions::
    wellFormedInput`, default `RE_WellFormedInputByDefault`, set by xlit), so
    `--input-errors` does not change how REs are compiled (no Unicode indexing for
    `drop`, no U+FFFD error marks).
  - the reports (`abort`, `--report-input-errors`, `--check-input`) are those of
    every tool reading UTF-8 (the input-errors standard,
    [command-line-options.md](command-line-options.md) §2.4): a C++ scan of the
    input after the run (`kernel::ReportInputErrors`; the input is opened
    seekable, the standard input spooled).

  `QA/xlit_input_errors_test.py` checks each path with each mode against the
  input corrected in Python (all 17 representative cases with
  `--extended-testing`).

## 10. Testing

- `QA/xlit_*_test.py` (about 60, each a ctest): rules files for a mechanism, run
  in both modes, with one thread and with four threads and segments of one stride,
  within filters and with `--lines`, compared with the regular plan or with
  expected outputs. They stay under 5 s cold and 1 s warm; larger content runs
  with `--extended-testing`.
- `ldml_trules --self-test` (ctest `ldml_trules_test`): the rule analyses.
- `QA/xlit_combinatorial/xlit_ct.py`: combinatorial testing of the options, with
  anomalies recorded, replayed (`check`) and bisected.
- `tools/ldml/xlit_coverage.py`: every CLDR transform's implementability, kernel
  counts and CLDR test data; `tools/ldml/xlit_survey.py`: compile and run times,
  plans and kernel counts, and xlit against ICU4C, ICU4J and uconv on corpora
  (doc/xlit-ICU-comparison.md); `icu4j_compare.py`: the same three on the CLDR
  test data. ICU4C and ICU4J apply the rules through `ICU4CRun.cpp` and
  `ICU4JRun.java`. The inputs are the 20 MB corpora of `QA/xlit/TestData`
  (`inputs.json` names each transform's corpus);
  `QA/xlit/TestData/xlit_corpora.py` builds them (from the Wikibooks dumps of
  `~/Wikibooks`), and only `inputs.json` and the first lines (`*.line`) are in
  git. The output digests and times of the uconv, ICU4C and ICU4J runs on them
  are kept in `QA/xlit/TestOutput/<tool>-<version>` (`uconv-79.1+ICU-22413`,
  `ICU4C-79.1`, `ICU4J-79.1`, …; `tools/ldml/icu_run_cache.py`).
- Practice: a salted object cache (`-object-cache-salt`) for uncommitted code;
  for a new pass, check every mode; for anything with carries, four threads and
  one-stride segments.

### Coverage

At the last full coverage run, all 28 built-ins and 424 of the 425
CLDR-defined transforms were implementable (392 of the 393 public ones). Of the
284 CLDR test files, those of implementable transforms all give their expected
results with the local CLDR fixes (`git diff cldr-upstream -- third_party/cldr`);
without them, ka-ka_Latn/BGN (215 cases) and my-my_FONIPA (2) differ, where the
test data disagrees with the rules and ICU. Each case is a text of its own
(`--lines`): rules that see the start or end of a text (`[$]`) would see line
breaks otherwise.

Beyond the test data, every mechanism was checked against ICU's
`createFromRules` on random rule sets (each on hundreds to thousands of random
lines, including one-stride segments and several threads): about 280 sets of
overlapping string rules, 350 with optional items, sets with strings and runs,
200 of SingleCaptureDoubleReplacement rules, 500 with insertion rules, 200 with
captures out of order, and the revisit compositions; and transforms without test
data on random or natural text of their scripts (Latn-Deva, Latn-Hang, Hans-Hant,
the Title transforms, Thai-ThaiLogical, Kana-Latn on 20,000 lines, …).
Hani-Latn differed from ICU 78.3 (2026-11) on readings where the CLDR rules are
newer than ICU's data; the comparison with ICU 79.1 is in
[xlit-ICU-comparison.md](xlit-ICU-comparison.md) §3.

### Compile and run times

`tools/ldml/xlit_perf_survey.py` (since merged into `xlit_survey.py`),
2026-11-21 (`a15e2d140`), Apple M3, LLVM 22,
each transform alone; cold is a one-line run into an empty object cache with
`--compile-threads=3`, warm the same run cached, run the 20 MB input in the
transform's source script at `-thread-num=4`:

| | median | 90% | max |
|---|---:|---:|---:|
| cold, s | 8.6 | 22 | 91 (Zawgyi-my; Jpan-Latn 259 s since) |
| warm, s | 0.09 | 1.2 | 29 |
| 20 MB run, s | 0.08 | 0.63 | |

Measured again on 2026-12-14 (`f4192df1c`, LLVM 23, compile threads chosen
automatically; [xlit-ICU-comparison.md](xlit-ICU-comparison.md) §4): cold 5.07 s
and warm 0.066 s at the median, cold up to 66.5 s (Hani-Latn).

About 0.04 s of cold start per kernel at the median. 259 transforms run at
200 MB/s or more, and 12 below 20 MB/s (Latin-ug, cs-ko, fa-fa_FONIPA and the
transforms through ICU; Thai-Latin's ICU step, now native, was the slowest).
`--lines` costs about the same. Kernel counts (`--kernel-counts`): a median of
about 230 per transform; the largest are Jpan-Latn and the `*-am` transforms
through am_FONIPA-am (about 3,000). Most pipelines spend more kernels on
normalization than on their own groups; canonical ordering sorts with
`SortRuns`, whose default of 2 parallel steps (`--parallel-sort-steps`) cut
Deva-Latn from 398 to 290 kernels.

## 11. Open work

- **Large sets with strings** (`[:RGI_Emoji:]`, 2,770 strings): texts, after
  contexts (`'(' } [:RGI_Emoji_Modifier_Sequence:]`), differences,
  intersections, complements and Basic_Emoji with RGI_Emoji_ZWJ_Sequence in one
  group match ICU 79 on `emoji-test.txt`, each in a few seconds at most. A
  before context of all of `[:RGI_Emoji:]` also matches, but takes 11.5 s
  cold (0.4 s for `[:RGI_Emoji_Modifier_Sequence:]`); the cost of several such
  rules in one transform is not yet known.

- **UTF-8 mode for the rest** (§3): captures moved or reversed, insertion rules,
  several subgroups, the
  remaining before contexts, deferred rules and shape groups still need Unicode
  segments.
- **Compile time of very large groups**: am_Ethi-am_Ethi/Geminate (7,718 string
  rules) compiles in about 100 s cold in the hybrid, about twice Unicode mode;
  Jpan-Latn's pipeline is the largest.
- **LocalCarries for correction loops**: their dependencies are unbounded by
  their semantics (chains of converted contexts, deleted runs, self-overlap
  chains), so they serialize segments; a static bound on a group's chains, or
  speculative execution with a serial fallback, would be needed. The
  finite-state scan (§5.2) removes the loop where the states are few. It could
  be extended to items deeper than one character, consumers and runs, and could
  share a decoding tree among the codes in `BlockPrefixMaps`. The post kernels
  of consumer loops and self-overlap selection, and applying run kernels, could
  move their unbounded part to kernels of their own.
- **Class layer and entity plans:** timing of the layered correction kernels, a
  nested If-hierarchy on the code's high bits, the thresholds of the character
  Ifs; rule Ifs for entity groups with before contexts.
- **Choice of Unicode mode** for a transform of large DivCode groups or dense
  expansions in bytes (Halfwidth-Fullwidth is slower in UTF-8 mode: every ASCII
  character becomes 3 bytes). With prefix runs in UTF-8 mode (`--utf8-prefix-runs`,
  on by default), the Ethi-Latn
  transforms are wholly in UTF-8 mode and about 5% slower than with their
  prefix runs and the group after them in a Unicode segment: that group's
  DivCode Translate kernel costs about twice as much on the bytes.
  Khmr-Latn/UNGEGN (texts S of two characters) is also wholly in UTF-8 mode,
  and about as fast; ja_Latn-ko, ro_FONIPA-ja, sk_FONIPA-ja,
  ro-ja and sk-ja (prefix runs that only delete, with no step reading the runs
  deleted) are wholly in UTF-8 mode and 2-6% faster; it-am, it-ja and
  ja_Latn-ru (whose groups after them read the runs deleted, by the hybrid)
  are wholly in UTF-8 mode, about as fast, 2% slower and 2% faster.
- **Deferred rules** copy a repetition of up to 16 characters (`DeferredMaxRun`,
  which bounds the positions reserved after each trigger); a longer copy leaves
  the trigger as it is. The one pass also leaves a trigger whose before context
  reaches back past the converted text it keeps (4096 characters, or 192
  positions after words copied whole). Where the rules fall back to rounds,
  they are exact only for chains of up to `--deferred-rule-rounds` triggers
  that reach back to each other. The one pass is sequential: its segments do
  not run concurrently.
- **Regions:** adjacent regions are not separated by the engine; function calls by
  masks (`&T($k)` applied at marked positions, each argument a region) are not
  started; run ends in UTF-8 mode.
- **Thai:** the other dictionary scripts (Lao, Khmer, Burmese) use the same
  algorithm with other constants; a bit-stream dictionary if compile times allow.
- **Pipeline size:** a single-kernel sort network, or normalizations shared
  between steps (the swap stages of the network move data backward, which Pablo
  allows only on a kernel's inputs).
- **Ill-formed input** (§9): the reports scan the input a second time (counts
  from the repair kernels as output scalars would avoid it); not measured: the
  repair's cost in Unicode mode (about 1% of Cyrillic-Latin's cycles on clean
  text) and the gain of `drop` without full Unicode indexing.  Hex-Any with
  `abort` stops at a bad escape (beyond 10FFFF, an isolated surrogate) silently,
  with exit status 0.
- **`xlit_coverage.py`:** record the exit status, carry warnings over to the
  invoking transforms, and report "implementable but failing its tests"
  separately.
- **Reports upstream:** the ka-ka_Latn/BGN test data and the other local CLDR
  fixes to CLDR, and ICU's backward step order to ICU
  ([ICU-uconv-CLDR-issues.md](ICU-uconv-CLDR-issues.md)).
- Known bugs: [known-bugs.md](known-bugs.md).
