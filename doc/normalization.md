# Unicode normalization: nfd, nfkd, nfc and xlit's normal forms

The normalization tools (`tools/transcoders/nfd.cpp`, `nfkd.cpp`, `nfc.cpp`) and
xlit's normal forms (Any-NFD, Any-NFKD, Any-NFC, Any-NFKC, Any-FCD, Any-FCC) share
one library, `kernel/unicode/normalization`
(`include/kernel/unicode/normalization/normalization.h`). This document describes
how it is organized, the choices behind it, what the measurements showed, and the
work that remains.

## 1. Focused transforms

Most text needs little or no change to be normalized. A **focused transform**
does the expensive work only where it is needed, in five stages:

1. **focus:** find the regions that may change (the *work*);
2. **filter:** extract the work into a short stream;
3. **transform:** normalize the short stream;
4. **placement:** compute where the transformed data goes in the output;
5. **reintegration:** merge the transformed data with the unchanged source.

The stages are assembled by `FocusedTransform`
(`include/kernel/streamutils/focused_transform.h`). A tool supplies its focus,
transform and placement as callbacks; the builder labels every kernel with its
stage (`PipelineBuilder::SetStageLabel`, shown by `-EnableCycleCounter`) and picks
the filter and reintegration implementations from the options.

### Two placement models

- **Placement from the source** (NFD, NFKD): the output length of each character is
  known from the source (the UTF-8 insertion and deletion counts), so placement
  does not depend on the transform and can run beside it.
- **Placement after the transform** (NFC): composition decides which positions of
  the working space survive. The transform returns a valid-position mask, from
  which the placement callback derives the placement.

### Options

The options are shared by every focused transform (`FocusedTransformOptions()`).
Older tool-specific names remain as aliases, so that existing scripts keep working.

| option | values (default first) | meaning |
|---|---|---|
| `-focus-filter` | `run`, `byte`, `bit` | extraction of the work: `RunFilterKernel` of the bytes, FilterByMask of the bytes, or FilterByMask of the basis bits |
| `-reintegrate` | `byte` (x86-64) or `run` (ARM), `bit`, `byte-replace`, `byte-spread` | merging transformed and unchanged data: MergeByMask of bytes, the same with the filter of `-unmodified-filter`, MergeByMask of basis bits, spread plus ByteReplaceByMask, or spread plus OR |
| `-unmodified-filter` | `run`, `byte` | extraction of the unchanged bytes for byte reintegration (not used with `-reintegrate=bit` or `byte`) |
| `-fill-run-gaps=N` | 0 | add gaps of at most N unchanged bytes between work regions to the work |
| `-NoFocus` | off | transform the whole text |
| `-focus-layers=` | none | a pipeline phase boundary after the given stages (`focus`, `filter`, `placement`, `transform`) |
| `-focus-flush-MiB=N` | 1 for `nfc` and xlit's Any-NFC, otherwise 0 (off) | flush the focused stream with ballast at most once per N MiB of source after sparse work (§6); `-focus-flush-MiB=4` is an interval of 4 × 2^20 = 4194304 bytes |

Aliases: nfd's `-ByteMerging`, `-ByteReplace`, `-RunFilter`, `-RunMerge`,
`-RunReplace`; nfc's `-ByteFiltering` (`-focus-filter=byte`) and `-UseLayers`
(`-focus-layers=filter`). nfd keeps `-SeparatedPipelineStages=2|4` and nfc
`-MultiStage` (separate pipelines for the stages), which are kept as a comparison
for the phase boundaries.

`RunFilterKernel` and `RunMergeKernel` (`kernel/streamutils/run_replace.h`) are
byte-stream equivalents of FilterByMask and MergeByMask. Each scans the run starts
(`mask XOR Advance(mask)`) with `TwoLevelScanKernel`, which skips any number of
64-bit words without a run start, and copies each run with `memcpy`. Both are data
parallel. MergeByMask of bytes is quicker than `RunMergeKernel`, which only
`-byte-merge-mode=runs` still uses. Every other implementation stays selectable, for other architectures,
data mixes and thread counts.

## 2. UTF-8 marker placement

A Pablo kernel computing a per-character property of UTF-8 text can mark either the
first or the last byte of each character. `-u8-bit-movement=lookahead|advance`
(`pablo::BitMovementMode`) selects it for the NFD and NFKD pipelines:

- **LookAhead** (default): the first byte. The kernel reads the later bytes with
  `Lookahead`, which reads ahead in the input buffer and keeps no state, so the
  pipeline marks the kernel `<StateFree>` and runs its segments in parallel.
- **Advance**: the last byte. The kernel moves information forward with `Advance`,
  whose carries make it process segments in order.

With LookAhead, the focus property kernels (dt=Can, ccc, NFKD's decomposables), the
placement's insertion and deletion class kernels, the decoder
(`UTF8_Decoder_LookAhead`) and the codepoint positions (`UTF8_InitialMask`) all use
first bytes. The kernels that stay serialized need forward movement: `NFD_Focus`
marks the character after each changing one, `U8Spans` extends first-byte marks
forward, and `InsertionSpreadMask` keeps running counts. They are cheap. Each
kernel name includes its mode, so both modes coexist in the object cache.

Single-threaded cost is the same in both modes. The gain is in scaling: the
insertion class kernel was 20% of nfd's single-threaded time on Korean, and as a
serialized kernel it capped the projected speedup at 5×; with LookAhead the cap
rises to about 20×. The same choice applies to other per-character property
kernels (nfc's candidate classes, icgrep's UCD property kernels).

## 3. NFD and NFKD

- **Focus.** The work is each character that changes (dt=Can for NFD; a canonical
  or compatibility decomposition, including Hangul syllables, for NFKD) or has a
  nonzero combining class, together with the character after it, which separates
  the work regions (`NFD_Focus`).
- **Placement** from the source: `ComputeWorkPlacement` with the UTF-8 insertion
  and deletion BixNums (`NFD_BixData`; NFKD inserts up to 30 bytes per character).
- **Transform:** decoding, the 21-bit decomposition (including Hangul by
  arithmetic, `LVT2NFD`), canonical ordering of runs of nonzero ccc (`SortRuns`),
  and encoding.

Entry points: `NFD_FocusedTransform` and `NFKD_FocusedTransform` (UTF-8, the tools'
default), `NFD_Masked` (UTF-8, with a mask, focused or in place) and `NFD_U21`
(the 21-bit basis, with a mask, focused or in place). nfd and nfkd select the
routes with `-NoFocus` and `--u21`, and test the masked routes with the hidden
`--mask=<hex ranges>` and `--mask-select=inside|outside`.

`NFD_PipelineBuilder::setHangulSyllables(false)` leaves the Hangul syllables as
they are in every route: they leave the insertion classes and the focus, and the
Hangul stages (`LVT_Indexes`, `LVT2NFD`) are not built. It is for masks that hold
no syllable, as FCD's regions.

### FCD

Any-FCD decomposes only the regions that fail the FCD test. A violation is a
character whose leading class (lccc, the ccc of the first character of its NFD)
is nonzero and below the trailing class (tccc) of the character before it. Its
region runs from the last possible start before it (a character with lccc = 0,
or one after a character with tccc ≤ 1) through the nonstarters after the
violation (`FCD_Violations`, `IndexedShiftBack`, `FCD_Regions`). The regions are
then decomposed by the masked NFD. `FCD_RegionMask` finds them on the 21-bit
basis. `FCD_U8_RegionMask` finds them on UTF-8, with the classes at first bytes,
the previous character reached by `IndexedAdvance` over the first bytes, and the
regions covering every byte of their characters. A Hangul syllable has lccc =
tccc = 0, so no region contains one (the character after it is always a possible
start), and FCD's decomposition is built without the Hangul stages.

## 4. NFC

### The pipeline

`NFC_FocusedTransform` (`lib/kernel/unicode/normalization/nfc.cpp`):

1. **Focus:** the composable second characters, the character before each, and
   the excluded composites, as whole UTF-8 characters.
2. **Filter:** the work regions concatenated into a short byte stream.
3. **Transform** (`NFC_Transform`): room for decompositions (the initial insertion,
   `InsertionSpreadMask`, `SpreadByMask`); the working-space stages (singletons and
   excluded composites; ccc = NR; short and self composables in several passes;
   long composables in passes of FindComposables, `IndexedShiftBack` and
   ApplyLongComposition; Hangul composition); the valid-position mask and its
   compression; decoding, canonical ordering and encoding.
4. **Placement** after the transform (`NFC_WorkPlacement`) and reintegration.

Composition comes before ordering. Sorting first would not make a starter and its
partner adjacent, since a mark of lower class may still lie between them, so long
composition finds its partner past such marks (`AdvanceThenScanTo`) anyway. After
composition the sort sees only runs of nonzero ccc.

`-nfc-input=nfd|nfkd` (and `NormalizationInput` in the library) declares that the
input is already decomposed: the excluded-composite and singleton stages and the
canonical ordering are skipped, and room is made only for characters of NFD_QC=Y
(NFKD_QC=Y). xlit uses it for Any-NFC after a stage it knows produces NFD
(`--nfc-input-nfd`), and for Any-NFKC (`NFKC_Bytes`, `NFKC_Masked`, `NFKC_U21`:
NFKD, then NFC with `InputIsNFKD`).

### The analysis: `NFC_Tables`

The kernels are built at run time from `NFC_Tables`
(`include/kernel/unicode/normalization/nfc_tables.h`), an analysis of the UCD
(`dm`, `dt`, `Comp_Ex`, `ccc`) computed once, in about 0.01 s:

- the singletons, excluded composites, and short, long and self composables;
- the overridable primaries (`A BC → AB C`): derived from a reference NFC (UAX #15
  on the UCD's decompositions, classes and exclusions), not one level deep. For each
  starter P in NFC whose decomposition has marks, and each composing mark m of a
  lower class than one of them, NFC(P m) is recorded where it is neither P m nor
  the composite of P and m;
- the insertion lengths: each long-composition starter has room for the longest
  composite it may still become plus the marks an override leaves (`maxReach`), so
  that a chain of compositions (`c U+0301 U+0327`) does not grow into the bytes of a
  mark not yet composed;
- the ccc passes, so that a starter composes with its lowest-class mark first; the
  short passes in dependence order; the conditional mark codes;
- the number of applications of each long-composition pass: the length of the
  longest chain of compositions through its classes (two for the pass of class 230
  today, one elsewhere), derived rather than hard-coded.

An override writes its starter, then zeroes, then the remaining marks,
right-aligned in P's region (`compositionTarget`).

`nfc -dump-nfc-tables` prints the analysis. The kernels (`nfc_kernels.cpp`:
`NFC_InsertionKernel`, `CharacterStage`, `ShortComposableStage`,
`SelfComposableStage`, `FindComposablesStage`, `ApplyLongCompositionStage`,
`CandidateClassKernel`) are named with a hash of the tables, so a change in the
analysis cannot reuse stale objects; once the analysis is stable the names can use
the Unicode version instead.

Building the kernels in C++ replaced `scripts/UCD/nfc_generator.py`, which emitted
17,705 lines of generated kernels. The C++ form makes the mask a constructor
parameter of each kernel class, makes the passes and codes inspectable data, puts
Unicode updates through the same UCD tables as everything else, and makes the
encoding (UTF-8 or 21-bit) a parameter. The generator is still in the tree, only for
its `--dump-tables` comparison; the C++ it emits no longer compiles.

### The 21-bit mode

`NFC_U21` runs on the 21-bit basis, one position per character: classes compiled on
the basis, an offset of 1 between adjacent characters, insertions counted in
characters (a composite never needs room), Hangul by arithmetic, and `SortRuns`
with no decoding. It is focused by default (the work filtered by character, the
placement replayed as `NFC_WorkPlacement` does) or in place. nfc exposes it as
`--u21`, with `--u21-via-utf8` for the route through UTF-8.

### FCC

ICU's FCC composes only contiguous characters: a mark composes with a starter
only if every character between them has composed into it. `FCC_U21` (with an
`NFD_PipelineBuilder`, as `NFKC_U21`) is the NFD, then the composition by one NFC
pipeline in `InputIsNFD` mode. The NFD is inside the function because the
composition is correct only on its output. The stages and passes of the
composition are NFC's, except that each long-composition application
(FindComposables, `IndexedShiftBack`, ApplyLongComposition) is a single
`ApplyContiguousComposablesStage21`.

- **Hangul.** The NFD leaves the Hangul syllables composed
  (`setHangulSyllables(false)`): the composition would only compose them again.
  No long composition has a syllable as its starter, and `Hangul_Composition`
  composes an LV syllable with the T after it, as it would its L and V. The NFD
  then builds no Hangul stages.

- **Contiguity** is the next *live* character: positions that are zero and not a
  null of the source are marks already composed. An NFD input needs no room, so
  at most `maxComposedMarks() - 1` (2) such positions lie between a starter and
  its next mark. The kernel builds the basis of the next live character at each
  starter within that reach, so the composite is written at the starter and the
  mark deleted in the same kernel, with no index shift and no mark codes.
- **Order.** In NFD the marks are sorted, so NFC's order (lowest class first) is
  left to right. A mark that does not compose stays live and blocks every later
  mark. The overridable primaries' entries need a mark of a lower class after a
  composite, which sorted marks never give, and are left out.
- The starter-starter, self-composable and Hangul stages already compose only
  adjacent characters, and no starter-starter composition starts from a mark
  composite, so they are NFC's unchanged. No canonical ordering is needed.

`FCC_Bytes` is FCC of UTF-8 text, focused, with placement after the transform:

- **Focus:** NFD's focus (the decomposables, without the Hangul syllables, and the
  marks, with the character after each) and NFC's in `InputIsNFD` mode (the
  candidates, with the character before each). Nothing composes or reorders
  across the seam between two work regions: the character starting a region is
  not a candidate (every mark, every character whose NFD starts with a mark or a
  composable second, and the Hangul V and T are candidates), so it begins with a
  starter that composes with nothing before it.
- **Transform:** only the work is decoded to the 21-bit basis. The NFD and the
  contiguous composition run as in `FCC_U21`, with the result left in place (not
  compressed, `Valid` marking the positions that remain). Each position is
  encoded into a slot of 4 bytes (`FCC_SlotUTF8`). The working space of a
  character c is then 4 |NFD(c)| bytes (one position for a syllable or a
  character outside the mask), known from the source; the valid mask marks the
  bytes of the characters that remain.
- **Placement** (`FCC_WorkPlacement`) as `NFC_WorkPlacement`: the source expanded
  by the room of the working space at the work, then the valid positions there.

No byte-level composition kernels are needed: the room and the gaps between a
starter and its next mark, which composing on bytes would need, do not arise.

xlit's Any-FCC is `FCC_Bytes` in UTF-8 mode, `FCC_U21` in Unicode mode: one NFC pipeline with 6 contiguous kernels, where it had been three NFC pipelines (54 long-composition kernels)
over windows of the starters and the characters after them.

## 5. Normalization within a mask

xlit applies normal forms within a filter, and `--lines` applies them to each line.
Within a mask, each run of the mask is normalized by itself: characters outside it
stay unchanged, and nothing composes, decomposes or reorders across them. The
masked routes are `NFC_Masked` and `NFD_Masked` (UTF-8) and `NFC_U21` and
`NFD_U21` (21-bit), each focused or in place, each returning an output mask.

In every kernel a mask means one change: each class stream is ANDed with the mask
at the class's position. With first-byte marking, the class marks a character's
first byte and the mask covers every byte, so one AND per class is enough. In
addition:

- **Insertion** makes no room outside the mask.
- **Long composition** is blocked by the bytes outside the mask: its blocking set is
  `ccc_NR ∨ outside`, so `AdvanceThenScanTo` stops there and `IndexedShiftBack`
  cannot move a mark code past it.
- **Canonical ordering**: a position outside the mask is a run boundary (the runs
  are nonzero ccc ∧ mask). This matters only for a nonstarter outside the mask that
  is kept as a focus predecessor (below), as in `q U+0301 [U+0323] U+0302` with only
  U+0323 outside.
- **NFD and NFKD**: a character outside the mask counts as a starter, so it ends a
  reorderable run.

**The focus seam.** A focused transform concatenates its work regions. Unmasked, no
composition crosses a seam, because a region never begins with a composable second:
the character before each candidate is in the region. With a mask, a candidate at
the start of a run has its predecessor outside the mask. That predecessor is still
kept in the region: its mask bits are 0, so no class matches it and it blocks long
composition, and reintegration writes back its unchanged bytes. Without this rule
the focused output differs on hundreds to thousands of lines per test. NFD keeps
the character after each candidate for the same reason.

**The mask through the pipeline.** It is filtered with the work, spread with the
insertions (inserted bytes inherit the mask of the character they follow),
compressed with the valid positions, and merged with the mask of the unchanged
bytes into the output mask. In UTF-8 mode the output byte mask replaces xlit's
masks directly; in Unicode mode xlit derives a position map from it
(`remove(selected)`, then `insert(outputMask, In)`). The 21-bit NFD output mask is
spread over each character's bytes by `U21_MaskToU8` where the UTF-8 route needs it.

**In xlit.** Unicode mode composes with `NFC_U21` and decomposes with `NFD_U21`,
masked or not (`--u21-nfc`, default on). UTF-8 mode uses `NFC_Masked` and
`NFD_Masked`. FCC is the masked NFD followed by each pass's masked NFC.
`--masked-normalization=0` restores the earlier barrier substitution (the
characters outside the filter replaced by barriers, then restored), and
`--u21-nfc=0` the conversion through UTF-8.

**NFD steps over small scopes (xlit).** An NFD step is often applied within a
filter whose characters have few or no canonical decompositions (Thai-Latin, the
Gujarati-X transforms). With `--nfd-ordering-only` (default on, `47659a807`), an NFD
step over characters without decompositions is applied as what it is, the canonical
ordering of their marks: the runs of the scope's marks, within the active mask,
sorted stably by keys that are the ranks of their combining classes within the
scope (1 to 3 bits). With `--small-nfd=N` (default 64, `0ff10b472`), a scope with
at most N decompositions is decomposed by a character map, then ordered the same
way. In UTF-8 mode the bytes themselves are sorted: `UTF8_MarkKeys` gives every
byte of a mark its key, so the stable `SortRuns` keeps each mark's bytes together
and in order and moves the marks as wholes (`UTF8PipelineBuilder::canonicalOrder`;
`RulePipelineBuilder::canonicalOrder` in Unicode mode). Thai-Latin's pipeline goes
from 362 to 251 kernels, Gujarati-Tamil's from 300 to 189.
`QA/xlit_nfd_ordering_test.py` checks both modes against ICU.

**Focused or in place.** Both are kept for every masked transform. Focus wins where
the work is sparse and the transform expensive; in place wins where the work is
dense or the transform cheap, and on the 21-bit basis it avoids the conversions.
The choice is `-NoFocus` today.

## 6. Phase boundaries between the stages

`-focus-layers` places a pipeline phase boundary (`PipelineBuilder::
InsertPhaseBoundary`) after chosen stages, so that a stage, above all the transform,
can process full segments of focused data and, later, get threads in proportion to
its work. Every thread runs phase 1, then phase 2, and so on; each phase has its own
segment numbers; a stream set crossing a boundary is buffered for
`--phase-segment-limit` segments (default 100), which is also the number of
segments a thread runs in a phase per visit.

Making boundaries correct and cheap took four pipeline-compiler fixes:

1. **Item counts from an earlier phase** (`readEarlierPhaseItemCounts`). A stream
   set produced in an earlier phase had its available count loaded by its first
   consumer and reused by later ones, even where the first consumer's block does
   not dominate them. The IR was invalid ("Instruction does not dominate all
   uses!"), and LLVM's greedy register allocator crashed on it
   (`HoistSpillHelper::runHoistSpills`, issue #26 part 3), depending on the LLVM
   version and the code's shape. Now the termination signals and produced counts of
   earlier-phase producers are read once per segment, at the phase's first
   partition, which dominates every kernel of the phase. A non-data-parallel
   consumer takes the maximum of that snapshot and its processed count.
2. **Consumed counts across phases** (`initializeEarlierPhaseTransitoryConsumedItemCounts`,
   f863dfdc3). A stream set last consumed in a later phase reported nothing
   consumed, so its buffer grew to hold the whole stream (350 MB for a 50 MB
   input). Later phases now start those counts from the produced counts, and
   consumers in different phases write separate slots whose minimum the producer
   reads.
3. **Claimed ranges** (`claimPhaseSegment`, 104b2f1ba). A partition root reading
   earlier-phase data has no static limit per segment, so one segment took all the
   available data, the next found none, skipped its partitions, and waited for the
   previous segment to release their locks in order: later phases ran one segment at
   a time. A thread now claims a later-phase segment only when the earlier phase's
   output has grown past the last claim (compare-and-swap), and the segment sees no
   more than it claimed.
4. **Claim after K segments** (`--phase-claim-segments`, default 4, f9ceaf4e1). A
   claim could still cover so little that partitions waited; the earlier phase must
   now have started K segments since the last claim. K=2 gives most of the gain.

With these, a boundary after the transform costs nothing measurable at 3 threads and
0–3% at 1 thread; other boundaries cost up to 19% at 3 threads. No boundary is yet
faster than none, so none is on by default. Memory is bounded but higher (nfd on ko:
82 MB with a boundary after the transform against 52 MB; up to 384 MB with a
boundary after the filter, from the 100-segment buffers; `--phase-segment-limit=16`
brings it down to about 77 MB).

**Lessons.** Run the phase-boundary tests with `-VerifyIR`, which would have
reported the invalid IR when `-focus-layers` was added; `-regalloc=basic` and
`--backend-optimization-level=none` only hid it. `QA/focus/issue26_regalloc_repro.sh`
runs the three tools with and without `-focus-layers=focus` on fresh object caches.
Waits in the partition-jump path appear in the cycle counter as pipeline overhead of
the phase's first kernel; `sample` and lldb (spin loops on a kernel's segment lock)
found them.

### Draining a backlog: the segment stride cap

A focused stage can hold back the whole pipeline after it. The kernels of the
focused stream run only on full strides, and reintegration cannot pass the first
focused item not yet processed. When the work is sparse, everything after the
focused stage waits until a stride fills or the input ends (§9).

A partition root whose inputs are not all constant has no limit per segment
(`no_static_max` in `determineNumOfLinearStrides`). So when the backlog is
released, one segment takes all of it. One thread carries millions of items
through every later partition, while the next segment brings those kernels
nothing and the other threads wait. This is the problem fix 3 above solves for
later phases, here without phase boundaries.

`--max-segment-strides-factor=K` (default 4; 0 turns it off) gives every such
root a limit: K × the segment's strides × the root's repetition count
(`StrideStepLength`). A root that reaches its limit is not in its final segment,
and it does not loop back for the input it leaves. The rest goes to later
segment numbers, which other threads take. So the drain is pipelined across
threads, and a state-free kernel can run several chunks at once.

Exempt from the cap:

- roots whose inputs are all constant, which already have a limit
- internally synchronized kernels and optimization branches
- nested pipelines and `--dynamic-multithreading`

K is compiled into the pipeline and is part of its signature (`+MSF`).

Measured 2026-12-11 at 4 threads, on the 20 MB corpora of
`QA/xlit/TestData/corpora`. Times are wall time minus startup; the outputs
were identical in every run.

- **`Hani-Latn` on nat-zh:** 0.68 s uncapped, 0.31 s at K = 4.
  - The largest per-segment item count after reintegration fell from 23.6 M
    to 262 K.
  - All cycles fell from 57.2 M to 26.4 M. The waits charged to the NFC focus
    and placement kernels, 55% of all cycles uncapped, are gone.
- **`Greek-Latin` on nat-el:** 0.97 s uncapped, 0.27 s at K = 4. Four threads
  were 1.06 times faster than one; with the cap they are 3.4 times faster.
- **`Latin-ASCII` on nat-vi:** 0.11 s uncapped, 0.08 s at K = 4.
- **The backlog is general.** Uncapped, 40–77% of the roots' strides ran after
  the source's last segment, on all three corpora.
- **Choice of K.** K from 1 to 8 gives the same times on nat-zh. K = 1 holds
  back the run kernels of the dense corpora (`RunStarts`, `PopCountB128`):
  their real rate exceeds the dataflow estimate, and 8.5–12.5% of their strides
  were pushed past the end of the input. K = 2 and K = 4 hold back nothing, so
  the default of 4 leaves a margin.

**Widening the work instead was tried and dropped.** An earlier "focus flush"
(not the ballast flush below) extended the work mask over unchanged text at
fixed intervals, so that the focused strides would complete.

- It reduced the burst on nat-zh but did not remove it: the end of each
  extension was itself left unprocessed, and reintegration needs it.
- It added nothing on top of the cap.
- On its own, it made nat-el 64% slower, because on dense text it only adds
  work.

Two other approaches were rejected without a prototype:

- **Synthetic filler** in the focused stream would have to survive the
  transform and be found again after a transform that changes lengths.
- **Partial strides** in mid-stream would break the block-aligned processed
  counts and the carries of Pablo kernels.

### Flushing a sparse focused stage: `-focus-flush-MiB`

The stride cap spreads the drain but does not remove the hold-back.
`-focus-flush-MiB=N` (by default 1 for the `nfc` tool and xlit's Any-NFC, off elsewhere) removes most of it for NFD and NFC by
completing the focused stages' strides with *ballast*, text that goes through the
transform and is then dropped.

- **When.** `FlushWindowKernel` watches the work mask. At the start of each
  interval of N MiB of source (N × 2^20 bytes: `-focus-flush-MiB=4` is an interval
  of 4194304 bytes), it flushes if work has come since the last flush and the
  interval before held fewer than `-focus-flush-threshold` work bytes (65536).
  Denser work fills the strides by itself.
- **What.** The flush takes whole blocks from the interval's start until they hold
  `-focus-flush-chars` characters outside the work (2560: the 2048-item stride of
  the compress and expand kernels in the 21-bit domain, plus lookahead).
  `BallastKernel` keeps their bytes outside the work, trimmed to whole UTF-8
  characters, and they join the work mask for the filter only.
- **Why the transform needs no change.** The ballast holds only characters
  outside the work: starters of ccc 0 that neither decompose nor compose with
  anything, the same property that lets the work regions sit next to each other
  in the focused stream. The transform leaves the ballast as it is.
- **Removal.** A mask of the work over the focused stream is carried through the
  transform: for NFC, `ExpandFilter` of `NFC_Transform`'s expansion mask
  (`ExpansionMaskOut`, with room inserted only within the work), which also gives
  the valid mask of the work alone for placement; for NFD, the placement of the work
  over the source (`ComputeWorkPlacement`), which also places the work with its
  ballast, as only the work has insertions and deletions: the first placement
  filtered by the second. `RunFilter` (bit reintegration:
  FilterByMask) removes the ballast from the transformed bytes. Placement and the
  unchanged bytes use the original work mask, so the output is the same.

Unlike the earlier "focus flush" above, the ballast is not needed by reintegration, so
its own tail held back in the focused stages delays nothing after them.

Measured 2026-12-24 on a 4-core Intel Xeon (2.3 GHz, AVX-512), 100 MB inputs,
best of 7 with interleaved runs; outputs identical:

- **nfc on Chinese** (`zhwikibooks` ×5): 0.442 s → 0.366 s at 1 thread, 0.353 s →
  0.303 s at 4 (interval 4 MiB); peak RSS 633 MB → 307 MB. On 20 MB, the share of
  the output produced after the source's last segment fell from 66.2% to 15.4%,
  and the unchanged-byte `RunFilter` from 338 M to 69 M cycles, as its buffer no
  longer grows.
- **nfc on dense text** (generated German-, Vietnamese- and Korean-like text):
  within noise (±3–8%).
- **nfd on Chinese:** peak RSS 223 MB → 110 MB, time unchanged. On dense text it
  is 7–33% slower, from the second placement over the focused stream; filtering
  the source placement's insertion and deletion counts into the focused stream
  would make it cheaper.
- An interval of 1 MiB measured about the same as 4 MiB.

Measured the same day on an Apple M3 (4 performance cores), inputs of 92–113 MB
(Wikibooks files repeated or cut), output to `/dev/null`, best of 7 (nfc) or 5
(nfd) with interleaved runs. The outputs are identical with the flush off, at
1 MiB and at 4 MiB, and equal ICU's (for nfc of decomposed text, where uconv
differs, Python `unicodedata`'s):

- **nfc on Chinese, Japanese, Korean, Vietnamese and German:** 1–2% slower at 1
  thread, 2–8% faster at 4 (Chinese at 4 MiB: 249 → 254 ms and 165 → 156 ms).
  Peak memory footprint at 4 threads 503–578 MB → 242–330 MB (1 MiB).
- **nfc on Arabic, Thai and fully decomposed Korean and Vietnamese:** from no
  change to 4% slower, with no memory gain.
- **Delivery (nfc, Chinese, 1 thread, to a pipe):** 22% of the output had arrived
  at 90% of the run time without the flush, 82% with it. The first output comes no
  sooner (about 60 ms).
- **nfd:** slower on every input, 3–10% on most and 19–24% on Korean; its footprint
  is only 28–56 MB without the flush.
- **Interval:** 1 MiB is as fast as 4 MiB and usually needs less memory for nfc.
- **Costs (1 thread, 4 MiB):** the added kernels take about 15 ms per 100 MB
  whether or not a flush happens, 8–9 ms of it in the FilterByMask of the work mask
  by the padded mask. On Chinese nfc the unchanged-byte `RunFilter` saves only
  6.5 ms (13.2 → 6.7 ms). On Korean nfd the second placement costs about 190 ms.

`FilterByMask` of bit streams (`StreamCompressKernel`) has since been given a path for
strides whose mask is empty, as nearly all are here. The FilterByMask of the work mask
fell from 8.8 to 0.3 ms per 100 MB on Chinese nfc; on Korean nfd, whose work is in
nearly every stride, it still takes 8.0 ms. Measured again on the M3, against the flush
off (best of 5 for nfc, 3 for nfd):

- **nfc on Chinese, Japanese, Korean and German:** 1–3% faster at 1 thread, 6–11%
  faster at 4; Arabic is 1–3% slower. The memory is as before.
- **nfd:** still slower: 5–7% on Chinese and German, 20–23% on Korean.

So the `nfc` tool flushes by default, once per MiB (as fast as once per 4 MiB, with
less memory); `-focus-flush-MiB=0` turns it off.

**nfd with one placement (2027-01-01).** Until then NFD computed the placement a
second time, over the focused stream, to mark the work in the output. Now the one
over the source also carries the mask of the work with its ballast. Measured on the
M3 on the 17 natural texts (`nat-*`) of `QA/xlit/TestData/corpora`, each repeated to
100 MB, output to `/dev/null`, best of 7 interleaved runs, 1 MiB against off; the
outputs are identical on all of them:

| | 1 thread | 4 threads |
|---|---|---|
| total of the 17 texts | 6.37 → 6.65 s (4.4% slower) | 2.26 → 2.45 s (8.5% slower) |
| Korean | 1.3% slower | 7.6% slower |
| the other 16 | 2–8% slower | 2–14% slower |

- The cost no longer grows with the work: 7–24 ms per 100 MB at 1 thread on every text.
  On Chinese, two thirds of the added cycles are those of the kernels that find the
  ballast (`FocusBallast` alone over a third), and the rest mostly those of the added
  filter, run starts and popcounts.
- The peak memory fell on English (371 → 341 MB at 1 thread) and Indonesian (94 →
  73 MB), and hardly changed on the others.
- xlit's Any-NFD is the same: 4.3% slower at 1 thread and 8.8% at 4 over Chinese,
  Korean, German, Arabic and Japanese (best of 5).

No text gains, so the flush stays off by default for nfd and Any-NFD.

xlit's normal forms, measured the same way in 2026-12 (1 MiB against off, best of 5;
identical outputs; Any-NFD with the second placement):

| form | text | 1 thread | 4 threads | peak footprint |
|---|---|---|---|---|
| Any-NFC | Chinese, Japanese, Korean, German | 2–4% faster | 4–6% faster | 244–289 → 59–119 MB |
| Any-NFC | Arabic | 6% slower | 4% slower | 53–57 → 43–49 MB |
| Any-NFKC | Chinese | 2% faster | 3% faster | 231–269 → 65–68 MB |
| Any-NFKC | Japanese, Korean, German, Arabic | 2–4% slower | 3–4% slower | little change |
| Any-NFD | Chinese, Japanese, German, Arabic | 6–8% slower | 4–7% slower | little or no gain |
| Any-NFD | Korean | 23% slower | 22% slower | no gain |

So xlit flushes by default for Any-NFC given as the whole transform, and not for the
other forms or for NFC within a rule transform (Any-Accents on German: 5–8% slower;
on Chinese the time is unchanged, with much less memory). Of Any-NFKC only the NFC
stage can flush; Any-NFKD, Any-FCC and Any-FCD do not flush at all.

The flush applies to `FocusedTransform::build` for NFD and NFC; NFKD and the
masked routes (`NFD_Masked`, `NFC_Masked`) do not flush.

## 7. Performance

Measured on an Apple M1 at up to 3 threads, best of 5 with a warm object cache,
October–November 2026, on 50 MB inputs cut from Wikibooks dumps (de, ja, vi, ko and
their NFD forms; `ascii` is de without its non-ASCII bytes). *Work density* is the
size of the focused stream as a share of the input; *ceiling* is the
single-threaded time divided by that of the largest serialized kernel, the most any
number of threads could gain.

- **Focus pays at low density and loses at high density.** nfd on de (2% work)
  is 1.9× faster than `-NoFocus` at 3 threads (2.6× at 1); on ko (64%) it is
  26–40% slower, because focus, filter, placement and reintegration cost more than
  the transform work they avoid. nfc has no input where whole-text processing wins
  (on ko.nfd, 76% work, `-NoFocus` is 19% slower). Focused nfkd is 52% faster than
  `-NoFocus` on de and 26% slower on ko.
- **Run-based filter and reintegration** (the defaults on ARM; on x86-64
  reintegration is by basis bits, which is quicker there:
  `working/spread-by-mask.md`) cut nfd's time by 18–42%
  at 3 threads on sparse text (40% at 1 thread) and nfc's by 13–16%. On vi (20%
  work, short runs) byte replacement is 9% faster than run merging, since a
  `memcpy` per short run costs more than merging per pack. Around 76% density
  (nfc on ko.nfd) bit or byte filtering wins by about 4%.
- **`-unmodified-filter=run`** doubles the scaling ceiling at low density (nfc on
  de: 4× to 10×) at equal wall time; the byte FilterByMask of the unchanged bytes was
  the largest serialized kernel.
- **`-fill-run-gaps`** brings no gain with run kernels: merging regions saves
  little once runs are copied with `memcpy`, and the extra bytes go through the
  transform.
- **What is left at low density** is placement and focus: about half of nfd's time
  on de, and their stateful kernels bound scaling at about 14–20×. In nfc,
  placement is 27–35%, mostly the initial insertion over the whole source, done only
  to compute the placement mask.
- **Masks** cost nothing measurable. For NFC, focus is faster than in place at both
  densities in UTF-8; the focused 21-bit route matches or beats the route through
  UTF-8 on every text measured. NFD and NFKD take 0.04–0.07 s on 10 MB at 4
  threads in every route.

`QA/focus_baseline.py` runs the tools over inputs and configurations, checks every
output against the 1-thread default, and records wall and system time, peak RSS
and stage tables (`--layers` adds phase-boundary settings). `QA/stage_report.py`
sums a cycle-counter report by stage and computes the ceiling from
`--PrintPipelineGraph`; `QA/phase_segments.py` summarizes
`-TraceStridesPerSegment` per phase. Timed runs must not use
`subprocess.run(..., timeout=)`, which polls with sleeps of up to 50 ms and rounds
every time up.

## 8. Testing

- `normalization_test` (ctest, under 2 s): the focus modes of nfd, nfc and nfkd on
  `QA/focus/focus_modes_test.py`'s generated text, at 3 threads with
  `--segment-size=1024` so that segment boundaries fall inside work regions,
  against Python's `unicodedata`; the masked, 21-bit and multistage cases; and
  `QA/nfc/TestFiles/composition_regressions` (overridable primaries with several
  marks, chains of compositions, singletons with the marks of their canonical
  character), also with `--u21`.
- `make nfd_test` and `make nfc_test`: the fuller conformance tests.
- xlit: `xlit_nfd_ordering_test` and `xlit_unobserved_normalization_test`, and
  the CLDR test data of the transforms that normalize under a filter.
- References: Python's `unicodedata` for the unmasked forms; for masks, the
  reference normal form of each run of the mask with the other characters
  unchanged (what barrier substitution computes). Useful masks: everything but the
  class-220 marks, everything but the Latin capitals, everything but the Hangul V
  jamo, a pseudo-random 60% of the code points, and everything.
- Inputs that found errors: NFC of every code point (in lines of 64), every short
  and long composition with a second mark in both orders, random sequences of the
  composing characters, and NormalizationTest.txt.

## 9. Open work

- **Choose focus adaptively,** per segment or block of segments, by measured
  density or run count: run filter and merge up to about 6% work, byte replacement
  around 20%, no focus above 40–60% (nfd, nfkd). A hybrid merge that copies long
  runs with `memcpy` and merges short ones per pack would remove the regression at
  middle density on its own.
- **Cheaper placement:** for nfc, compute the insertion BixNum only within the work
  regions instead of over the whole source; for nfd, derive placement from the
  transform's per-region output lengths, or run it as a separate task.
- **Phase boundaries:** measure all inputs, boundaries and ceilings on mains power
  (`QA/focus_baseline.py --layers`), the memory/time trade-off of
  `--phase-segment-limit`, and icgrep's timing with its own phase boundaries (now
  under the claim rules). Releasing skipped partitions without waiting for the
  previous segment needs a different lock protocol (a per-kernel record of skipped
  segments); it matters with more threads. Thread allocation per layer is the next
  phase of this work.
- **Canonical ordering on the UTF-8 bytes in the library's NFC and NFD.** xlit's
  restricted NFD steps already sort UTF-8 bytes (`UTF8_MarkKeys`, §5). The
  library's UTF-8 routes still decode to 21-bit code points, sort with `SortRuns`
  and re-encode. NFC sorted UTF-8 bytes once, from `71986112d` (2025-07) until
  `3ec81e748` (2026-10-08), with a bitonic sort in 32-byte instances: a multibyte
  mark crossing an instance boundary was torn apart (invalid UTF-8, e.g. `a`
  followed by 10 × U+08E4 and U+08E3), and the bitonic network was wrong for runs
  whose length is not a power of 2. `SortRuns` now completes runs longer than its
  network with the sequential `SeqRunSort`, so the instance-boundary problem is
  gone, and xlit's keys show the way: every byte of a character carries its key.
  Runs are 2–4 times longer in bytes, so the byte sort needs its own number of
  parallel steps (`--parallel-sort-steps` is 2, for characters): choose 3 or 4 by
  the run lengths after composition on mark-heavy text, and measure it against the
  decode, sort and encode it would replace.
- **An auxiliary-stream facility** in `FocusedTransform` (streams filtered,
  transformed and reintegrated with the basis), to replace the masks that
  `NFC_Masked` and `NFD_Masked` carry themselves.
- **Retire** `scripts/UCD/nfc_generator.py` and xlit's barrier substitution
  (`--masked-normalization`, `--u21-nfc`).
- The cycle counter reports waits in the partition-jump path as pipeline overhead
  of a phase's first kernel; a separate figure would make them visible.
- **The hold-back of a sparse focused stage** remains where the flush is off (§6):
  nfd, NFKD, the masked routes and normalization within rule transforms. It costs
  time and memory, and changes no output. The kernels of the focused stream run only
  on full strides (128 or 512 items, plus lookahead), and reintegration cannot pass
  the first focused item not yet processed. When the work is sparse, everything after
  the focused stage waits until a stride fills or the input ends. The stride cap makes
  that drain parallel, but the buffers in front of the focused stage still grow to
  the whole input (about 20 M items on nat-zh).
  - *Reproduction*, from a build directory: `xlit Hani-Latn
    ../QA/xlit/TestData/corpora/nat-zh.txt -TraceProducedItemCounts -thread-num=4`
    (the corpora are not in the repository: `QA/xlit/TestData/xlit_corpora.py` makes
    them). Only 762 of its 20 MB need NFD work. `streamMerge1:64_1:1` produces
    nothing in 1095 of 1541 segments, and 85% of its output comes after the source's
    last segment (2027-01-01, build23).
  - *Dense texts* too: uncapped, 77% of the strides of the partition roots run after
    the source ends for `Greek-Latin` on nat-el, and 40% for `Latin-ASCII` on nat-vi.
  - *A flush for nfd* no longer needs a second placement, but still loses 4–9% in
    total. It would first have to find the ballast for much less: for example skip
    `FocusBallast` where there is no window (a Pablo `If`): at best a third of the
    cost, for nfc too.
- **The next bottleneck after the cap:** on nat-zh, the first character-class
  kernel after NFC reintegration (not state-free) has 49.5% of all cycles,
  more than half of it other threads queuing for it.
- **`-focus-layers` has no effect on `NFD_Masked` and `NFC_Masked`.** They
  call the stages directly, and only `FocusedTransform::build` inserts the
  boundaries.
