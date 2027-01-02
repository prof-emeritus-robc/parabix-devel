# The regular expression engine: modes, goals and strategies

The regular expression engine (`RE_PipelineBuilder`, `include/kernel/re/regexp_engine.h`,
`lib/kernel/re/regexp_engine.cpp`) compiles an RE into a pipeline of bit-stream
kernels. Its clients are icgrep, grepcsv, xlit and the tools built on them. This
document describes the choices the engine makes for an RE: the **indexing mode**
(what a position is), the **goal** (what it computes), the **strategies** for
what forward matching does not give directly (starts of matches, lookaheads,
capture boundaries), **reversal**, **multiplexed alphabets**, and the gaps
between them. §1 gives the overall flow.

## 1. The pipeline of an RE

1. **Preparation** (`prepareRE`, `PreparedRE`): `resolveModesAndExternalSymbols`
   (escapes, grapheme mode, properties, including property values given by
   REs, case folding, `-U2` equivalences, atomic groups by lookaheads (§1.3),
   possessive quantifiers as `X*(?!X)`),
   then `regular_expression_passes` (`standardizeAssertions`, star normal form,
   `minimizeRE`/`simplifyRE`, `resolveDiffs`). The passes are a table of
   `{name, goals, pass}` (`lib/re/unicode/regex_passes.cpp`); each goal runs
   those that preserve what it computes, and `-ShowREs` names the ones skipped.
2. **Mode** (`determineREMode`): the length and index alphabets (§2).
3. **Source preparation** (`ensurePrepared`): the basis for the mode (bytes, the
   UTF-8 index, or a basis per character, 21 bits or multiplexed codes), and one
   match region for the whole text if the RE refers to its end. The text is then
   extended by one position, the region's follow. A client's regions whose last
   follow may be that position (`RE_context::followsPastText`, as xlit's
   `RegionEdges` for `--lines`, like `UnterminatedLineAtEOF::Add1`) extend the
   text the same way, so that the kernels made over it (the UTF-8 index, the
   runs of a repetition) reach the follow of an unterminated last region.
4. **Mode passes** (`applyModePasses`, one `ModeTransformation` shared with the
   precondition check): `expandPermutes` (with the pieces of a permutation,
   groups of terms of one length, as `PermD_` externals of fixed length, see
   `doc/pxre.md` §7.1), the RE passes again for the length
   alphabet, externals for properties (`PropertyExternalizer`) and mixed-length
   classes (`VariableLengthCCNamer`), `toUTF8` for UTF-8 code units (and for
   the definitions of the `PermD_` pieces), string
   classes (`StringClassRepNamer`), lookaheads (`LookAheadNamer`, and
   `ReversedLookaheadNamer` for those matched by reversal), references.
5. **Compilation**: `RE_Kernel` → `RE_Compiler`, forward marker propagation; a
   mark sits at the last code unit of a match (or one past it, `grepOffset`).
   The kernels that mark the ends of matches (`compileMatchEnds`, for every
   goal) first bound a large repetition of the main sequence in a space of its
   own (`EndsPlan`, §1.1).
6. **Goal-specific stages**: spans, starts, selection and replacement (§3).

The strategies of stages 5 and 6 are decided by a plan (§1.2) before any
kernel is built. Unsupported constructs are found by `checkPreconditions`, and
reported (`preconditionReport`); the pipeline methods treat a failure as fatal,
and clients such as xlit check first and choose another implementation.

### 1.1 Bounded repetitions

`RE_Compiler::compileRep` bounds `R{m,n}` in about log₂ n steps when R is a
single code unit (ordinary advances), a single character in an indexed mode
(advances indexed by the characters), or has a *characteristic subexpression*
C, R = E1 C E2 (`CharacteristicSubexpressionAnalysis`): C occurs once in every
iteration and twice in R R, so the matches of C E2 E1 C link consecutive
occurrences of C, one iteration each. C is a class, a sequence of classes
within R, or, for an alternation whose alternatives begin with classes found
nowhere else in them, the union of those classes (`(ab|c)`: `[ac]`, with
E2 = `(?<=a)b|(?<=c)`). Within one kernel, the steps are advances indexed by
the occurrences of C.

The marks of a single character R that ends with a zero-width item (`[ab](?!b)`,
`[ab]\b`, `a|b(?!b)`) are after it, at the next character; its iterations are
stepped there (`compileRepEndingAfter`). With UTF-8 indexing, a marker at the next
character is on its final code unit, from which a C that is only part of a
character (the first byte of `é` in `(?:a|éb)`) cannot be matched: the first
iteration is then compiled apart, and the form is not used if an iteration can
itself leave its marker at the next character (`a|é(?!b)`).

The classes compared to find C are those of properties (`\w+\s`), negated classes
(`[^,]*,`) and names too (`re::exactCharClass`). In the UTF-8 indexed mode, where they
are of characters and other classes are of code units, the latter are compared
as characters if they are ASCII (`\w+,`).

Failing those, an R of a fixed length of N code units, 2 ≤ N ≤
`--max-fixed-repetition-length` (default 8), is bounded by the positions
modulo N (`compileFixedLengthRep`, `(ab|ba){m,n}`). Consecutive matches of R
end N code units apart, so the iterations from a cursor stay in its residue
class. The lower bound is the first iteration advanced by N(m−1), ANDed with
the ends of m−1 consecutive matches (doubling, advances by N). For the upper
bound, the ends within n−m steps of N are masked, and each residue class r
gets its own MatchStar: it starts from the cursors of class r and runs through
the positions of the other classes, so it stops at the first position of
class r that is not a masked end. The N results are ORed. The classes are
repeating patterns for N a power of 2 (`0x55`/`0xAA` for N = 2), and otherwise
`EveryNth(Ones, N)` and its advances by 1 to N−1. Both are computed in the
entry scope, since an EveryNth counts across blocks. For a greater N, the upper
bound is by doubling the steps: the positions reached in at most 2i steps are
those reached in at most i, and those i steps after them at the ends of i
consecutive matches. An R of zero width is matched once.

Other repetitions are expanded, up to `--max-repetition-expansion` copies (default
10; 0 for no limit; `RepetitionExpansions`, a precondition). The bounds of nested
expansions multiply; those of repetitions counted in log₂ steps do not count, nor
do bounds of 1 or 2 on bodies that would be. A body that is counted with full
Unicode indexing only (`(?:éa|ab){20}`, of a fixed length in characters but not in
code units; `(?:é*\s){20}`) excludes the UTF-8 modes if it would exceed the limit
there (`expandsTooFar`). An unbounded repetition of more than a class is a loop with
one copy of its body, for X+ as for X* (`expandUnboundedRep`: X{m,} is m−1 copies
and X+), so nested ones (`((a+b)+c)+`) grow linearly. The exception is a body with a
difference or intersection that has an unbounded repetition as an operand: its first
iteration is compiled apart from the loop, where the operand would be incomplete in
any one iteration. The limit does not count the log₂ forms. These compile their
bodies from the marker once, and once from every position; the latter matches do not
depend on the marker, so they are kept and shared (`compileEverywhere`), and nested
forms grow as the square of the depth, not by a factor at each level. For this, an
unbounded one goes on by a `MatchStar` through the steps rather than by a loop, and
bounds of 2 use these forms too where their copies would multiply to 8 or more
(`SmallExpansionCopies`; fewer copies are faster to match).

Two more limits hold in every mode (`repetitionLimitFailures`, of the RE as prepared,
before the mode is determined, since that runs the passes again for each mode tried):
`--max-star-height` (default 5), the nesting depth of repetitions other than X?; and
`--max-log2-repetition-steps` (default 20), the steps ⌈log₂ n⌉ of the repetitions not
expanded, added up over nested ones. The latter bounds the distances of the advances,
for which the kernels hold that length of the stream: bounds somewhere above 16
million crashed. The definition of a name (a property, not a rule of a grammar,
which is inlined) is counted apart from its uses.

Where the ends of the matches of an RE are marked (`compileMatchEnds`: for
MatchEnds, the RE; for MatchSpans and MatchStarts, the RE and the parts that
their strategies match to their ends, length classes or a unique prefix with
its suffix; for SearchReplace, the ends selected), the plan of the ends
(`planEnds`) takes the last repetition of the main sequence `P R{m,n} S` with such a C (m ≥ 1, not a
single code unit) whose bound (n, or m if unbounded) is at least
`--filtered-rep-threshold` (default 64; 0 turns it off, as does
`-DisableLog2BoundedRepetition`), and bounds it in the positions of the
occurrences of C:

- three `RE_Kernel`s mark the ends of C, of P E1 C (the start, with P
  transformed in turn) and of C E2 E1 C (the steps), at the last code units of
  C (C is made of classes only, so no mark is at a next character). In the
  UTF-8 indexed mode, C has to be of whole characters (`splitsCharacter`):
  matching begins there at the final code units of characters, so the steps
  from a C that is the first code unit of a character (`[\xD0\xD1]` for
  `.[а-я]{2,90}`) are never found, and the repetition keeps the indexed
  advances of `compileRep`;
- `FilterByMask` by the occurrences of C leaves one position per occurrence, and
  one per region follow (below), where `FilteredRepetitionKernel` counts with
  ordinary advances: the starts advanced m−1 and ANDed with the runs of m−1
  steps (by doubling), then a `MatchStar` through the steps within n−m of them;
- `SpreadByMask` returns the result to the text as the `FilteredRep_` external
  X of P R{m−1,n−1} E1 C, a variable-length first element, and the RE becomes
  X E2 S.

The steps join occurrences only within a region, so the counts in the filtered
space do not cross region boundaries. The follows of the regions (the line ends
of icgrep) are kept in the filtered space too: they have no start, step or last,
and are never between two occurrences joined by a step. They bound the lag: the
filtered kernels run when a block of positions is complete, so without them the
pipeline holds the text until a block of occurrences has come (the whole of a
text with few or none). A text with no regions, or a very long region, is still
held.

The starts and spans are then found from these ends by the strategies of §4, which analyze the RE as it was (the
external stands only in the kernel of the ends); for `P R{n} S`, the spans
and `P R{m,n} S` with n bounded, the spans are found in the filtered positions
themselves (§4, filtered repetitions), and for `P R{m,} S`
with the lookahead of a star. Repetitions within other
constructs, and in the kernels of externals, lookahead chains and string
classes, keep the indexed advances of `compileRep`.

### 1.2 The plan

After the mode passes, the strategies are decided from the RE as compiled,
without building kernels, and the pipeline methods carry out the decisions as
made (`regexp_engine.cpp`):

- `planEnds` (`EndsPlan`): the ends of an RE, with a filtered repetition
  (§1.1) or as one `RE_Kernel`, and the large repetitions not filtered, with
  why;
- `planMatchStarts` (`MatchStartsAlternative`): for each alternative, the
  starts strategy (§4), with the ends plans it needs, and the strategies
  rejected before it; the alternatives with none (`UnsupportedStarts`);
- `planMatchSpans` and `planSpan` (`SpanPlan`): the span algorithm of each
  alternative of the RE as factored for spans, whether its spans are exact
  (else partial, and why), and the ends plans it needs; where the factored
  spans would be partial, the filtered repetition of the whole RE (§4);
- `re::repetitionForm`: the form in which `compileRep` compiles each
  repetition (expansion for small bounds, log₂ over code units, characters
  or a characteristic subexpression, or expansion in groups), with why the
  log₂ forms do not apply; `compileRep` itself follows it.

The same planning functions give the precondition failures
(`ModeTransformation::failures`: a starts alternative with no strategy, a
partial span, each with the reasons its strategies were rejected) and the
decisions of `planRE` (`RE_Plan::decisions`, `RE_Decision`: subject,
strategy, construct, the strategies rejected and why, and the decisions within
it). `-ShowPlan` prints the decisions of each pipeline as it is built: its
mode and goal, then its ends, starts or spans, with the repetitions of each
RE kernel, the captures and references of a search and replace, and the
externals.

- `planLookahead` (`LookaheadPlan`): for each lookahead of more than zero
  length named by `LookAheadNamer` or `ReversedLookaheadNamer`, the strategy
  for the starts of the matches of its asserted RE (fixed length, a unique
  prefix, a lookahead chain, a filtered repetition in place of reversal, or
  reversal), carried out by `compileExternal`
  and `lookaheadStarts`;
- `planExternal` (`ExternalPlan`): for each name read by the RE compiler as a
  stream of its own, how it is computed: given by the client, a class of
  characters of several UTF-8 lengths or a string class (named by the mode
  passes and computed in `applyModePasses`), a filtered repetition (§1.1), a
  back reference at a fixed distance (`compileReference`), a codepoint or
  boundary property (`compileProperty`), a lookahead (`LookaheadPlan`), or
  else the ends of one RE kernel (zero width, of fixed length, or
  end-indexed); `compileExternal` follows it, and `externalDecisions` reports
  the externals, nested ones included, after the decisions of the goal;
- `SearchReplacePlan` (§6): the replacement as literal pieces around
  references, the capture walk for the captures referred to
  (`re::planCaptureWalk`) and the captures moved back (`planReferences`),
  each with why it does not apply; the preconditions of a search and replace,
  its `-ShowPlan` decisions (the steps of the walk, the boundaries of each
  capture, the rotations) and `replaceMatches` and `captureSpansPipeline`
  all use it.

### 1.3 Atomic groups

`resolveAtomicGroups` (`lib/re/transforms/resolve_atomic.cpp`) rewrites each
`(?>…)` into an RE without order, so nothing after it knows of atomic groups. It
runs after classes and case are final, and before possessive quantifiers are
resolved. With K for the rest of the group (never what follows the group):

- `(A|B)K` → `(A|(?!AK)B)K`;
- greedy `R*K` → `R*(?!R+K)K`, lazy `R*?K` → `((?!K)R)*K`;
- the choices within R are rewritten in the same way, with `R*K` as their rest.

A choice so depends only on the position where it is made, not on how the position
was reached: markers that meet can be merged, and matching stays linear.

**Order.** The parser marks the alternations and repetitions of an atomic group
(`Alt::isOrdered`, `Rep::Kind::Greedy` and `Lazy`), and the transformers keep the
marks: `makeAlt` otherwise moves classes and the empty alternative last, and
`makeRep` merges nested repetitions. A pass that builds an `Alt` or `Rep` anew
before `resolveAtomicGroups` must keep them, or matches are wrong with no error.

**Alternatives never taken.** B of `A|B` is first dropped if every match of `BK` begins
with a match of `AK`: A is then taken wherever B could be (`reachable`). So `a|ab`
at the end of a group is `a`, and `(?>(?:a|ab)*)` is `a*+`, but `(?>(?:a|ab)c)` keeps both.
The test (`beginsWithMatch`) compares the two from the front, a class with a class
that contains it, and gives up after 500 steps; an alternative that it misses
gets its lookahead. In a repetition, K holds the later iterations, so alternatives
are dropped only if it is unbounded with a lower bound of 0 or 1, optional, or
followed by what may be empty.

**Fewer lookaheads.** None is made where what is excluded and what has to match begin
with different characters; an excluded class is subtracted from the class it precedes;
and an expression with a single end needs no choice. This decides which REs
have exact spans: `(?>[ab]*?b)c` becomes `a*bc`, which has them, and
`(?>(?:a|ab)*c)d` has none, so `-o` is an error, and `--replace` often refuses.

**Limits.** An unbounded repetition of a nullable RE, a back-reference copied into a
lookahead and a permutation of terms of variable length are errors, as is a total
size of the lookaheads and copies over `--max-atomic-group-size` (60).

**Copies** are made only where each repetition has to choose by the number left: in a bounded
repetition of what may end at several positions. There are at most `--max-atomic-group-copies`
(2) in all, and never copies within copies: it is an error if an expansion, or a lookahead, would
copy a part that has an expansion or a lookahead made here (`checkNotNested`), as is an expansion within
a further bounded repetition of variable length, which the engine might copy (`checkRepeated`).
`R*` and `R+` are loops. The greedy `R{0,m}K`, where R has a single end, takes about log₂ m
steps (`mostOf`): with h = ⌈m/2⌉ it is `(R{h} | (?!R{h,m}K))`, followed by the same for `R{0,m-h}K`, as
either h repetitions can be taken, or fewer than h are. The repetitions in it are left to the forms of §1.1 (log₂
or `MatchStar`). With atomic groups, full Unicode indexing is used where a repetition would be expanded to more
than 2 copies on UTF-8 code units but not on characters (`expandsTooFar`, `RE_ModeOptions::atomicGroups`).

The limits are from the time to compile random patterns, three at once: those within them took mostly under 1 s,
with one of 6 s; beyond them there were time-outs of 12 s. A lookahead made here can also
fail the general preconditions of lookaheads (§4), whose error does not name the
atomic group.

## 2. Indexing modes

The modes that can match an RE correctly are found in this order, and the first is
used, other than for icgrep's choice of lines, where the cheapest is (§2.1):

| mode | length alphabet / index alphabet | positions | when |
|---|---|---|---|
| **Byte mode** (fixed UTF-8) | UTF-8 / UTF-8 | code units | every CC has one UTF-8 length (`validateFixedUTF8`), references only as below, and none of the exclusions below; with few CCs the CCs are compiled on the bytes, without S2P (`byteCClimit`) |
| **UTF-8 indexed** | Unicode / UTF-8 | code units, characters stepped by `UTF8_index` (`IndexedAdvance`) | not byte mode, no references, for MatchStarts and SearchReplace a forward strategy for the starts of every alternative there (`utf8IndexedStartsFailures`, below), each lookahead of more than one character whose body has several UTF-8 lengths, or with a boundary, matched by a Unicode-indexed pipeline of its own (`LAuni_`, below), exact spans where spans are computed, no `unicodeBasisOverride` (`-UnicodeBasisMode`), no `-Unicode-lines` (`forceUnicodeIndexing`) |
| **Unicode indexed** | Unicode / Unicode | characters (a basis per character, compressed by `FilterByMask`; results spread back to the bytes) | otherwise: the fallback |
| **Grapheme cluster indexed** | Unicode / Unicode, over a cluster alphabet | grapheme clusters | `--grapheme-indexing=cluster`, for an RE in grapheme mode throughout, where the client takes it (below) |
| **Unicode, with an index of the grapheme clusters** | Unicode / `cc::ClusterUnits`, over a cluster alphabet | characters, clusters stepped by `GraphemeClusterIndex` (`IndexedAdvance`) | `--grapheme-indexing=index`, for the same REs, where the RE has forward strategies there (below) |

A mode is *indexed*, with an index stream that marks the ends of characters, where the two alphabets
differ (`cc::isIndexed`). What depends on the encoding itself, such as the number of code units in a
character, tests for `cc::UTF8`. `cc::ClusterUnits` is the alphabet of code points as the
units of grapheme clusters, of any number in each.

**Grapheme cluster indexing** (`RE_PipelineBuilder::prepareClusters`) matches the form of an RE
over a cluster alphabet (§9) as if each cluster were a character: lengths, repetitions and lookaheads
count clusters, and no `\b{g}` is left. Hence `(?g).{12}x` and `(?g)^.{1,20}$` are matched, which the RE
rewritten with boundaries exceeds the limits for. The text is filtered twice:

1. to characters, by `UTF8_index`, as the codes of one partition for the rule of
   `\b{g}`, the classes of the RE and the characters of its strings;
2. to clusters, by `GraphemeClusterIndex`, as the codes of the RE's classes
   (`ClusterCodesKernel`): the code of the character for a cluster of one, else that of the surrogate
   of its set of strings. These are always multiplexed (§7), whatever `--re-multiplex` and
   `--multiplexed-stream-limit` say.

Other boundaries (`\b`, `\b{w}`, `\b{script}`) are those of the characters, from the 21-bit basis,
filtered by the first characters of the clusters (`boundaryMarks`). `getU8Index` gives the last code
units of the clusters. A zero-width match can't lie within a cluster, as it can with the
rewritten RE: `(?g)\b` holds between U+002E and U+0301 only there.

The ends, starts and spans of matches are at clusters. `codeUnitSpans` maps spans to the bytes: they are
spread by the first bytes of the clusters and filled to the last ones with a `MatchStar`, as a cluster
has no limit of length. Text without match regions, and separate regions (`separateRegions`), are supported.
Text masks are not.

**With an index of the clusters over the characters** (`--grapheme-indexing=index`), the second filter is
left out: the codes stay at the last characters of the clusters, and the RE is matched there
as in the UTF-8 indexed mode, the characters in the place of the UTF-8 code units. Starts are at the first
characters of clusters, ends at the last, and spans are of whole clusters. The code 0, which
the other characters have, is in no class. What differs from the UTF-8 indexed mode, as a cluster has no
limit of length (`clusterUnits`):

- the first characters of the clusters marked at their last ones are found by a filter by the index and a
  spread by the first characters (`firstCodeUnits`), and spans are completed by a `MatchStar` (`characterSpans`);
- a class is filled over its clusters from their codes (`codeUnitClassFill`);
- every lookahead of more than one cluster is a chain on the characters, or has a pipeline of its own
  over the clusters (`LAuni_`, `textAtClusters`).

There is no reversal: an RE with a lookahead that needs it, without a forward strategy for its starts, or without
exact spans, is matched with grapheme cluster indexing. Results are at characters, so the source may be
of code points (`RE_ModeOptions::clusterUnitsOnly`, grepcsv `-u21`), and a search and replace is matched so: its
text is that of the characters, and the boundaries of its captures are found over the clusters. Captures
moved back are sorted or rearranged, and not rotated.

`QA/grapheme_perf.py` times both and the rewrite. Both are off by default. A client asks for them with `RE_ModeOptions::clusterIndexing`, as icgrep and
grepcsv do. With `=cluster`, a search and replace, and a source of code points, are over characters. Where the RE over clusters has no exact spans and that over
characters has them, the latter is used. `-ShowPlan` says why an RE is not matched so.

grepcsv doubles the quotes of an RE over characters (`DoubleQuoteEscape`). A quote can be in a cluster with
other characters, so over clusters the first quote of each pair is filtered out of the text instead
(`parseCSV`), and the records are mapped back by their separators. Then `(?g)^.{1,20}$` is not an
RE of several lengths. An RE over characters with boundary properties is matched in that text too: the
boundaries are those of the field without the doubling.

Byte mode is also ruled out:

- with `--input-errors=drop` (the characters around dropped input
  must be adjacent, which only character positions give), and where a CC of
  U+FFFD would match an ill-formed subpart of 1–3 code units; neither applies
  when the client has repaired its input (`RE_ModeOptions::wellFormedInput`,
  default `RE_WellFormedInputByDefault`, set by xlit);
- for a back reference that byte mode cannot compare (`byteReferenceFailure`). The
  code units of a capture are compared with those at a distance before them, so both
  have to be fixed in code units: `([a-z])\1`, `(é)[аб]\1`; not `([aé])\1`. Nor can a
  property of the characters be compared (`\p{scf=\1}`). For a search and replace,
  references keep full Unicode indexing, which also replaces ill-formed input in the
  result, where byte mode leaves it as it is;
- for an RE that can match the empty string and has assertions (byte mode tries
  every code unit, so a zero-width match conditioned by lookarounds could succeed
  inside a multibyte character);
- for lookahead chains (compiled one position per character) and lookaheads that
  `ByteModeLookaheads` rejects;
- where a bounded repetition would be expanded beyond `--max-repetition-expansion`
  there (`expandsTooFar`, §1.1), which also rules out the UTF-8 indexed mode;
- for the MatchStarts and SearchAndReplace goals, unless every alternative has a
  fixed UTF-8 length, length classes in code units, a filtered repetition
  (§4), or (for starts) a unique prefix of fixed length in code units, a
  prefix unique before a bounded suffix, or a leading star of a class of ASCII
  characters before a rest with one of these (§4, strategy 9), and matches at
  least one character;
- where partial spans are accepted (`RE_ModeOptions::partialSpans`, set for
  colouring) and the RE has a character beyond ASCII and some span of it would
  be partial in byte mode (`byteModePartialSpans`): partial spans are counted
  in code units there, and the shortest match before an end may begin within a
  character (`é(éa|b){3,17}` on `xébéaéay`). In the other modes they are counted
  in characters and extended to whole characters (`CharacterSpans`);
- by `-UnicodeIndexing` (`unicodeIndexingOverride`).

The UTF-8 indexed mode, where byte mode does not apply:

- **Lookaheads** (`UTF8IndexedLookaheads`): a lookahead of at most one
  character is compiled inline, stepping along `UTF8_index`; a longer one whose
  body has one UTF-8 length (`\w(?=ab)`, `.(?=é😀)`) is an external read with
  Pablo `Lookahead` over code units (the offset counts code units, see
  `compileExternal`). A longer one of several UTF-8 lengths (`.(?=.b)`,
  `x(?=.*1)`), or one with a boundary, needs one position per character. If
  its body is a lookahead chain of classes (`parseCodeUnitChain`: stars of
  classes, `[\x{300}-\x{36f}]* a`, `.*1`, lower bounds up to 4, sequences of
  classes (`.{2}の`), one-character lookaheads (`[a-z]*(?![a-z])`) and the end
  of the text; no strings of several characters), it is matched on the code
  units instead: named
  `LAcu_` + a hash before the passes, and computed by `codeUnitChainStarts`.
  A run of characters of a class is the run of their code units
  (`UTF8ClassFill`, from the class at the first code units, by
  `CharClassesKernel`'s LookAhead mode, through the next index position; a
  class with U+FFFD is the complement of the fill of its complement, so that
  ill-formed subparts are in it), so the kernels of the chains with one
  position per character (`StarLookaheadIndex`, `StarLookaheadSpans`,
  `StringClassStarIndex`, `StringClassStarSpans`) apply to the code units; a
  character step marks the last code units of its class followed by the rest,
  moved to their first (not at a region follow), one-character lookaheads hold
  where their classes' fills do (`ChainAssertionEnd`), and the rest after each
  step is kept at first code units. Otherwise it is
  named `LAuni_` + a hash before the passes (`UnicodeLookaheadNamer`) and its
  starts are found by a pipeline of its own with full Unicode indexing
  (`unicodeIndexedStarts`: the MatchStarts goal of the asserted RE, over the
  same basis, index and regions, with the lookaheads within it), spread back
  by the index and moved to the first code units of the characters
  (`FirstCodeUnits`), and read as a StartIndexed external of offset 1. The rest
  of the RE stays UTF-8 indexed, so a property or class outside the lookahead
  is computed on the UTF-8 basis, and only the lookahead's body is decoded (or
  multiplexed). It applies only where a forward strategy finds the starts with
  Unicode indexing (`unicodeIndexedLookahead`): a lookahead matched by
  reversal (`中(?=.{0,3}x)`, whose pipeline may extend the text), a body with
  a reference, or a lookahead of at most one character with a boundary
  (`.(?=.\b{g})`) still needs full Unicode indexing for the whole RE.
- **Boundaries** (`\b{g}`, `\b{w}`) are computed by a pipeline of their own,
  over the match regions (§8), for the UTF-8 index (`UnicodePropertyLogic`; `\b{w}`, whose rules look two
  characters ahead, filters to one position per character there and spreads
  its result back), so they do not rule the mode out; the lookaheads of their
  definitions are not those of the RE.
- **Spans** (the MatchSpans goal, and where a client computes spans of an RE
  prepared for another goal, `RE_ModeOptions::spansComputed` or
  `partialSpans`: icgrep's `-o` and colouring): only if every span is exact in
  the UTF-8 indexed mode (`utf8IndexedSpanFailures`); some span algorithms
  count one position per code unit. A span there is of whole characters: the
  code units of each character whose last code unit is in it
  (`CharacterSpans`), and the ends of a match marked at the next character
  (after a final boundary or one-character lookahead, `a\b`, `\w(?!x)`) are
  moved to the first code unit of that character before the fixed-length span
  kernels count back from them, or the unique prefix strategy shifts them back
  (`nextCodeUnitEnds`). The span of an external of one character is exact,
  whatever its UTF-8 length (`\w+`). The unique prefix strategy keeps in place
  an end at its own prefix (a match ending at the last code unit of a
  zero-width suffix, `\p{L}$`), which the shift back would pass. A span
  pipeline extends the text by the position after it where the client's
  regions are followed by it (`followsPastText`, icgrep's lines), so that an
  end after the last character of an unterminated line has a position. The
  RE kernel marks a match ending at the next character at that character's
  last code unit (`RE_Compiler::compileRE`), as its consumers read it, also
  where the compiler leaves the marker at the first code unit (the `Start` of
  `^\p{L}`).

- **Starts** (the MatchStarts and SearchReplace goals): marked at the first
  code units of the matches, as in byte mode, so that a client reads them as
  it reads those of byte mode (`usesUnicodeIndexing()` is false). The mode is
  used where every alternative has a forward strategy for its starts there
  (`utf8IndexedStartsFailures`: no starts by reversal, which would reverse the
  code units of characters): fixed length and length classes in characters
  (`getCharacterLengthRange`, `characterLengthClasses`: a class of
  continuation bytes is part of the character before it, a named class of
  several UTF-8 lengths is one character), their ends moved back along the
  index and then to the first code units of the characters reached
  (`characterStarts`: `IndexedShiftBack` from the furthest, the ends of each
  length joined as they are reached, then `FirstCodeUnits`); a unique prefix,
  shifted back in code units where it has a fixed length in them, otherwise
  in characters, not after lookbehinds; a prefix unique before a bounded
  suffix; a leading star of any class (its fill over the code units of its
  characters, `codeUnitClassFill`), not after lookbehinds, before a rest with
  one of these. Filtered repetitions (one position per code unit) and lookahead
  chains (one position per character) are not used there. The ends of a
  search and replace marked at the next character are moved back a character
  (`IndexedShiftBack`). The selection, the deletion of the matches and the
  insertion of the replacement are by position, as in byte mode. References
  to captures found by a capture walk are made on the code units too, in byte
  mode as well (§6).
- **Unique prefixes** end where a character does (`prefixToCharacter`): an
  external at the start of an RE is matched at the last code units of
  characters (`mMatchable`), so a prefix ending within a character (the
  first code unit of `é`, as `ParseUniquePrefix` may give on the code units)
  matched nowhere (`-UnicodeIndexing -o 'éx[ab]*y'` found no spans). It is
  extended over the continuation bytes that begin the suffix.

So `-UnicodeIndexing` alone usually gives the UTF-8 indexed mode, and
`-UnicodeBasisMode` rules out the UTF-8 indexed mode, so the two together force
Unicode indexing.

**Giving a mode.** icgrep's `--re-mode=byte|utf8|unicode` (`RE_ModeOptions::forcedMode`)
gives the mode of the RE, for tests and measurements, in place of the choice above
(`auto`). It is not for the pipelines that the engine makes for a part of the RE
(`LAuni_`), which keep the mode they need, and unlike `-UnicodeBasisMode` it leaves the
choice of multiplexed codes. A mode that cannot match the RE is an error, by its
preconditions. So is one that would match it wrongly with none to fail
(`wrongInForcedMode`):

- where full Unicode indexing is required (`forceUnicodeIndexing`), or dropped input;
- UTF-8 indexed: a back reference, which is at a distance in characters;
- byte mode: a back reference that compares a property of characters; a class of
  characters of several UTF-8 lengths, a property or `.`, as the
  item after it is taken to be one code unit on (`,,[é中]`); an empty match that may
  be found within a character; partial spans that may split one.

`-ShowPlan` prints, after the mode of an
RE, the other two: why each was not chosen, and whether it can be given (`otherModes`).
`QA/mode_perf.py` times the three, and works out the cost of an indexed advance and of
full Unicode indexing on a machine.

### 2.1 The choice of a mode by its cost

A client that sets `RE_ModeOptions::modeByCost` (icgrep) has the mode of the least
estimated cost of those that can match the RE, for the MatchEnds goal and for spans
(`-o`, `--colors`). On equal costs it is the first of them in the table above. `-UnicodeIndexing`,
`-UnicodeBasisMode` and `--re-mode` turn the choice off. (`estimateModes`,
`determineREMode`.)

An estimate is of the parts that the modes do not have in common, in ms of CPU for 1 GB
of text, as a mean over texts of ASCII, of 2-byte and of 3-byte characters:

- the **indexed advances**, short or long (64 positions or more), of the bounded
  repetitions. They are counted by the rules of `compileRep`, on the RE as transformed
  for the mode, by `re::indexedAdvances`; the distances are those of the functions that
  the compiler itself uses (`consecutiveDistance`, `withinDistances`). An advance by 1
  is a scan, and is not counted; for a repetition nested in another, a part that is made
  twice may be counted once;
- **Unicode indexing**: filtering the codes, and a cost for each stream of them above 2.
  It is a candidate only with multiplexed codes (§7), as the 21-bit basis costs more;
- the **index of the characters**, in the other modes where byte mode can match the RE;
- **filtered repetitions** (§1.1), in any mode, and the **lookaheads** that have a
  pipeline of their own in the UTF-8 indexed mode (`LAuni_`, or a chain on the code
  units);
- for spans, the **character shifts** of the UTF-8 indexed mode: the starts of matches
  of a fixed length are found from their ends one character at a time, each by an
  `IndexedShiftBack` kernel, so that a match of n characters takes n − 1 (of the longest
  length class). With Unicode indexing they are one plain shift. The indexed advances
  are those of the parts that the spans are found from (the fixed length of a factored
  repetition, say); those of the ends of the whole RE count for `--colors`, which writes
  the lines too, and not for `-o`, where the pipeline leaves that kernel out.

For spans, every candidate has to have exact ones. Where the first mode has only partial
spans, which `--colors` accepts, it is kept: what is shown does not depend on the
machine. `--replace` is not chosen by cost for that reason: on ill-formed text, its output
with Unicode indexing (U+FFFD) is not that of the other modes (the bytes as they are).
Nor would it gain: the results are transposed back from 21 bits, which costs more than
the indexed advances of most REs that can be replaced.

If the first mode has none of these, no other is tried: most REs are not
transformed more than once.

The costs (`ModeCostTable`) are fits to `QA/mode_perf.py` on three machines: the Xeon
W-2102 for AVX-512; the i7-7700 for AVX2; both for x86 without PEXT and PDEP; and the
M3 for ARM. `--re-mode-costs` takes those of another machine than the host, for
tests, or `none`, the first mode that can match the RE. With them, Unicode indexing
replaces the UTF-8 indexed mode from 3 short indexed advances with AVX-512 and from 5 with
AVX2, and from 1 without PEXT and PDEP or on ARM, if its codes are of 1 or 2 streams. By
those measurements, the mode chosen for each pattern of the script is the best for it, as a
sum over the three texts, or within 2% of it. All of them take 52% of the time
of the modes that were used before costs, and before references in byte mode, on the M3, 83%
on the i7-7700 and 72% on the W-2102.

The cost of a character shift was measured with AVX-512 and on the M3; with AVX2, and
without PEXT and PDEP, it is taken to be that of a short indexed advance
(`QA/mode_perf.py --output=matches` measures it). On the M3, the modes chosen for spans
take 0.6% longer in sum than the best ones.

Byte mode tests the bytes themselves if the RE has few tests (`--byte-CC-limit`), counted
on its UTF-8 code units, and repeats no item of several code units, which would have
kernels of its own that each test the bytes. Else it transposes them first.

What the estimates leave out: the starts and replacements of the other goals; the text, which is not known (Unicode indexing costs more on texts of 3-byte characters); and
the time to compile.

Mode passes can still break a mode's precondition after the mode is chosen (a
simplification merging `(?:é|b)` into a mixed-length class after byte mode was
picked was such a bug). Check any new pass against all three modes.

## 3. Goals

`re::RE_Goal`, carried by `RE_ModeOptions::goal`:

| goal | output | pipeline |
|---|---|---|
| **MatchEnds** | a mark at (or `grepOffset` after) the last code unit of every match | `matchSearchPipeline` |
| **MatchSpans** | the union of the positions of all nonempty matches | `matchSpanPipeline` (icgrep `--colors`, `-o`) |
| **MatchStarts** | a mark at the first code unit of every match (offset 0; the first character with Unicode indexing) | `matchStartsPipeline` |
| **SearchReplace** | the text with the matches of a search pattern replaced | `prepareSearchReplace`, `searchReplacePipeline` (UTF-8 bytes), `searchReplaceCodeUnitsPipeline` (the result in the shape the client creates: UTF-8 bytes, or the basis bits of UTF-8 or of code points), `captureSpansPipeline` (start, coverage and follow of named captures) |

The internal `StartIndexed` convention (start plus an offset along the index
stream) stays for externals.

### Passes by goal

Most passes are valid for every goal. The exceptions:

- `removeUnneededCaptures`: for SearchReplace, the captures referenced by
  back-references *or* the replacement are kept
  (`removeUnneededCaptures(r, {r, replacement})`).
- Star normal form and minimization: in SearchReplace only on capture-free
  subtrees (they move capture boundaries).
- `resolveCaseInsensitiveMode` never folds the replacement.
- `removeNullableSuffix` (`ab*` → `a`) and `foldTrailingLookaheads` (a trailing
  positive lookahead folded into the body) are passes of MatchStarts only: the
  set of match starts is unchanged. (Their duals, `removeNullablePrefix` for
  MatchEnds, are not implemented.)
- `emptyMatchElimination` is for spans only.
- Preconditions: MatchSpans needs an exact span algorithm for each alternative,
  unless the client accepts partial spans (`RE_ModeOptions::partialSpans`, as
  icgrep's coloring does: the spans of the shortest matches ending at each end).

## 4. Starts, spans and lookaheads

The compiler propagates forward, so **match ends are native and match starts
are not**. The starts of the matches of R are the positions where `(?=R)` holds,
as the ends are where `(?<=R)` holds: lookbehinds are cheap (the body is compiled
everywhere and ANDed in), and lookaheads of more than one character need the
starts of their body. The same strategies serve MatchStarts, lookaheads,
spans and capture boundaries.

**Starts strategies** (`planMatchStarts`, per alternative of the factored RE;
an alternative with none may be split by `variableAltPromotion`):

1. strip a leading lookbehind (it filters the starts) and fold a trailing
   lookahead into the body;
2. `removeNullableSuffix`;
3. **fixed length**: the ends shifted back (in the UTF-8 indexed mode, by
   characters, §2);
4. **unique prefix** (`ParseUniquePrefix`): a prefix of fixed length and a suffix
   that is not nullable; the ends shifted back along the prefix
   (`uniquePrefixEndsBack`); in byte mode too. `^` (Start) is a unique prefix
   of length 0, marked at the first code unit of the line (external offset 1,
   so a lookahead's starts are offset by the prefix length plus 1). The end
   of a match of one code unit there (`c` for `^[ab]{0,70}c`) is at its own
   prefix, which the shift back would pass, so such ends are kept as starts
   and only the others are shifted, as for the spans of a unique prefix with
   an index;
5. **length classes** (`lengthClasses`, at most 16 lengths): each class's ends
   shifted back by its length (in the UTF-8 indexed mode, lengths in
   characters, `characterLengthClasses`, §2);
6. **filtered repetition** (`planFilteredRepetitionSpans`,
   `filteredRepetitionStarts`): `P R{m,n} S` and `P R{m,} S` as for their
   spans (below): the classes of `P E1 C` ending at the first occurrences of C
   in the matches, each shifted back by its length; in code units, so in byte
   mode too; for an unbounded `R{m,}`, only after a lookahead
   chain (8) fails;
7. **prefix unique before a bounded suffix** (`parsePrefixBeforeSuffix`,
   `prefixBeforeSuffixStarts`): `P Y S` as for its spans (below), with P of a
   fixed length in code units: the matches of P reached from the ends of `P Y`,
   shifted back by the length of P; in code units, so in byte mode too (for
   MatchStarts, as for a unique prefix); before an unbounded filtered
   repetition;
8. **lookahead chain** (`parseLookaheadChain`, `chainFormStarts`): `B* C D* E …`
   with each star run maximal, right to left; full Unicode indexing; a fixed
   segment may contain lookbehinds of any length, since its ends are compiled
   over the whole text (`x+\A{a|bc}q`, whose permutation expands with
   lookbehinds; `x+a(?<=xa)bcq`); as parsed by `parseChainForm` (starts
   and spans), a fixed segment may also have up to 16 lengths, matched as its
   length classes (`x+(a|bcd)q`);
9. **leading star** (`leadingStarStrategy`, `leadingStarStarts`): after any
   lookbehinds (not in the UTF-8 indexed mode), `C{lb,} E` with C a class
   (of ASCII characters in byte mode; filled over the code units of its
   characters in the UTF-8 indexed mode), lb at most 4 and E not nullable,
   with a forward strategy of its own (any of these, so `C* D* E` too). A
   position p starts a match of `C* E` if and only if some start s ≥ p of E
   has the positions from p to s in C, so no start is paired with an end. With
   B′ the positions of C other than region follows and H the starts of E,
   the starts of E preceded by B′ (Hp) are shifted back (`IndexedShiftBack`)
   along the run starts of B′ together with Hp (`LeadingStarIndex`), each to
   the start of its run or to the start of E before it in that run; a
   MatchStar from there through B′, stopping at a position of Hp that is not
   itself a shifted position, marks the starts between (`LeadingStarStarts`).
   The starts of E can lie within the runs of C (C and the first characters
   of E need not be disjoint, unlike the stars of a chain). The lower bound
   is lb positions of B′ before the start, shifted back by lb (in the UTF-8
   indexed mode, lb character steps, as in `codeUnitChainStarts`). Tried after
   a lookahead chain, which it extends to any rest with a strategy, in byte
   mode and the UTF-8 indexed mode too: `x*k(a?bc?){4}z` (a unique prefix
   after the star), `[xy]*(ab|cde)[0-9]{5}z` (length classes), `\w*ing`.
   Not covered: a class of several code units in byte mode, or of one UTF-8
   length beyond ASCII in the UTF-8 indexed mode (`é+…`, compiled as a
   sequence of code units, not a class), which use Unicode indexing;
10. **reversal** (`reversedStarts`): the ends of the matches of `reverse(R)` in the
   reversed regions, reversed back (§5).

**Lookaheads.** A lookahead of zero width or one character is compiled inline. A
longer body is an external, by the first of these that applies (`LookAheadNamer`,
`ReversedLookaheadNamer`, `planLookahead`):

1. a fixed length;
2. a unique prefix of fixed length;
3. a chain of maximal runs (`B* C D* E …`);
4. a repetition of a class of strings;
5. a unique prefix before a suffix of bounded length (`"\w{3,20}"`), or a
   repetition counted by a characteristic subexpression (§1.1);
6. matching backward over the reversed text (§5), for any other body, such as
   `(?:[^"]*"[^"]*")*[^"]*$`, in which unbounded repetitions are nested or overlap.

Strategies 1 to 5 read the text forward, as it streams, with no limit of length.
Some need one position per character (full Unicode indexing), which costs more
than UTF-8 indexing; the last always does. It reverses only the parts of the text in
which the lookahead is tested, from each such position to the next character that
the body cannot match, or the end of the region: by region, for parts up to
`--reverse-region-limit`, or in passes over the whole text in memory. Lookbehinds
of any length are compiled forward, in the same pass as the rest.

**References.** A back-reference to a capture of length n at a fixed distance d is
the external `<property>_dist_<d>_<n>` (`FixedReferenceTransformer`): the n characters
that end at a position compared with those that end d before. They are named before
the mode passes, and the captures then removed, so that the strategies above take
a reference as they take any external, and prefixes and chains do not pass
over one (`resolveCharClass`). The distance is that of `buildReferenceInfo`:

- the capture is matched by every match that reaches the reference (not in an
  alternative only, `(?:(a)|b)\1`);
- a reference repeated after its capture is at the distance of the first
  repetition. That serves for the others if the text there is matched by another
  reference to the same capture, as in `(\w)(?:x\1)+` (`checkRepeatedReferences`).

Each lookaround body is a scope for captures: the parser refuses a reference to a
capture of another scope (`mLookaroundScopes`), and unreferenced captures become
groups (`removeUnneededCaptures`). For matching backward, `reverse` exchanges a
capture with its references, which is right only if every match of the scope has
both. Other references, and property references, are first restated by lookbehinds
(`restateReferencesForReversal`): `\1` as `.(?<=(.)\1)` for n = d = 1, which are
matched forward (`LBfwd_`, §5). A body with references is reversed without windows,
so its region limit applies to whole regions.

**Spans** (`planSpan`, `getSpan` per alternative): named fixed spans
(`FixedMatchSpansKernel`), chains (`chainSpans`, `ChainCoverage`), unique prefixes
(`LongestSpan`), length classes (in the UTF-8 indexed mode, in characters:
the last code units of the characters of each match, the ends moved back
along the index, `characterSpanMarks`, completed by `CharacterSpans`),
prefix-closed extensions, filtered
repetitions, prefixes unique before a bounded suffix, leading stars, else a
minimum-length approximation (partial spans). The spans of a repetition `X{m,n}` are those of
`X{m}` (for an alternative of the whole RE only: the argument, that windows of
`m` repetitions cover each match, fails within a sequence).
Alternatives that share their items up to and including their last star,
followed by items of bounded length, are merged into one chain where that
parses (`mergeSharedStarAlternatives`): `x+aq|x+bcdq` is spanned as
`x+(a|bcd)q`, and the alternatives of the permutation in `x+\A{a|bc}q` share
one pass over the runs of `x` (one index and one `IndexedShiftBack`).

A **prefix-closed extension** (`nullableExtensionSpans`, `prefixClosedExtension`)
is a sequence `B X` whose maximal nullable suffix `X` is prefix-closed: every
prefix of a match of `X` is a match. Such an `X` is built from repetitions with
a lower bound of 0 of items that each match one position (one code unit,
outside the UTF-8 indexed mode), under sequence and alternation:
`EnableCycleCounter[^"]{0,200}`, `\w+=[^;]{0,40}`. Every match of `B` is then a
match of `B X`, and the matches of `X` from a match end `e` of `B` end at each
position from `e` to the farthest one, so the spans are those of `B` together
with the ends of `B X`. No end is paired with a start, so a match of `B` within
another match's extension needs no special care (`B` need not be a unique
prefix). Not covered: an `X` with an assertion (a trailing lookahead, `\b`), a
repeated item of more than one position (`(ab){0,3}`, or `é` in byte mode), and
a suffix that is not nullable. A general `X` would need the farthest end of `X`
from each end of `B`, e.g. as the spans of `(?<=B)X′` with `X′` the nonempty
matches of `X`. A fill from each end of `B` to the next end of `B X` is wrong:
every end of `B` is itself an end of `B X`.

A **leading star** (`leadingStarSpans`, `SpanStrategy::LeadingStar`) spans
`C* E` where the starts have a leading star (strategy 9 above) and E has
exact spans of its own. Every position in the run of C of a match is itself a
start of `C* E` (the rest of the run, then the same E), and every match of E
is a match of `C* E`, so the spans are the spans of E together with the
starts of `C* E` (`leadingStarStarts` with its run coverage, on every code
unit of the characters of C in the UTF-8 indexed mode, completed by
`CharacterSpans`). `C{lb,} E` is spanned as `C* E′` with `E′ = C{lb} E` (lb
copies of C), whose starts and spans must then have strategies of their own
(`x{2,}k[a-c]{1,9}z`: the unique prefix `xxk`). It is tried after a prefix
unique before a bounded suffix, and before a filtered repetition by region
reversal: `x*k[a-c]{1,40}z`, `[a-zé]*k[a-c]{1,9}z`, and `\w*ing` in the UTF-8
indexed mode (a chain needs one position per code unit). Not covered: a
lookbehind before the star (E would need it too: not every match of E would
be a match), and `C{lb,} D* E` with lb > 0 (`C{lb} D* E` begins with no
star).

A **filtered repetition** (`planFilteredRepetitionSpans`,
`filteredRepetitionSpans`) spans `P R{m,n} S` (n bounded) where the ends
filter `R{m,n}` by the occurrences of C (§1.1), with `P E1 C` and `E2 S` each
bounded with at most 16 lengths in code units. A match of k iterations holds
k occurrences of C, one per iteration; its *last* is that of a match of X
`E2 S` (X the `FilteredRep_` external): the ends of X `S_k`, for each length
class `S_k` of `E2 S`, shifted back by k. In the filtered positions, the
counts split into sub-ranges [a,b] with b ≤ 2a−1 (`[m,2m−1]`, `[2m,4m−1]`, …,
about log₂(n/m)), and for each (`FilteredRangeKernel`):

- the lasts of the matches of a count in [a,b] are the lasts ANDed with a
  `FilteredRepetitionKernel` of bounds a,b over the same filtered starts and
  steps;
- the *firsts*: for a = b, those lasts shifted back by a−1; else the starts
  with a last from a−1 to b−1 after them, the steps between all present. This
  window looks ahead, and a reach computed forward and shifted back would lose
  the positions whose reach runs past the last occurrence of the input, so it
  is computed by doubling with lookaheads of real data: `FilteredBackReachStep`
  carries the lasts within 2^k after each position (the steps between
  continuous) and the runs of 2^k steps, about log₂ n kernels shared by the
  sub-ranges, and the window [a−1,b−1] combines two of each;
- the *joined* occurrences, those followed by another within a match: each
  occurrence of a match but the last lies within a−2 after its first, or
  within a−1 before its last (otherwise the match would have at least 2a > b
  occurrences). So the joined occurrences are the forward reaches of a−2 from
  the firsts and from the lasts shifted back by a−1, with no pairing of firsts
  and lasts. For a = b, the second is the first.

The text from each joined occurrence to the next is in a match
(`JoinedOccurrenceSpans`), and so are the classes of `P E1 C` ending at a
first occurrence and the classes `S_k` after a last one. The strategy is tried
within the factored form where a unique prefix has variable length or nothing
else applies, and on the whole RE where the factored spans are partial, since
factoring for spans can hide the characteristic subexpression (`(a?bc?){n}`
becomes a repetition of an alternation of strings). The same first
occurrences give the starts of the matches (strategy 6 above), for
MatchStarts, search and replace and lookaheads.

A **prefix unique before a bounded suffix** (`planPrefixBeforeSuffixSpans`,
`prefixBeforeSuffixSpans`) spans a sequence `P Y S` that has no other exact
strategy. It is tried last, before the minimum length. The conditions:

- P is a prefix of classes of a fixed length in code units (or, in the UTF-8
  indexed mode, one character);
- Y matches at least one code unit, and in the UTF-8 indexed mode it begins
  with a character, not a continuation byte;
- S is bounded with at most 16 lengths in code units, and the ends of each
  `P Y S_k` are marked at their last code units (no trailing lookahead);
- P is unique in `P Y`: `CC_Sequence_Search` finds P nowhere in the rest of
  P followed by Y.

For example, in `c[ab]{3,70}c` or `c(ab|ba){3,7}c`, P = `c` and S = `c`. The
`c` of S may occur again; it is excluded from Y. The split chosen, for each
prefix of classes, is the shortest Y with a bounded suffix.

Then no match of P ends inside a match after its own P, up to the end of Y,
and every end of Y lies after its P. So the ends of `P Y` in the matches (the
ends of `P Y S_k` shifted back by k) are spanned as for a unique prefix. An
`IndexedShiftBack` over the matches of P and those ends moves each end to the
previous end of the same P, or to that P, and `LongestSpan` spans from each
P reached to the longest end after it. The spans of the classes `S_k` are
added to these. Matches that overlap or touch (`cababcbabac` for
`c[ab]{3,9}c`, sharing the middle `c`) give one span, as the union of the
matches. Not covered:

- a repetition whose body holds the prefix (`c(abc|bca|cab){2,5}c`);
- an RE beginning with the repetition (`[ab]{3,70}c`), whose starts depend on
  the upper bound, not on a prefix;
- a prefix that is not made of classes, or that begins with an assertion.

The same split gives the starts (strategy 7 above) and the lookaheads. The
matches of P reached from the ends of `P Y` by the shift back are the P's that
begin matches; shifted back by the length of P (fixed in code units, also in
the UTF-8 indexed mode), they are the starts, with no `LongestSpan`. A
lookahead whose asserted RE has no unique prefix of fixed length but splits
so is named `LApys_` by `LookAheadNamer` (given the code unit alphabet), which
leaves it to no reversal: its starts are marked at their first code units
(offset 1). `ByteModeLookaheads` admits it, so `x(?=c[ab]{3,70}c)` stays in
byte mode, and there is no region limit (`x(?=c[ab]{3,7000}c)` over a run of
2400 code units, which reversal refused). In the UTF-8 indexed mode such a
lookahead of several code-unit lengths still needs one position per character
(`UnicodeLookaheadNamer`), and its own pipeline finds its starts by the
strategy above. Search and replace still requires that no match ends within
another (`c[ab]{3,70}c` is refused: two matches may share a `c`).

An **unbounded** `P R{m,} S` (as `StringClassRepNamer` leaves it, `R{m}`
followed by a star of the string class `R`, or `N{1,}` for the name `N` of the
class if m = 1, rejoined by `rejoinRepetitionStars`) has no bound to split into sub-ranges. A match
holds the occurrences from its first to its last, all linked by steps. Any
last of a run of linked occurrences is m−1 or more after the first start of
the run (the ends X say so), so an occurrence is in a match if it is reached
from a start through steps (forward, `MatchStar`) and reaches a last through
steps (backward). The reach back is unbounded; an occurrence that is not a
last reaches one through a run of linked occurrences that are not lasts, up to a
linked last: the lookahead of a star in the filtered positions
(`FilteredLastRuns`, `StarLookaheadIndex`, `IndexedShiftBack`,
`StarLookaheadSpans`), with no reversal and no limit. Then (`FilteredUnboundedKernel`):
the firsts are the starts with m−1 steps after them whose occurrence m−1
after reaches a last, and the joined occurrences those reached from a start
whose next occurrence is linked and reaches a last.

**Repetitions of strings.** `(s1|s2|…)*` and `(s1|s2|…)+`, for strings of
character classes, are matched with externals for the occurrences of the strings.
`StringClassEnds` marks their ends, matched forward with each class computed
once (and, after the first `IfInsertionGap` characters, only where a match is
pending). If occurrences cannot overlap (`isRepeatableStringClass`),
`StringClassSpans` has the starts, the ends of each length looked ahead, and the
fill, the `InclusiveSpan` from starts to ends; the repetition is a `MatchStar`
through the fill. If the occurrences of a single string may overlap, but `s s`
has no occurrence of `s` other than its halves (`isPrimitiveString`: `aba`), the
fill would join occurrences that are not consecutive (`ababa`), so only the ends
E are used: those one length after another, `E & Advance(E, L)`, continue a run,
and any other end stops it. Other bodies (`[ab]{2}`, `ab|ba`) are not named.

**Unbounded repetitions with no loop.** Other bodies R of `R*` and `R+` are
repeated by a form that `RE_Block_Compiler::starForm` chooses:
- *masked*, for R = `S|T1|T2|…` with S a class and the Ti fixed strings of classes
  whose first classes occur nowhere else in R (`[a-z]|%[0-9A-F]{2}`): a `MatchStar`
  through S, the first classes, and the matches of the prefixes of the Ti, whose
  ends are those not within a string;
- *characteristic*, for a body with a characteristic subexpression C: a `MatchStar`
  over the occurrences of C (`compileCharacteristicRep`);
- *factored*, for R = `S|T1|T2|…` as `S*(T S*)*`, if `T S*` has a characteristic
  subexpression (`[a-z]|&[a-z]+;`);
- a *factored loop*, for other R = `S|T1|T2|…` (`[^"\\]|\\.`): `S*(T S*)*` with a
  loop for the second repetition, which iterates over the Ti only, and not over
  each character of S (two of the Ti in each iteration, if they are short);
- otherwise (`ab|ba`) a *loop*.

A characteristic body is matched from every occurrence of C in the text, so a body
that has a repetition by a loop (`(?:(?:ab|ba)*c)*`) is itself repeated by a loop:
the inner loop then runs from the positions that a match reaches only.
`-DisableCharacteristicStar` keeps the loop for all three.

**Lookaheads.** Zero-width and one-character bodies are compiled inline.
Longer bodies become named externals: fixed length (read with Pablo
`Lookahead(k)`, which works in code units, so not in the UTF-8 indexed mode),
unique prefix (`IndexedShiftBack`), chains, string-class repetitions
(`(s1|s2|…){lb,}`, `StringClassRep`), and otherwise by reversal
(`LArev_…`), except that a lookahead named for reversal whose body is a
filtered repetition (`(?=(?:b|ac){64,200}x)`) is matched forward by its
first occurrences instead (`planLookahead`). Negative lookaheads store the positive stream and negate it where
it is read. Lookbehinds are compiled inline with no length limit.

## 5. Region reversal

`kernel::RegionReversal` (`include/kernel/streamutils/region_reversal.h`)
reverses each region of a stream set in place: for a region `[s, f)`,
`R(X)[i] = X[s + f − 1 − i]`. Matches never cross region boundaries, so
matching in the reversed streams matches every region backward; the regions keep
their places, and the reversal is its own inverse. Positions are characters (full
Unicode indexing): reversing code units would reverse the bytes of a character.

- **Region limit:** at most L positions (`--reverse-region-limit`, default 1000).
  The kernel has fixed rates, a lookahead of L positions, and the open part of a
  region in its state, so it streams with bounded buffers. A longer region is a
  run-time error naming the option, or (`RegionOverflow::Truncate`, for a client
  that can use the end of a region in place of the whole) has only its final L
  positions reversed, as a region of their own, and 0 before them.
- **By words:** the barriers are found by scanning words of their stream, and
  each word of the result is the bit reversal of 64 consecutive source bits.
  Short regions, of at most 12 positions, are reversed together, in a window of up
  to 64 positions (`ShortRegions`): the pairs of positions that mirror each other
  are exchanged, those at each distance in all of the regions at once. The masks
  for this are computed once for all of the streams.
- **Barriers:** the region follows (line breaks), and for reversal only the
  characters no CC of the RE (or its assertions) can match
  (`matchableCodepoints`), which narrows long lines to the limit.
- **Anchors:** `Start` and `End` of a line divided by barriers are not at the
  reversed regions' edges; the first and last characters of each line are
  reversed with the same barriers (`ForwardAnchorMarks`, `ReversedAnchors`) and
  the reversed RE's anchors become zero-width externals (`^rev`, `$rev`).
- **Boundaries:** the rules of `\b{g}` and `\b{w}` are not symmetric (no break
  before an Extend character), so they are not computed from the reversed text.
  Each is computed forward, shifted back by one position (a boundary before the
  character at q is marked at q − 1, the last character before it) and reversed
  with the regions; there it marks the boundary before the character it lands on,
  and is the backward pass's external of the same name. The boundary
  before a region, at which its reversed region ends, is marked at the follow of the
  region, its barrier (`ReversibleBoundaries`), so an RE with boundaries takes only
  the region follows as barriers.

Uses:

- **MatchStarts strategy 8**, after the cheaper ones.
- **General lookaheads** `(?=R)`/`(?!R)` with no forward strategy
  (`foo(?![a-z]*bar)`, `x(?=(?:ab|c)+d)`, `x(?=(?:a*b)*c)`), as `LArev_` externals.
  Lookaheads within them, and lookbehinds that become lookaheads of the reversed
  RE, are compiled backward, by nested reversal where needed.
  Only the windows in which they are tested are reversed (below).
- **Lookbehinds matched forward** (`ForwardLookbehindNamer`, `LBfwd_`): a
  lookbehind of an RE matched by reversal is a lookahead of the reversed RE; its
  ends are computed forward and reversed with the same regions, as externals of
  the backward pass, so neither direction needs a lookahead strategy.
- Without match regions, the backward pass alone extends its text by one position
  for negative lookbehinds (`ExtendByOne`, `TextPositionsMask`).

The streams of the forward pass that the backward pass needs (the code units,
the anchor marks, the lookbehind ends) share one `RegionReversal` of their
concatenation. `RE_ModeOptions::reversal` turns reversal off: xlit does, since a
text without `--lines` is one region of any length.

**Windows** (`--reversal-filter=windows`, the default; `none` reverses all of the
text). The value of an `LArev_` lookahead matters only where the RE tests it, and
its body reads only up to the next barrier. `reversalMask` marks the windows:

- **The tests** are the positions after the matches of the part of the RE before
  the lookahead (`re::lookaheadReach`, from the RE as compiled), where the body
  can begin (`re::fixedPrefixes`: for each alternative, its items of fixed length,
  else the class of its first characters). The first condition is used only for
  the ends of matches (`compileTestedEnds`), whose kernels are exact for any value
  of the lookahead where it is not tested; the streams made with it are not kept
  for other REs. The second alone is used for the other goals (`-o`, colours,
  replacement): outside it the lookahead has no match.
- **A window** runs from a test up to and including the next barrier, so that the
  windows remain separate regions once filtered. If the body has lookbehinds or
  boundaries, it begins one position earlier, where their marks for the test are.
- **The backward pass** runs on the streams filtered by the mask (`FilterByMask`),
  with the filtered barriers as region follows, and its result is spread back
  (`SpreadByMask`). Anchors come from the marks of the whole text. All lookbehinds
  of the body are matched forward (`LBfwd_`), as the characters before a window
  are not in it; a body with one that cannot be is reversed without windows.
- **The region limit** then applies to a window: a line of any length is matched
  if each of its windows is within the limit.

**Regions** (`--reversal-filter=regions`): only the match regions (lines) in which
the RE matches with its hard lookaheads relaxed (`re::relaxLookaheads`: a condition
that holds wherever the lookahead does) are reversed, whole; no other region has a
match. The mask is made from the regions known to have none (`UnmatchedFollows`,
moved from the follows to the starts of the regions by a filter and a spread, then
`OtherRegions`), so a last region without a follow is kept. It is used for the ends
of matches only, without references, and where the relaxed RE has a forward
strategy; otherwise all of the text is reversed. The region limit applies to the
regions kept.

**Lines with a match** (`matchRegionsPipeline`; icgrep's `-c`, `-l`, `-L` and `-q`, and
the lines it writes, but for `-o` and with colors, which need the matches):
where only the match regions that have a match are needed, the starts found in the
reversed text are not reversed back. `P(?=B)S` has a match in a region if and only
if `(?=B)` holds after some match of `P(?=S)` there, and reversal moves no mark out
of its region. The ends of `P(?=S)`, found forward, are reversed with the text, as
one more stream, and compared with the starts of B there (`TestsThatHold`); the
marks that remain, spread if the text was filtered, select the regions. So a
lookahead takes one `RegionReversal`, not two. For `(?!B)`, a test outside the
windows holds (`TestsNotReversed`). `planRegionMatches` has the conditions:

- each alternative has its first hard lookahead in its main sequence, not within a
  repetition or another assertion, and any references are within the lookahead;
- if S has hard lookaheads too, `(?=B)S` is matched backward as a whole, where they
  are lookbehinds, without reversals of their own. S may then match only characters
  that B can, so that no window is longer than those of B, for the region limit.

Otherwise the ends of the matches are computed as for the other goals.

**Whole-text reversal** (`--reversal=whole`) has no limit of length; all of the
above is `--reversal=region`. The default, `auto`, uses both (below). icgrep loads
the text into memory, and runs passes over it before the search (`ReversalStages`;
used where the plan has an `LArev_` lookahead):

1. **Forward** (`RE_PipelineBuilder::reversalStash`, after icgrep's own source
   preparation, so the positions are those of the search): the code units, the
   region starts and follows, the ends of the `LBfwd_` lookbehinds and the `\b{g}`,
   `\b{w}` streams, written to memory (`StashSink`, `StashBuffer`). The text is
   extended by one position (`ReversalStash`), which holds the follow and the
   boundary of an unterminated last line.
2. **Backward** (`ReversalStages::compile`): the stash read in reverse order
   (`ReversedStashSource`), and the reversed bodies of all the lookaheads matched
   in it. The region [s, f) becomes [f' + 1, s' + 1) (`ReversedRegions`), so there
   are no barriers, and `^` and `$` need no externals.
3. **The search**, which reads the starts found, reversed back, as the `LArev_`
   externals.

With `--reversal-filter=windows` (the default) or `regions`, the stash holds only
the union of the parts of the text selected as above for each of the lookaheads
(`stashMasks`, `StashWindows`); with a lookahead that cannot be filtered, all of
the text. The regions of the filtered text are the runs of these parts, divided
at the region follows (`WindowStash`, `ReversedWindows`): the last position of
one is at or after the barrier of each lookahead tested in it. The anchors are the
marks of the text, stashed only if a reversed body has any. The forward pass also
stashes the mask, one bit per character, by which the search spreads the starts.
Starts found from the tests of the RE (the ends goal) are used only for that RE;
its other hard lookaheads are taken to hold where these tests are computed
(`HardLookaheadEraser`).

The stash is freed after the backward pass. It takes one bit per character for
each stream, and more than `--whole-text-reversal-limit` bytes (default: half of
the physical memory) is an error.

**`--reversal=auto`**, the default, in icgrep: region reversal first, and
whole-text reversal for the files that have a region too long for it.
`RegionReversal` then reports the region to the callback object of the pipeline
(`RegionOverflowSignal`, `RE_PipelineBuilder::signalRegionOverflow`) in place of
the fatal error, and its results are 0 from there on. The pipeline runs to its
end, without lines being written; the results of the group of files, which are
held until it was searched, are discarded, and the group is deferred, as are the
groups not yet searched. When no thread is searching any more, the pipelines with
whole-text reversal are compiled, once, and the deferred groups are searched again
(`GrepEngine::searchAllFiles`), so that nothing is compiled while a pipeline runs,
and only a search that needs these pipelines pays for them.

Two cases are decided before any code is generated. If an input cannot be read
again (the standard input, a pipe), whole-text reversal is used from the start:
the input is read to its end, and exceeding the memory limit is an error. If
whole-text reversal could need too much memory (`ReversalStages::withinMemory`:
ten times the largest group of files searched together, for each of the threads
that search files, is more than `--whole-text-reversal-limit`), region reversal is
used alone, and a region too long is an error. grepcsv, which writes its output as
it runs, does not try region reversal first: it uses whole-text reversal within
that memory.

Measured with 4 threads on an M3, on wiki text of 54 and 195 MB: with no region
too long (three REs), `auto` takes the time and memory of region reversal,
0.04–0.21 s and mostly about 50 MB, against 0.06–0.22 s and 4 to 5 times the size
of the text for whole-text reversal with windows. With a region too long, it takes
0.05–0.23 s more than whole-text reversal alone (0.56 s to 0.74 s for
`\p{Lu}(?=(?:\p{Ll}*n)*\p{P})`), wherever that region is, as the first pipeline is
not stopped there. The factor of ten is from the highest peak seen, 9.6 times the
size of the text, with `--reversal-filter=none`. `windows` was never slower than
`regions`, and remains the default filter.

A hard lookahead that the backward pass has in turn (in a lookbehind within the
body of another one) is matched by stages of the backward pass (`mNested`), to any
depth; the outer stash is then not filtered, as the anchors within the nested
lookahead are the edges of its regions. icgrep and grepcsv have these stages. In
grepcsv the regions are the selected fields, which do not follow one another
(`RE_context::separateRegions`).

Reversal is still by region, with its limit, for starts by reversal
(`matchStartsPipeline`; no tool uses them); xlit has no reversal.

## 6. Search and replace

The engine's search and replace is limited to **unambiguous** search patterns,
for which every convention (greedy or lazy, leftmost-longest or leftmost-first,
empty matches, capture binding) gives the same result:

- **U1, unique end:** from each start, at most one match end. Sufficient tests:
  fixed length; length classes in which no shorter string is a prefix of a longer
  one; chains ending with a fixed segment, `End` or a covering negative lookahead;
  a unique prefix with such a suffix; possessive repetitions.
- **U2, nonempty:** the pattern is not nullable.
- **U3, unique captures:** each referenced capture is on every path (not within a
  repetition, alternation or assertion), and each boundary is found by a
  **capture walk** (`re::planCaptureWalk`): forward from the match start over
  items of fixed length or maximal runs of a class (the characters that can follow
  are not of the class, or a negative lookahead or `End` follows), or back from
  the match end likewise (`CaptureWalk::backSteps`), after a prefix that is not
  nullable. The walk back needs no reversal (`backwardWalk`): each match has one
  cursor, and a maximal run of the class X is preceded in the match by a
  character not of X, so a step over the run is a shift back by one position
  (`IndexedShiftBack`) of the index of the positions not of X and the cursors. A
  run may have any length, and xlit has these walks too.
  Forward and backward walks meet in the middle.

**Selection.** If no match can end within another other than at its end
(`re::matchEndsUnique`), overlapping matches end together and each start has one
end, so every convention replaces the first start of each set of overlapping
matches; a start is selected unless it is within the match of an earlier one,
bit-parallel (`LeftmostMatchSelection`). Patterns where a match may end within
another (`\d+`, `ab|abc`, `([a-z]+)@([a-z]+)(?![a-z])` on `a@b@c`) need a
sequential selection and are rejected.

**Replacement** (`re::parseReplacement`, `re/parse/replacement_parser.h`):
literal characters and references to the captures of the search pattern: `$n`,
`${n}`, `${name}`, `\n`, `$$`, `\$`, `\\`, the usual escapes, `\xHH`, `\x{H…}`.
Capture n is the capture named `"\n"` (the RE parser's, numbered by opening
parenthesis, as in PCRE) or `"n"` (LDML's). `$0` and `${0}` are the whole match
(`re::WholeMatchName`), unless the pattern has a capture of that number; `$&` is
not supported. Analyses: unresolved references (a precondition),
`foldReplacement` (a reference to a capture of one string folded into a literal),
`replacementLengthRange`. References may be in any order, repeated, to captures
within others, and to the whole match (`SearchReplacePlan`).

**Assembly**, by the first of these that applies:
- **in place:** references to distinct captures, not nested, in their order:
  the referenced captures stay in place and the rest of each selected match is
  deleted; the literal pieces are inserted before anchors (the piece before
  reference j before its capture's start, the last before the match's follow)
  by one insertion pass of all the slots (`ReplacementAnchors`, `FillSlots`);
- **rotation** (`planReferences`, full Unicode indexing only): captures moved
  back just before a capture kept in place, over disjoint regions, then as in
  place. A capture of fixed length with enough characters of the match around
  it is rotated through them (`RotationPrepare`, `RotationMerge`). Otherwise,
  if the capture moved and those it passes are nonempty and the region from
  the start of its destination to its own start has at most 64 characters in
  every match, by a **region move** (`Rotation::region`, xlit's `MoveRegions`):
  the region is taken out (`FilterByMask`) and put into as many positions
  inserted after the capture (its length counted by `RunIndex` and
  `RegionMoveCounts`, `InsertionSpreadMask`, `MergeByMask`), the starts and
  coverage of the captures moving with the text (`RegionMovePrepare`,
  `RegionMoveMarks`). A plan with rotations is prepared with full Unicode
  indexing (`utf8References`), unless the search is not supported with it
  (some starts are found on the code units only);
- **sorting each match** (`sortReferences`; at most 31 references): any other
  replacement. Before each position of a selected match, a copy of its code
  unit for each reference but the last (the position itself), and before its
  start a separator and the code units of the pieces (`ReferenceLayout`, one
  insertion pass). A copy is kept where the text referred to by its reference
  has the position, with the key 2j + 1 for reference j, and the code units of
  piece j have the key 2j (`ReferenceExpand`). Each match is then a run of
  positions between separators, sorted stably by the keys (`SortRuns`), and
  the separators are deleted. On UTF-8 code units (where full Unicode indexing
  does not support the search) the captures moved back are sorted too.
- **rearranging each match** (`rearrangeReferences`, only with
  `--capture-replace=rearrange`, in every mode): references to distinct,
  nonempty captures not within one another, in any order. The capture of each
  reference is a region of RegionRearrangementKernel (a copy of cutcsv's
  DataRearrangementKernel, for regions marked by two bit streams, their starts
  and their follows, rather than fields between separators), and the regions
  of a match form a record. The pieces of the replacement are inserted with
  the captures, within their regions: piece j before the start of the capture
  of reference j, and the last piece after the end of the capture of the last
  reference (before the piece of a capture starting there); the rest of the
  match is deleted (`RegionLayout`, `RegionExpand`, one insertion pass). With
  the regions put in the order of the references, a match reads piece 0,
  reference 0, piece 1, ..., the last piece. The kernel moves code units
  (bytes on UTF-8, `P2SKernel`; 32 bits with Unicode code units,
  `P2S21Kernel`) and writes the text outside the regions too, in place: a
  record keeps its place and length, so no merge is needed. Where the result
  is UTF-8 (its bytes, as icgrep's output, or its basis bits, as xlit's in
  UTF-8 mode), the kernel writes the bytes itself: on UTF-8 code units
  directly; with Unicode code units the kept text is first encoded in UTF-8
  (`U21_to_UTF8`, which also gives the masks of the first and final bytes of
  the characters), the starts and follows of the regions are spread to the
  first bytes of their characters, and the regions are rearranged as bytes (a
  record keeps its length in bytes too); the follows of the result, and the
  changes to the positions, are at the final bytes. Basis bits are then one
  `S2PKernel`; a result of code points is transposed back from 32 bits
  (`S2P_21Kernel`). The position map records the pieces inserted (within the
  matches) and the text deleted, as for sorting; the permutation within each
  match is not recorded, so a client's stream must be constant over each
  match (xlit's filter masks are: the matches lie within the filter).
  Without the deleted text, the follow of a region is the position after a run
  of the regions or the start of the region just after it (`RegionFollows`:
  regions are nonempty, and adjacent ones share a position, the follow of one
  and the start of the next), so no separator marks a region, and the text
  needs no code units wider than its own. The copies of sorting, and with them
  the n-fold expansion of each match, are not needed; the whole match, copies,
  nested captures and captures that may be empty fall back to sorting.

`--capture-replace` (`re::CaptureReplace`) chooses the strategy: `auto` (the
default) the first of in place, rotation and sorting that applies; `sort`
sorting wherever it applies; `rearrange` rearranging wherever it applies. A
strategy that does not apply falls back to `auto`, and `-ShowPlan` says why.
Neither `sort` nor `rearrange` needs full Unicode indexing, so they keep the
engine's own mode where `auto` would force it for a rotation.

The **capture walk** is over characters. With full Unicode indexing it is
made on the code points; on UTF-8 code units (byte mode or the UTF-8 indexed
mode) it is made at the first code units of the characters, with
the streams of the matches and the classes of its runs filtered to them and the
boundaries spread back (`UTF8CharacterView`), so references no longer force
full Unicode indexing (`prepareSearchReplace` forces it only for
rotations, `utf8References`). In byte mode
the basis bits are the result; with Unicode indexing the code points are encoded.
`searchReplaceCodeUnitsPipeline` gives the result in the shape of the stream set
the client creates (`replaceMatches`): UTF-8 bytes (`<1 x i8>`), the basis bits
of UTF-8 (8 streams), or those of code points (21; not from a search on UTF-8
code units); a result of UTF-8 from code points is encoded, its position map
inserting the code units before the final one of each character with its bit. A **text mask** restricts the
matches to positions within it while lookarounds see the whole text (xlit's
filters, `RE_context::textMask`); not with starts by reversal or negative
lookaheads of variable length (`textMaskFailures`). On a source of UTF-8 the
mask has the same bit at every code unit of a character, so in byte mode it
applies to the code units as given; with full Unicode indexing it is compressed
to the characters; the UTF-8 indexed mode does not support it yet. The result's
position map is returned for the client's other streams. Without match regions
or an extended text, the streams of the matches may still mark the position
after the text (where a lookahead was tested, `a(?=b)`), which is not kept.

**Clients:** icgrep `--replace=REPL` (matching lines with their matches replaced,
as ripgrep; files one at a time) and `-o` (spans); xlit applies a conversion group
of a single string rule or MultipleCaptureMultipleReplacement rule (also with its
captures referred to out of order) by the engine when its preconditions hold (`engineSearchReplace`, `--disable-engine-search-replace`;
see [xlit.md](xlit.md) §5.7).

## 7. Multiplexed alphabets

With full Unicode indexing, an RE distinguishes only a few classes of characters.
A **multiplexed alphabet** (`cc::MultiplexedAlphabet`, `re/alphabet/multiplex_CCs.h`)
partitions the code points into the exclusive sets of the RE's CCs (the
characters belonging to exactly the same CCs; code 0 for those of none) and
represents the text by the `k = ⌈log2(n + 1)⌉` bits of their codes. For
`\p{L}+\d`, three sets and `k = 2`.

- **The partition** covers every code point, so any union of exclusive sets
  (unions, intersections and complements of the collected CCs, code 0 included)
  is expressible (`codes`, `expressible`); its signature (ranges and codes) goes
  into kernel signatures.
- **Properties** (`\w`, `\p{Lu}`) resolved to a class are of the partition as the
  CCs are, and compiled from the codes (`compileProperty`). An RE with no classes
  (only `.`) distinguishes no characters, and has one stream of codes that it does
  not read.
- **At the kernel boundary:** every RE and analysis stays in the Unicode
  alphabet; CCs are translated to codes where a kernel is made (`RE_Kernel`,
  `compileClasses` with `MultiplexedClassesKernel`, string-class kernels, capture
  walks), so the printed codes and the basis shape determine the kernel exactly.
- **The basis** is computed from the UTF-8 basis at the final code units and
  filtered by `UTF8_index` (`k` streams), in place of decoding and filtering 21.
  Every builder of the pipeline (reversal, lookbehinds matched forward, nested
  lookaheads) uses the same codes, so each reversal reverses `k` streams, and the
  barriers are a class of codes.
- **When:** `--re-multiplex=off|auto|force` (default `auto`): multiplex unless the
  RE needs code points (back-references and fixed-distance references,
  boundaries compiled from code points, the text of a replacement, CCs of other
  alphabets, names without definitions), and only if the codes need at most
  `--multiplexed-stream-limit` streams (8). `-ShowREs` prints the decision.
  Sources already of 21 bits (grepcsv, xlit) are unchanged.
- **Ill-formed UTF-8** has defined semantics for both bases
  (`--input-errors=replace|drop|abort`): each
  maximal ill-formed subpart (Unicode Standard §3.9) is U+FFFD, is dropped, or
  stops the input; the multiplexed codes give a subpart the code of U+FFFD.

Measured on reversal pipelines (65 MB, one thread): codes instead of 21 bits, with
one shared reversal, roughly halve the cycles.

## 8. Regions

Matches, lookarounds and anchors are confined to match regions given by start and
follow streams (`RE_context::matchStarts`, `matchFollows`; icgrep's lines or, with
`-z`, NUL-terminated records, grepcsv's fields, xlit's `--lines`): every class, `.`
and external is intersected with the region span `SpanUpTo(starts, follows)`, and
`^`/`$` are the region start and follow; the lookahead chain kernels and region
reversal take the follows as barriers. Each region is a text of its own for `\b{g}` and
`\b{w}`: it begins and ends with a boundary (GB1, GB2, WB1, WB2), and what is outside it
has no effect, so the CR of a line ending with CR LF is a cluster. Nothing crosses a region boundary in any
mode; a line break inside a region (with `-z`, or in a quoted grepcsv field) is an
ordinary character ([pxre.md](pxre.md) §6.6).

## 9. Sets with strings

A class may hold strings: `\q{…}` (UTS #18 RL2.2) and the properties of
strings of UTS #51 (RL2.7) in icgrep, `{…}` and `[:RGI_Emoji:]` in xlit's
UnicodeSets ([pxre.md](pxre.md) §3.3, §6.1; [xlit.md](xlit.md) §2). Both tools
give a set the value of `re::SetWithStrings` (`include/re/adt/set_with_strings.h`):
a pair (C, T) of code points and strings (of length 0 or 2 or more).

| Operation | Value |
|---|---|
| union | (C₁ ∪ C₂, T₁ ∪ T₂) |
| intersection `&&`, `&` | (C₁ ∩ C₂, T₁ ∩ T₂) |
| difference `--`, `-` | (C₁ ∖ C₂, T₁ ∖ T₂) |
| complement `[^…]`, `\P{…}`, `[:^…:]` | (ℙ ∖ C, ∅) |
| property of strings | (its single characters, its strings) |

The complement is the code point complement of UTS #18 (Annex D) and of
ICU, which drops the strings; the optional full complement `[!!…]` and
symmetric difference `~~` are not provided. ICU 79's UnicodeSet agrees on 150
random set expressions with strings and 15 operations on properties of strings
(2026-12-19). The tools differ only in the member chosen where several match:
icgrep matches the alternation of the members, xlit the longest, possessively.

- **Parsing** (icgrep, `classWithStrings` in `lib/re/parse/parser.cpp`): before
  properties are resolved, `separateStrings` takes the class apart: its strings,
  computed exactly by the operations above, and an expression of its single code
  points whose leaves (CCs, ranges, properties) stay as written. The class
  becomes `makeStringsAlt`: the strings, longest first, then that expression. A
  property of strings is its value (`UCD::getStringProperty`), and `\q` outside
  a class is an error. Under `-i`, each string is matched case-insensitively,
  as a literal.
- **Data:** `scripts/UCD/string_properties.py` generates
  `lib/ucd/data/EmojiSequences.cpp` from the emoji 18.0 files of the UCD in use;
  RGI_Emoji, the union of the six others, is formed by the lookup
  (`string_properties.cpp`). RGI_Emoji_Qualification and the optional
  Named_Sequence (UTS #18 §2.8) are not provided.
- **Compilation:** the alternation is compiled as literals, in every mode. An
  alternation of 32 or more strings goes through `minimizeRE` at every
  optimization level (`LargeStringAltFinder`, `regex_passes.cpp`), which
  factors common prefixes and suffixes: `\p{RGI_Emoji}` (2,770 strings)
  compiles in about 2 s, against more than 20 min unfactored. A lookahead of an
  alternation is one lookahead per fixed length of its alternatives
  (`AssertionStandardizer`), not one per alternative.
- **Grapheme mode:** a class is a set of clusters (`ClusterSet`,
  `lib/re/unicode/boundaries.cpp`): its code points, its strings, whether it
  holds every cluster of several code points, and the strings excluded.
  Whether a string is a single cluster, given a boundary before it, is decided
  from the string (`singleClusterAfterBoundary`, which follows the rules of
  `\b{g}`), so the members that are whole clusters share one pair of
  boundaries. A complement leaves out the class's strings that are single
  clusters, so that `(?g)[^a\q{x̣}]` is the complement among clusters.
  `(?g)[^\p{RGI_Emoji}]` compiles in about 5 s.
- **Grapheme clusters as an alphabet** (`resolveModesToClusters`,
  `cluster_lowering.h`): an RE that is in grapheme mode throughout also has a form in
  which each item is a CC of a `cc::ClusterAlphabet`, of length 1, with no boundaries.
  The code of a cluster of one code point is that code point. Surrogates are the codes
  of the others: U+D801 and up for the strings of the RE, one for each set of
  strings that are in the same classes, and U+D800 for the rest. There is one
  alphabet for each mapping of surrogates to sets of strings, whose digest is in its name, so that CCs,
  multiplexed alphabets and kernels of different mappings are never taken for each
  other. `cc::isCharacterAlphabet` is for the analyses that take CCs as classes of
  characters, whether code points or clusters. `-ShowREs` prints the form, or why there is none
  (an item outside the mode, a back reference, `\B{g}`). It is matched with grapheme cluster indexing (§2).

## 10. Known gaps

- **UTF-8 indexed mode:** lookaheads of more than one character of several
  UTF-8 lengths (Pablo `Lookahead` counts code units), or with boundaries, that
  are not chains of classes on the code units (`LAcu_`) are
  matched by pipelines of their own with Unicode indexing, except those matched
  by reversal, with references, or of one character with a boundary, which
  need Unicode indexing throughout;
  spans that are not exact there (`é\w*`, whose unique prefix is not unique
  over code units) fall back to full Unicode indexing; for MatchStarts and
  SearchReplace, alternatives with no forward strategy for their starts there
  (a lookahead chain, a filtered repetition, a unique prefix after
  lookbehinds) and references to captures.
- **Reversal:** regions (for lookaheads, the windows of regions that are
  reversed, §5) longer than `--reverse-region-limit` are an error, except for the
  lookaheads that icgrep and grepcsv match by whole-text reversal, so other
  clients with unbounded regions (xlit without `--lines`) turn it off and keep the
  forward strategies only.
- **Adjacent regions** (one region's follow on the next one's start) are not
  separated: their spans merge, and the chain kernels and reversal would exclude
  the second region's first character.
- **Search and replace:** no overlapping matches that end apart (sequential
  selection), no semantics for patterns failing U1–U3 (leftmost-longest,
  leftmost-first, lazy, empty matches). Moved, copied and nested captures and
  the whole match (`$2$1`, `$1$1`, `$0`) are assembled by sorting each match
  (§6), with an n-fold expansion of the match for n references.
- **Text masks:** not with starts by reversal or negative lookaheads of variable
  length, nor in the UTF-8 indexed mode on a source of UTF-8.
- **Multiplexing:** not for references, boundaries such as `\b{g}`, or
  replacement text.

## 11. Open work

- **Grapheme cluster indexing** (§2): choosing it, and its index over characters, by itself where they are faster.
- **Filtered repetitions:** lookaheads left unsupported by
  `LookAheadNamer` where reversal is off (xlit) are not yet tried as filtered
  repetitions, as the namers run before the plan.
- **Reversal:** windows within the regions selected by a relaxed RE (the two
  filters combined); stopping a pipeline at a region too long, before the text is
  searched again (§5); meeting in the middle beyond capture walks (backward
  matching of a suffix from the ends, for boundaries after items that are not
  runs); what region limit suits streaming. Spans from the starts found backward
  and the ends found forward, which `-o`, `--colors` and `--replace` lack for REs
  without a span strategy (`(?:a*b)*c`): the starts by reversal exist, without
  whole-text stages, but each has to be paired with its end where matches overlap.
  Whole-text reversal for xlit: the text of a step is the result of the steps
  before it, so each step with a hard lookahead would divide the transform into
  passes; no transform is known to need it. `ReversedStashSource` is serial,
  though it is a function of block addresses only.
- **Multiplexing:** fold the `\b{g}`/`\b{w}` classes into the main
  partition (reversal needs the boundaries computed forward, §5); a code assignment that keeps the
  basis CCs coarse and each CC's codes contiguous, with a cost model choosing
  multiplexed codes or 21 bits; one partition per pipeline or per RE, and split
  partitions; byte-mode multiplexing where `byteTestsWithinLimit` fails, only if
  measured to gain.
- **Modes:** confine the other parts that need Unicode indexing to pipelines
  of their own, as the `LAuni_` lookaheads are: lookaheads matched by
  reversal (a nested pipeline whose text may be extended), the spans that are
  not exact in the UTF-8 indexed mode, and back-references; the cost of a mode (§2.1)
  for the starts of matches (no tool needs them of a mode chosen by cost); lookahead chains on the code units (`codeUnitChainStarts`) as a
  starts strategy of the code-unit goals, in byte mode and in the UTF-8
  indexed mode; `removeNullablePrefix` for
  MatchEnds.
- **Search and replace:** sequential leftmost selection of overlapping matches
  (generalizing xlit's `LeftmostMatches`); moved and copied captures (swaps by
  region reversal, as xlit does); for xlit, groups of several rules (one
  replacement per alternative), and functions applied to `captureSpans`.
- **Sets with strings:** one shared kernel for large sets (an all-members mode
  of `kernel::StringSetKernel`, with an external of a stream per length,
  matched from a marker as the union over k of `IndexedAdvance(m ∧ S_k, k)`)
  has not been needed since the minimizer handles RGI_Emoji; it would be the
  next step if the compile time of larger sets matters.
- **Descriptions:** `-UnicodeIndexing` says "Enable CC multiplexing and Unicode
  indexing" (multiplexing is `--re-multiplex`), and `-UnicodeBasisMode` has a typo.

## 12. Tests

`re_preconditions_test` (preconditions of every goal, no pipeline compiled),
`match_starts_test` (strategies against Python's `re` at each position, including
reversal, anchors, lookbehinds matched forward, no regions),
`re_replacement_test`, `replace_test` (icgrep `--replace` against `re.sub`),
`capture_spans_test` (against `re.finditer`), `region_reversal_test`,
`reversed_lookahead_test`, `multiplexed_alphabet_test`, `multiplexed_engine_test`
(each pattern over 21 bits and codes, compared at every position),
`grapheme_index_test` (`GraphemeClusterIndex`, for texts of known clusters),
`cluster_lowering_test` (the forms over cluster alphabets),
`grapheme_modes_test` (icgrep and grepcsv with both kinds of grapheme cluster indexing, against Python's `re` on the codes of known clusters),
`multiplex_auto_test`, `re_mode_costs_test` (the mode chosen with the costs of each
machine, and the advances of an estimate against those of the program), the `_multiplexed` variants of the starts, spans and
lookahead tests, `utf8_errors_test`, `xlit_engine_test`, and greptest
(`QA/greptest.xml`, with `knownbug=` for open cases). Pattern semantics are checked
against GNU grep's PCRE mode (`ggrep -P -c`) or `pcre2grep`.
