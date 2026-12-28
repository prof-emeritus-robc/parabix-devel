# Working plan: compiling a large pipeline in separately compiled pieces

Status: 2026-12-07 (replaces the plan of 2026-12-06 for splitting the
`ComputeThread` function, whose measurements are kept below). Stages 0 to 2
are built: the compute function is split into chunks of about 10,000
instructions by default (`--pipeline-chunk-size`), compiled in parallel. The
experiment that compiled pipeline kernels at back-end level `none` was kept in
a local `git stash` and is not in the repository.
When the work is done, fold the conclusions into a summary document and remove
this plan.

## The problem

A cold start of a large xlit transform is dominated by compiling the pipeline
kernel. It runs alone on one compile thread after every other kernel is done:
each `generateUncachedKernels` call is a level, and the levels are barriers
(`CPUDriverWorkQueue::pop`). `xlit --time-phases` shows it.

es_419-chr (713 kernels), cold, `--compile-threads=3`:
- The 660 other kernels compile in 4.6 s. The pipeline kernel `P2765…` then
  takes 11.8 s alone: declaration 0.95 s, IR 0.04 s, optimization 1.8 s,
  codegen 8.7 s. 24.0 idle thread-seconds, all at level barriers.
- Nearly all of it is one function, `<P>_ComputeThread1_713`: 169,322
  instructions in 16,737 blocks (94% of the module).
- 319 partitions; median 2 kernels per partition, at most 18 (partitions 188,
  232 and 85 have 18, 16 and 13).

The pipeline kernel at back-end level `none` (stashed experiment) gave the same
outputs as level `standard` and as the installed xlit:

| transform | cold wall, standard → none | P codegen | 20 MB run, standard → none |
|---|---|---|---|
| es_419-chr | 16.5 → 8.2 s | 8.68 → 0.45 s | 0.511 → 0.519 s (+2.0%) |
| am_Ethi-am_Ethi/Geminate | 19.2 → 18.7 s | 1.53 → 0.14 s | 0.559 → 0.578 s (+1.4% by min) |
| Latin-ASCII | 5.9 → 3.9 s | 2.18 → 0.17 s | 0.031 → 0.038 s (+19%) |
| Accents-Any | 1.5 → 0.66 s | 0.94 → 0.09 s | 0.019 → 0.023 s (+28%) |
| Deva-Latn | 3.5 → 2.2 s | 1.36 → 0.11 s | 0.143 → 0.146 s (+2%) |

Level `none` loses a roughly fixed 5–10 ms per run in slower glue code, which is
too much for the small transforms. Level `less` saved nothing in codegen. The
goal is to keep level `standard` and change how the pipeline kernel is compiled:
in pieces, each its own module, compiled in parallel on the threads that sit
idle today, and each cached on its own.

Target for es_419-chr, from Stage 0: codegen 8.9 → 3.5 s by splitting alone
(Stage 1), and to about 1.3 s with the chunks compiled on three threads (Stage
2). The pipeline kernel's 11.8 s would then be about 3 s, and the cold wall
about 8 s.

## Goals and constraints

- How the pipeline runs does not change: the same partitions, phases, buffers,
  synchronization locks and segment schedule. Only the code layout changes.
- With the option off, the generated code is exactly today's.
- The split is deterministic. It depends only on the pipeline analysis and the
  option value, so the cache key can encode it.
- Applies first to top-level multithreaded pipelines
  (`generateMultiThreadKernelMethod`). Nested pipelines
  (`generateSingleThreadKernelMethod`) keep one function until the top level
  works.

## The unit: a chunk of consecutive partitions

A *chunk* is a run of consecutive partitions within one phase. The chunk
boundaries are partition boundaries because:
- partition entries are the only join points of the compute code. Each one has
  entry phis (`makePartitionEntryPoints`, `codegen/partition_processing_logic.cpp`)
  that list exactly what flows into it: produced item counts
  (`mPartitionProducedItemCountPhi`), termination signals
  (`mPartitionTerminationSignalPhi`), pipeline progress
  (`mPartitionPipelineProgressPhi`) and, with the cycle counter, the start time
  (`mPartitionStartTimePhi`);
- a jump (`writeJumpToNextPartition`, `checkForPartitionExit`,
  `writeInitiallyTerminatedPartitionExit`) always lands on a partition entry;
- thread-local stream sets do not cross partitions
  (`identifyAllThreadLocalStreamSetsInCurrentPartition`), so their buffers never
  cross a chunk boundary.

Why not split by other means:
- More phases change how the pipeline runs: a buffer crossing a phase is
  `CrossesPhaseBoundary` (and `PreserveEntireStreamSet` with FD-backed buffers),
  and phases claim segments of their own.
- Nested pipelines (a `PipelineKernel` per group of partitions, made by the
  builder) change synchronization: a nested pipeline runs single-threaded inside
  one kernel slot of the outer pipeline.
- LLVM's `CodeExtractor` on the finished `ComputeThread` gives functions in the
  same module only, after the whole function has been built. It stays useful as
  a cheap measurement (Stage 0) but cannot give separate modules generated in
  parallel.

## The chunk interface

Each chunk is a function

    i32 <P>_Chunk<first>_<end>(ptr threadStruct, i64 segNo, ptr carry, i32 entryPartition)

returning the partition it exits to (`end` or a later partition, the phase end
included).

**The carry struct.** Every value that crosses a chunk boundary goes through a
thread-private struct, never through a reload of the pipeline's shared scalars.
Reloading is wrong: once a chunk releases kernel k's lock, the thread running
segment n+1 can run k and overwrite its produced item count before the next
chunk of segment n reads it. The struct has one slot per:
- non-thread-local stream set: its available item count (the value an entry phi
  for that stream set would receive; one slot per stream set, whichever
  partition is entered);
- kernel with a termination signal that some entry phi carries;
- value the compiler uses directly in a later partition, without a phi, because
  every path to the use passes the producer: the fully produced counts and
  termination signals at kernel and loop exit (`mLocallyAvailableItems`,
  `mKernelTerminationSignal`). Stage 0 found about 20 of these per boundary in
  es_419-chr, more than the phi values;
- the pipeline progress flag, and the partition start time when the cycle
  counter is on;
- value read once per segment at the start of the phase and used throughout:
  the earlier-phase item counts and signals (`readEarlierPhaseItemCounts`,
  `mEarlierPhaseAvailableItems`, `mEarlierPhaseTerminationSignal`). Today they
  are read once per segment, at the phase's first partition entry, so a closed
  producer implies a final count. The first chunk reads them and stores them,
  and later chunks load the snapshot. Rereading would let two consumers of a
  phase see different counts.

The struct lives in the thread struct (`getThreadStuctType`) or as an alloca in
the phase function. Its layout comes from the analysis only.

**Code generation at a boundary.** The pipeline compiler already routes every
incoming value through `phi->addIncoming` in `phiOutPartitionItemCounts`,
`phiOutPartitionStatusFlags` and the cycle-counter code. When the target
partition is in another chunk, it does this instead:
- store the values into the carry slots of the target's phis;
- branch to the chunk's exit block, which returns the target partition id.

The synchronization lock of the target is acquired before the jump, as today
(`acquirePartitionSynchronizationLock`), so nothing changes there.

**Chunk entry.** The entry block switches on `entryPartition` to one landing
block per partition of the chunk that an earlier chunk can enter: its first
partition, and any partition that is the target of a jump from an earlier
chunk. Each landing block loads the slots for that partition's phis and branches
to the partition entry, adding itself as the phis' incoming block. Within a
chunk, the phis and edges are unchanged.

**The phase function.** `<P>_ComputeThread<first>_<end>` keeps its interface
and becomes a run of guarded calls:

    p = firstPartition
    if (p < end_1) p = chunk_1(ts, segNo, carry, p)
    if (p < end_2) p = chunk_2(ts, segNo, carry, p)
    ...

The partition ids only increase, so one pass over the chunks is enough. The
return value (`hasPipelineTerminated`, progress) is computed from the carry
struct after the last call.

**Per-chunk prologue.** Each chunk repeats what `makeDoSegmentLogicFunction`
does at entry: `readThreadStructObject`, `readDoSegmentState`,
`initializeScalarMap`, and `start()` (`loadInternalStreamSetHandles`, the
rethrow block under `-EnableAsserts`). Each chunk call in each segment costs a
call, these loads, and spills at the boundaries. Fewer, larger chunks keep that
small.

## Stage 0: measurements (done 2026-12-07)

Method: the optimized module of a pipeline kernel was written as bitcode just
before codegen (a temporary hook in `materializeObject`, not committed), then
compiled offline with LLVM 23's `llc -O2 -mcpu=apple-m3`. `llc` reproduces the
in-process codegen time (es_419-chr: 8.98 s against 8.9 s). A probe tool
(LLVM's `CodeExtractor`) outlined runs of consecutive partitions of
`ComputeThread`. It routed every outside edge into a chunk through a dispatch
block that switches on the entry, as the landing blocks above do, and verified
the module.
Blocks are assigned to partitions by the `PartitionN` labels in layout order.

**Where codegen time goes** (es_419-chr pipeline kernel, 180,427 instructions
after optimization, `ComputeThread` 16,737 blocks): machine scheduler 3.14 s,
greedy register allocator 1.84 s, live intervals 0.91 s, instruction selection
0.87 s; total 8.82 s. The plan's earlier figure of 19 µs per instruction was
wrong: it is 49 µs, the same as the largest ordinary kernel of the transform
(NFC composition, 31,880 SIMD-heavy instructions, 1.57 s).

**Splitting alone, one thread** (es_419-chr; chunk size in instructions):

| chunks | total | scheduler | reg. alloc. | live int. | isel |
|---|---|---|---|---|---|
| none (today) | 8.82 s | 3.14 | 1.84 | 0.91 | 0.87 |
| 21 × 7.5k | 3.60 s | 0.82 | 0.94 | 0.09 | 0.85 |
| 16 × 10k | 3.66 s | 0.82 | 0.98 | 0.10 | 0.84 |
| 9 × 20k | 3.45 s | 0.44 | 1.12 | 0.13 | 0.81 |
| 5 × 40k | 3.76 s | 0.32 | 1.26 | 0.26 | 0.81 |

Codegen time grows much faster than function size, so Stage 1 pays off on its
own: 8.8 → 3.5 s, with no parallelism. The object code is the same size (1.09
→ 1.10 MB at 10k).

The gain depends on each chunk computing its own scalar-map addresses. The
entry block of `ComputeThread` computes about 600 addresses (constant offsets
from the two handles loaded from the thread struct), and they are live across
the whole function. Passed to each chunk as arguments instead (one struct of
400–1,400 values per chunk), the split gives only 7.42 s. Moving those
computations to their uses without splitting gives 6.55 s (per block) or 7.02 s
(per partition). The function size itself is the main cost; the long live
ranges are a smaller one. So in the plan's design, each chunk's prologue must
set up the scalar map afresh, as `initializeScalarMap` does today. It is not
passed in.

**Separately compiled chunks** (Stage 2 estimate): the 16 chunks of 10k as
modules of their own compile in 0.16–0.30 s each (0.20 s for the rest of the
pipeline kernel), 3.61 s in sum. Spread over the 3 compile threads (longest
first) that is 1.25 s; over 4, 1.01 s. Against today's 8.9 s, and with the
optimization (1.85 s) still to divide, the pipeline kernel's 11.8 s should come
to about 3 s.

**What crosses a boundary** (es_419-chr, 16 chunks of 10k): each chunk is
entered at 1 or 2 partitions, by 1 to 3 edges, with 0 to 24 partition-entry phi
values. About 20 values per boundary cross without a phi (see the carry
struct). Some crossings are made by GVN (a termination-signal load or a
`.pre-phi` shared by two partitions). Code generated per chunk has none of
these: each chunk loads what it needs.

**Geminate** (`am_Ethi-am_Ethi/Geminate`, pipeline kernel 57,479
instructions, codegen 1.55 s in-process, 27 µs per instruction): `llc` 1.64 s;
5 chunks of 10k 1.17 s; 3 chunks of 20k 1.23 s. Its cold start (18.7 s) is
mostly the other kernels (38.8 busy thread-seconds at level 0), so the split
saves it at most about 2 s.

**Jpan-Latn** (about 3,000 kernels; cold start 164.6 s): the pipeline kernel
has 729,954 instructions and takes 122.9 s alone: declaration 14.2 s, IR
0.25 s, optimization 25.7 s, codegen 80.9 s (111 µs per instruction, against
49 for es_419-chr and 27 for Geminate). Split, one thread: 61 chunks of 10k
take 24.6 s, 32 chunks of 20k 23.3 s. The scheduler still takes 9.7–11.6 s of
that, even though no chunk exceeds 16.5k instructions. As modules of their own,
the 62 pieces take 25.2 s in sum (median 0.33 s, the largest chunk 0.89 s, the
rest of the pipeline kernel 1.53 s). Over 3 threads that is 8.4 s; over 4,
6.3 s. Once codegen is divided, the declaration (14.2 s, the pipeline analysis)
and the optimization (25.7 s) dominate this kernel. The optimization divides
with the chunks in Stage 2, but the analysis does not.

**Chunk size.** On es_419-chr, chunks from 5k to 20k instructions all take
3.45–3.78 s on one thread. Smaller chunks give more parallelism and add more
boundaries. Start Stage 1 at 10k.

The probe's carry goes through memory: every value used outside its chunk and
every phi of a block entered from another chunk is demoted to a stack slot
(es_419-chr at 10k: 176 values and 129 phis; Jpan-Latn at 10k: 984 and 1,358).
This gives the same times as passing the values to `CodeExtractor` (3.71 s
against 3.66 s at 10k). Without demotion, `CodeExtractor` breaks dominance where
a chunk's outputs feed a later chunk that a jump can reach past it.

Not measured: the optimization stage per chunk (1.85 s for the whole module,
which would need the unoptimized module), and run time (it needs a working
split).

## Stage 1: chunks as functions in the same module

- Option `--pipeline-chunk-size=N`: chunk length as an instruction estimate
  (0 = off; the default has been 10000 since `f34c6c781`). Boundaries are chosen before
  generation from a per-partition estimate (kernels and ports, calibrated with
  Stage 0), preferring boundaries with few crossings. They cannot depend on
  instructions counted after generation, because Stage 2 generates chunks
  separately.
- The pipeline kernel's signature includes the option value.
- Implement the carry struct, the boundary rewriting, the chunk entry switch and
  the phase function above. Chunks are `noinline` and internal.
- The audit: every `PipelineCompiler` member that holds an `llvm::Value` made in
  one partition and used in a later one must go through the carry struct or be
  remade per chunk. The IR verifier finds any that are missed ("Referring to an
  instruction in another function"). `isFromCurrentFunction` asserts already
  guard the phi paths. Run `-VerifyIR` with the option on over the xlit test
  transforms and `greptest`. Known candidates: `mEarlierPhase*`,
  `mKernelTerminationSignal`, `mLocallyAvailableItems`, `mPipelineProgress`,
  `mCycleCounters`, `mRethrowException`, the scalar map and handles,
  `mExpectedNumOfStridesMultiplier`, and the PAPI/statistics/illustrator state.
- Measure the pipeline kernel's stage times, and run time with the protocol
  below (needs permission).

### Stage 1 as built (2026-12-07): a split after generation

Stage 1 was built as a rewrite of the generated compute function, not as
chunk-aware generation. The audit above is not needed for it, and the same
rewrite can feed Stage 2 by moving the extracted functions into modules of
their own. `splitComputeFunction`
(`lib/kernel/pipeline/compiler/codegen/compute_chunk_logic.cpp`) runs after
`makeDoSegmentLogicFunction` when `--pipeline-chunk-size` is set:

1. Blocks go to partitions in layout order (`mPartitionEntryPoint`), and runs of
   partitions become chunks of at least N instructions (measured on the IR, a
   short last chunk joins the one before).
2. Values used in another chunk, and phis with an incoming edge from another
   chunk, are demoted to stack slots.
3. Each chunk gets a dispatch block (a switch on its entry edge).
4. Per-chunk copies of the compiler's allocas (below).
5. Entry allocas used in several groups become the fields of one carry struct.
6. Repeatable values (address arithmetic from the arguments; loads from the
   thread struct when nothing writes it) are recomputed in each chunk instead,
   with addresses placed next to their uses (Stage 0: per-chunk addresses are
   needed).
7. Each chunk is extracted with `CodeExtractor` (aggregate arguments,
   `noinline`; one `CodeExtractorAnalysisCache` for all the chunks, as
   HotColdSplitting does).
8. Each chunk's copies are promoted, and each use of a copy's value on entry
   loads it from the carry struct where it is used.

**The compiler's allocas.** The compiler keeps item counts and buffer state in
allocas of the entry block (3,530 in Jpan-Latn, with 625k stores and 11.5k
loads before promotion). The optimizer promotes them to registers, and once the
function is split, allocas shared by chunks would stay in memory (71k stores
left in es_419-chr; codegen 12.6 s). Promoting them before the split, by SROA
over the whole function, costs time growing with allocas × function size
(11.3 s of a 14.1 s split on Jpan-Latn; unsplit, the same cost is most of the
25.7 s of optimization). Instead, a chunk works on a copy of each shared alloca
it uses, loaded in its dispatch block, and promoted within the chunk after
extraction. Each use of the value on entry then loads it where it is used
(loaded in the dispatch block, it would be live from the chunk's entry). How a
copy gets back to the shared alloca was measured on es_419-chr (chunk size
20000; codegen; SROA over the whole function: 162k instructions, 2.72 s):

| copies stored back | instructions | codegen |
|---|---|---|
| in one exit block | 228k | 7.0–7.3 s |
| in a stub per exit successor | 234k | 7.3 s |
| written through at each write | 242k | 3.7 s |
| written through, when live on exit (liveness) | 165k | 2.61 s |

Stored on exit, every value written in a chunk is live to its exits. Written
through at every write, the jumps over skipped kernels store each of their
counts (about 160 per jump block), which in SSA form feed phis that are never
read. With liveness (the blocks on entry to which the alloca may be read before
a whole store; walked back from the reads, by block numbers and bit vectors), a
write is written through only when the alloca is live on entry to a successor
outside the chunk, and no whole store follows it in its block. Following the
paths from each write to the exits changed nothing more. The pipeline kernel's
pass list ends with a `DCEPass` when the option is on: `MemCpyOpt` merges
stores to adjacent carry fields into memsets and leaves their addresses dead
(39k instructions in es_419-chr).

Two other changes were needed:

- **Lock releases by table.** A jump to the end of a phase released the lock of
  every kernel jumped over with a store of its own, each with its own address:
  24,785 of the 28,619 atomic stores of es_419-chr, in blocks of up to 1,045
  stores. The machine scheduler's register-pressure tracking is quadratic in
  such blocks, and inside a chunk they cost 0.3–0.8 s each.
  `releaseSynchronizationLocksByTable` now releases them by a call to a loop over
  a constant table of lock offsets, with the same stores in the same order.
  Only with the option on, for now; it also helps an unsplit function.
- **`PHICanonicalizerPass` bug (fixed for every pipeline).** It matched phi
  entries to predecessors with `std::find`, so a block with two edges from one
  predecessor got a stale incoming value. Chunk size 5000 then crashed in
  SimplifyCFG.

Measured on es_419-chr (output identical to the option off, `-VerifyIR`),
with the copies:

| chunk size | instructions | IR generation | optimization | codegen |
|---|---|---|---|---|
| off | 180k | | 1.85 | 8.9 |
| 1000 | | 0.46 | 0.50 | 2.46 |
| 20000 | 165k | 0.25 | 0.50 | 2.61 |

(declaration about 1.0 s.) With SROA over the whole function instead, chunk
sizes 2000 to 10000 gave codegen 2.52–2.56 s, 40000 gave 3.11 s and 80000
3.79 s. Before the lock table, codegen stayed at 5.4–5.8 s for every chunk
size.

Jpan-Latn (730k instructions; chunk size 10000; output identical), seconds:

| | declaration | IR generation | optimization | codegen | pipeline kernel |
|---|---|---|---|---|---|
| off | 14.2 | 0.3 | 25.7 | 80.9 | 122.9 |
| split, SROA first | 15.5 | 14.7 | 3.2 | 12.3 | 51.3 |
| split, copies | 17.1 | 3.7 | 3.2 | 13.8 | 39.2 |

The split's 3.4 s: promoting the copies 1.7 s, extraction 0.9 s, liveness
0.26 s, planning the write-throughs 0.43 s. (Declarations vary by 2–3 s from
run to run.) The pipeline kernel's time also includes the object cache's IR
hash (`recordIRHash`), which prints the unoptimized module: with the carry
struct a literal type of thousands of fields, printed in full at every use,
that took 22 s and 5.9 GB; the carry struct is a named type now (1.5 s
outside the four phases, max RSS 2.8 GB). Wall time of the whole xlit run:
86.7 s.

Correctness checks (2026-12-07): ctest with `TEST_FLAGS` set to a private cache,
`--pipeline-chunk-size=1000`: 126 of 126 pass (`objcache_test` excluded, since
`TEST_FLAGS` overrides its cache directory); 1,122 of the 1,180 pipelines it
compiled were split. Again with the per-chunk copies: 126 of 126; 1,121 of
1,178 pipelines split. es_419-chr on a 0.9 MB input, identical output with
`-EnableCycleCounter`, `-thread-num=1` and `4`; a warm run compiles nothing.
`--dynamic-multithreading` is broken with the option off too
([known-bugs.md](../known-bugs.md)), so it is untested.

## Stage 2: separate modules compiled in parallel

The plan first had each chunk generated by a task of its own, which needs the
compiler's state split per task, the state types rebuilt in each task's
context and a thread-safety audit of the kernels. Stage 1's split after
generation makes that unnecessary: the chunks already exist as functions once
the pipeline's module is generated and optimized, so only the back end (the
largest cost) has to run in parallel, and the module is split at that point.

### As built (2026-12-07)

- `splitComputeFunction` gives each chunk the function attribute
  `parabix-compute-chunk` (`ComputeChunkAttribute`, `pipeline_kernel.h`).
- `materializeObject` (`orc_jit_backend.cpp`), after the optimization passes and
  when there are at least two compile threads and no `-ShowASM`, calls
  `splitOutComputeChunks`: each chunk is cloned (`CloneModule` with only the
  chunk, and the local functions and constants it uses, defined) into a module
  of its own, written as bitcode, and its body in the pipeline's module is
  replaced by an external declaration. A local *variable* a chunk uses must not
  be copied: it is made external, under a name prefixed with the module's.
  Chunk names already start with the pipeline's name, which is unique in the
  JIT. The chunk module gets the pipeline module's flags; without a debug-info
  version among them its debug info is stripped, as the bitcode reader would do
  (with a warning on stderr for each chunk, which failed seven tests).
- The bitcode is compiled by `ComputeChunks` tasks pushed at the pipeline's own
  level (one per other worker), each reading a chunk into a fresh `LLVMContext`
  and running the back end with its worker's `TargetMachine`. The pipeline's
  thread compiles the rest of the module, then takes the chunks no worker has
  started (claims go through an atomic counter), so it waits only for chunks
  being compiled and the workers cannot deadlock waiting on each other.
- The objects are kept together as a *bundle* (`ParabixObjectCache::
  makeObjectBundle`: a magic, the count, the sizes, then the objects at 16-byte
  offsets), which is the pipeline's single `.o` entry in the cache; its object
  hash covers the whole bundle. Every place that adds a kernel's object to the
  JIT (`addObjects`) adds each object of a bundle. The MCJIT backend, which
  takes one object per module, treats a bundle as a miss and recompiles.
- `-ShowIR` shows the whole optimized module (taken before the split);
  `-ShowASM` turns the module split off.

### Results

Measured on build23 (LLVM 23, M3, 4 compile threads), with fresh private
caches and `--pipeline-chunk-size=1000`; the times are those of the pipeline
kernel's task in `--time-phases` (seconds):

| Jpan-Latn | declaration | IR generation | optimization | codegen | pipeline kernel |
|---|---|---|---|---|---|
| unsplit | 14.2 | 0.3 | 25.7 | 80.9 | 122.9 |
| Stage 1 | 17.1 | 3.7 | 3.2 | 13.8 | 39.2 |
| Stage 2 | 15.0 | 5.2 | 3.2 | 5.3 | 30.9 |

es_419-chr: the pipeline's codegen 2.61 s at Stage 1, 1.30 s at Stage 2.

- Splitting out the modules: Jpan-Latn's 594 chunks take 0.80 s and
  es_419-chr's 168 take 0.17 s, now counted as codegen. A first version
  with `CloneModule` took 0.55 s for es_419-chr, since each clone declares
  every global of the whole module; the chunk modules are now built from the
  globals each chunk uses (`CloneFunctionInto`).
- Warm runs load the bundle: Jpan-Latn 0.96 s wall, "243 from the cache".
- The outputs of both transforms are identical to the unsplit ones, cold and
  warm.
- ctest with `TEST_FLAGS="--object-cache-dir=<private> --object-cache-salt=…
  --pipeline-chunk-size=1000"` and `-E objcache_test`: 126 of 126 pass, and
  1,071 of the cache's objects are bundles.
- Jpan-Latn's compile is now bounded by the kernels of level 0 (43 s, the
  longest a character-class kernel of 37.9 s), not by the pipeline: further
  gains for it are outside this plan.

## Correctness checks for each stage

- Option on against off, identical outputs: xlit's tests, `greptest` (nested
  pipelines), kernel tests, `normalization_test`, the five transforms above on
  their 20 MB inputs.
- `-EnableAsserts` (the invoke/rethrow paths) and `-VerifyIR`.
- `-EnableCycleCounter`, dynamic multithreading (phase functions not inlined),
  `-thread-num=1` and `-thread-num=4`.
- A warm run after a cold run with the option recompiles nothing
  (`-trace-object-cache`). Removing one chunk's entry makes the whole pipeline
  recompile.
- Experiments use `-object-cache-salt`.

## Measurement protocol

Cold and warm wall time with `--time-phases`, `--compile-threads=3`; run time on
20 MB inputs with `-thread-num=4`, alternating old and new, outputs compared
(needs permission). Transforms: es_419-chr, Geminate, Latin-ASCII, Accents-Any,
Deva-Latn. Jpan-Latn (cold start about 259 s) runs in the background.

## Risks

- Run time of the fastest transforms: each chunk call costs a call, the prologue
  loads and the carry stores and loads, once per segment (level `none` cost
  Accents-Any 28%). Small pipelines may need no split at all: apply the option
  only above a size threshold.
- Codegen is superlinear in function size (Stage 0), so Stage 1 gains even where
  the compile threads are busy with other kernels.
- For the largest pipelines (Jpan-Latn), the pipeline analysis (14.2 s) stays
  serial and becomes the largest part of the pipeline kernel's time after
  Stage 2.
- The carry struct may be large where many jumps cross a boundary (Stage 0's
  report tells). Choosing boundaries with few crossings is the remedy.
- Instrumentation paths (cycle counter, PAPI, histograms, illustrator,
  `PRINT_DEBUG_MESSAGES`) carry state across partitions that the audit must
  find. They can stay unsupported with the option on at first, provided the
  option is then refused rather than silently ignored.
- Family kernels, optimization branches and internally synchronized kernels
  need their own checks against the split.
