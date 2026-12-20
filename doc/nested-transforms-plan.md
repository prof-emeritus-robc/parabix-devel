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
2. *A crash at the end of a long input with variable-rate outputs.* Not
   reproduced with the test. It may be problem 4, or the variable-rate
   outputs on several threads below (both fixed).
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
5. *Loading a cached nested pipeline costs about 0.26 s.*
   `ProgramBuilder::makeKernel` calls `generateUncachedKernels` for every
   nested pipeline, as for the program, and adds the program's command-line
   scalars (the thread counts) as inputs. Open.
6. *`CreatePipeline` takes the number of input and output streams at compile
   time.* xlit needs a nested pipeline whose bindings (the masks, the
   streams of a transform) are known only at run time. Open.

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

## Steps

1. Make the nested path of `ProgramBuilder` cheap (problem 5): keep
   `generateUncachedKernels` and the thread-count scalars for the program.
   Then measure the load of a cached nested pipeline again.
2. A run-time form of `CreatePipeline` (problem 6): the input and output
   bindings given as vectors of `Binding`. The templated form would build on
   it.
3. The prototype of the issue: `xlit --nested-transforms`, one nested pipeline
   per `:: Name;` transform. Check its outputs against the inline plan over
   the transform test data and the large inputs. Look again for problems 1
   and 2 here.
