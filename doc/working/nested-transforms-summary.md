# Nested and inline pipelines for xlit transforms: where the performance stands

Status: summary, 2026-12-21. It covers the performance side of
`xlit --nested-transforms` (issue #31); the framework fixes and the prototype
are described in the plan, removed by `6356312e4` (`git show
6356312e4^:doc/nested-transforms-plan.md`). When the work is done, fold
the conclusions into `doc/xlit.md` and remove this file.

## What nesting was meant to give

With `--nested-transforms`, each transform invoked by a `:: Name;` rule (other
than a built-in one such as NFD or NFC) becomes a nested pipeline kernel,
compiled and cached as a unit. The expected gains were:

- **Cold**, a new composition of cached transforms would compile only its own
  pipeline, a smaller one than the inline plan's, since each nested transform
  is a single kernel in it.
- **Warm**, a cached nested transform would cost one cache entry, not one per
  kernel.
- **Run time**, about the same as inline.

## Measurements

Surveys by `tools/ldml/xlit_config_survey.py`, on 452 transforms with their
20 MB inputs, in four configurations: inline and nested, each in UTF-8 mode
(the default) and Unicode mode (`--utf8-mode=0`). Their results are not in the
repository; they were kept on the measuring machine:

- `~/xlit-config-survey-2026-12-20`: cold, warm, and run times on 1 and 4
  threads, at 4e0e54bca. The warm times of the nested configurations are
  inflated there by two bugs, both since fixed: `-InitialTest` set globally by
  the UTF-8 compiler, and the family-name signature bug (a74072582).
- `~/xlit-config-survey-2026-12-20-warm4t`: warm and 4-thread run times after
  both fixes, at c5085f9bb, on the kept object cache.

The outputs of all four configurations are identical for all 452 transforms.
229 transforms nest at least one transform: 16 nest one, 200 nest two, 11
nest three, and one each nests four and six. The ratios below are geometric
means over those 229, nested ÷ inline, in the same mode.

| | UTF-8 mode | Unicode mode | survey |
|---|---|---|---|
| cold compile (empty cache per transform) | 1.17 | 1.10 | 12-20 |
| warm | 0.98 | 1.01 | warm4t |
| run, 1 thread (time less warm) | 1.05 | 1.07 | 12-20 |
| run, 4 threads (time less warm) | 1.89 | 1.68 | warm4t |
| total, 4 threads (including warm) | 1.45 | 1.40 | warm4t (12-20: 1.44, 1.40) |
| speed-up of the run from 1 to 4 threads, inline | 3.10 | 2.99 | 12-20 |
| the same, nested | 1.75 | 1.92 | 12-20 |

The 4-thread run ratio grows with the number of nested transforms (UTF-8
mode; transforms whose inline run takes over 0.02 s): 1.55 with one, 1.88 with
two, 2.97 with three. The worst cases are si-ar (0.11 → 0.72 s), cs-am
(0.45 → 1.82 s), es_419-chr (0.22 → 0.97 s) and Ethi-Latn (0.06 → 0.22 s,
one nested transform). cs-am nested is slower on 4 threads than on 1 (1.40
against 1.29 s).

So, as things stand, nesting saves nothing warm, costs 10–17% cold, and costs
40–45% of total time on four threads.

## (a) Warm and cold compile: why the expected savings cancel out

### Warm time is xlit's analysis and pipeline construction, which nesting does not skip

`xlit --time-phases` on warm runs (UTF-8 mode, one line of input; the phase
times are each phase's own time):

| transform | analysis | pipeline build | compile, inline → nested |
|---|---|---|---|
| Hani-Latn | 0.83 | 0.57 | 0.014 → 0.011 |
| Hant-Latn | 0.85 | 0.59 | 0.025 → 0.020 |
| Han-Latin/Names | 0.86 | 0.30 | 0.033 → 0.025 |
| Jpan-Latn | 0.53 | 0.15 | 0.045 → 0.021 |
| si-ar | 0.23 | 0.15 | 0.029 → 0.020 |
| Ethi-Latn/Beta_Metsehaf_Geminate | 0.23 | 0.13 | 0.038 → 0.022 |
| cs_FONIPA-ko | 0.02 | 0.03 | 0.018 → 0.012 |
| Hang-Latn | 0.02 | 0.04 | 0.016 → 0.013 |

- **Analysis and pipeline build are identical in both forms.** They make up
  most of a warm run. The only phase nesting shortens is the compile phase
  (cache lookups, loading, linking), and only by 3–24 ms. Pipeline build grows
  by about as much (up to 20 ms; Jpan-Latn 0.142 → 0.162 s), so the warm
  totals come out equal.
- **The cache key of a nested pipeline is computed from its built kernels.**
  `makePipelineHashName` hashes the signature, which lists the kernel names. To
  find a cached nested transform, xlit therefore does everything it does
  inline:
  - analyses the transform's rules;
  - chooses the plan's shape;
  - builds every kernel and looks it up in the cache.

  On cs-am, the nested am_FONIPA-am still costs 0.08 s of analysis and
  0.065 s of shape choice, more than half of the 0.25 s run. The nested run
  constructs and looks up more kernels than the inline one, not fewer
  (Hani-Latn: 313 against 309; Jpan-Latn: 1141 against 1118).
- **A cached nested pipeline still loads every kernel it calls.** Its object
  code calls each kernel's functions by symbol, so a nested transform costs one
  more cache entry, not one instead of many.
- **The dearest analysis is often in the top-level transform, which is never
  nested.** In Hani-Latn, DisambiguateOrder (0.28 s) and the shape groups
  (0.45 s) are spent on Hani-Latn's own rules. Its nested transforms
  (Han-Spacedhan, Fullwidth-Halfwidth) cost a few milliseconds. Only a cache
  of whole plans, keyed before analysis, would save this.

To realise the warm saving, a nested transform needs a cache key known before
its analysis. That key must cover everything that shapes its pipeline: the
rule file's contents, the mode, the masks and streams that cross the
boundary, and the character set reaching it. Analysis and kernel construction
must then be skipped on a hit, which in turn needs the nested pipeline's
object to resolve its kernels without the C++ kernel objects.

### Cold compile of a new composition: the outer pipeline is still most of the work

Test (UTF-8 mode, a fresh object cache for each form): compile Beng-Arab and
Gujr-Deva, then compile Beng-Deva. Beng-Deva nests the same Bengali-InterIndic
as Beng-Arab and the same InterIndic-Devanagari as Gujr-Deva.

- Both nested pipelines are reused, so only the outer pipeline is compiled
  (one `Wrote` line).
- Inline reuses every kernel too, since kernels are cached one by one, and
  likewise compiles only its pipeline kernel.
- The pipeline kernel takes 0.77 s nested against 0.82 s inline. The run takes
  0.82 s against 0.87 s wall.

The inline Beng-Deva pipeline has 186 kernels in 96 partitions; the nested
Bengali-InterIndic pipeline has 9 kernels. Beng-Deva is "filter; NFD;
Bengali-InterIndic; InterIndic-Devanagari; NFC". The filter and the
normalization frames, which stay inline (built-in transforms are not nested,
and the nested builder shares the normalization frames), and the glue around
the nested kernels make up most of the outer pipeline. The cost of a cold
compile is dominated by that one pipeline kernel (see
`doc/working/split-pipeline-compilation.md`). Taking two small transforms out
of it saves about 6%.

With an empty cache (the 12-20 survey), nesting costs 10–17% more:

- every nested pipeline is one more pipeline kernel to declare, optimize and
  generate;
- each level of nesting adds a level of the compile queue, and levels are
  barriers: cs-am warm has 5 levels nested against 3 inline;
- there are more kernels at the boundaries: the selection of outputs, and the
  streams each nested pipeline recomputes from the basis.

## (b) Run time: the pipeline structure behind the regressions

### A nested pipeline runs one segment at a time

xlit declares a nested pipeline's outputs `UnknownRate(), ManagedBuffer()`.
Its inputs are `GreedyRate`, `Deferred()`. A kernel with variable rates
cannot be run data-parallel: a later segment needs the item counts that the
earlier one produces. `isKernelStateFree` therefore makes such a nested
pipeline stateful (the fix of "Variable-rate outputs on several threads" in
the plan), and the calling pipeline runs it one segment at a time.

- Inline, the same transform is spread over its own partitions. Its state-free
  kernels run data-parallel, and the partitions of different segments run
  concurrently on the four threads.
- Nested, all of the transform's partitions run inside one stateful kernel
  call on the calling thread. The nested pipeline is compiled without threads
  of its own (`InternallySynchronized()`). It becomes a serial stage: by
  Amdahl's law it bounds the speed-up of the whole run, which falls from
  about 3.0 to 1.75–1.9.
- Each nested transform is such a stage. Consecutive nested transforms
  overlap only as a pipeline (segment i in the second while segment i+1 is in
  the first), which is why the 4-thread ratio rises with their number.
- When nearly all the work is in nested transforms (cs-am: am_FONIPA-am and
  cs-cs_FONIPA), four threads gain nothing and lose to synchronization: 1.40 s
  against 1.29 s on one thread.

This is a property of the current structure, not of nesting. A nested pipeline
could run its partitions on the calling pipeline's threads, or be
data-parallel when its rates allow. Its rates are variable because a
transform's output length is not known in advance. Two ways out:

- the nested pipeline could take its threads from the caller's pool;
- the plan could nest only transforms whose own pipeline gives little
  parallelism anyway.

### Costs at the boundary (one thread: 5–7%)

On one thread the nested runs are 1.05× (UTF-8) and 1.07× (Unicode) the
inline ones. The boundary adds work that the inline plan avoids, seen in the
nested Bengali-InterIndic pipeline (`-PrintPipelineGraph`) and in the kernel
counts:

- **Recomputation.** The nested pipeline gets the basis streams and the masks,
  and recomputes the derived streams it needs: in UTF-8 mode, its own text
  positions and character classes (`TextPositions8`, `Div32Code`), since the
  nested builder makes its own Unicode segments. Inline, these are often
  shared with the neighbouring transforms: the "same as another" kernels.
- **Copies of the outputs.** Each output is compressed inside the nested
  pipeline (`streamCompress`), then copied to the pipeline's output
  (`StreamSelect`).
- **Buffers.** The managed outputs grow dynamically and are all globally
  shared (`updateInterPartitionThreadLocalBuffers`), never thread-local. The
  greedy inputs are masked after their final item count
  (`zeroInputAfterFinalItemCount`), and the `Deferred()` inputs hold back the
  bytes kept for lookahead and hand them over again.
- **Invocations.** A nested pipeline is `MustExplicitlyTerminate()`: the caller
  invokes it again until its sink partitions have terminated. Each invocation
  pays the pipeline's own segment-loop overhead.
- **Optimization across transforms is lost.** Inline, the plan may shape and
  group the rules of consecutive transforms together ("shape groups"; where it
  applies), and CSE merges equal kernels across them. Nesting fixes the
  boundary.

The first two are confirmed from the graph. The share of each item in the
5–7% has not been measured.

## Open work

1. A cache key for a nested transform that is known before its analysis, with
   analysis and kernel construction skipped on a hit (section a). Without it,
   nesting cannot reduce warm time. Even with it, the gain is limited to the
   nested transforms' share of the analysis, which is small for the
   transforms with the dearest warm times.
2. Parallelism inside a nested pipeline, or a rule for which transforms to
   nest, before nesting is used for speed on several threads (section b).
3. Measure the boundary costs one by one on one thread (section b).
4. How nested pipelines declare their inputs (plan, step 2): since
   `f79106ca2`, `ProgramBuilder::makeKernel` makes their Fixed, PartialSum and
   Greedy inputs Deferred; xlit still declares its own as `GreedyRate`,
   `Deferred()`. What is left is whether xlit needs its own declarations.
