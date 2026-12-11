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
   - `-EnableAsserts`, whose deadlock assertion ("could not progress after two
     iterations") checks that every capped segment makes progress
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

## 5. Risks and open questions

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
