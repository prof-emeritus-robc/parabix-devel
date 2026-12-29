# Test coverage by case

What each case of a test driver covers, where a case is one run of a tool, not one ctest
test.  The plan this is the first step of, and its reasons, are in
[working/coverage-test-pruning.md](working/coverage-test-pruning.md).  Measuring doesn't
change which cases run; the core tier (below) is chosen from what it finds.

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
| pipeline | All of these for the pipeline compiler, its driver and the pipelines | |

`$PARABIX_JIT_COVERAGE_FILE` works with any build, with or without `PARABIX_COVERAGE`.
The instrumented code holds addresses of the process, so its object cache entries are named
for the process (`jitcov<pid>`) and no other process loads them.

Edges are named by ordinals, which hold for one build only: don't compare runs of
different builds.

## Pipelines are covered by their own tests

Every test runs the pipeline compiler, and compiles pipelines of its own, so that nearly
every case covers some element of one that no other case does.  That is no reason to keep
the case.  The report has these elements as a layer of their own, `pipeline`, and does not
count them, except with `--pipeline`, in the tests that are there to cover them:
`nested_pipeline_outputs_test`, `partition_lag_test`, `provisional_lookahead_test`,
`unread_family_call`, `test_repeatingstreamset`, `test_truncatedstreamset`,
`test_emptyprogram`, `test_emptystreamset`, `inout_thread_local`, `nesting_tests`, and
`normalization_test` for focused pipelines and flushing.

When a test of something else finds a fault in the pipeline compiler, or needs a new
feature of it, the case for that goes to one of these.

## Data for the kernels of Unicode data

Most branches of these kernels are Ifs that test for characters of a range in a block, so
their coverage depends on the text more than on the options.  An If inside another is
skipped only by a block with a character of the outer range and none of the inner, so a
text of all characters is not enough: `QA/normalization_data.py` puts each item in a block
of its own, for runs with `-NoFocus`.  Composition also needs sequences, and the kernels
finding marks a mark of each range after a starter of each prefix.

Some Ifs can't be skipped: in the NFC kernels, many test the first byte of a character
within an If that has already tested it.

## The three levels of testing

```
ctest --test-dir build -j4                               # core-changed, between steps
PARABIX_TEST_TIER=core-all ctest --test-dir build -j4    # the core tier
PARABIX_TEST_TIER=extended ctest --test-dir build -j4    # everything
```

`core` and `all` are other names of the last two.  `ctest -R` and the other options that
select tests take them from the core tier, changed or not.

### core-changed

A test is left out if nothing it depends on has changed since it last passed in this build
directory (`QA/test_keys.py`).  Its key is a hash over

- the source hashes (`cmake/ParabixSourceHash.cmake`) in the programs it runs and in all the
  Parabix libraries they link, read from the files built.  The programs are those of its
  command and those its scripts name;
- its command, its scripts and what they import, and the files of `QA`, `tests` and `doc`
  that these name;
- the data in `third_party` that the libraries read;
- the processor, the version of Python, and the `PARABIX_` variables and `TEST_FLAGS`.

A test that failed is run until it passes, and one whose key can't be told is always run.
The last 8 keys with which each test passed are kept (`build/Testing/parabix-passed.json`),
so that going back to an earlier state runs nothing again.  Every level records them, at the
end of the run: one that is interrupted records nothing.  `minimal_test` does the same for
each of its cases.

`python3 QA/test_keys.py build --explain TEST` prints what the key of a test is made of.  A
test that reads a file it doesn't name, or runs a program under a name it puts together,
has to say so there.  A change of LLVM or of another library of the system is not seen
unless it changes the build: run `core-all` then.

A change of the pipeline compiler, the IDISA builders or a header of `include` that belongs
to no module (`include/pablo/ast`, `include/util`, ...) affects every test.

### The core tier

The extended tier, in `QA/test-tiers.json`, is the tests and cases that add little to what
the core tier covers.  ctest leaves its tests out (`cmake/test-tiers`), and says at the end of
its summary how many more tests and cases there are; a test driver says how many of its cases
it left out.  The minimal cases of fixed bugs (`QA/minimal`) are all in the core tier, and
run first.  A new test or case is in the core tier until the next analysis, as is one whose options are changed.

A fault may be found by a case of the extended tier only: one that depends on the length
of the input, say, and not on the branches taken.  The daily run of CI is for those: it
runs everything on linux-x64 and linux-arm64 in turn, and the core tier in its other jobs.
All platforms run everything before a release (`release.yml`), and in a run by hand
(`gh workflow run ci.yml -f tier=all`).  When one of these finds one, the case that did gets
a pin in its driver, with the reason, and is run in the core tier from then on (`pin`,
`QA/testcase.py`).  Whole tests are pinned in `PINNED_TESTS` of `QA/coverage_select.py`: those that
check errors, those of the pipeline compiler and those of the CSV tools.  Those in
`EXTENDED_TESTS` are in the extended tier whatever they cover.

To choose the tier again, run the tests in a `PARABIX_COVERAGE` build with a
`$PARABIX_COVERAGE_DIR` for each driver, and `QA/coverage_tests.py` for the tests whose
drivers don't use `testcase.py`, then:

```
python3 QA/coverage_select.py --build build-cov --share 0.9 --write <directory>...
```

With `PARABIX_TEST_TIER=core` in the environment, only the core tier is measured, and
`--trim` makes it smaller: what is not chosen joins the extended tier.  Whole tests of a few
seconds are kept whatever they cover (`--quick`).

It takes all the tests together, so that a case may be left out for what another test
covers, and prints the time of the core tier for each share of the coverage.

Check a new selection with faults, as coverage says little about which case finds one: undo
some fixes of bugs (`git show <fix> -- lib include tools | git apply -R`), and see that the
tests that failed before the change of the tier still do.  A test that alone finds one is
pinned, or gets a minimal case in `QA/minimal`.

After a change to one driver, collect the coverage of that driver only, and add `--update`:
the rest of the file is left as it is.  Coverage does not tell apart the instructions chosen
for the features of a CPU, where no branch depends on them, so a driver that runs its cases
with several sets of features is to pin one for each.  Rather than all the combinations of
many settings, run a 2-way cover, with every pair of them (`tests/filter_spread_merge_test.py`).

## Using it in a test driver

```python
case = testcase.case_id('nfc', flags, 'focus_text')
if testcase.selected(case):
    result = testcase.run(case, cmd, stdout=subprocess.PIPE)
```

The id has no paths.  Several runs that are compared are one case, with the same id.
Without `$PARABIX_COVERAGE_DIR`, `testcase.run` is `subprocess.run`.  With it, each run has
an empty object cache, so that its kernels are generated, and every case is run.

## Results of a reference in Python

Many tests compare a tool with a reference in Python (an oracle: `re`, `unicodedata`, or a
function of the test).  The rules:

- **Fast** (less than about a second for a test): run it.  First see that it is not run for
  the cases that are not selected, nor again for the same input, which is what made most of
  the slow ones slow.
- **Slow**, as `re` with patterns that take quadratic time on long lines: store its result.

```python
want = testcase.stored('replace_test.json', 'long lines', expected_lines, pattern, replacement, lines)
if not want.matches(output):
    print(want.difference(output))
```

`QA/oracles/replace_test.json` then has a hash of the result, and a hash of what it was made
from: the source of the function, and its arguments.  If either has changed, or nothing is
stored, the function is run, and the test says so.  To store the new results, run the test
with `PARABIX_STORE_ORACLES=1` (and `PARABIX_TEST_TIER=extended`, if its cases are not in the
core tier), and commit the file.

The function is otherwise run only when the output is not as stored: to show where it
differs, or that it is the stored result that is wrong.  Nothing else checks the stored
results again.  Functions that the function calls, and the version of Python, are not in
the hash: after a change of one that matters, remove the entries and store them again.
