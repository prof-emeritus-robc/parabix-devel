# Plan: flushing sparse focused regions

Status: plan, 2026-12-11. Nothing implemented yet.

## The problem

A focused transform (`doc/normalization.md` §1) compresses the work regions
of a text into a short focused stream and transforms that. The fixed-rate
kernels on the focused stream run only on full strides, each with its
lookahead, and reintegration cannot pass the first focused item not yet
transformed. When the work is sparse, the focused stream fills a stride only
every few megabytes, so everything after the transform waits, then runs in a
few segments at the end on one thread each. `doc/known-bugs.md` (xlit, "A
sparse focused stage holds back the rest of the pipeline") has the
reproduction: Hani-Latn on `QA/xlit/TestData/corpora/nat-zh.txt`.

Measured there (build23, `-TraceProducedItemCounts`, 1 thread):
- The NFD ordering stage has 762 focused bytes in 20 MB. They reach the
  focused stream at segments 184, 251, 388, 597, ….
- `s2p8` on the focused stream (stride 128) first produces at segment 251, and
  `UTF8_Decoder_LookAhead` (512 items) at 1077. The sort network finishes its
  only output at segments 1224–1231.
- `streamMerge1:64_1:1` (reintegration) produces nothing in 1056 of 1246
  segments, then 17 M items in segments 1228–1232. The buffers on the way grow
  to the whole input.
- At 4 threads `NFC_MaskStreams2` takes 30% of all cycles waiting, and 4
  threads are hardly faster than 1.

The filter and reintegration kernels are not the cause. `streamCompress`
emits its items in the segment it finds them, and the expansion kernels
consume compressed data at `PopcountOf` rates. Only the fixed-rate kernels
inside the transform hold data back.

## Approaches considered

**A. Partial strides in the pipeline compiler.** Let a kernel on a compressed
stream run a partial stride at the end of a segment, as it does at the end of
the input. Rejected: a Pablo kernel's processed count must stay block-aligned
except at its final invocation, and its carries assume the next call starts
at a stride boundary. Masked partial strides mid-stream would need every
kernel to restart within a block. This touches the core of the pipeline
compiler and every kernel kind.

**B. Synthetic fill in the focused stream.** At each flush point, insert
filler items into the focused stream so every stride completes, then remove
them before reintegration. Rejected as the first choice:
- The filler must survive the transform unchanged.
- The filler must be identifiable after the transform, which changes lengths
  (NFD expands, NFC deletes). A byte value is not reliable: any value
  that is safe for the decoders can also occur in the work.
- Carrying a filler mask through every transform means changing each
  transform.
- Placement after the transform (NFC's valid mask) would also have to skip the
  filler.

**C. Phase boundary before reintegration.** Tried on 2026-12-11 with
`-focus-layers=transform`, with no effect: `NFD_Masked` and `NFC_Masked` call
the stages directly, and only `FocusedTransform::build` inserts boundaries.
Wired in, it would only move the wait: phase 1 holds back exactly as before,
and phase 2 cannot pass the first focused byte.

**D. Widen the work at flush points (recommended).** At each flush point,
extend the work mask over the following unchanged characters, enough to
complete every stride of the transform. The extension is real text; the
transform leaves it unchanged, and reintegration and placement handle it as
they handle any work. This is the reasoning behind `-fill-run-gaps`: a
superset of the work gives the same output. No transform, placement or
reintegration code changes.

## Design of D

**Flush points.** Divide the source into intervals of N bytes
(`--focus-flush=N`; 0 turns flushing off). At the end of each interval that
has had work since the last flush, the work region ending last in that
interval is extended forward by F whole characters. The extension stops
early if it reaches the next work region, where the two merge, or the end of
the input. It may cross into the next interval.

**Determinism.** The output does not depend on N or F, since the widened work
transforms to the same text. Flush points follow source positions, not
segments, so the pipeline's item counts do not depend on segment size or
thread count either.

**How many characters (F).** Each space inside the transform (bytes, code
points, the expanded spaces after insertions) has its own strides and
lookaheads. Let S be the largest stride and L the largest total lookahead
along any chain of kernels. In every space, F ≥ S + L − 1 extra items flush
all real items, whatever the alignment there.

The extension is made of whole characters the transform leaves unchanged, so
each one gives at least one item in every space: at least 1 byte, exactly 1
code point, and unchanged by insertion and deletion. So F characters suffice
in every space, and F is counted in characters, not bytes.

S and L come from the kernels of the transform stage: their strides and
fixed-rate factors, and their `LookAhead` attributes along each path. Step 1
measures them; step 4 computes them.

**The kernel.** `FocusFlush(workMask, u8index, N, F) → widenedWorkMask` goes in
`lib/kernel/streamutils`, next to `FillRunGaps`. It is a scanning kernel
(`MultiBlockKernel` or `TwoLevelScanKernel`, as in `RunCopyKernel`), and it
does work only at intervals that had work.
- *State:* whether there has been work since the last flush, and an
  extension in progress (characters still to add).
- *Statefulness:* the kernel is stateful, so it is serialized, but its cost
  is a scan per interval with work.
- *Alternative:* a state-free version that caps the extension at the
  interval end, with `LookAhead`, is an option if serialization shows in
  profiles.
- *Separate kernel:* it is a new kernel, not folded into the focus kernels
  (memory: prefer separate kernels).

**Where it goes.**
- `FocusedTransform::focus` (`lib/kernel/streamutils/focused_transform.cpp`),
  after `FillRunGaps`. That covers `FocusedTransform::build`, `NFD_Masked`,
  `NFC_Masked` and xlit's normalizations through `NormalizationFocusOptions`.
- `NFD_PipelineBuilder::NFD_FilterStage` (`nfd.cpp:802`), which has its own
  focus stage, and the focus stage of `tools/transcoders/nfc.cpp`.
- `FocusOptions` gets `FlushInterval` and `FlushChars`, and `fromCommandLine`
  reads `--focus-flush=N` and `--focus-flush-chars=F`. The second overrides
  the computed F.

**The correctness condition.** `-fill-run-gaps` fills whole gaps, so regions
still end where the focus ended them. The flush extension ends inside a gap,
between two characters the focus left out. This needs a new contract for the
focus function, stated in `focused_transform.h`:

> A work region may also end between any two characters outside the work.

For NFD and NFKD this holds: a character outside the work neither decomposes
nor needs reordering, and ordering never crosses a starter. For NFC it should
hold too: two adjacent characters that do not compose are both outside the
candidates, and the candidate selection includes the character before each
candidate. Each normalization must still be checked, by argument and by the
tests of step 3. A transform for which the condition fails would supply a
stream of allowed region ends; that is an extension, not part of the first
version.

**Cost.** The extension adds at most F characters to the focused stream per
interval with work. With S + L around 600 and N = 16 KB, sparse Han text would
add up to about 1.8 KB per interval (11% of the input), against 0.004% now.
That is still the low-density range where focus wins (`doc/normalization.md`
§7), but N should be several segments: N = 64 KB gives 2.7%. Waiting a few
segments is harmless at 4 threads; waiting until the end of the input is the
problem. At high density the stream fills strides by itself. A possible
refinement, padding only what the byte space needs, is left for later.

## Steps

1. **Measure S and L.** Add `--focus-flush-chars=F` alone, with a
   fixed N, and find the smallest F with which `-TraceProducedItemCounts`
   shows the focused stages producing in every interval with work. Do this
   for Hani-Latn (NFD ordering and NFC), NFD and NFC through the `nfd` and
   `nfc` tools, and one NFKD case. Compare the results with the strides and
   lookaheads in `-PrintPipelineGraph`, including where the 512-item decoder
   stride comes from.
2. **Implement `FocusFlush`** and wire it in at the three places above, off
   by default. Check it with `-VerifyIR` and `-EnableAsserts` at 1 and 4
   threads.
3. **Correctness.** Outputs must be byte-identical with and without the flush.
   - Corpora: `QA/xlit/TestData/corpora`, and the normalization test data
     (ctest `normalization_test`).
   - Stress settings: a tiny N (64 bytes) to put flush points everywhere, a
     large F, and small `-segment-size` values.
   - Tests: `xlit_nfd_ordering_test.py`, and the xlit QA tests of masked
     normalizations, per the targeted-testing policy.
4. **Compute S and L** from the kernels created in the transform stage. One
   way is a `PipelineBuilder` query over the kernels added since a stage
   label. The other is for the transform to declare them, with a check that
   compares the declaration against the bindings when asserts are on.
5. **Measure** (with permission, per the testing policy), at 4 threads, on
   nat-zh with Hani-Latn and on the Wikibooks inputs of
   `doc/normalization.md` §7. Compare the default against `--focus-flush` for
   several N, and against `-NoFocus`, comparing the outputs each time.
   Report the cycle counter's SYNC share, the segments where reintegration
   produces nothing, peak memory (the buffers should stop growing to the
   input), and wall time.
6. **Default and documentation.** Choose a default N from step 5. Fold the
   design into `doc/normalization.md` (§1 and §7), remove the known-bugs
   entry in the commit that fixes it, and remove this plan.

## Open questions

- Is the new region-end contract true for every focus function? NFC's
  candidate selection, Hangul and the masked forms need the closest look.
- Should F be computed for all spaces, or only the byte space, adding a
  margin for the deeper ones?
- xlit's rule transforms are not focused today. If they become focused, the
  contract must hold for rule contexts too.
- Separately: `-focus-layers` is silently ignored by `NFD_Masked` and
  `NFC_Masked`. Either wire it in or reject it there.
