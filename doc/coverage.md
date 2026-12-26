# Test coverage by case

What each case of a test driver covers, where a case is one run of a tool, not one ctest
test.  The plan this is the first step of, and its reasons, are in
[working/coverage-test-pruning.md](working/coverage-test-pruning.md).  Nothing here
changes which cases run.

## Measuring

```
CC=clang-18 CXX=clang++-18 cmake -S . -B build-cov -DCMAKE_BUILD_TYPE=Release -DPARABIX_COVERAGE=ON -DLLVM_PATH=<LLVM>
cmake --build build-cov -j8
for i in 1 2 3; do
    PARABIX_COVERAGE_DIR=/tmp/coverage/$i ctest --test-dir build-cov --timeout 7200 -R 'nested_pipeline_outputs_test|^normalization_test'
done
python3 QA/coverage_report.py --build build-cov --tsv cases.tsv /tmp/coverage/1 /tmp/coverage/2 /tmp/coverage/3
```

`QA/normalization_coverage.sh` does all of this for `normalization_test`, on macOS (with
Homebrew's LLVM) or Linux, and packs the results.

`PARABIX_COVERAGE` needs Clang and its profile runtime (`libclang-rt-18-dev` on Ubuntu),
and makes `ARTIFACT_MODE` Single.

Every case compiles all its kernels, so the time depends on the kernels, not on the test's
usual time: on 2 cores, a run of `nested_pipeline_outputs_test` (390 cases) took 2 minutes,
but one case of `nfc` takes over 30 s (0.15 s with its kernels cached), hence the
`--timeout`.  The raw profiles take 23 MB a case until the report reduces them.

With several threads a case doesn't reach the same code
in every run, so the report takes several runs and counts what every run covered.

## What is recorded

| Layer | Elements | Recorded by |
|---|---|---|
| host | Outcomes of the branches of the C++ sources, which generate the kernels | Clang's source-based coverage, to `$LLVM_PROFILE_FILE` |
| jit | Edges out of the branches of the generated code, after optimization | `JITCoveragePass` (`lib/kernel/pipeline/driver/jit_coverage.cpp`), to `$PARABIX_JIT_COVERAGE_FILE` |
| kernel | The kernels compiled | The same file |

`$PARABIX_JIT_COVERAGE_FILE` works with any build, with or without `PARABIX_COVERAGE`.
The instrumented code holds addresses of the process, so its object cache entries are named
for the process (`jitcov<pid>`) and no other process loads them.

Edges are named by ordinals, which hold for one build only: don't compare runs of
different builds.

## Data for the kernels of Unicode data

Most branches of these kernels are Ifs that test for characters of a range in a block, so
their coverage depends on the text more than on the options.  An If inside another is
skipped only by a block with a character of the outer range and none of the inner, so a
text of all characters is not enough: `QA/normalization_data.py` puts each item in a block
of its own, for runs with `-NoFocus`.  Composition also needs sequences, and the kernels
finding marks a mark of each range after a starter of each prefix.

Some Ifs can't be skipped: in the NFC kernels, many test the first byte of a character
within an If that has already tested it.

## Using it in a test driver

Run each case through `testcase.run` (`QA/testcase.py`) in place of `subprocess.run`, with an
id that has no paths:

```python
testcase.run(testcase.case_id('nfc', flags, 'focus_text'), cmd, stdout=subprocess.PIPE)
```

Without `$PARABIX_COVERAGE_DIR` that is `subprocess.run`.  With it, each case has an empty
object cache, so that its kernels are generated.  Cases that test the cache between runs
(`-trace-expansions`, twice, in `nested_pipeline_outputs_test`) therefore look like
repeats.
