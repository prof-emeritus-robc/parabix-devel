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
   reproduced with the test. It may be problem 4 or the race below.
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

The race found with the reproduction is in `doc/known-bugs.md` ("Nested
pipelines"). Several threads run the segments of a nested pipeline at once,
and when a dynamic buffer between two of its kernels grows, its released
buffers are sometimes released twice.

## Steps

1. Fix the race on a dynamic buffer inside a nested pipeline (known-bugs). Find
   which call sites release the buffers: the producer's
   `freePendingDeletions`, the expansion, or the nested pipeline's own
   prologue. Then compare their locking with the same buffer in a main
   pipeline, where the inline reference passes. Then add the four-thread
   variants with the copy kernel to `nested_pipeline_outputs_test`.
2. Fix `-TraceDynamicBuffers` with a nested pipeline on several threads.
   Before step 4 it crashed in `allocateOwnedBuffers` at compile time; check
   it again now.
3. Make the nested path of `ProgramBuilder` cheap (problem 5): keep
   `generateUncachedKernels` and the thread-count scalars for the program.
   Then measure the load of a cached nested pipeline again.
4. A run-time form of `CreatePipeline` (problem 6): the input and output
   bindings given as vectors of `Binding`. The templated form would build on
   it.
5. The prototype of the issue: `xlit --nested-transforms`, one nested pipeline
   per `:: Name;` transform. Check its outputs against the inline plan over
   the transform test data and the large inputs. Look again for problems 1
   and 2 here.
