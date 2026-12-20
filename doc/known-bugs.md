# Known bugs

Open bugs of Parabix and its tools, each with how to reproduce it and how it
was last confirmed. Behaviour of ICU, uconv and CLDR goes in
[ICU-uconv-CLDR-issues.md](ICU-uconv-CLDR-issues.md); limitations by design
go in the open-work sections of the design documents.

An entry is removed when its bug is fixed; the fixing commit says so.

## Pipeline framework

- **A constant scalar given to a pipeline call crashes the pipeline compiler.**
  A scalar made by `CreateConstant` and passed as an argument of a call
  (`PipelineBuilder::CreateCall`) crashes in
  `PipelineCompiler::getFinalOutputScalars`
  (`lib/kernel/pipeline/compiler/codegen/scalar_logic.cpp`) while the pipeline
  is compiled. Found 2026-11 by the UTF-8 mask checks of xlit (masked
  transforms, step 14), which now pass a callback per check instead.
  *Last confirmed:* 2026-12-04, by the code only: `scalar_logic.cpp` is
  unchanged since 2026-08 (`a40319baf`). There is no standalone reproduction
  yet.

- **`--dynamic-multithreading` generates broken IR for every pipeline.** With
  `--VerifyIR` the verifier reports a phi (`%nextCheckPhi`, in `PipelineLoop`)
  after non-phi instructions, and the `pthread_attr_init`/`pthread_create`
  calls referring to an instruction in another function. Without it, LLVM
  traps in `SelectionDAGBuilder::visit` during codegen (exit 133).
  Reproduction: `xlit --dynamic-multithreading Latin-ASCII <any input>`, with a
  fresh `--object-cache-dir`. *Last confirmed:* 2026-12-07, build23 (LLVM 23)
  and the installed xlit of 2026-12-06.

- **A nested pipeline with fixed-rate inputs can lose input.** The calling
  pipeline takes the items it gives a kernel with fixed-rate inputs as
  processed. A nested pipeline's partitions may need more input per stride
  than a stride of the pipeline kernel (after `FilterByMask`, a partition
  stride of 256 bytes against 128), and process none of a shorter non-final
  chunk; the caller then moves past it, and the nested pipeline reads the
  positions again from memory no longer holding them (zeros). Workaround:
  declare the nested pipeline's inputs `GreedyRate(1)` (and `GreedyRate()`
  after the first), `Deferred()`, as grep's nested colorization pipeline
  does: it then returns the items it processed. Reproduction:
  `tests/bin/nested_pipeline_outputs -delete -runtime <file>` on the first 200
  bytes of the test's input (`-deferred-input` gives the right output).
  *Last confirmed:* 2026-12-20, build23.

- **A family kernel's name in a pipeline's signature depends on whether it was
  compiled yet.** `Kernel::getFamilyName` (`lib/kernel/core/kernel.cpp`), which
  lists a family call in the signature of the pipeline calling it, includes
  whether the kernel has shared and thread-local state types, and these are
  known only once the kernel is generated or loaded from the cache. A
  signature made earlier says it has none. The pipeline's code does depend on
  them (`addFamilyKernelProperties`), so its cache entry may be filed under the
  name of a stateless family; and the name of a pipeline made while compile
  threads are at work depends on their timing. With `xlit --nested-transforms`
  (UTF-8 mode), whose nested pipelines are compiled before the calling one is
  made, a cold run names the top-level pipeline after the `RE_Kernel` family
  calls without state, and the next run, which loads them, with it: the second
  run compiles the top-level pipeline again. Reproduction: `xlit
  -object-cache-dir=<empty> -trace-object-cache --nested-transforms ky-am
  QA/xlit/TestData/corpora/pool-ky.txt.line`, twice (the second writes a cache
  file, the third none). *Last confirmed:* 2026-12-20, build23.

## Pablo

- **`While` loops cannot recompute their state** (issue
  [#21](https://github.com/prof-emeritus-robc/parabix-devel/issues/21)). The
  carries of an `Advance` inside a `While` loop take the previous block's
  carry only in the first iteration, so a loop whose Vars are recomputed in
  each iteration (a fixpoint that may lose bits) loses its carry-in. Loops
  must accumulate (known-in / known-out Vars); every loop in the code base
  does. *Last confirmed:* 2026-10-12 (the issue).

- **The research tool `xml` fails while parsing its Pablo source.** Every run
  of `bin/xml` fails, differently each time, while `xml.pablo`
  (`research/tools/xml`, 19 KB) is lexed and parsed: an uncaught
  `std::invalid_argument: stoul: no conversion` or `std::out_of_range`, or a
  parse error at a random place in `share/parabix/pablo/xml.pablo` (`unexpected
  symbol`, `illegal integer literal`) where the source is correct. The varying
  failures point to reading invalid memory in the Pablo lexer or parser
  (`lib/pablo/parse`); `json`, whose Pablo source is 3 KB, works.
  Reproduction: `bin/xml -enable-object-cache=0 t.xml` with `t.xml` holding
  `<?xml version="1.0"?>` and `<a x="1"><b>text</b><c/></a>`; it fails the same
  way with `-thread-num=1` and `-SerializeThreads`. `xml_test` needs the
  Python module `lxml`, so where that is missing the failure goes unnoticed.
  *Last confirmed:* 2026-12-13, build23 at `282d15093` and a build of
  `ad0a0e79f` (before the Boost replacements).

- **`-CarryMode=BitBlock`: an `If` whose only carries are those of a
  non-carry-collapsing `While` tests the loop's bookkeeping as its summary.**
  `CarryManager::analyse` (`lib/pablo/compiler/carry_manager.cpp`) gives such
  an `If` a summary borrowed from its first nested scope. The state of a loop
  with `setRegular(false)` is `{capacity, last incoming carry iteration,
  carry state pointer}` (`NestedCapacity`, `LastIncomingCarryLoopIteration`,
  `NestedCarryState`), so `readCarryInSummary` loads a whole BitBlock from
  `NestedCapacity`: the two counts with 128-bit blocks, and also the pointer
  and 8 bytes beyond the struct with 256-bit blocks. The capacity is nonzero
  once the loop has allocated its carry states, so the `If` is entered in
  every later block. No carry is lost, as the pending-carry count is among
  the bits read, but the `If` is never skipped and the load overreads. The
  default compressed carry manager gives an `If` holding a `While` an explicit
  summary and is not affected; no kernel has such an `If` now (the only
  non-regular loop, `kernel/util/nesting.cpp`, is at the top level).
  Reproduction: a Pablo kernel with `pb.createIf(c, ib)`, where `ib` holds only
  `ib.createWhile(pending, wb)` with `setRegular(false)` and an `Advance` in
  `wb`, compiled with `-CarryMode=BitBlock -ShowUnoptimizedIR`: the If's test
  loads `<2 x i64>` through `getelementptr { i64, i64, ptr }, …, i32 0, i32 0`
  (the output is that of the default mode). *Probable fix:* in `analyse`, do
  not borrow from a non-carry-collapsing nested scope: give the `If` an
  explicit summary (as for two or more carries), into which the loop's
  carry-out accumulator is combined on leaving it, or else test
  `LastIncomingCarryLoopIteration != 0` for the borrowed summary. (The fix of
  summaries borrowed from regular loops, read at the loop selector, applies
  only where the borrowed element is a carry pack.) *Last confirmed:*
  2026-12-20, build23 (a temporary probe kernel).

## xlit

- **Bopo-Latn in UTF-8 mode writes NUL bytes after the end of its output.**
  `printf 'ㄙ' | xlit Bopo-Latn` writes `s ī 00 00` (`printf 'ㄙㄙ\n'`: `sīsī\n`
  and two NULs); with `--utf8-mode=0`, `sī`. On the 20 MB input of the survey
  (`gen-Latn-Bopo-from-nat-en.txt`), three NULs after the final CR LF. Found by
  the survey of 2026-12-20 (`tools/ldml/xlit_config_survey.py`). *Last
  confirmed:* 2026-12-20, build23 and the installed xlit of 2026-12-16, on one
  and four threads.

- **am_FONIPA-am gives different outputs in UTF-8 and Unicode modes.** On
  `tʼːʷaː` (U+0074 U+02BC U+02D0 U+02B7 U+0061 U+02D0), UTF-8 mode writes
  U+1327 U+135E and `--utf8-mode=0` U+1327 U+135D: 1977 of the 170622 lines
  of the survey's input (`pool-am_FONIPA.txt`) differ. ICU4C, ICU4J and uconv
  give the output of UTF-8 mode (the comparison of 2026-12-14); the backward
  rule at line 672 of am-am_FONIPA.xml (`$1 \u135D ← ($IPA_CONSONANT ː [w]?
  $IPA_VOWEL ː);`) may call for U+135D; which mode is wrong is not settled.
  *Last confirmed:* 2026-12-20, build23.

- **`--capture-strings=0` within a global filter adds a gemination mark in
  am_FONIPA-am** (issue
  [#49](https://github.com/prof-emeritus-robc/parabix-devel/issues/49)). The
  regular expression pipeline of a capture rule (am-am_FONIPA.xml line 674,
  backward: `$1 ፟ ← ($IPA_CONSONANT ː [w]? $IPA_VOWEL?);`) matches
  across a character outside the filter. With the rules

  ```
  :: [ .acdefjmoíðȸȹɔɕəɨɸɽɾʂʈʊʐʑʒʣʦʨʷˌ̝̥̪̰̼̊͆βᵐ] ;
  :: am-t-am-fonipa ;
  ```

  in a rules file, the input `fːo` (U+0066 U+02D0 U+006F, no final line
  break) gives `ፍːኦ፟` (U+134D U+02D0 U+12A6 U+135F) with
  `xlit --capture-strings=0 --rules-file=RULES INPUT`, in Unicode
  (`--utf8-mode=0`) and UTF-8 mode, at any segment size. With the default
  `--capture-strings=1` it gives `ፍːኦ`, as ICU does (with the transform
  named `am_FONIPA-am`). Without the filter, both settings give
  ICU's `ፎ፟`. Found by the combinatorial tester (anomaly `859c10cfc0`,
  2026-11-20, in `~/.parabix/tconv-ct`), where it was attributed to
  `-segment-size=1`. The same fault occurs with `--apply-shape-groups=0` and
  the default `--capture-strings=1` (am-fonipa-t-am: `ር፝ ` with U+135D
  outside the filter gives `rːɨ፝ `, ICU `rɨ፝ `), and in Zawgyi-my with
  `--capture-strings=0` (`ေတ` with `တ` outside the filter gives `တ`, ICU
  `ေတ`; rule 186 of my-t-my-s0-zawgyi.xml); see the comment on the issue.
  *Last confirmed:* 2026-12-04 with build22's xlit (built 2026-12-03 from
  `9daf7b7f0`), as tester anomalies `859c10cfc0`, `509efc16f1`,
  `1dd0528eee`, `da1754c6db`, `868e943187`, `ffe4dc516f`, `d3ff05bec5` and
  `6e37fb8ee4`.

- **`--capture-strings=0` cannot build d0-morse-t-am-Ethi in mixed modes**
  (issue
  [#51](https://github.com/prof-emeritus-robc/parabix-devel/issues/51)).
  `printf 'ት' | xlit --capture-strings=0 d0-morse-t-am-Ethi` stops with
  `LLVM ERROR: xlit: a hybrid group with the external xlitFilterRunEnd`;
  the default gives `- .`, as does `--mixed-modes=0`. *Last confirmed:*
  2026-12-04 with build22's xlit (tester anomaly `9f5fc06ae1`).

- **A sparse focused stage holds back the rest of the pipeline until the end
  of the input.** In a focused transform (`doc/normalization.md` §1), the
  kernels of the compressed (focused) stream run only on full strides (128 or
  512 items, plus lookahead), and reintegration cannot pass the first focused
  item not yet processed. When the work is sparse, everything after the
  focused stage waits until a stride fills or the input ends, and then runs in
  the last few segments, on one thread each, while the other threads wait.
  Reproduction (from a build directory): `xlit Hani-Latn
  ../QA/xlit/TestData/corpora/nat-zh.txt -TraceProducedItemCounts
  -thread-num=4`. Only 762 of its 20 MB need NFD work.
  - **With the default segment stride cap** (`--max-segment-strides-factor=4`,
    `doc/normalization.md` §6), `streamMerge1:64_1:1` produces nothing in 1095
    of 1541 segments, and 71.5% of the strides of the partition roots run after
    the source's last segment. The cap only spreads that drain over the
    threads.
  - **The buffers in front of the focused stage** still grow to the whole
    input (about 20 M items).
  - **Uncapped** (`--max-segment-strides-factor=0`), the drain is also serial:
    `streamMerge` produced 7.9 M items in one segment, and 4 threads were
    hardly faster than 1 (2.10 s against 2.24 s; with the cap, 1.74 s).
  - **The dense corpora behave the same way.** Uncapped, 77% of the roots'
    strides run after the source ends for `Greek-Latin` on nat-el, and 40% for
    `Latin-ASCII` on nat-vi.

  *Last confirmed:* 2026-12-11 with build23's xlit (`ca25af0e0`, with the cap
  at K = 0 and K = 4).
