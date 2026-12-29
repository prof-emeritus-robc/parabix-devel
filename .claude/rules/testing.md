# Parabix: building, testing and commits

C++ that generates kernels by LLVM at run time (JIT).  The documents are listed in
`doc/README.md`; those on testing are `doc/coverage.md` and `QA/minimal/README.md`.

## Build and test

- Build out of the source tree (`README.md`, "Contributing and development").  In a cloud
  session the build directory is `build`.
- With little memory, use few jobs: `tools/ldml/xlit.cpp` alone takes several GB.
- Between steps run `make check` (or build, then `ctest -j4`): the core tests affected by what
  changed since they passed.  Do not run the extended tier: CI does, once a day.

## Tests that go with a change

Load the skill `write-tests` before writing or changing a test.

- **A bug fix has a minimal case**: the smallest input that fails without the fix.  See it fail
  without the fix (`QA/check_fix.py`).
- **A new branch has a case that reaches it**, in the C++ and in the generated code.  Where the
  branches depend on ranges of Unicode, vary the data of a few cases; do not add many cases.
- **Many settings have a 2-way cover**, every pair of them, not every combination.
- **The pipeline compiler is covered by the tests of pipelines.**  That another test reaches a
  branch of it is no reason to add or keep that test.
- **A new case says something new.**  Do not add one that covers only what others do.
- **A slow reference in Python has its result stored** (`testcase.stored`).
- Leave the object cache on, unless the test is of the cache or of compilation.

## Commits

In Claude Code a hook checks each commit (`QA/check_commit.py`).  Where it asks for a test and
none is needed, give the reason in a line `Tests: ...` of the message; if the tests can't be run,
in a line `Untested: ...`.  Give the real reason: people read it.  Do not go around the hook.
