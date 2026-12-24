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

- **A kernel behind the root of its partition loses its last full strides.** A
  kernel of a partition runs at most as many strides as the root of the partition,
  so one whose inputs were short for a segment stays behind it. When the root
  finishes, such a kernel is called once for all its remaining items, as a final
  call of 0 full strides: it writes one block, but all the items are counted as
  produced, and the blocks not written keep what their circular buffer held (the
  data of 131,072 positions before). In a trace (`PRINT_DEBUG_MESSAGES`, one
  thread), `StringClassStarIndex` had 325 items left at blocks of 128 (`accessible =
  325`, `numOfStrides = 2`, `isFinal = 3`, `executing = 0`), its partition's root 69.
  Found 2026-12-24 with a filter that selected the match regions to reverse
  for a lookahead (`FilterByMask` by the region follows, `SpreadByMask` by the
  starts, then `FilterByMask` of the text): the lookahead chains of the same RE
  were wrong in the last lines of the text. The filter was not kept, and no
  existing pipeline is known to be affected, so there is no standalone reproduction.
  *Last confirmed:* 2026-12-24, build23 (LLVM 23) and debug-build (LLVM 22),
  Apple M3; no assert of the pipeline compiler fails.

- **`S2P_PabloKernel` corrupts code units wider than 8 bits.** Transposing
  16-bit code units to 16 bit streams with `S2P_PabloKernel`
  (`lib/kernel/basis/s2p_kernel.cpp`; elsewhere used only for bytes, under
  `-PabloTransposition`) gives wrong bits from the 65th item on: a round trip
  of a file read as bytes (`S2PKernel`, then `P2S16Kernel` of the 8 streams
  with the high byte zero, `S2P_PabloKernel` to 16 streams, the low 8 selected,
  `P2SKernel`) differs from its input from byte 65 (any input of more than 64
  bytes; build23, Apple M3, 128-bit blocks), with a fresh object cache.
  `P2S16Kernel` is checked by `u8u16_test`. Found 2026-12-22 by the engine's
  rearrangement of references (which then used 32-bit units for UTF-8; it
  now moves bytes, `RegionRearrangementKernel`). *Last confirmed:* 2026-12-22,
  build23.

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

## Regular expressions

- **A lookahead over a bounded repetition of mixed UTF-8 lengths is refused.**
  `icgrep 'x(?=(?:ab|éx){3}x)'` stops with "a lookahead of variable length must have
  a unique prefix or be a lookahead chain", but matches with `-UnicodeIndexing`: the
  body has a fixed length in characters, not in UTF-8 code units, and the mode
  chosen by default cannot match it. *Last confirmed:* 2026-12-24, build23 and
  the installed icgrep of the same date.

## xlit

- **A region moved after a capture of more than 64 characters is corrupted.**
  A MultipleCaptureMultipleReplacement set with a capture moved back
  (`MultipleCaptureMultipleReplacementSet::moved`) moves the region before it
  by `MoveRegions` and `MoveCounts` (`tools/ldml/xlit.cpp`), which count its
  positions with a `RunIndex` of 6 bits: a region of more than 64 positions
  is moved by its length modulo 64, and the text around it is lost. The plan
  does not bound the region. Reproduction: the rule
  `'#' ([a-z]+) ([0-9]+) ';' > $2 $1 ';' ;` in a rules file, with
  `--disable-engine-search-replace` (a group of this rule alone is otherwise
  applied by the engine, which is correct), on lines `#` + 65 or more `a` +
  `12;`: `#` + 65 `a` + `12;` gives `12a;` (uconv: `12` + 65 `a` + `;`). Groups
  of several rules have no engine path. The engine's region moves
  (`Rotation::region`, `doc/re-modes.md` §6) are bounded to 64 characters and
  sort longer ones. *Last confirmed:* 2026-12-22, build23.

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
