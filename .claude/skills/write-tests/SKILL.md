---
name: write-tests
description: How to add or change tests in Parabix. Use when fixing a bug, adding a feature, branch, option or kernel, writing a regression or minimal case, making a test faster, or when QA/check_commit.py asks for a test.
---

# Tests of Parabix

Aim for the fewest and fastest cases that would find the fault.  Whole runs of the tests take
hours on CI, and everyone waits for the core tier between steps.

## 1. Choose the kind of test

| The change | The test |
|---|---|
| A bug fix that a tool shows | A case in `QA/minimal/cases.json` |
| A bug fix in a kernel, Pablo or the pipeline that no tool shows easily | A `TEST_CASE` in `tests/minimal_kernels.cpp`, named `fix_<hash or issue>_<what>` |
| A new feature or option of a tool | Cases in the tool's driver in `QA/` |
| A kernel with modes, or code chosen by CPU features | A 2-way cover, as `tests/filter_spread_merge_test.py` |
| No change of behaviour (a refactoring, speed) | None, if the present tests reach the code: say which in `Tests:` |

Look first for a driver of the same thing (`ls QA tests`), and add to it rather than write one.

## 2. A minimal case for a bug fix

1. Start from an input that fails without the fix.
2. Remove lines, characters, options and rules while it still fails.
3. Give `-BlockSize=128`, `256` or `512` if it fails at one width only, and `-thread-num` or
   `-segment-size` if it depends on them.  A race runs several times.
4. Write the case with the correct output.  It should run in much less than a second.
5. See that it fails without the fix, and passes with it:

       python3 QA/check_fix.py <build> -- python3 QA/minimal/minimal_test.py <build> -k <id>

   This undoes the uncommitted changes of `lib`, `include` and `tools` (or those of
   `--commit <hash>`), builds, runs the command, and puts them back.  A case that passes
   without the fix is no case.
6. Add a line to the table of `QA/minimal/README.md`.

A case of `cases.json` is one line: `id`, `test`, `kind` (`bug`), `fix`, `date`, `tool`, `args`,
`files` and `out`; copy a line near it.  The hash of the fix isn't known before the commit: use
the issue (`issue51`), or a short name.

## 3. New branches

List the branches that the change adds: in the C++, and in the code it generates (`CreateCondBr`,
Pablo `If` and `While`).  Each needs data that takes it, and data that doesn't.  Usual ones:

- a value at, before and after the end of a 64-bit field, a block, a stride and a segment;
- nothing marked, everything marked, runs that cross blocks;
- empty input, one item, input without a line break at the end;
- for ranges of Unicode, characters of 1, 2, 3 and 4 bytes, in and just out of each range: one
  file with all of them is one case.

Reaching a branch is not enough: the case must also check the value.  To measure what is reached,
see `doc/coverage.md` (a `PARABIX_COVERAGE` build, of Clang; it takes long, so not for each change).

## 4. Keep it fast

- No combination of all the settings: a 2-way cover, checked by the script itself.
- Leave the object cache on.  Settings that change the code are to be in the kernel's name: if two
  settings share an entry of the cache, that is a bug to fix.
- `-backend-optimization-level=none` compiles in a third of the time.  Keep some cases without it.
- Compute what is expected once for each input, and only for the cases that are selected.
- A reference in Python of more than a second: `testcase.stored` (`doc/coverage.md`).
- Seed random data (`random.Random(1)`), so that a failure can be repeated.

## 5. Tiers

Use `testcase.case_id`, `selected` and `run`, so that cases have tiers and coverage.  A new case
is in the core tier.  Do not edit `QA/test-tiers.json` by hand; `pin=` keeps a case in the core
tier, with the reason.  Name in the script the files it reads and the programs it runs
(`"csv2json"`), as `core-changed` finds them there (`python3 QA/test_keys.py <build> --explain <test>`).

## 6. Before the commit

`make check`, or build and `ctest -j4`.  Say in the message what the test covers.
