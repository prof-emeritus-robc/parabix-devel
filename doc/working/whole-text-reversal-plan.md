# Plan: whole-text reversal for arbitrary lookaheads, with prefiltering

Working plan (2026-12-24; steps 1 to 3 are done, and step 4 in part, see §6). When the work is done, fold what remains true into
`re-modes.md` §4–5 and §10–11 and `pxre.md` §1 and §4, then remove this file.

## 1. The problem

A lookahead with no forward strategy (`foo(?![a-z]*bar)`, `x(?=(?:ab|c)+d)`) is
matched by reversal (`re-modes.md` §5):
- `RE_PipelineBuilder::reversedStarts` reverses each region in place
  (`kernel::RegionReversal`);
- it matches the reversed body there;
- it reverses the ends back, and they become an `LArev_` external that marks
  where the lookahead holds.

The same function also serves MatchStarts strategy 10.

This has two limits:

1. **Region limit.** `RegionReversal` looks ahead `--reverse-region-limit`
   positions (default 1000), and a longer region is a fatal run-time error.
   As a result:
   - long lines fail;
   - `-z` records and grepcsv fields fail when long;
   - xlit turns reversal off (`RE_ModeOptions::reversal = false`), because a
     text without `--lines` is one region;
   - the barriers of characters no class can match (`reversalBarriers`) only
     soften the limit.
2. **Cost.** `parabix_reverse_regions` moved one bit at a time (before step 1). Its
   fixed cost dominated the reversal pipelines (about 6,100 thousand cycles per kernel
   plus 830 per stream on 65 MB, `re-modes.md` §7). Every position of every
   region is reversed, even where no match of the RE can test the lookahead.

The plan has two parts:
- **Whole-text reversal (W)** removes limit 1: the text is reversed as a whole,
  in passes run one after another, with no length bound.
- **Prefiltering (F)** removes most of cost 2: first match the RE with its
  hard lookaheads replaced by simple constraints, then reverse only the
  windows of text that a real match could need.

F is useful alone, with region reversal. Its limit then applies to windows,
not lines. Combined with W, it also bounds W's memory by the size of the
windows. This is the scheme of Mamouras & Chattopadhyay (POPL 2024): a
right-to-left pass computes the truth of each lookahead at each position for
the forward pass. Here it is done in bit streams, and the pass is skipped
where it cannot matter.

## 2. Facts the design rests on

- **No whole-input barrier inside one pipeline.** Phases interleave segment by
  segment (`normalization.md` §6). The file-backed buffers for streams that
  cross a phase boundary (`FdBackedDynamicBuffer`, `buffer_analysis.cpp`) and
  `PHASES_RUN_TO_COMPLETION` are compiled out (`DISABLE_FD_BACKED_BUFFERS` in
  `lib/kernel/pipeline/compiler/config.h`). A kernel cannot read its input
  from the far end.
- **Staged pipelines work today.** `tools/transcoders/nfd.cpp` chains
  pipelines with `Output<streamset_t>(…, ReturnedBuffer(1))` outputs, and
  `MemorySourceKernel` (with `inPlace`) reads a caller's buffer without
  copying. `EmitMatchesEngine` already runs the grep pipeline over memory, and
  `doGrep` already rereads a file for `--input-errors=abort`.
- **Regions keep their places in the current reversal.** The backward pass
  uses the forward `mMatchStarts` and `mMatchFollows`. Whole-text reversal
  moves them: region `[s, f)` of a text of N positions becomes
  `[N − f, N − s)`. So the backward pass needs streams of its own (§3.3).

## 3. Part W: whole-text reversal

### 3.1 Reversal as passes

Each reversal becomes a sequence of pipelines, run one after another over the
same input in memory:

| Pass | Direction | Computes | Kept |
|---|---|---|---|
| F0 (forward) | forward | the streams the backward pass reads | the **stash** S: k streams over N′ positions |
| B (backward) | reversed | the ends of the reversed bodies of every reversed lookahead of the RE | one stream per lookahead, in reversed order, N′/8 bytes each |
| F (main) | forward | the pipeline as now; each `LArev_` external read from B's output | — |

F0 computes the following, as `reversedStarts` now gathers into
`forwardStreams` for its one `RegionReversal`:
- the character basis: the multiplexed codes, or 21 bits;
- the region start and follow marks;
- the ends of the lookbehinds matched forward (`LBfwd_`);
- the forward `\b{g}`/`\b{w}` streams, shifted back by one.

**Nesting.** The reversed RE turns the lookaheads inside a body into
lookbehinds, which are cheap. It turns the lookbehinds inside a body into
lookaheads, which F0 computes forward. An `LBfwd_` that itself contains a
reversed lookahead needs a backward pass before F0. In general, the passes
alternate direction once per alternation of lookahead and lookbehind nesting
that has no forward strategy. The planner (§3.5) builds the list of passes
recursively. Depth 1 (F0, B, F) covers every current test.

### 3.2 Reading a stash reversed: `ReversedStashSource`

**Implemented** (`include/kernel/streamutils/reversed_stash.h`, test
`tests/test_reversed_stash.cpp`; used by icgrep, §6 step 2).
`ReversedStashSource` is a source kernel. Its scalar inputs are the stash
pointer and the number of positions N′; the stream count k and the order of
the stash are fixed when the kernel is built. It is generated in LLVM IR with
the IDISA builder, so that each target can use its own native instructions.

- `StashOrder::Text`: pass B reads F0's stash; M positions are produced.
- `StashOrder::Reversed`: pass F reads B's output, and gets its N′ positions
  in forward order.

**Alignment by padding.** The stash is written padded to M = N′ rounded up to
the block width BW, and reversal maps p ↦ M − 1 − p. Output block b of
stream j is then the reversal of input block (M/BW − 1 − b) of stream j. No
block straddles two input blocks, so there is no funnel shift by N′ mod BW.

The M − N′ padding positions come first in the reversed text:
- the kernel makes them 0 in every stream, whatever the stash has after
  position N′, so F0 need not clear the end of its last block. They lie before
  the first reversed region start, so no region holds them;
- reversing B's result back puts them at the end; the kernel's produced
  count stops at N′, and the rest of the last block is 0.

A `Reversed` stash is read as M positions. A bit that B has at position M (its
text is extended by one, §3.3) is not read: B must place its result within the
M positions.

This requires explicit region marks, which every reversal client has: a text
without regions gets one region (§3.3).

**One block, reversed.** Position i is bit i of the block, little-endian, so
reversing a block of BW positions takes three steps:

1. reverse the bits within each byte: `simd_bitreverse(8, …)`;
2. reverse the order of the bytes across the whole vector: a constant
   `shufflevector`, or a 64-bit field reversal (`simd_bitreverse(64, …)` per
   field, then a constant reversal of the field order);
3. take the blocks in reverse order. This is address arithmetic: block
   (nb − 1 − b), stream j, at `base + ((nb − 1 − b)·k + j)·BW/8`.

**Native operations by target:**

| Target | Bits within bytes | Bytes across the vector |
|---|---|---|
| AArch64 NEON | `rbit.16b` (`llvm.bitreverse.v16i8`) | `rev64` + `ext` |
| x86 with GFNI (Ice Lake and later, Zen 4) | `gf2p8affineqb` with matrix `0x8040201008040201`, one instruction at 128, 256 and 512 bits | as below |
| SSSE3 / AVX2 | `pshufb` nibble table (two lookups, a shift, an or) | `pshufb` within 128-bit lanes + `vpermq` to swap the lanes |
| AVX-512 VBMI | as above (GFNI if present) | `vpermb`, one instruction |
| AVX-512 without VBMI | as above | `vpermq` + in-lane `pshufb` |

A C++ compiler can reach these only through intrinsics for one target. IDISA
picks them per target from one kernel definition.

**Shape of the kernel:**
- A `SegmentOrientedKernel` with no stream inputs, a `FixedRate` output in a
  buffer of the pipeline, and a stride of one block. The stash is read through
  the pointer scalar, at any alignment.
- It sets its produced count and terminates at the end of the stash.
- Its name encodes k and the order, as the object cache requires.
- Each output block depends only on its address, so the kernel could be data
  parallel (difficulty 6).

**Difficulties:**

1. **Native bit reversal in IDISA** (branch `IDISA-reversal`):
   - The x86 builders override `simd_bitreverse` (`x86_simd_bitreverse`):
     - at fw 8 with GFNI, `vgf2p8affineqb` with the matrix
       0x8040201008040201, in the widths of the builder's instruction set;
     - otherwise, from SSSE3 on, LLVM's `bitreverse` of bytes, which LLVM
       (16 to 23) lowers to two `pshufb` nibble lookups, or to GFNI when the
       target has it.
   - The ARM builder already used `llvm.bitreverse` (`rbit`, `rev`) for
     fw 8–64 at 128 bits; it now does so for any multiple of 128 bits.
   - Wider fields keep the generic constant byte shuffle. LLVM 23 lowers it
     to `vpshufb`+`vpermq` (AVX2), `vpshufb`+`vshufi64x2` (AVX512-BW), or
     `vpermb` (AVX512-VBMI), so no IDISA override is needed.
2. **GFNI recognized.** `Feature::GFNI` is in the toolchain and IDISA feature
   sets and is set from the host's `gfni`.
   - `--cpu-features` used to reach only the default block size. The IDISA
     builders and the JIT target took the host's features, so the suite's
     `sse2` mode, and any `-gfni` mode, did not change the generated code.
   - Both backends now apply `--cpu-features` (`ApplyCPUFeatureOptions`) to
     the target and to the builder. With the option given, cache entries get
     a prefix of their own (`cpu-…_`).
   - The test modes are in `scripts/idisa_suite/config-demo.yaml`
     (`*-nogfni`, `avx-512-novbmi`). x86 is to be tested on the Linux
     machine.
3. **Cross-lane byte reversal on AVX2** is handled by LLVM's lowering of the
   constant shuffle (difficulty 1), not by `mvmd_shuffle`.
4. **Block width varies by target and by `-BlockSize`** (settled). The padding
   M, the block addresses and the stash layout all depend on BW. F0 and B are
   built in the same process with the same BW, so they agree, and the IDISA
   builder's name in the cache key keeps the kernels of different BWs apart.
5. **The stash's memory layout** (settled for N′ > 0). A `ReturnedBuffer`
   output is linear, with block 0 at the base and k streams per block in turn,
   and is readable to the end of its last block: the test writes a stash with
   one pipeline, reverses it with a second and restores it with a third. For
   an empty text, `-EnableAsserts` reports a write by `S2PKernel` to a
   returned buffer of capacity 0. Guard Malloc finds no overrun, but the
   client should skip the passes for an empty input.
6. **Data parallelism.** The kernel is a pure function of block addresses, so
   segments could be reversed by several threads.
   - Declaring a source kernel stateless needs care: the BPE pretokenizer bug
     was a race between thread-local streams and a state-free kernel
     (`isKernelStateFree`).
   - Keep it serial until a multithreaded test compares outputs.
7. **Gains are bounded by memory bandwidth.** Each block is a handful of
   vector operations against a load and a store of BW·k bits. Any SIMD form
   is limited by bandwidth, so the native instructions (GFNI, `vpermb`,
   `rbit`) are a second-order gain over a generic SIMD form. The first-order
   gain is block-at-a-time over bit-at-a-time. Measuring them needs
   permission (testing policy), with the outputs compared (`cmp`) in the same
   runs.
8. **Unpadded inputs.** For a stash that cannot be padded (a client's
   buffer), output block b straddles two input blocks. It needs a funnel
   shift by r = N′ mod BW:
   - `mvmd_dsll(64, …, r/64)` for whole fields;
   - 64-bit shifts with the bits carried from the neighbouring field for
     r mod 64.

   r is a run-time scalar, so these are variable shifts: two or three more
   operations per block. Plan for it, but build the padded case first.
9. **Region reversal is harder.** The per-region `RegionReversal` (§6, step 1)
   reverses unaligned spans of every length, each with its own shift. The
   block method fits it only for regions of a block or more, with the
   remainder by masked funnel shifts. Step 1 rewrites it word-at-a-time in C
   first; an IDISA version is a later option.

**Tests.** `test_reversed_stash` compares both orders with a reference that
reverses bit by bit, for k = 1, 3, 8 and 21 and lengths about the boundaries of
blocks and segments (0 included), with random bits in the padding, and checks
the three passes of difficulty 5. It passes on the M3 at blocks of 64 to 512
positions. On x86, run it with `--cpu-features=-gfni` as well. If difficulty 6
is ever lifted, add `-thread-num=4`.

### 3.3 Regions, anchors and the end of the text after reversal

R is the reversal map, p ↦ M − 1 − p (M is N′ padded to a whole block, §3.2), and Adv is an advance by one position.
For any start and follow streams:
- **reversed starts** = Adv(R(follows)): the reversed region begins just after
  the reversed position of its follow;
- **reversed follows** = Adv(R(starts)): the reversed position of s − 1, the
  previous region's follow. The first region of the text (s = 0) gets its
  follow at M, one past the padded text. The backward pass therefore extends its
  text by one position (`ExtendByOne`), as the backward pass without regions
  already does.

This also handles CRLF and other two-position separators, because starts and
follows are reversed independently.

**Anchors.** `^` and `$` of the reversed RE are the reversed region starts and
follows, so `ForwardAnchorMarks`, `ReversedAnchors` and the `^rev`/`$rev`
externals are not needed for whole-text reversal. They exist because barriers
divide lines. Whole-text reversal needs no barriers. The exception is the
filtered variant of §4.4, which keeps `$rev`.

The streams that depend on context are computed forward over the original text
and reversed with the stash, never recomputed over reversed text:
- `LBfwd_` ends;
- `\b{g}` and `\b{w}` streams;
- property and boundary externals.

Their offsets stay as `reversedStarts` handles them now.

### 3.4 Memory

The stash costs k bits per position. Some figures for a text of N characters:

| Stash | Bits per position | 1 GB of text |
|---|---|---|
| multiplexed codes (k ≤ 8, usually 2–4), plus starts and follows | about 5 | 625 MB |
| 21-bit basis, plus starts and follows | 23 | 2.9 GB |
| B's result | 1 per reversed lookahead | 125 MB each |

This is why part F matters (§4.5). The input is held in memory for all the
passes: mmap for files, and a read into an `AlignedFileBuffer` for pipes.

Proposed: `--whole-text-reversal-limit=<bytes>` (default: a fraction of
physical memory) refuses an input whose stash would exceed it, with an error
that names the option.

### 3.5 Integration

**Planner.** `planReversalPasses(RE, RE_ModeOptions)` lists the passes and,
for each one:
- the bodies it matches;
- the stash streams it reads and writes.

It is computed from the RE after the mode passes, so the prepass pipelines and
the main pipeline agree. `RE_Plan` and `-ShowPlan` report it.

**`ReversalStages` object.** It is created by the client, compiles the prepass
pipelines with the client's driver, and runs them:
`stages.run(buffer, length)`. It owns the stash and result buffers between
runs, and frees them at the next run, as `MemorySourceKernel` does.

**Main pipeline.** With `RE_ModeOptions::reversalStages` set, `reversedStarts`
does not build the backward pass inline. It builds a `ReversedStashSource`
over the stage's result, whose pointer and length come in as input scalars of
the main pipeline. The `StartIndexed` external is added unchanged.

**icgrep.** `GrepEngine::grepCodeGen` compiles the stages when the plan needs
whole-text reversal. In that case the main pipeline reads the input with
`MemorySourceKernel` (`inPlace`) instead of `FDSourceKernel`, as
`EmitMatchesEngine` does. `doGrep` loads each input once, runs the stages,
then runs the main pipeline.

The prepass must compute the regions and basis exactly as the main pipeline
does:
- line breaks;
- `-z`;
- CRLF;
- `--input-errors` replacement.

So F0 is built by the same source-preparation code as `grepPipeline`, with a
flag that stops after the stash. It must not be a second copy of that code.

**Option.** `--reversal=region|whole|auto`:
- `region` is today's behaviour;
- `whole` uses W wherever the plan has reversal;
- `auto` is decided in §6, step 5.

xlit and grepcsv come later (§6, step 4).

## 4. Part F: prefiltering by the RE with simple lookaheads

### 4.1 Hard lookaheads and their relaxation

A lookahead is **hard** if its plan is `LookaheadStrategy::Reversal`. These
are exactly the ones `ReversedLookaheadNamer` names `LArev_`.

The **relaxed RE** Rx replaces each hard assertion by a simple one, chosen by
the polarity of the context the assertion occurs in. The polarity is negative
inside an odd number of negative lookarounds.

| Assertion | Positive context | Negative context |
|---|---|---|
| `(?=B)` | `(?=B↑)` | `(?=B↓)` |
| `(?!B)` | `(?!B↓)` | `(?!B↑)` |

Here B↑ ⊇ B and B↓ ⊆ B are approximations with forward strategies:

- **B↑, an over-approximation:** the longest prefix of B, in its main
  sequence, that has a forward strategy: a fixed-length prefix, the first
  character class, or a chain up to its first unsupported item. An
  alternation takes the union of its alternatives' approximations. If nothing
  applies, B↑ = ε, so the assertion is true.
- **B↓, an under-approximation:** the alternatives of B that have forward
  strategies. If none has one, B↓ = ∅, so the negative assertion is true.
  A later refinement replaces an unbounded `X*` in B by `X{0,k}` when that
  gives a forward strategy.

**Why it is sound.** The match ends of an RE are monotone in an assertion
stream that occurs positively, and antitone in one that occurs negatively.
Each relaxation moves the stream in the direction that can only add matches.
Therefore matches(RE) ⊆ matches(Rx) for *every* value of the hard streams. Two
consequences:

1. a region with no match of Rx has no match of the RE;
2. the value of a hard stream outside the windows of §4.2 cannot change the
   result, so spreading zeros there is correct for both senses. (A negative
   lookahead is stored positive and negated where it is read.)

### 4.2 Windows

A hard lookahead h is tested only at the positions Tₕ where the RE's marker
reaches it, which are positions inside candidate regions. Its body reads only
from a test position to the end of the region. More precisely, it reads up to
the first character its body cannot match: `reversalBarriers(B)` with
`matchableCodepoints`.

Window granularities, the first two from coarse to fine, then a combination:
- **F-regions:** the regions where Rx matches. Tₕ = every position of them.
- **F-windows:** Tₕ = the positions where the part of Rx before h matches (a
  lookbehind, compiled forward and cheap), ANDed with h's simple constraint
  B↑. The window of h is ∪ over t in Tₕ of [t, b(t)), where b(t) is the next
  barrier of B. This is `SpanUpTo(Tₕ, barriers of B)`, one kernel.
- **Union:** several hard lookaheads share one window mask M, the union of
  their windows, so that one filtered stash serves them all. Separate masks
  per lookahead are an option if measurement favours them.

### 4.3 Filtering and spreading back

1. `FilterByMask(M)` applies to the stash streams of §3.1, computed over the
   full text before filtering.
2. The backward pass runs over the filtered positions.
3. Its result is spread back with `SpreadByMask(M)`.

Each window is a region of the filtered text:
- **its starts** are the first positions of the runs of M;
- **its follows** are the positions after the runs. They are recomputed in
  the filtered space from a run-end mark filtered with the rest.

### 4.4 Anchors in filtered windows

A window's start is generally not the start of its region. So in the reversed
RE:
- `$rev` (the original `^` inside a body) must come from the true region-start
  marks, filtered with the stash. It is a zero-width external, as the
  existing `ReversedAnchorNamer` path makes it.
- `^rev` (the original `$`) is the window's end, which F-windows extend to the
  region's follow or to a barrier. At a barrier that is not a follow, `$`
  cannot hold. So `^rev` also comes from the filtered follow marks, not from
  the window's edge.

### 4.5 Combinations

| Reversal | Filter | Stream? | Memory | Limit |
|---|---|---|---|---|
| region | none | yes | bounded | region ≤ L (today) |
| region | F-windows | yes | bounded | window ≤ L |
| whole | none | no | k bits × N | none |
| whole | F-windows | no | k bits × windows (+ the input) | none |

The region-with-F-windows variant needs no staging. Everything stays in one
streaming pipeline (Rx, mask, filter, `RegionReversal`, spread). It is the
first deliverable (§6, step 1).

**Option:** `--reversal-filter=none|regions|windows` (default `windows`).

**Mask M in pass F.** Pass F needs M to spread B's result. It recomputes M
with the same kernels (object cache hits), rather than stashing N/8 more
bytes. Stashing is the fallback if recomputing is found to cost more.

## 5. Tests

These follow the testing policy: ≤ 2 min in the foreground, only the cases the
change touches, no speed runs without permission.

- **`region_reversal_test`:** the word-at-a-time kernel against the
  bit-at-a-time one, on random regions and stream counts, plus
  `ReversedStashSource` against a C++ reference reversal.
- **`reversed_lookahead_test` and `match_starts_test`:** each case under
  `--reversal=region`, `whole`, and each `--reversal-filter`. The results must
  agree at every position, as `multiplexed_engine_test` compares its two
  bases. Add new cases:
  - lines and `-z` records longer than 1000 characters, which fail today;
  - `^` and `$` inside bodies, which exercise §4.4;
  - nested lookbehinds in bodies (`LBfwd_`);
  - `\b{g}`/`\b{w}` in bodies;
  - a body whose barrier splits the window.
- **Relaxation unit tests** in `re_preconditions_test` style, with no pipeline:
  - the B↑ and B↓ chosen for each polarity;
  - Rx printed by `-ShowREs`;
  - a check that matches(RE) ⊆ matches(Rx) on random inputs.
- **greptest:** cases with `knownbug=` for long lines lose the attribute.
  Semantics are compared with `ggrep -P -c` where PCRE agrees: no lookbehinds
  of unbounded length.
- **Memory:** one background check of the stash size against §3.4 on a large
  file, only with permission.

## 6. Steps

1. **Word-at-a-time reversal and F-windows over region reversal.**
   - Rewrite `parabix_reverse_regions` to move whole words within regions
     (open work in `re-modes.md` §11).
   - Add the relaxation (§4.1), the window mask (§4.2), and filtering and
     spreading (§4.3–4.4).
   - All in one pipeline, with no staging. This removes the limit for every
     line whose windows fit it, and cuts reversal cost by the filtered
     fraction.

   **Done** (2026-12-24; `re-modes.md` §5), with these differences:
   - One mask per hard lookahead, not a union: each has its own barriers.
   - A window keeps its final barrier, so windows stay apart once filtered,
     and no run-end mark is needed.
   - All lookbehinds of a body are matched forward, and its window begins one
     position earlier, since filtering removes the characters before it.
   - The part of Rx before h is used for the ends of matches only; for other
     goals, B↑ alone gives the windows.
   - B↑ is the fixed-length prefix or first characters of each alternative, without
     chains.
   - **F-regions** (`--reversal-filter=regions`) are an alternative to the
     windows, not combined with them. The mask is: the unmatched follows of Rx,
     filtered by the follows, spread by the starts, and the regions of the
     others.
2. **Passes F0/B/F for icgrep.**
   - `planReversalPasses`, `ReversalStages` and `ReversedStashSource`;
   - reversed starts and follows, and the extension (§3.3);
   - inputs loaded once, with `MemorySourceKernel` in the main pipeline;
   - `--reversal=whole`, `--whole-text-reversal-limit`.

   **Done** (2026-12-24; `re-modes.md` §5), with these differences:
   - No separate planner: `ReversalStages::needed` reads the plan of the RE
     (`planRE`), and the forward pass records the lookaheads it stashes for,
     which the search looks up by name (one not recorded is matched by region
     reversal).
   - The stashes are written by a kernel (`StashSink`) rather than as
     `ReturnedBuffer` outputs, whose number of streams would have to be known
     before the pipeline is built, and which could not check the limit.
   - The text is extended by one position in both passes (§3.3), so that the
     follow of an unterminated last line, and the boundaries at both ends of the
     text, have positions.
   - Lookaheads in the RE of `-o`, `--colors` and `--replace` are served too; the
     other uses of reversal are those of step 4.
   - The limit is checked as the stash is written, for each stash.
   - `--reversal=auto` waits for step 5; the default is `region`.
3. **Whole-text reversal with F-windows:** the stash holds only the windows.

   **Done** (2026-12-24; `re-modes.md` §5), with these differences:
   - One mask for all the hard lookaheads (§4.2, union), since they share the
     stash; `--reversal-filter=regions` applies too.
   - The forward pass stashes the mask (N/8 bytes) rather than the search
     recomputing it (§4.3): the two cannot then differ, and the kernels of the
     tests are compiled and run once.
4. **Other users of reversal:**
   - starts by reversal (MatchStarts, for `-o`, `--colors`, `--replace`);
   - capture walks back (`re-modes.md` §6);
   - unbounded filtered repetitions `R{m,}` (§1.1);
   - grepcsv, where fields are long;
   - xlit, for texts without `--lines`, where reversal is now off;
   - nesting of more than one level (§3.1).

   **Done** (2026-12-24; `re-modes.md` §4–5):
   - `R{m,}`: no longer uses reversal at all. The reach back to a last occurrence
     is the lookahead of a star over the occurrences, which streams without a
     limit, for xlit too, and the spans of colouring are exact.
   - nesting: the backward pass has stages of its own.
   - grepcsv: `--reversal=whole` loads the input. This found that the region starts
     of a UTF-8 source with full Unicode indexing were made from the follows, as for
     lines, so that the columns not selected were searched too (fixed:
     `RE_context::separateRegions`).

   - capture walks back: no longer use reversal either. A step back over a maximal
     run of a class is a shift back by one position of an index (the positions not
     of the class, and the cursors, one per match), so there are no extra passes
     and no limit; also for xlit and on UTF-8 code units.

   **Open:**
   - starts by reversal: `-o`, `--colors` and `--replace` do not use them (they
     refuse such REs, or find partial spans), so there is no client to serve before
     a span strategy is made from them;
   - xlit: the text of a step is the result of the steps before it, so each step
     with a hard lookahead would divide the transform into passes.
5. **Defaults.** Measure across the corpora and settle `--reversal=auto` and
   the default filter. Per the adoption policy, a mode is not dropped because
   one configuration is slower; `auto` is decided on correctness and memory
   first. Then fold this plan into `re-modes.md` §5 and `pxre.md` §1 and §4:
   the region limit becomes a property of `--reversal=region` only.

## 7. Questions to settle

- **Pipes under `--reversal=whole`:** buffer all of stdin (up to the limit), or
  fall back to region reversal with F-windows? Proposed: buffer, since grep
  over a pipe with a hard lookahead fails today on long lines anyway.
- **Default for icgrep:** `region` with `windows` (streaming, bounded memory)
  or `whole` with `windows` (no limit)? Proposed: `whole` with `windows` for
  files and inputs under the limit, else `region` with `windows`. To be
  decided in step 5.
- **Run-to-completion phases instead of staging:** whether to revive them in
  the pipeline compiler (the file-backed buffers, a kernel that may address
  its whole input). That would allow W in one pipeline, but it is
  pipeline-compiler work with a history of subtle bugs (`normalization.md`
  §6). It is deferred unless staging proves awkward for xlit.
