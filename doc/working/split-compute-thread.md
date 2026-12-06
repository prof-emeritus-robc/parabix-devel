# Working plan: splitting a pipeline's ComputeThread function

Status: plan, 2026-12-06. Nothing implemented yet. The experiment that compiled
pipeline kernels at back-end level `none` is in `git stash` ("experiment:
--pipeline-backend-optimization-level"). When the work is done, fold the
conclusions into a summary document and remove this plan (see CLAUDE.md,
Documentation).

## The problem

A cold start of xlit is dominated by compiling the pipeline kernel, which runs
alone on one compile thread after every other kernel is done (each
`generateUncachedKernels` call is a level, and the levels are barriers:
`CPUDriverWorkQueue::pop`). `xlit --time-phases` shows it.

es_419-chr (713 kernels), cold, `--compile-threads=3`:
- The 660 other kernels compile in 4.6 s; the pipeline kernel `P2765…` then
  takes 11.8 s alone: declaration 0.95 s, IR 0.04 s, optimization 1.8 s,
  codegen 8.7 s. 24.0 idle thread-seconds, all at level barriers.
- Nearly all of it is one function, `<P>_ComputeThread1_713`: 169,322
  instructions in 16,737 blocks (94% of the module).
- 319 partitions; median 2 kernels per partition, at most 18 (partitions 188,
  232 and 85 have 18, 16 and 13).

The pipeline kernel at back-end level `none` (stashed experiment), same
outputs as level `standard` and as the installed xlit:

| transform | cold wall, standard → none | P codegen | 20 MB run, standard → none |
|---|---|---|---|
| es_419-chr | 16.5 → 8.2 s | 8.68 → 0.45 s | 0.511 → 0.519 s (+2.0%) |
| am_Ethi-am_Ethi/Geminate | 19.2 → 18.7 s | 1.53 → 0.14 s | 0.559 → 0.578 s (+1.4% by min) |
| Latin-ASCII | 5.9 → 3.9 s | 2.18 → 0.17 s | 0.031 → 0.038 s (+19%) |
| Accents-Any | 1.5 → 0.66 s | 0.94 → 0.09 s | 0.019 → 0.023 s (+28%) |
| Deva-Latn | 3.5 → 2.2 s | 1.36 → 0.11 s | 0.143 → 0.146 s (+2%) |

Level `none` loses a roughly fixed 5–10 ms per run in slower glue code, too much
for the small transforms. Level `less` saved nothing in codegen. The goal here
is to keep level `standard` and make its codegen cheaper by giving the back end
smaller functions (and, later, by compiling them on the idle threads).

## Why the pipeline's phases are not the split

There is already one `ComputeThread` function per phase
(`PartitionPhaseBoundaries`), but phases are semantic: a buffer that crosses a
phase is flagged `CrossesPhaseBoundary` (and `PreserveEntireStreamSet` when
FD-backed buffers are enabled), and the phase functions are `AlwaysInline`
unless dynamic multithreading is on. Adding phases would change how the
pipeline runs. The split must change only the code layout within one
`ComputeThread`.

## What crosses a partition boundary

- The partition entry phis made by `makePartitionEntryPoints`
  (`codegen/partition_processing_logic.cpp`): `mPartitionPipelineProgressPhi`,
  `mPartitionProducedItemCountPhi`, `mPartitionTerminationSignalPhi`, and
  `mPartitionStartTimePhi` with the cycle counter.
- A partition root can jump forward over several partitions
  (`writeJumpToNextPartition`, `checkForPartitionExit`; target
  `PartitionJumpTargetId`).
- Values loaded once by `start()` (`codegen/multithreading_model_logic.cpp`)
  and used by every partition: the scalar map, stream-set handles, the
  thread-state values.

## Step 1: measure first

1. Where the time goes: report LLVM's pass timers for the pipeline kernel's
   optimization and codegen (the call to `reportAndResetTimings` in
   `finalizeObject`, `lib/kernel/pipeline/driver/orc_jit_backend.cpp`, is
   commented out, so `-time-passes` prints nothing). The pipeline kernel's
   codegen runs at about 19 µs per instruction; measure the same for ordinary
   kernels to see whether that is unusually slow.
2. Jump structure: a debug report from the pipeline compiler listing the
   partitions, the jump edges, and how many jumps cross each partition
   boundary. Run it on es_419-chr, Geminate and Jpan-Latn (about 3,000
   kernels).
3. Decision: go on only if the dominant passes grow faster than linearly with
   function size (register allocation, scheduling, block placement on the one
   function).

## Step 2: prototype with LLVM's CodeExtractor, behind an option

- After the pipeline kernel's IR is generated and before optimization (so
  optimization also works on small functions), outline runs of consecutive
  partitions of `ComputeThread` as internal `noinline` functions of about
  5,000–10,000 instructions each.
- `CodeExtractor` with `AggregateArgs` passes the values a chunk uses in one
  struct. A chunk with several exits (jumps to later partitions) returns an exit
  index and the caller switches on it.
- A chunk must have a single entry. Where jumps from earlier chunks land on a
  partition inside a chunk, either put the boundary at that partition or give
  the chunk a dispatch block that switches on the target partition, its values
  coming through the struct. Step 1's crossing counts decide which.
- The pipeline compiler's code generation is unchanged, and with the option off
  the output is exactly today's.
- Option: `--pipeline-split-instructions=N` (0 = off). Chunk boundaries depend
  only on partition ids and instruction counts, so they are deterministic.
- Cache key: the split changes the object code, so the pipeline kernel's
  signature must encode the split setting.
- Measure: the pipeline kernel's time per stage, including the cost of the
  extraction itself on a 169,000-instruction function; run speed with the
  protocol above (five transforms, 20 MB inputs, `-thread-num=4`, alternating
  runs, outputs compared; needs permission); Jpan-Latn as a background run
  (its cold start is about 259 s).

## Step 3 (only if still too slow on one thread): parallel codegen of the chunks

The compile threads are idle while the pipeline kernel compiles, so the chunks
could be compiled there: either `llvm::splitCodeGen` (clones parts of the module
into contexts of their own and compiles them on several threads), or the chunks
as tasks of the compile pool. Both produce several objects for one kernel; the
object cache stores one object per kernel, so it would need a multi-object
entry (with a format version change) or a relocatable link into one object.

## Step 4 (only if Step 2's cost or run-time loss is too high): split in the pipeline compiler

Generate each chunk as its own function directly. At a boundary, store the
values the next partitions' entry phis would receive into a context struct (an
alloca in `ComputeThread`) and return the target partition; the caller
dispatches on it. Each chunk reloads the scalar map, handles and thread-state
values. This touches `start()`, `partition_processing_logic.cpp` and the
scalar-map setup, so it comes only after the prototype has shown the gain.

## Correctness checks for each step

- Option on against off, identical outputs: xlit's tests, `greptest` (nested
  pipelines), kernel tests, `normalization_test`, the five transforms on their
  20 MB inputs.
- Runs with `-EnableAsserts` (the invoke/rethrow paths) and `-VerifyIR`.
- With `-EnableCycleCounter`, and with dynamic multithreading (where
  `ComputeThread` is not inlined).
- After a cold run with the option, a warm run recompiles nothing
  (`-trace-object-cache`).
- Experiments use `-object-cache-salt`.

## Risks

- `CodeExtractor` on a function this size may cost a noticeable part of what it
  saves.
- Values that stayed in registers go through memory at chunk boundaries: one
  call per chunk per segment, which matters most for the fastest transforms
  (the level-`none` experiment cost Accents-Any 28%).
- If codegen time grows only linearly, Step 2 gains little without Step 3.
- Nested pipelines, family kernels, optimization branches, the statistics and
  cycle-counter instrumentation, and the exception paths (`mRethrowException`)
  all need checking against the split.
