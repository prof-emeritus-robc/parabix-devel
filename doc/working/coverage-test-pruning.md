# Code coverage and test pruning plan for parabix-devel

Status: 2026-12-28. Steps 1 to 3 are done and on master (see [coverage.md](../coverage.md)); step 4 is open;
the pilot measurements are from master `43aec9beb`.

Measure coverage per case, not per CTest test, on the host branches, the edges of the JIT-generated IR and the kernels compiled. Then treat tests by kind: give tests of Unicode data kernels better data, and prune only tests that are grids of settings. Pipeline code is covered once, by its own tests, and never counts as a reason to keep a case elsewhere.

- **Tooling:** clang source-based coverage in a separate `ARTIFACT_MODE=Single` build, with the object cache off so generator code is counted.
- **JIT code:** a small pass in the JIT optimization pipeline records which branch edges of the generated code ran; without it, host coverage keeps only 23 cases and misses most of what differs.
- **Safeguards:** race repeats, one case per thread count, segment size, block size and input-length class, documented regression cases and error-checking cases are pinned to core; removals are checked by replaying known bugs.
- **Removed means extended, not deleted:** `QA/test-tiers.json` lists the extended tests and cases. `ctest` runs the core tier between steps; the daily run of CI runs everything on linux-x64 and linux-arm64 in turn, and a release on every platform.
- **Status:** the core tier is chosen for the whole suite: at first 86 of 148 tests, passing in 7¼ minutes on 2 cores with a cold object cache and 1¾ minutes with a warm one.

## Pilot: nested_pipeline_outputs_test

On master `43aec9beb`, 137 of the 386 cases keep all of the test’s stable coverage on three layers, with the race and configuration safeguards, in 41% of its run time. Host branch coverage alone would keep only 23 cases, which shows why it can’t be the only measure.

Setup: clang 18 coverage build (`ARTIFACT_MODE=Single`, Release) on a 4-core cloud machine; every case run 3 times, each with its own profile, JIT edge file and empty object cache; sets are the intersection of the 3 runs.

| Measure | Elements covered | Cases kept | Time kept (instrumented) |
| --- | --- | --- | --- |
| All 386 cases | 12,586 | 386 | 121.5 s |
| Host branch outcomes only | 4,737 | 23 | 11.1 s |
| Host + JIT edges + kernel sets | 12,586 | 110 | 37.4 s |
| Same, with safeguards (47 pinned) | 12,586 | 137 | 49.5 s |

- **JIT edges matter most.** The generated code adds 7,500 edges to 4,700 host branch outcomes, and needs 109 cases on its own against 23 for host coverage.
- **Removals come from the size grid.** 233 of the 284 size-grid cases (9 lengths × 8 variants × 2 thread settings × 2 block sizes) add nothing; the delete, variant and stage cases mostly stay.
- **Threads make coverage noisy.** 378 of 386 cases reach some element in only some runs, and 130 elements (1%) are reached unreliably. In a single run the five identical race repeats differed by 21 to 52 elements each, so one run would call every repeat unique. Hence the 3-run intersection.
- **Pins:** the 30 short-segment race cases, plus 17 cases so that every thread count, segment size, block size and input-length class appears at least once.
- **Caveat:** `llvm-cov` reported about 1,150 functions with mismatched data, inline functions compiled into both the test program and the library; their lines are left out. Mapping inline functions to one object (or linking the test statically) fixes that in the real job.
- **Run cost:** each full pass took 2 min to run and 2.8 min to reduce to sets on 4 cores; the clang build took about 12 min from clean.

The pilot's scripts and its JIT pass (a prototype of about 85 lines in `driver.cpp`) were not committed; step 1 of the rollout replaced them with `QA/coverage_report.py`, `QA/testcase.py` and `JITCoveragePass` (`lib/kernel/pipeline/driver/jit_coverage.cpp`).

## Tooling and build configuration

Use clang’s source-based coverage (`-fprofile-instr-generate -fcoverage-mapping`, read with `llvm-profdata` and `llvm-cov`) in a separate `build-cov` tree, not gcov. It gives branch coverage per process with no shared `.gcda` files, so cases can run in parallel and each writes its own profile. The LLVM 18 toolchain that CI already installs has it; on Ubuntu it also needs `libclang-rt-18-dev` for the profile runtime.

- **Configure:** `CC=clang-18 CXX=clang++-18 cmake -DCMAKE_BUILD_TYPE=Release -DARTIFACT_MODE=Single -DCMAKE_C_FLAGS/CMAKE_CXX_FLAGS="-fprofile-instr-generate -fcoverage-mapping"` plus the same flag on the exe and shared linker lines. The CMake option `PARABIX_COVERAGE=ON` now wraps this, so nobody copies flags by hand ([coverage.md](../coverage.md)).
- **One library:** `ARTIFACT_MODE=Single` builds one `libparabix.so`, so `llvm-cov` needs only `-object libparabix.so` beside each tool, not 40 libraries.
- **Release, not Debug:** coverage mapping comes from the front end, so -O2 keeps exact counts and the run stays close to CI speed. Debug would also change which `assert` paths exist.
- **Object cache off:** a kernel found in `~/.parabix/objcache` is loaded without generating its IR, so the generator code never runs and its lines read as unexecuted. Every coverage run sets `PARABIX_OBJECT_CACHE_DIR` to an empty directory per case (or passes `-enable-object-cache=false`). The pilot does this; cached and uncached coverage of the same case differ completely.
- **Excluded files:** `third_party/`, LLVM headers and `research/` via `-ignore-filename-regex`, so the numbers are about Parabix code.
- **Where it runs:** by hand on linux-x64, when the core tier is to be chosen again. It takes hours, so it is not part of the daily CI.

## JIT-generated kernel code

Host coverage sees the C++ that generates kernels, not the IR it generates, so measure three layers and treat a case as redundant only when it adds nothing in any of them.

1. **Generator coverage (host, clang):** which code-generation paths ran, in pablo, the kernels’ `generate*` methods and the pipeline compiler. Most Parabix logic lives here, so this layer already separates many kernel shapes. It says nothing about what the generated code did with the data.
2. **Edge coverage of the generated IR:** a function pass at the end of the JIT optimization passes (`JITCoveragePass`, `lib/kernel/pipeline/driver/jit_coverage.cpp`), turned on by `PARABIX_JIT_COVERAGE_FILE`. Every edge out of a conditional branch or switch gets a block that stores 1 into a host byte array; at exit the taken edges are written as `function:branch:successor`. This covers the pipeline compiler’s run-time logic (segment hand-over, final strides, buffer growth), where the Dec 24 race lived. The pilot below used an 85-line prototype of it in `driver.cpp`.
3. **Configuration coverage:** the set of kernels compiled for a case (their cache signatures, read from the per-case object cache directory) and the run-time settings that select code paths only by timing: thread count, segment size, `-BlockSize`, input length class. For parameter grids, the existing IPOG covering arrays (`QA/xlit_combinatorial/covering.py`) pick a 2-way or 3-way covering subset instead of the full product.

Limits of layer 2, and what to do about them:

- **Names are per build.** `function:ordinal` is stable across processes of one build, which is all one analysis run needs; never compare edge sets across commits.
- **After optimization.** Edges are counted on the optimized IR, so branches folded by InstCombine or SimplifyCFG don’t exist to cover. Instrumenting before optimization is possible but slows the code and distorts what runs.
- **No source line.** An edge names a generated function, not the C++ line that emitted it. A later step can tag each `CreateCondBr` in `KernelBuilder` with the caller’s `std::source_location` as debug info, so `llvm-cov`-style reports point at generator lines. Not needed for pruning.
- **Baked addresses.** The counter address is a constant in the code, so coverage runs must not reuse cached objects (already required for layer 1).
- **LLVM’s own SanitizerCoverage** (`-fsanitize-coverage=inline-8bit-counters`) is the off-the-shelf alternative, but it relies on linker-made section start and stop symbols, and I haven’t checked that the ORC JIT path resolves them; the hand-written pass needs no linker support.

## Per-case collection

The unit of coverage is one case: one tool invocation by a test driver, not one CTest test. `nested_pipeline_outputs_test` is one CTest entry but 386 cases, and greptest is one entry over 663 grep cases; only per-case data can show which of them repeat each other.

1. **A shared helper, `QA/testcase.py`.** Each driver builds its case list as today, then runs each case through `testcase.run(case_id, cmd, ...)` instead of `subprocess.run`. The id is stable and readable: driver name plus the canonical flags plus an input tag, for example `nested_pipeline_outputs:-runtime -stages=3 -stage-kernels=2 -stage-extra=2 -segment-size=1 -thread-num=4:40001`. Repeats of the same case get `#2`, `#3` suffixes.
2. **Coverage mode in the helper.** With `PARABIX_COVERAGE_DIR` set, the helper gives the process `LLVM_PROFILE_FILE=<dir>/<hash of id>.profraw`, `PARABIX_JIT_COVERAGE_FILE=<dir>/<hash>.jit`, an empty object cache, and writes `<hash>.json` with the id, argv, input size, exit status and time. Without it, the helper is a plain `subprocess.run` and costs nothing.
3. **C++ kernel tests** (`tests/test_*.cpp` via `parabix_add_kernel_test`) are one process each, so each executable is one case until it is worth splitting; a `--only=<name>` flag in the `testing` library would make each sub-test its own case later.
4. **Merging per case:** `llvm-profdata merge -sparse` per profile, then `llvm-cov export -format=text` with branch regions, reduced to a set of covered branch outcomes `(file, line, column, true|false)`. Stored as one compressed bit vector per case over a shared index, so 2,000 cases fit in a few MB.
5. **Drivers first:** start with the drivers that have many cases and long run times (nested_pipeline_outputs, greptest, proptest, normalization, the xlit drivers), since the helper is a small change per driver. The pilot did the same thing without changing the driver, by replacing `subprocess.run` in the imported module.

## Finding redundant cases

A case is redundant when every element it covers, on all three layers, is also covered by the cases that stay, and no safeguard pins it. Finding the smallest such set is set cover, so use the standard greedy approximation.

1. **Stable sets.** Run each case 3 times in the coverage job. Its set is the intersection of the runs; elements reached in only some runs are marked unstable. A case that is the only one to reach an unstable element can’t be shown redundant and stays.
2. **Greedy by gain per second.** Repeatedly keep the case that adds the most not-yet-covered elements per second of run time, until everything covered by the full suite is covered. Ties go to the shorter case.
3. **Reverse pass.** Walk the kept cases from last to first and drop any whose elements are all covered by the other kept cases. Greedy alone leaves a few of these.
4. **Safeguards (pinned cases, never removed by the analysis):**
   - Cases a driver names as the regression for a past bug, such as the issue #31 list at the top of `nested_pipeline_outputs_test.py`. Each gets a `pin="<commit or issue>"` in its id.
   - Race and timing cases: repeated runs with `-segment-size=1` and more than one thread, like the 30 that catch the Dec 24 race. A race is a timing window, not a path, so coverage sees nothing new in the 2nd to 5th repeat. Keep the repeat count the driver chose.
   - At least one case per value of thread count, segment size, `-BlockSize` and input-length class (0, under a block, partial final stride, many segments). Coverage can’t tell these apart either.
   - Cases that check an exit status or an error message (`input_errors_test`, `utf8_errors_test`), since equal coverage with a different oracle is not the same test.
5. **Fault replay before any removal takes effect.** Build the commits just before known fixes (for example the race fix `e98bd3f22` and the `clearUnwrittenOutputData` fix `d79e1fc`) and check that the core suite still fails there. If it doesn’t, the case that caught it goes back to core and gets pinned.
6. **Platform code.** Coverage is measured on linux-x64 only, so arm64 lowerings and macOS or FreeBSD paths are not measured. Those platforms run the core suite, plus any case that only they exercise, marked by hand.

## Better data, or fewer cases

Which one a test needs depends on what its cases vary.

| Kind of test | What decides its coverage | What to do |
| --- | --- | --- |
| Kernels of Unicode data (normalization, xlit) | The text: most branches test for characters of a range in a block | Improve the data first; prune only what is still redundant |
| Grids of settings (`nested_pipeline_outputs_test`) | Combinations of options on similar data | Prune by set cover, with the safeguards |

`normalization_test` is the evidence. A text generated from the Unicode data (`QA/normalization_data.py`) puts each item in a block of its own, so that inner Ifs are skipped as well as entered.

- **`nfc`, default mode:** two runs on that text and one on `NF-source` reach 4,105 of the 4,344 edges of the Unicode kernels. The 50 earlier cases reached 3,379.
- **Thin data makes cases look necessary:** in kernels that also ran on rich text, the cases on small texts alone reached only 21 edges on an M3 and 11 on x86-64. In kernels that never did, they reached 1,005 and 926.
- **Little left to prune:** 6 of the 55 cases add nothing on either machine, and dropping them would save about 10% of the time. All 55 stay.

## Pipeline code is covered by its own tests

No case of an xlit test, or of any other test that isn’t about pipelines, is kept because it reaches a branch of the pipeline compiler or an edge of a pipeline. Every test compiles pipelines of its own, so by that measure almost every case is unique.

This is safe because the pipeline tests already reach almost all of it. Two cases from each of 63 xlit drivers (110 in all) reached 4,043 branch outcomes in the pipeline C++, and the tests below miss 46 of them.

- **The pipeline tests:** `nested_pipeline_outputs_test`, `partition_lag_test`, `provisional_lookahead_test`, `unread_family_call`, `test_repeatingstreamset`, `test_truncatedstreamset`, `test_emptyprogram`, `test_emptystreamset`, `inout_thread_local` and `nesting_tests`, with `normalization_test` for focused pipelines and flushing.
- **In the report:** `QA/coverage_report.py` shows pipeline code as a layer of its own and leaves it out of what makes a case unique, except with `--pipeline`, for the tests above.
- **New faults:** when another test finds a fault in the pipeline compiler, the case for it goes to one of the pipeline tests.
- **Remaining gap:** the 46 are mostly calls made by a pipeline itself and some long lookahead chains. A unit test for each would close most of it.

## Keeping removed cases and re-running the analysis

No case is deleted. A removed case moves from the core suite to an extended suite that still runs, just less often.

- **Manifest:** `QA/test-tiers.json` lists the extended tests and cases. Anything not listed is core, so a new case is core until the next analysis.
- **One selection for the whole suite:** a case may be left out for what another test covers. Cases are taken by coverage gained per second, up to 90% of what the full suite covers; the last 10% would take most of the time (13% of the instrumented time for 95%, 48% for 100%, against 7%).
- **Always core:** pinned cases and tests (`PINNED_TESTS`: checks of errors, of the pipeline compiler and of the CSV tools), the quickest case of each driver, cases without coverage data, such as those that must end in an error, and the minimal cases of fixed bugs (`QA/minimal`), which run first.
- **Selection:** the `testcase.py` helper and `ctest` read `PARABIX_TEST_TIER=core-changed|core-all|extended` (default `core-changed`: the core tests affected by what changed since they passed, by the source hashes in their programs; `QA/test_keys.py`). `ctest` leaves the extended tests out, and says at the end of its summary how many more tests and cases there are.
- **Where each tier runs:** `ctest` runs what changed of core. The daily CI runs `all` on linux-x64 and linux-arm64 in turn, and core in its other jobs; `release.yml` runs `all` on linux-x64, arm64, macOS and FreeBSD.
- **What core can miss:** a fault that depends on the length of the input or on timing, not on the branches taken. When the daily run finds one, the case that found it is pinned to core.
- **Coverage is not enough for kernels with few branches:** alone, it left out the default mode of `FilterByMask` of bit streams, and 26 of the 64 pairs of operation and CPU features in `filter_spread_merge_test`. That driver now has a 2-way cover of its settings, 133 runs in place of 5125, all in the core tier.
- **Re-running:** `QA/coverage_select.py` makes the selection again from new coverage data, and prints the time for each share of the coverage. With `--update` it does so for some drivers only.
- **Costs nothing in normal runs:** without `PARABIX_COVERAGE_DIR` the helper is a plain `subprocess.run`, and the JIT pass is only added when its variable is set.

## Rollout and cost

Four steps, each usable on its own; the effort figures are estimates of focused work, not measurements.

1. **Measure (done).** `PARABIX_COVERAGE` CMake option, the JIT edge pass behind its variable, `QA/testcase.py`, the report, and the helper in the drivers with many cases.
2. **Choose the core tier (done).** Coverage of the whole suite, `QA/test-tiers.json`, and fault replay on 4 known fixes: the core tier finds each of them.
3. **Switch the default (done).** `ctest` runs core; the daily CI runs everything on linux-x64 and linux-arm64 in turn, and a release on every platform.
4. **Make core cheaper.** Split the slow tests that are still one case each, and give richer texts to kernels that run only on thin ones.

**Machine cost:** it depends on the kernels, since every case compiles all of its own. A case took 0.3 s in `nested_pipeline_outputs_test`, 7 s on average in the xlit sample, and 34 s in `normalization_test` on 2 cores (14 s on an M3). An estimated 3,000 to 6,000 cases, 3 times each, are therefore well over the 6-hour limit of one GitHub job, and the job has to be split by driver. Disk use is transient: 23 MB of raw profile per case, deleted once reduced to a set.
