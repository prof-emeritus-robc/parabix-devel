# Working plan: transforms as nested pipelines (issue #31)

Issue [#31](https://github.com/prof-emeritus-robc/parabix-devel/issues/31)
proposes compiling each `:: Name;` transform of a compound transform as a
nested pipeline kernel, so that xlit can cache and reuse it as a unit. This
working plan records what the pipeline framework needs first. When the work
is done, what remains true goes into `doc/xlit.md` and this file is removed.

## The problems listed in the issue, and their state

The issue found these with a prototype of `xlit --nested-transforms`, which
was not committed. The reproduction now is `tests/nested_pipeline_outputs`: a
nested pipeline that repeats each byte k times, with a choice of declarations
for its output and for the pipeline. Its ctest entry,
`nested_pipeline_outputs_test`, runs the variants that pass deterministically.

1. *An intermittent crash on a cold compile, in `PipelineCompiler::getReference`
   via `calculateNumOfLinearItems`.* Not reproduced yet.
2. *A crash at the end of a long input with variable-rate outputs.* With the
   prototype below, the end of the output was lost, and the heap was overrun
   with several deferred inputs (both fixed); see "The prototype".
3. *No output for an expansion by 8.* Not reproduced: k = 8 gives the right
   output, up to 8.8 MB.
4. *A compile-time crash in `setConsumedItemCount` (from
   `readExternalConsumerItemCounts`) for a `BoundedRate(0,8)` output, managed
   or not.* Fixed (2026-12-20) by two changes:
   - A nested pipeline treated an output buffer owned by the outer pipeline as
     its own. It allocated and released the buffer, and it read a consumed
     count that is not passed to it. Such an output is now unowned
     (`PipelineAnalysis::identifyOwnedBuffers`), so the nested pipeline writes
     through the `ExternalBuffer` that `KernelCompiler` expects.
   - A pipeline was compiled as nested only if it was declared
     `InternallySynchronized()` (`PipelineAnalysis::IsNestedPipeline`). A
     nested pipeline without the attribute was compiled as a main program,
     with threads of its own and with returned output buffers (whose
     allocation multiplied a null expected size). `ProgramBuilder::makeKernel`,
     the nested path, now adds the attribute, and `compile` makes the program
     kernel.
5. *Loading a cached nested pipeline costs about 0.26 s.* Not reproduced in
   the framework (2026-12-20). `tests/nested_pipeline_outputs -stages=20
   -stage-kernels=10` chains 21 nested pipelines of 200 distinct kernels in
   all: warm, it runs in 20 ms against 18 ms for the same kernels inline
   (`-nested=false`), about 0.1 ms per nested pipeline. Cold, the nested form
   compiles faster (0.74 s against 1.38 s), as its pipelines are compiled in
   parallel. The suspected cause, a `generateUncachedKernels` call for each
   nested pipeline, adds a barrier between groups of cache loads in the
   compile queue, but a cached kernel loads in tens of microseconds. So the
   prototype's cost lies in xlit's own work for each nested transform, or in
   the framework of a8bc19e0d; `xlit --time-phases` should place it (step 2).
   Resolved (2026-12-20): the "warm" runs compiled again, from the two bugs
   of the survey below; with both fixed, Latin-Hangul on ko-t-cs-fonipa takes
   0.12 s warm nested and inline.
   Forty cold compiles of the same program (`-ForcePipelineRecompilation`,
   one and four threads) did not reproduce problem 1 either.
6. *`CreatePipeline` takes the number of input and output streams at compile
   time.* xlit needs a nested pipeline whose bindings (the masks, the
   streams of a transform) are known only at run time. Done (2026-12-20):
   `CreatePipeline(driver, PipelineConfig)` takes the bindings as vectors of
   `Binding` (with their rates and attributes), the pipeline's attributes and
   an optional signature, and returns a `ProgramBuilder`; the typed form
   collects the same `PipelineConfig` from its arguments and makes its kernel
   with the same function (`ProgramBuilder::makePipelineKernel`), so the two
   forms give the same kernel and share its cache entry. One stream set may
   be given to only one input of a pipeline: two masks that are the same
   stream set must be passed once. `nested_pipeline_outputs -runtime` builds
   its nested pipelines this way, and `-stage-extra=m` gives each stage m
   more streams in and out (with `-stage-unknown`, all `UnknownRate(),
   ManagedBuffer()`, as xlit's text and masks would be).

Found with the reproduction and fixed (2026-12-20):

- *Variable-rate outputs on several threads.* `ALLOW_INTERNALLY_SYNCHRONIZED_KERNELS_TO_BE_DATA_PARALLEL`
  let the outer pipeline run every internally synchronized kernel data-parallel,
  whatever its rates. A data-parallel kernel starts its next segment from the
  item counts that the outer pipeline computes before the call, which only fixed
  rates allow. With an unknown-rate output, a later segment got the counts of an
  earlier one: the produced count went backwards, and stdout then wrote zeros
  without end, or a grown buffer was released twice. `isKernelStateFree` now
  requires the same rates of an internally synchronized kernel as of any other.
  A nested pipeline with fixed rates still runs data-parallel; with a variable
  rate it runs one segment at a time.
- *Cache key.* A nested pipeline's signature did not include its own attributes
  or the rates, attributes and types of its own bindings, so variants that
  differed only in those shared a cache entry. `PipelineBuilder::makeKernel` now
  adds them.
- *Two inputs of a pipeline given one stream set.* `PipelineBuilder::makeKernel`
  detects it, but its error report took the pipeline's input vertex for a
  kernel and crashed. It now reports the input.
- *`-TraceDynamicBuffers`.* A kernel that manages stream sets of its own
  (`KernelFlags::HasInternallyManagedStreamSet`, which every pipeline kernel
  has) declares the expansion callback and the pipeline handle as arguments
  of its segment function. The outer pipeline passed them only to a kernel
  with a managed output port, so a nested pipeline with a fixed-rate output
  got two arguments too few. The caller now tests the same flag. Also, an
  unknown-rate output without `ManagedBuffer()` is managed, but its buffer
  had no expansion history: with no port to trace, no callback was generated
  and a null one was passed. Such an output is now traced like a
  `ManagedBuffer()` output.

## The prototype (2026-12-20)

`xlit --nested-transforms` (`RulePipelineBuilder::nestedTransform`) applies
each transform invoked by a `:: Name;` rule, other than a built-in one, as a
nested pipeline made with the run-time `CreatePipeline`; `--nested-transforms-trace`
reports each one, nested or inline and why. It works in both modes, each
compared with the inline plan of its own mode: `RulePipelineBuilder::nestedTransform`
in Unicode mode, `UTF8PipelineBuilder::nestedTransform` in UTF-8 mode (with
the 8 basis streams of the UTF-8 code units and the masks as UTF-8 masks
crossing the boundary; the nested builder makes its own Unicode segments).

- What crosses the boundary are streams: the text, and the `apply` and
  `bounds` streams of each mask in effect (the regions of line mode are masks
  too), each distinct stream once (one stream set may be given to only one
  input), returned kept in step. The outputs are `UnknownRate(),
  ManagedBuffer()`; the inputs `GreedyRate(1)` (the text) or `GreedyRate()`
  (the masks), `Deferred()` (see below).
- The other state of the builder is set by `transform` for the transform
  applied, saved and restored around it by `applyAnalysis` (the runs deleted
  by the step before), or lives within a conversion group. A transform invoked
  while a stream of that state is in effect (runs deleted before it, the
  hybrid's bytes, a stage on other positions, front-letter revisits) is
  applied inline, as are built-in transforms. The nested builder shares the
  normalization frames and applies its transform inline; the transforms that
  transform invokes are nested in turn.

Results: `:: Devanagari-InterIndic;`, `:: InterIndic-Bengali;` (insertions
and deletions) and Devanagari-InterIndic under a filter, each nested alone,
give the inline output on one and four threads, and so does Devanagari-Bengali
(a filter, then the two nested), clean under Guard Malloc since the fixes below.

Over the CLDR test data (2026-12-20): of the 290 test files, 203 nest at
least one transform, none falls back to applying one inline, and all 290 give
the output of the inline plan, with the IR of both verified (`-VerifyIR`, a
fresh object cache). `QA/xlit_nested_transforms_test.py` checks
Devanagari-Bengali by default and, with `--extended-testing`, Latin-Hangul,
ko-t-cs-fonipa, InterIndic-Bengali and every test file.

Warm, a nested plan can cost more than the inline one: Latin-Hangul on the
104 lines of ko-t-cs-fonipa takes 0.9 s nested against 0.12 s inline
(Devanagari-Bengali: 0.10 s both). This was problem 5: the second run
compiled again (see the survey below); now 0.12 s both.

Framework problems found with it, each reproduced with
`tests/nested_pipeline_outputs -delete` (deletions in the nested pipeline,
by `FilterByMask`):

- *The end of the output lost* (problem 2 of the issue, or close to it).
  Fixed: the calling pipeline took a nested pipeline's final invocation as its
  termination, before the partitions after a variable-rate one had run their
  final strides. `ProgramBuilder::makeKernel` now makes a nested pipeline
  `MustExplicitlyTerminate()`: the caller invokes it again until its sink
  partitions have terminated.
- *Input lost with fixed-rate inputs* (`doc/known-bugs.md`): a nested
  pipeline's partitions may need more input than a stride of the pipeline
  kernel, and the caller takes what it gives as processed. Declaring the
  inputs `GreedyRate`, `Deferred()`, as grep's nested colorization pipeline
  does, avoids it. Open: the framework could make that the rule for nested
  pipelines, or give the pipeline kernel the stride its partitions need.
  `UnknownRate()` inputs on a nested pipeline overflow the stack in a compile
  thread, and `BoundedRate(0, 1)` inputs hang.
- *A heap overrun with several deferred inputs, and a hang on inputs over
  about 10 KB.* Fixed, in two parts (found with the debug build, Guard Malloc
  and `-jit-symbol-map`, which names the frames of JIT code):
  - A managed output read in its producer's partition (an `UnknownRate(),
    ManagedBuffer()` output of one nested pipeline read by the `Greedy`,
    `Deferred()` input of the next) kept the default thread-local locality:
    it was given a thread-local slot of size 0, and no consumed count.
    `updateInterPartitionThreadLocalBuffers` now makes every managed output
    globally shared. Its consumer's greedy input is then masked
    (`zeroInputAfterFinalItemCount`), which sized the copy from the port's
    maximum, 0 for a greedy rate; the least size is now a block.
  - A kernel whose inputs are all `Greedy` took the first input to close for
    the start of its final segment, and was then called again and again in
    that segment with nothing to take, while the producer of another input
    could close only in a later segment. Such a kernel is now in its final
    segment only once all its inputs are closed (`checkForSufficientInputData`).
- *A UTF-8 character split by the end of the input given* (UTF-8 mode: in
  Devanagari-Bengali, one character in about every 1024 bytes left
  unconverted). A kernel within a nested pipeline reading a pipeline input
  with `LookAhead(3)` (the character classes of UTF-8 mode, marked at the
  first byte) had its lookahead cleared, as if the calling pipeline applied
  it; but the caller applies none to a `Greedy` input, so the kernel
  classified a character split by the end of the bytes given without its
  last bytes. The consumers of a `Greedy` input of a nested pipeline now keep
  their lookahead (`PipelineAnalysis`, buffer analysis): they hold back the
  bytes they cannot yet read past, which the `Deferred()` input returns.
- *Invalid IR for a nested transform within a nested one* (ko-t-cs-fonipa and
  ko-t-cs crashed in LLVM's register allocator; Latin-Hangul alone gave
  invalid IR without crashing). A partition root whose consumers propagate
  their termination enters its terminated block from the loop entry too,
  before the thread-local memory is laid out for its strides, but the loop
  exit took the layout made for the kernel call. The terminated block now has
  phis of the thread-local base address and offsets, fed on each edge
  (`updateThreadLocalMemoryTerminationPhiNodes`).

Survey of 2026-12-20 (`tools/ldml/xlit_config_survey.py`, 452 transforms
on their 20 MB inputs; results in `~/xlit-config-survey-2026-12-20`): nested
and inline outputs are identical in both modes. 229 transforms nest at least
one transform. Over those, nested against inline (geometric means): cold 1.17
(UTF-8) and 1.10 (Unicode); run 1.05 and 1.07 on one thread, 1.87 and 1.65 on
four, as a nested pipeline with variable rates runs one segment at a time
(see "Variable-rate outputs on several threads"); warm 8.6 and 1.4, inflated
by two bugs that made the second run compile again: the UTF-8 compiler set
the global `-InitialTest` while compiling a kernel, renaming the kernels made
after it (fixed in `lib/ucd/utf/utf_compiler.cpp`), and a family kernel's
name in a pipeline's signature depended on whether the compile threads had
declared the kernel yet (`Kernel::getFamilyName` includes its state flags; the
pipeline builder now waits for the kernels it has queued,
`BaseDriver::waitForKernelDeclarations`, before it lists the family calls).
The wait costs no measurable cold time: the compile threads do the same work,
and the main thread would wait for it later anyway (A/B on cold compiles,
alternated, 2 or 3 runs each: medians within ±4% on 7 xlit cases and 1.02 on
greptest, outputs identical; `~/family-wait-ab-2026-12-20`).
Measured again after both fixes on 10 transforms
(`~/xlit-config-survey-2026-12-20-warm-sample`), the nested warm times equal
the inline ones in both modes (ky-am 0.26 s against 7.68 s, Hani-Latn 1.49 s
against 61.5 s, it-ja in Unicode mode 0.16 s against 1.29 s).

## Steps

1. Measure the cost on four threads of nested pipelines run one segment at a
   time. Done (2026-12-21): `doc/working/nested-transforms-summary.md`, with
   the compile and run-time issues behind the remaining costs.
2. Decide how nested pipelines should declare their inputs (above), and fold
   what remains true into `doc/xlit.md` and the framework's documents.
