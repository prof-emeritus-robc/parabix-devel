# Plan: capping the strides a partition root takes per segment

A working plan (see CLAUDE.md, Documentation). It complements
[focus-flush.md](focus-flush.md): that plan tries to keep a sparse focused
stage from holding data back. This one accepts that a backlog can form, from
that cause or any other, and makes the pipeline drain it in parallel.

## 1. The problem

In `xlit Hani-Latn ../QA/xlit/TestData/corpora/nat-zh.txt -thread-num=4`
(known-bugs.md, "A sparse focused stage holds back the rest of the
pipeline"), reintegration (`streamMerge1:64_1:1`) is blocked until the end of
the input. It is then released in a few segments:

- 102 outputs, from `RunMerge_6432.merged` to `p2s_8.byteStream`, produce up
  to 7.9 M items in one segment (10.6 M for the output bytes). An ordinary
  segment carries about 16 K items (20 M bytes in 1246 segments). All of it
  happens in segments 1228–1232.
- With the focus-flush prototype (`--focus-flush=65536`,
  `--focus-flush-chars=4096`), the bursts are smaller (up to 3.4 M) but spread
  over 8 segments between 252 and 1216.
- 162 kernels in 76 partitions (of 124) lie downstream of `streamMerge`, and
  87 of those kernels are state-free.

Each burst is processed by whichever thread holds that segment number. That
thread carries the burst through all 76 partitions alone: kernel K at segment
s+1 waits for K at segment s, and segment s+1 brings nothing new. So the other
threads have nothing to run. This is why 4 threads are hardly faster than 1
(2.10 s against 2.24 s, of which about 1.4 s is startup).

## 2. The mechanism today

- **Each thread runs one segment number through every kernel of the phase,
  in order.** See `multithreading_model_logic.cpp`, the `PipelineLoop` (around
  line 1377).
- **A partition root has a static maximum only if all of its inputs are
  constant streamsets (sources included).** That maximum is the segment's
  expected strides × `calculateBufferScalingFactor(root)`, minus the strides
  already taken in this segment (`kernel_io_calculation_logic.cpp`, lines
  91–105). Any other root goes to `no_static_max` and takes every accessible
  stride.
- **A kernel that is not a root is bounded by its root's strides**
  (`mNumOfPartitionStrides`, lines 106–114), so a capped root caps its
  partition.
- **Within a segment, a kernel loops back while `mHasMoreInput` is set**
  (`kernel_segment_processing_logic.cpp`, line 352). This covers output space
  and the penultimate subsegment before a final partial stride.
- **Roots with a static maximum already handle closed input under a bound.**
  In the final segment, a root whose penultimate stride count reaches the
  maximum is not treated as final; it continues in the next segment
  (`finalPenultimateSegment`, lines 389–392 and their two counterparts). The
  cap below reuses this path.
- **The expected strides per segment are a runtime value**
  (`mExpectedNumOfStridesMultiplier`, from `getNumOfStrides()`;
  `multithreading_model_logic.cpp`, around line 1051).

## 3. The design

Add a pipeline option `-max-segment-strides-factor=K` (default 0: off, as
today). With K > 0:

1. Every partition root with an input gets a static maximum: K × the expected
   strides of a segment × `calculateBufferScalingFactor(root)`, minus the
   strides already taken. This is the formula of constant-input roots, with
   K as the slack. Accessible input beyond the cap stays in the buffer.
2. A capped root does not loop back for the input it left. The segment moves
   on to the next partition, and the remainder goes to the next segment
   number, so another thread can take it. Partitions downstream then receive
   at most about K segments' worth per segment.
3. A burst of N items becomes about N / (K × 16 K) segments. These pipeline
   across threads: while one thread runs partition p+1 of segment s, another
   runs partition p of segment s+1. State-free kernels go further: their
   pre-invocation lock is released before the kernel call
   (`kernel_execution_logic.cpp`, around line 43), so chunks of one kernel can
   run at the same time.
4. Side effect: the dynamic buffers after the backlog no longer grow to the
   whole input. Only the buffers that hold the backlog do.

Excluded from the cap:

- kernels that are internally synchronized
- optimization branches (they have their own span logic,
  `checkOptimizationBranchSpanLength`)
- the source kernels, which keep their bound with K = 1

Nested pipelines and `--dynamic-multithreading` are out of scope.

**Global option, not per kernel.** Capping only the reintegration root would
be enough here, because a capped root bounds everything downstream. A global
option also covers backlogs from other causes (the flush prototype's bursts,
a slow kernel) and needs no knowledge in the focused-transform code. A kernel
attribute can come later if one root must be exempt.

## 4. Steps

1. **Baseline trace.**
   - At 4 threads, record `-TraceProducedItemCounts`, `-TraceStridesPerSegment`
     and `-EnableCycleCounter` (SYNC, EXEC, wall time) for nat-zh.
   - Name the roots that take the burst.
   - All runs use `-object-cache-salt`.
2. **The option and the cap.**
   - Add the option in `lib/toolchain/toolchain.cpp` (`PipelineOptions`).
   - Make the change in `determineNumOfLinearStrides`
     (`kernel_io_calculation_logic.cpp`): for an eligible root with K > 0,
     compute the static maximum in place of `goto no_static_max`.
   - Check that the code after it accepts a non-null maximum together with
     non-constant inputs:
     - `calculateTransferableItemCounts` and its two variants
     - the `potentialNumOfStrides` branch that sets `mHasMoreInput`
       (line 469), which asserts that the maximum is null
     - the thread-local allocation for a root
       (`allocateThreadLocalMemoryForMaximumNumOfStrides`)
   - Cache: if K is a compile-time constant, it changes the pipeline's code
     and must be part of the pipeline's cache key. Making K a runtime value
     beside `mExpectedNumOfStridesMultiplier` avoids this. The
     capped/uncapped choice itself is still compile time.
3. **Correctness** (outputs compared with `cmp`):
   - nat-zh at K = 1, 2, 4 and 8, at 1 and 4 threads
   - the same with `-segment-size=64` and `-segment-size=1`, on a small input
     with a backlog (a focused transform with sparse work), so that the cap
     binds when the input closes
   - every run finishing: a capped segment that made no progress would hang
     the pipeline (`-EnableAsserts` is kept for debugging a specific crash)
   - the xlit tests, `normalization_test` and `greptest` with the option on
4. **Measurement.** At 4 threads, compare K = 0 with the best K:
   - wall time, SYNC and EXEC shares
   - the largest per-segment item count downstream of `streamMerge`
   - outputs compared in the same runs (check-correctness-in-perf-runs)

   This is an old-against-new speed comparison, so it runs only with your
   approval (testing policy).
5. **Steady-state check.** The expected strides come from the dataflow
   analysis, which estimates `PopcountOf` and other variable rates. If a
   root's real rate exceeds K × its estimate, the cap binds every segment and
   a backlog builds up all through the run. Look for this in the trace (cap
   reached in segments before the source closes), on nat-zh and a dense
   corpus (Latin, Greek). If it occurs, raise the factor or cap only when the
   accessible input exceeds the cap by a margin.
6. **Combination with the focus flush.** With the prototype on, the 3.4 M
   bursts should spread over segments in the same way. If the two together
   bring 4 threads clearly ahead of 1, decide the defaults. Then fold the
   design and the measured conclusions into a summary document (the pipeline
   part of `doc/normalization.md` §7, or a new pipeline section) and remove
   this plan.

## 5. Baseline (step 1)

Measured 2026-12-11 with build23's xlit at `221be2f43`, with the focus-flush
prototype in the tree but off. Settings: `-thread-num=4`, nat-zh, segment size
16384. The output was identical to the earlier runs in every run.

- **Wall time:** 2.06 s and 2.10 s (2.09 s with the cycle counter).
- **Cycle counter totals:** SYNC 34.0%, PART 0.4%, EXPD 0.3%, PIPE 32.8%,
  EXEC 32.4%.
- **The three kernels with the most cycles hold 70% of them, mostly
  waiting:**
  - `NFC_MaskStreams2+CMCompressed` (kernel 165, the NFC focus): 30.5% of all
    cycles, of which SYNC 32.6% and PIPE 67.0%.
  - `streamExpand4:64_1:1` (kernel 231, NFC placement): 24.4%, of which SYNC
    50.5% and PIPE 49.4%.
  - The first character-class kernel after NFC reintegration (kernel 294):
    15.0%, of which EXEC 63.4%.
- **Which roots take the burst (`-TraceStridesPerSegment`):** the 53 partition
  roots from kernel 155 on that have strides.
  - Every one of them takes 85–87% of its strides in five segments, mostly
    1228–1233. The rest come in a handful of early segments, or in small
    amounts in every segment (kernel 165).
  - `streamMerge1:64_1:1` (kernel 160) has strides in only 188 of the 1250
    segments. Its largest segment has 61472 strides; the largest anywhere
    downstream is 661248, at `UTF8_CharMapTails`.
- **Caps to expect:** to bound these roots at K segments' worth, the cap must
  hold a root that ordinarily takes tens of strides a segment (kernel 165:
  median 11) where it now takes up to 61472.

The traces are `b1.cyc` (the cycle counter) and `b2.trace` (strides and item
counts per segment). They are in the session scratchpad, which is not
durable; rerun to reproduce.

## 6. Results of steps 3 and 4

Measured 2026-12-11 with build23's xlit at `ca25af0e0`.

**Correctness (step 3).** Every run below gave output identical to the
uncapped run, and every run finished.

- nat-zh at K = 1, 2, 4 and 8 with 4 threads, and at K = 1 and 4 with 1
  thread.
- The first 300 KB of nat-zh at `-segment-size=64`, and its first 20 KB at
  `-segment-size=1`, with K = 1 and 3 against K = 0, at 4 threads and at 1.
  At these segment sizes the cap is one or a few strides, so it binds in
  almost every segment, including after the input closes.
- With `TEST_FLAGS="--max-segment-strides-factor=1"`, `greptest`, the 65 xlit
  tests and `normalization_test` all pass. `normalization_test` first failed
  in every case; build23's `nfd`, `nfc` and `nfkd` were older than the
  libraries and aborted even without the option. After a rebuild, it passed
  with and without the option.

**Speed (step 4).** nat-zh; three runs each after a run that compiles; the
output was compared in every run.

| threads | K | wall time (s) |
|---|---|---|
| 4 | 0 | 2.13, 2.15, 2.20 |
| 4 | 1 | 1.80, 1.78, 1.78 |
| 4 | 2 | 1.77, 1.78, 1.79 |
| 4 | 4 | 1.79, 1.81, 1.80 |
| 4 | 8 | 1.80, 1.81, 1.79 |
| 1 | 0 | 2.27, 2.30, 2.31 |
| 1 | 4 | 2.23, 2.21, 2.20 |

- **Startup** is 1.48 s, measured on a 4-byte input at K = 0 and K = 4.
- **Processing** (wall time minus startup), at 4 threads: about 0.68 s at
  K = 0 and 0.31 s at K = 4. That is 2.2 times faster. At 1 thread it is
  about 0.81 s, so 4 threads went from 1.2 times faster than 1 to 2.6 times.
- **K hardly matters** between 1 and 8.
- **The cycle counter at K = 4:**
  - All cycles fell from 57.2 M to 26.4 M.
  - The totals went from SYNC 34.0%, PIPE 32.8%, EXEC 32.4% to SYNC 30.4%,
    PIPE 0.7%, EXEC 68.0%.
  - The waits charged to `NFC_MaskStreams2` (kernel 165) and the NFC
    placement `streamExpand4:64_1:1` (kernel 231) are gone. Before, they
    were 55% of all cycles.
- **Largest per-segment count** of any output from `streamMerge` on: 23.6 M
  items at K = 0 and 262 K at K = 4 (`u8depositMask.extractionMask` in both
  cases). The run takes 1541 segments in place of 1249.
- **The new bottleneck** is the character-class kernel after NFC
  reintegration (kernel 294, `cc_f12472b3…+CMCompressed`, the x4 stride
  kernel). It is not state-free, so its strides run one segment at a time.
  It has 49.5% of all cycles, of which SYNC is 55.1%: other threads queue
  for it.

**Steady state (step 5).** Three transforms, at 4 threads, with K = 0, 1, 2
(nat-el and nat-vi only) and 4: `Hani-Latn` on nat-zh, and two dense cases,
`Greek-Latin` on nat-el and `Latin-ASCII` on nat-vi. The output was identical
to the uncapped output in every run.

A root that takes exactly its cap in a segment is not necessarily held back.
At K = 1, the kernels after the source take exactly one segment's worth,
because the source delivers exactly that. So the measure is the share of each
root's strides that run after the source's last segment, compared with K = 0.

| corpus | segments K = 0 / 1 / 4 | mean late share, K = 0 | roots whose late share grows by over 5 points, K = 1 / 2 / 4 |
|---|---|---|---|
| nat-zh | 1250 / 2472 / 1542 | 71.6% | 0 / – / 0 |
| nat-el | 1285 / 3420 / 1784 | 76.6% | 9 / 0 / 0 |
| nat-vi | 1263 / 2424 / 1511 | 40.1% | 20 / 0 / 0 |

- **K = 1 throttles the dense corpora.** `RunStarts+CMCompressed`,
  `PopCountB128` and the roots of the focused stage behind them push 8.5%
  (nat-el) and 12.5% (nat-vi) of their strides past the end of the input.
  Their real rate exceeds the dataflow estimate.
- **K = 2 and K = 4 throttle nothing** on any of the three corpora.
- **The backlog is not peculiar to nat-zh.** Uncapped, 40–77% of the roots'
  strides run after the source's last segment, on the dense corpora too. Which
  stage holds them back has not been traced; the roots K = 1 throttles
  (`RunMerge`, `streamMerge`) suggest the focused stages again. The cap's gain
  extends to them (below).

**Speed on the dense corpora.** Three runs each, after a run that compiles;
the output was compared in every run.

| corpus | threads | K = 0 (s) | K = 4 (s) |
|---|---|---|---|
| nat-el (`Greek-Latin`) | 4 | 1.07, 1.07, 1.07 | 0.37, 0.37, 0.37 |
| nat-el | 1 | 1.14, 1.13, 1.13 | 1.03, 1.03, 1.03 |
| nat-vi (`Latin-ASCII`) | 4 | 0.20, 0.20, 0.20 | 0.17, 0.17, 0.17 |
| nat-vi | 1 | 0.38, 0.38, 0.38 | 0.37, 0.37, 0.37 |

- **Startup** (a 4-byte input, 4 threads) is 0.10 s for `Greek-Latin` and
  0.09 s for `Latin-ASCII`.
- **nat-el**, processing (wall time minus startup) at 4 threads: about
  0.97 s at K = 0 and 0.27 s at K = 4, 3.6 times faster. Four threads were
  1.06 times faster than one; with the cap they are 3.4 times faster.
- **nat-vi**: about 0.11 s against 0.08 s at 4 threads.

## 7. Risks and open questions

- **The final-segment logic for capped roots with non-constant inputs is
  untested.** It is the main risk. A closed input with more than the cap left
  must take the penultimate path and not be marked final. Step 3 tests it
  directly.
- **Provisional-stride kernels** (`isProvisionalStrideKernel`) process one
  provisional stride past their full strides. With a cap, they do so in every
  capped segment, which is extra work but should not change the output. To be
  checked.
- **Per-segment overhead.** Draining 20 M items at K = 4 takes about 300 extra
  segments. Each passes through all 124 partitions (locks, partition jumps,
  termination checks). The cycle counter's SYNC and PART columns show whether
  this outweighs the parallelism.
- **The gain is bounded by the drain itself.** At best, the work after the
  backlog's release runs on 4 threads in place of 1. The wait for the
  focused stage, and the buffering in front of it, stay as they are. The
  cap does not replace the focus flush; it reduces what the flush must
  achieve.
- **Greedy inputs** take all accessible input by definition. Should a root
  with a greedy input be capped or excluded?
