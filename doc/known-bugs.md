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

- **A stream set replaced in place can be read after it was replaced, if its
  kernel is a duplicate.** `mapInOutStreamSets` orders the readers of the
  input of an `InOut` output before the kernel that replaces it, but runs
  before `combineDuplicateKernels`. Where that input is made by two identical
  kernels, the readers of the other copy are not ordered, and get the
  replaced data. Any `InOut` kernel can be affected; no wrong output of a tool
  is known. Reproduction: in the operation `items` of
  `tests/filter_spread_merge.cpp`, take the first streams of the `InPlace`
  base unrotated (`rotated.push_back(i)`), so that with `-n=1` it is selected
  as the mask is. Nearly half of the output bytes for random input are then
  wrong, also with one thread, and none with `-DisableInOutAttributes`.
  *Last confirmed:* 2026-12-27, LLVM 18, x86-64.

- **`ByteReplaceByMask` gives wrong output with `-DisableInOutAttributes`.** It
  skips blocks with nothing to replace. That is right in place, but the
  separate buffer that the option gives it is then never written there. Only
  this debugging option is affected. Reproduction:
  `nfd --reintegrate=byte-replace -DisableInOutAttributes` on some KB of ASCII
  text with one accented letter. To be fixed with stage 5 of
  [spread-by-mask.md](working/spread-by-mask.md). *Last confirmed:*
  2026-12-27, LLVM 18, x86-64.

- **`--asserts=streams` fails for `SpreadByMask` of a source that ends at the
  end of its buffer.** `BitSpreadKernel` and `StreamExpandKernel` load the
  block of the next source item, which is past the end when the last item
  ends a block. The bits are not used, so the output is right. Reproduction:
  `tests/bin/test_zero_extended_popcount --asserts=streams`. *Last confirmed:*
  2026-12-27, LLVM 18, x86-64.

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

- **Optional and repeated text of a rule sees across an outer filter.** Where
  a transform is applied within the filter of another (`:: [filter] ;
  :: transform ;`), the rules whose texts the plan restates with after contexts
  see the characters outside the filter there, as contexts do, rather than the
  end of the run: a leading run (`SplitLeadingRuns`: `e+ ([kt]) → $1 e ;` as
  `e } e+ [kt] → ;` and `e ([kt]) → $1 e ;`) and an optional last item
  (`ExpandFiniteTexts`: `a k? → X ;` with `a } [^k] → X ;`). A set that is a
  complement, as the last item of a text, also matches at the end of a run in
  ICU (`(c [^b]) → $1 2 ;`), and not here. The plan is made without the outer
  filter. Reproduction: with the rule as a transform of a directory given by
  `--transforms-dir`, applied by `:: [^k] ; :: transform ;`: `eek` gives `ek`
  with `--apply-shape-groups=0` (ICU `eek`), `ak` gives `ak` (ICU `Xk`), and
  `ck` gives `ck` (ICU `c2k`). (Rules with captures matched by the engine are
  within the filter, `RulePipelineBuilder::restrictToFilter`.) A transform's own
  filter is known to the plan, but its rules with an optional last item have the
  same fault (`:: [^k ] ; :: Null ; a [kb]? → X ;`: `ak` gives `ak`, ICU `Xk`),
  and only the last of several complements that end a text matches at the end of
  a run (`a [^b] [^c] → X ;`: `a` gives `a`, ICU `X`). *Last
  confirmed:* 2026-12-27, a build of master with LLVM 18.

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

- **`cutcsv --standardize=0` writes stray bytes in some fields** of inputs of
  more than about 4 KB: the output has the right length, but part of a field is
  replaced by NULs or bytes that look like those of the heap, as if
  `DataRearrangementKernel` read a data buffer after its release. The default,
  `--standardize`, takes another path and is not affected. Reproduction:
  `yes abcdefghij,x | head -350 > c.csv; cutcsv --columns=1 --standardize=0
  c.csv | sort -u` should give one line. It depends on the block and segment
  sizes. *Last confirmed:* 2026-12-28, master `78b817e9a`, LLVM 18, AVX-512 and
  `-BlockSize=128`.
