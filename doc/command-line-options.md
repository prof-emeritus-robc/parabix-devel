# Command-line options of the Parabix tools

How the options of the tools in `tools/` are given, organized and shown, how
to add one, and the open work on making them uniform across the tools.  The
complete per-tool listing is `doc/command-line-reference.md`, generated from
the tools themselves (§3.3).

## 1. Giving options

All the tools parse their command lines with
LLVM's `cl` library, through `codegen::ParseCommandLineOptions`
(`lib/toolchain/toolchain.cpp`).  So, in every tool:

- `-name` and `--name` are the same option.  A value follows `=`
  (`--thread-num=4`); for most options also as the next argument
  (`--thread-num 4`, `-A 2`).
- A boolean option takes an optional `=true`/`=false` (or `=1`/`=0`):
  `--read-ahead=false`.
- Single-letter options declared with `cl::Grouping` combine as in GNU tools:
  `icgrep -rnE`, `icgrep -cF`.
- An option that takes one value may be given only once (LLVM since version 15
  silently keeps the last; Parabix restores the error).  An option named by
  its values, such as icgrep's `-c`/`-l`/`-L`/`-q`, is one option: only one of
  its names may be given.  List options (`--exclude`, `-e`) may repeat.
- An unknown option is an error, with a suggestion of the nearest name.
- Command-line errors exit with the tool's usage error code: 1, or 3 for
  icgrep (`UsageErrorCode`; GNU grep uses 2).
- `TEST_FLAGS="--use-mcjit --thread-num=1"` (environment) appends options to
  every tool's command line: e.g. to run `make check` under another setting.
  A single-value option given there overrides the command line's.
- Inputs and outputs follow `include/toolchain/toolio.h`: an input named `-`,
  or none, is the standard input; results go to the standard output or
  `--output`; messages go to the standard error.

## 2. Organization

### 2.1 Categories, tiers and scopes

Every Parabix option belongs to a `codegen::OptionCategory`
(`include/toolchain/option_category.h`).  A category has

- a **tier**: *user* (shown by `--help`) or *developer* (shown by
  `--help-hidden` only); and
- a **scope**: *tool* (the options of one tool, defined in `tools/`) or
  *shared* (options defined in a library, accepted by every tool linking it).

An option in no Parabix category is one of LLVM's own (there are about 2,000
of them, from the code generators): only `--help-llvm` shows them.  An option
can still be hidden within its category (`cl::Hidden`: shown by
`--help-hidden` only), as the GNU long-name aliases of icgrep's options are.

Each tool names the categories it uses to `ParseCommandLineOptions`.  The
named user categories are shown by `--help`, in the order named; then the
shared user categories every tool shows (Execution, Object Cache) and LLVM's
Generic Options.  `--help-hidden` shows every Parabix category the tool has,
in the order: user (named, then the others by rank), developer (the tool's,
then the shared ones by rank).  The ranks are those of
`OptionCategory::Rank`.

Shared options are registered with the library that defines them: a tool
has those of the libraries it links, whether it uses them or not (xlit
accepts `-i` from `lib/re`).  Options that only some tools use are created on
request instead, so that the others do not have them: `toolio::RegisterInputOptions`
(`--mmap`, `--read-ahead`), `toolio::RegisterOutputOptions` (`--output`),
`toolio::RegisterOutputEncodingOption` (`--output-encoding`),
`argv::RegisterFileSelectOptions` (file selection) and the CSV options
(`csv::InitializeCommandLineInterface`).

### 2.2 The shared categories

User tier:

| Category | Defined in | Options | Used by |
|---|---|---|---|
| Regular Expression Options | `lib/re/toolchain` | `-i`; icgrep adds `-E -F -G -P -e -f -v -w -x` | icgrep |
| CSV Processing Options | `lib/csv` (on request) | `--delimiter/-d --tabs/-t --quotechar/-q --headers --headers-from-file`; column selection `--columns --zero` (cutcsv, grepcsv); grepcsv adds `--regex/-r --field-match/-x --keep-header` | csv2json, cutcsv, grepcsv |
| File Selection Options | `lib/fileselect` (on request) | `-r -R -d -D -s --include --exclude --include-dir --exclude-dir --exclude-from --exclude-per-directory` (GNU grep's) | icgrep, wcount |
| Input and Output Options | `lib/toolchain/toolio.cpp` (on request) | `--mmap --read-ahead --output`; `--output-encoding` | most tools; `--output-encoding`: gb18030, u8u16, u32u16 |
| Input Error Options | `lib/toolchain`; `kernel/unicode/utf8_wellformed` (on request) | `--input-errors=abort\|drop\|replace`; `--report-input-errors --check-input` (§2.4) | icgrep, gb18030, nfc, nfd, nfkd, xlit, u8u16, cutcsv, csv2json; the two others: all but icgrep and gb18030 |
| Execution Options | `lib/toolchain` | `--thread-num --segment-size` | all (always shown) |
| Object Cache Options | `lib/toolchain` | `--enable-object-cache --object-cache-dir --object-cache-salt --update-object-cache --trace-object-cache`; hidden: `-ForcePipelineRecompilation -VerifyCache` | all (always shown) |
| Unit Test Options | `lib/testing` | `--suppress-output --extended-testing` | kernel tests |

Developer tier (in this order):

| Category | Contents |
|---|---|
| Diagnostic Output Options | the code of each stage: `-ShowREs -ShowAllREs -ShowExternals -ShowPablo -ShowOptimizedPablo -ShowIR -ShowUnoptimizedIR -ShowASM -ToShow -ShowCarryExtent -PrintPipelineGraph -PrintKernelSizes -TraceFiles --print-nesting-streams` |
| Instrumentation Options | `-EnableCycleCounter -TraceCounts -time-kernels -trace` and the other statistics and traces of executed code; `--pablo-count-while-iterations`, the illustrator |
| Checking and Debugging Options | `--asserts=<case>,…` (the assertions compiled into the generated code; `-EnableAsserts` is `--asserts=default`: all but `address` and `align`, the checks of each load and store), `-EnableAsserts -EnableStreamSetAsserts -EnablePipelineAsserts -EnableMProtect -VerifyIR -SerializeThreads` (one `cl::bits`), `-CheckWhileProgress -PoisonReusedBuffers --free-bisect-value` |
| Pipeline and Threading Options | `-DisableThreadLocalStreamSets -DisableCacheAlignedKernelStructs -DisableInOutAttributes`, buffers, phases, thread-local streamsets, dynamic multithreading, `--max-task-threads --scan-blocks` |
| Code Generation Options | `-DisableIndirectBranch`, optimization levels, `--cpu-features --BlockSize --i64-builder --compile-threads --use-mcjit`, the JIT memory manager |
| Pablo Compiler Options | Pablo passes, `-CarryMode -LocalCarries -ProvisionalLookAheadStride` |
| Regular Expression Engine Options | modes and strategies of `doc/re-modes.md`: `-UnicodeIndexing -UnicodeBasisMode --re-multiplex --reversal --reversal-filter --reverse-region-limit --max-repetition-expansion --if-insertion-gap --byte-CC-limit …` |
| Character Class and UTF Compiler Options | `--ccc-type`, the UTF compiler's cost model and partitioning |
| Stream Kernel Options | implementations of S2P, FilterByMask, PDEP/spread, sorting, character-class kernels |
| Normalization Options | `--u8-bit-movement` (NFD/NFKD kernels) |
| Focused Transform Options | `--focus-filter --reintegrate --unmodified-filter --fill-run-gaps --focus-layers -NoFocus` |

### 2.3 The tools' own categories

A tool's user options are in `<tool> Options` (icgrep: Input Options and Output
Options; xlit: Transform Options).  Its options that choose among
implementations, or report on them, are in developer categories of its own:
`nfc`/`nfd Implementation Options`, `Decomposition Mode Options` (nfd, nfkd),
`editd Implementation Options`, `ztf-scan Implementation Options`, the
`Implementation Options` of gb18030, xch and grepcsv (`--u21`,
`--output-editing`, `--buf`),
`BPE Options` (tokenizer) and, for xlit, `Transform Diagnostic Options`
(`--time-phases`, `--kernel-counts`, the reports) and `Transform Strategy
Options` (the planning switches of `doc/xlit.md`).

| Tool | Own categories | Shared user categories in `--help` (with Execution, Object Cache) |
|---|---|---|
| `icgrep` | Input, Output | Regular Expression, File Selection, Input and Output, Input Error |
| `wcount` | `wcount Options` | File Selection, Input and Output |
| `csv2json` | `csv2json Options` | CSV Processing, Input and Output, Input Error |
| `cutcsv` | (positional only) | CSV Processing, Input and Output, Input Error |
| `grepcsv` | (positional only) | CSV Processing, Input and Output |
| `xlit` | Transform; Transform Diagnostic, Transform Strategy (developer) | Input and Output, Input Error |
| `nfc`, `nfd`, `nfkd` | `nfc Options`; Implementation, Decomposition Mode (developer) | Input and Output, Input Error |
| `gb18030` | `gb18030 Options`; Implementation (developer) | Input and Output, Input Error |
| `ldml_trules` | `ldml_trules Options` (compiles no kernels: no Execution or Object Cache) | Input and Output |
| `tokenizer` | `tokenizer Options`; BPE (developer) | Input and Output |
| `editd` | `editd Options`; Implementation (developer) | none |
| `u8u16` | `u8u16 Options` | Input and Output, Input Error |
| other tools | `<tool> Options` (if any) | Input and Output |

### 2.4 Ill-formed UTF-8: the input-errors standard

The tools that read UTF-8 text and make it well-formed (xlit, nfd, nfc, nfkd,
u8u16, cutcsv, csv2json) follow one standard, implemented in
`kernel/unicode/utf8_wellformed` (`RegisterInputCheckOptions`, `CheckInput`,
`ReportInputErrors`):

- The input is made well-formed at the entry, before any processing, as
  `--input-errors` says: each maximal ill-formed subpart (Unicode Standard §3.9)
  replaced by U+FFFD (`replace`, the default), removed (`drop`), or ending the
  text (`abort`).  In a pipeline, `WellFormedUTF8` on the basis bits after S2P (a
  copy on well-formed text); text read in C++ (CSV headers, ICU runners), by
  `RepairUTF8`.  So the output is well-formed, and nothing after the entry
  checks the input again.
- With `abort`, the text before the first subpart is processed; the tool then
  reports "`<tool>: <input>: ill-formed UTF-8 at byte N: the input after it is
  not processed (--input-errors=abort)`" and exits with status 4
  (`InputErrorsExitCode`; the tools' other statuses are below 4).  What the
  tool does with the shortened text is what it does with that text as input
  (cutcsv: a header cut short may lack a column asked for: its usage error).
- `--report-input-errors`: after the run, on the standard error, "`well-formed
  UTF-8 (N bytes)`" or "`K maximal ill-formed UTF-8 subparts, the first at byte
  X (N bytes), replaced by U+FFFD`" (`dropped`; nothing with abort).
- `<tool> --check-input [<input>]`: the same report on the standard output,
  without processing the input; exit status 0 if it is well-formed, 4 if not.
- The reports scan the input again after the run (a C++ scan, ASCII eight bytes
  at a time), so the input is opened by `openSeekableInput` when one is asked
  for (`InputMustBeSeekable`: the standard input is spooled); nfc, which reads its
  input into memory, scans its buffer.

`QA/input_errors_test.py` (ctest `input_errors_test`) and
`QA/xlit_input_errors_test.py` check the standard against Python's correction.
icgrep follows `--input-errors` in its own way (`doc/re-modes.md`: the RE is
compiled for ill-formed input, and abort reports per file), and gb18030 decodes
another encoding.

### 2.5 Thread counts

Three options set the threads of a tool; each is 0 by default, meaning
automatic, and an explicit count is kept as given.  `resolveThreadCounts`
(`lib/toolchain/toolchain.cpp`) resolves them at the end of
`ParseCommandLineOptions` (and in the driver's constructor, for a program
that parses no command line) from the processors detected by
`toolchain/host_cpus.h`:

| Option | Automatic value |
|---|---|
| `--thread-num` | `$PARABIX_THREADS` if set, else the performance cores, at most 8 |
| `--compile-threads` | the usable CPUs, at most 8: the most JIT compile workers |
| `--max-task-threads` | the usable CPUs (icgrep's file groups, each a pipeline) |

The processors detected:

- **usable**: the logical CPUs the process may run on. On Linux this is the
  affinity mask (`taskset`) within a cgroup CPU quota (v2 `cpu.max` of the
  cgroup or an ancestor, v1 `cpu.cfs_quota_us`), rounded up. On macOS it is
  `hw.activecpu`, and on FreeBSD the affinity mask.
- **physical cores**: these with SMT siblings counted once. On Linux they come
  from the sysfs topology, on macOS from `hw.physicalcpu`.
- **performance cores**: the physical cores of the fastest class, which on
  macOS is `hw.perflevel0`. On Linux it is Intel's `cpu_core` CPUs, or the
  highest ARM `cpu_capacity`. Otherwise every core counts.

The choices behind the defaults:

- A pipeline runs on the performance cores and not on SMT siblings or
  efficiency cores: its kernels keep the SIMD units busy, and a slow core
  makes its segments late for the others.
- The cap of 8 bounds what segment parallelism can use, since a pipeline's
  partitions and phases synchronize. The cap is still to be measured
  (§6.4).
- Compiling is scalar LLVM code, so it uses every usable CPU. It ends before
  the pipeline runs, so the two counts do not share a budget.
- `setTaskThreads` divides the usable CPUs among the tasks, and reduces each
  task's `--thread-num` to its share.

The ORC JIT backend starts compile workers as they are needed, up to
`--compile-threads`:

- It starts with one worker.
- It adds another when a kernel is not in the object cache, when more than
  64 tasks per worker wait, or for the chunks of a pipeline's compute
  function.
- Each worker makes its own LLVMContext and TargetMachine, in its own
  thread.

So a run whose kernels are all cached makes few contexts, none of them on
the calling thread.

None of these counts reaches cached code. The thread count of a pipeline is a
scalar of its `main` function, compiled on every run, and the buffer and
scheduling analyses use it only as the number of threads evaluating
candidates. So runs with different counts share the object cache.

`-print-thread-config` prints what was detected and chosen, and `--version`
shows the default counts on the host. `tests/test_host_cpus.cpp` (ctest
`test_host_cpus`) checks the Linux detection on fake sysfs and cgroup trees.

## 3. Help

### 3.1 The forms of help

| Option | Shows |
|---|---|
| `--help`, `-h` | the user options of the tool (§2.1); `-h` only where the tool has no `-h` of its own (icgrep's is GNU grep's) |
| `--help-hidden` | every Parabix option the tool accepts, developer options included |
| `--help-llvm` | all options, LLVM's own included, in LLVM's own form (what `--help-hidden` showed before) |
| `--help-markdown` | the tool's own categories, with hidden options, in Markdown (for §3.3) |
| `--help-markdown-shared` | the shared categories in Markdown |
| `--version` | the Parabix revision, Unicode version and target CPU |
| `--print-options` | (with a run) the options of the command line, `TEST_FLAGS` included, each with its category, on the standard error: to see what a run was given and where an option comes from |

Descriptions are wrapped to the terminal's width (or `$COLUMNS`); when the
output is not a terminal and `COLUMNS` is not set, each description is one
line, for searching (`icgrep --help-hidden | icgrep -i cache`).

A tool that compiles no kernels (`ldml_trules`) declares a static
`codegen::ToolWithoutJIT`, and its `--help` leaves out the Execution and
Object Cache Options.

LLVM's `--help-list` and `--help-list-hidden` (flat lists) still work, but
are not shown.  LLVM's own `--print-options` (renamed `--print-llvm-options`)
and `--print-all-options` are hidden: they print only where a tool calls
`cl::PrintOptionValues`, and then list hundreds of LLVM's options without
defaults as changed.

### 3.2 Implementation

`lib/toolchain/option_help.cpp`: before parsing, `InstallParabixHelp`
renames LLVM's `--help-hidden` to `--help-llvm`, hides LLVM's `--help`, and
registers the Parabix `--help`, `--help-hidden` and `--help-markdown*` options,
whose callbacks print and exit.  `PrintParabixHelp` chooses and orders the
categories, wraps the descriptions (by inserting line breaks in them, which
LLVM indents), and prints each option with LLVM's own `printOptionInfo`, so
that options look as they always have.

### 3.3 The generated reference

```
python3 scripts/gen_option_reference.py <build>/bin doc/command-line-reference.md
```

runs `--help-markdown` and `--help-markdown-shared` on every tool of a build
and writes the reference: each tool's own categories, then the shared ones
once (the union over the tools, as each has only those of its libraries).
Regenerate it when options change.

## 4. Adding an option

- Put it in a category: a tool's own, or the shared one where it belongs
  (§2.2; the category objects are declared in `toolchain/option_category.h`
  and the library headers).  **An option in no Parabix category is taken for
  one of LLVM's**: it works, but no Parabix help shows it.
- A tool category is `static codegen::OptionCategory X("<tool> Options",
  "<description>")`, or with `codegen::OptionCategory::Tier::Developer` for
  options that choose implementations; name its user categories to
  `ParseCommandLineOptions` (the developer ones need not be).
- An option only some tools use, defined in a library, is created on request
  (the `Register…Options` pattern of §2.1).
- Names: user options in lower-case words separated by `-`, with GNU tools'
  names and letters where there are such (`--output`, `-r`, `-c`); one-letter
  options `cl::Grouping`; long names for the options of one-off tools.  See §6.1 for the developer options.
- The description says what the option does, in a sentence, with its default
  where that is not evident ("(default 3)").  The values of an enumerated
  option are given by `cl::values`, each with its description.
- An option that changes the code a kernel generates must be part of the
  kernel's name (and so of its object cache key): see `CLAUDE.md`, "JIT
  compilation and the object cache".
- Regenerate `doc/command-line-reference.md` (§3.3).

## 5. Fixed in this reorganization

- The help listed LLVM's ~2,000 internal options (`--help-hidden`: about 2,450
  lines per tool, now 240 to 400), and `editd --help` listed them all.
- Options in no category (`-thread-num`, `-max-task-threads`, the grep engine
  options, tokenizer's 66 BPE options, editd's options, …) were shown only in
  LLVM's "General options", among its own; each now has a category.
- `--help` of most tools showed the developer categories (JIT information,
  instrumentation) and not `-thread-num` or the object cache options; the
  categories were ordered alphabetically, hence the "A.", "J.", "X." prefixes
  in their names, which are gone.
- Category names were uneven ("Command Flags" in nine tools, "Demo Options",
  "Decompositon Options").
- Descriptions copied from another option (`--preserve-all-streamset-data`,
  `--double-streamset-size`, the four `--dynamic-multithreading*`), missing
  parentheses (`-ShowASM`, `-ShowUnoptimizedIR`) and typos.
- idisa_test's usage line ("Operation to test Test field width (default
  64). Operand 1 data file. …").
- icgrep's `-E -F -G -P` could not be grouped with other letters (`-nE`,
  `-rlE` were unknown arguments).
- A repeated option named by its values (`icgrep -c -c`) gave one error per
  name (ten lines); repeated options exited with 1 rather than the tool's
  usage error code.

### 5.1 Unifications

Each old name below still works, as a hidden alias (`cl::alias`) or a hidden
option, so that scripts, the tests of `QA/` (which use the old names, and so
test the aliases) and notes keep working.

| Now | Before | Tools |
|---|---|---|
| `--input-errors=abort\|drop\|replace` (Input Error Options) | `--utf8-errors=abort-on-error\|drop-bad-characters\|use-replacement-char`; gb18030's bare `--abort-on-error`, `--drop-bad-characters`, `--use-replacement-char` | icgrep, xlit, nfc, nfd, nfkd, gb18030 |
| `--output-encoding=<encoding>` (Input and Output Options; any case, `-` optional; a name the tool does not support is an error) | `--encoding` (each tool its own spellings; u8u16 aborted on an unknown one) | gb18030 (UTF-8, all), u8u16 (UTF-16BE, UTF-16 forms), u32u16 (UTF-16, UTF-16 forms) |
| `--u21` (developer) | `--nfc-u21`, `--nfd-u21`, `--U21`; grepcsv's `--u21` was a user option | nfc, nfd, nfkd, xch, grepcsv |
| `--u21-via-utf8`, `--mask`, `--mask-select` | `--nfc-u21-via-utf8`, `--nfc-mask`, `--nfd-mask`, `--nfc-mask-select`, `--nfd-mask-select` | nfc, nfd, nfkd |
| `--focus-layers=filter` | `-UseLayers` (now hidden; nfd's meant the same, with `-SeparatedPipelineStages=4`) | nfc, nfd |
| `--grep-phase-boundaries` | `-GrepUseLayers` | icgrep |
| `--time-file-select`, `--trace-file-select` (hidden) | `-TimeFileSelect`, `-TraceFileSelect` | file selection |
| `--time-run` | `--report-timing` (idisa_test), `--timing` (idisa_exerciser) | |
| `--factor`, `--threshold`, `--lower-case`, `--hex` | `-f` (audioamplifier), `-t` (discontinuity), `-l` (hexlines), `-x` (idisa_exerciser) | |
| `--unicode-lines` | `--Unicode-lines` | icgrep |
| `--mmap` | `-PreferMMap` (removed) | |

Also:

- The `DebugFlags` bits are split by category: `CheckFlags` (Checking and
  Debugging), `PipelineFlags`, `CodeGenFlags` and the hidden `CacheFlags`
  (`-ForcePipelineRecompilation -VerifyCache`, Object Cache); the option
  names are unchanged.
- Implementation switches moved out of user categories into developer ones:
  xch `--u21 --buf`, gb18030 `--output-editing`, grepcsv `--u21`;
  nfd's `-ByteMerging -ByteReplace -RunFilter -RunMerge -RunReplace` and nfc's
  `-ByteFiltering`, each the same as a Focused Transform Option, are hidden.
- Removed: `--io-thread` (nothing read it), u8u16's `--branch` (its code was
  disabled), gb18030's `--replacement-character` (nothing read it).
- `ldml_trules` uses `ParseCommandLineOptions`: its analyses are one
  enumerated option (`--overlaps`, `--partition`, …, `--self-test`, given as
  before), `--forward`/`--backward` another, and it has `--help` and
  `--output` from toolio.  Usage errors exit with 2.
- The Parabix `--print-options` (§3.1).
- Terse or uncapitalized descriptions rewritten (editd, xch, grepcsv,
  `--scanmatch-blocks`, …).

## 6. Open work

### 6.1 Naming

User options follow GNU (`--exclude-dir`, `--line-buffered`) and lower-case
words.  The developer options still mix styles: CamelCase (`-ShowIR`,
`-EnableAsserts`, `-UnicodeIndexing`, `-CircularBufferPool`), lower-case words
(`--segment-size`), snake case (`--idisa_experiment`) and mixtures
(`--git-RE-coalescing`, `--byte-CC-limit`, `--enable-simple-RE-kernels`).  New
options take lower-case words; the CamelCase diagnostic flags (`-ShowREs`,
`-EnableAsserts`), many and much used, stay as they are.

### 6.2 Not unified

- `-UnicodeBasisMode` (icgrep) is not `--u21`: it rules out UTF-8-indexed
  mode rather than choosing a basis outright (`doc/re-modes.md`), and the
  name `u21` would collide with the tools that link `lib/grep` and have
  their own `--u21` (grepcsv).
- The phase boundaries of each stage (`--focus-layers`, `--grep-phase-boundaries`,
  xlit's `--shape-phase-boundaries`) remain separate options.
- `--input-errors` has no `--replacement-char`; gb18030's drop and replace
  give the same output (the invalid byte is dropped), a gap of its decoder.
- No `--input-encoding`: no tool reads several encodings yet.

### 6.3 The same letter with different meanings

| Letter | Meanings |
|---|---|
| `-c` | count matching lines (icgrep), bytes (wcount) |
| `-d` | directories action (File Selection), delimiter (CSV), decompress (ztf1, ztf-runs, ztf-hash) |
| `-q` | quiet (icgrep, idisa_test, idisa_exerciser), quote character (CSV) |
| `-r` | recursive (File Selection), regular expression (grepcsv) |
| `-t` | tabs (CSV) |
| `-x` | whole lines (icgrep), whole field (grepcsv) |
| `-l` | files with matches (icgrep), lines (wcount) |
| `-f` | patterns file (icgrep, editd) |

These follow a model tool (grep, wc, csvkit's `-d -t -q -r`), and a letter
means one thing among the options a tool has.  The letters of the shared user
categories (`-r -R -d -D -s -i`) keep their GNU meanings in every tool that
has those categories, so the CSV tools cannot take file selection options
without changing `-d`.

### 6.4 Smaller items

- `unicode_set_test` takes no options.
- The help does not show defaults (LLVM's `printOptionValue` could); the
  descriptions give them where they matter.
- icgrep rejects a repeated `-E` (or any single-value option); GNU grep
  accepts repeats, the last winning.  Kept: a repeat is more often a mistake.
- The thread caps (§2.5: 8 running a pipeline, 8 compiling) are measured
  only on an Apple M3 (4 performance and 4 efficiency cores; 2026-12-14,
  `ff0d1180d`, warm runs, median of 3, every output the same as with 1
  thread).  Running a pipeline, the best count is 3 or 4, and the efficiency
  cores make every workload slower (s; 500 MB of mixed natural text, 100 MB
  for Han-Latin and Deva-Latn):

  | Workload | 1 | 2 | 3 | 4 | 5 | 6 | 8 |
  |---|---:|---:|---:|---:|---:|---:|---:|
  | xlit Any-NFC | 0.94 | 0.65 | 0.52 | 0.54 | 0.75 | 0.75 | 0.88 |
  | xlit Any-Upper | 1.99 | 1.10 | 0.78 | 0.68 | 0.95 | 0.97 | 1.11 |
  | xlit Han-Latin | 4.91 | 3.31 | 3.00 | 3.07 | 3.32 | 3.30 | 3.49 |
  | xlit Deva-Latn | 2.77 | 1.53 | 1.14 | 0.98 | 1.31 | 1.17 | 1.00 |
  | icgrep -c | 0.63 | 0.34 | 0.27 | 0.25 | 0.32 | 0.33 | 0.35 |

  Compiling (cold, into an empty cache), the efficiency cores still help a
  large pipeline a little: Latin-Greek (221 kernels compiled) takes 22.8,
  13.4, 11.8, 10.0, 9.8 and 8.9 s with 1, 2, 3, 4, 6 and 8 workers, and
  Any-Upper (9) 1.14, 0.74, 0.65, 0.62, 0.63 and 0.64 s.  So the
  performance-core rule holds here.

  On a Linux machine with 4 SMT cores (8 logical CPUs; 2026-12-14,
  `a2965f2d4`, LLVM 21, inputs from the CLDR tests, every output the same),
  a pipeline gains little past the 4 physical cores, and the 8 threads of
  both SMT siblings make most workloads slower, Any-NFC and Any-Upper by 2 to
  3.6 times; only Deva-Latn gains (0.94 to 0.86 s):

  | Workload | 1 | 2 | 3 | 4 | 5 | 6 | 8 |
  |---|---:|---:|---:|---:|---:|---:|---:|
  | xlit Any-NFC | 2.87 | 1.65 | 1.35 | 1.30 | 1.30 | 1.21 | 2.50 |
  | xlit Any-Upper | 1.92 | 1.15 | 0.94 | 0.91 | 0.91 | 0.94 | 3.30 |
  | xlit Han-Latin | 7.58 | 5.64 | 5.18 | 5.11 | 5.40 | 5.61 | 5.81 |
  | xlit Deva-Latn | 2.93 | 1.51 | 1.14 | 0.94 | 1.17 | 1.02 | 0.86 |
  | icgrep -c | 0.59 | 0.32 | 0.24 | 0.24 | 0.31 | 0.34 | 0.39 |

  Compiling, the SMT siblings gain 4% on Latin-Greek (37.8, 23.6, 19.3,
  16.7 and 16.0 s with 1, 2, 3, 4 and 8 workers) and nothing on Any-Upper
  and icgrep.  So the rule of physical cores holds too.  The caps are
  untested: that wants a machine with more than 8 performance cores.  `scripts/thread_scaling.py <build>`
  makes these measurements (its inputs are built from the CLDR test data
  where the corpora of `QA/xlit/TestData` are absent).  An input of a few segments could
  also cap the pipeline's threads (its `main` is compiled on every run, so a
  tool knowing the input size could pass a smaller count), and
  `--dynamic-multithreading` is unmeasured as a default.
