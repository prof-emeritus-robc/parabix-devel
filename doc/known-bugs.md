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

- **Nested pipelines with variable-rate outputs** (issue
  [#31](https://github.com/prof-emeritus-robc/parabix-devel/issues/31)). A
  pipeline kernel whose outputs have `UnknownRate()` and `ManagedBuffer()`
  needs `InternallySynchronized()`, or every run segfaults in
  `PipelineCompiler::allocateOwnedBuffers`. The issue lists the remaining
  problems, found with a prototype of `xlit --nested-transforms` (not
  committed). *Last confirmed:* 2026-10-26 (the issue); not re-checked.

- **`--dynamic-multithreading` generates broken IR for every pipeline.** With
  `--VerifyIR` the verifier reports a phi (`%nextCheckPhi`, in `PipelineLoop`)
  after non-phi instructions, and the `pthread_attr_init`/`pthread_create`
  calls referring to an instruction in another function. Without it, LLVM
  traps in `SelectionDAGBuilder::visit` during codegen (exit 133).
  Reproduction: `xlit --dynamic-multithreading Latin-ASCII <any input>`, with a
  fresh `--object-cache-dir`. *Last confirmed:* 2026-12-07, build23 (LLVM 23)
  and the installed xlit of 2026-12-06.

## Tools

- **`xch` writes wrong UTF-8 for a 4-byte target in its UTF-8 path.**
  `xch -src=a -tgt=𐍈 FILE` on `banana` gives `b` then `E0 F0 8D 88` for each `a`
  (U+10348 is `F0 90 8D 88`); `-src=é -tgt=𐍈` gives `C0 F0 8D 88` for `é`. The
  lead byte is wrong and the bytes after it shifted. With `--u21` the output is
  correct, and so is a 3-byte target (`-src=a -tgt=€`) or a same-length one.
  xch's in-place XOR translation is the technique xlit's UTF-8 character maps
  extend (`kernel::UTF8_CharMapPipeline`), which handle 4-byte replacements
  correctly. *Last confirmed:* 2026-12-04 with build22's xch
  (`tools/transcoders/xch.cpp` last changed in `2f19d4783`).

- **`icgrep -o` prints nothing for matches on lines of 512 characters or
  more.** `python3 -c "print('SEG'+'x'*509)" > FILE; icgrep -o 'SEG' FILE`
  prints nothing; GNU grep prints `SEG`. A 511-character line works, and
  so did the only long-line case tried where the match ends the line (600
  `x` then `SEG`). On a long line, the match is missed at every offset tried
  (0, 1, 63, 64, 100, 400 and 509, in a 703-character line). `-c`
  counts the line correctly, and `-b -o` prints `0:SEG`; `-n -o` prints
  nothing. Of two lines, only the short one's match is printed. Found on the
  16.9 KB header line of `-TraceProducedItemCounts`. *Last confirmed:*
  2026-12-11 with the installed icgrep (2026-12-10) and build23's
  (`34f41631b`).

## Regular expressions

[parabix-regex.md](parabix-regex.md) marks the example of each bug *(bug)*;
`regex_doc_test` fails when one of them changes behaviour. All were confirmed
on 2026-12-12 with the installed icgrep (2026-12-12, `20b61e253`) unless noted.

- **A permutation with a repeated term or terms of different lengths can
  match a string that is not a permutation.** `^[[|aab|]]$` matches `abb`, and
  `^\A{ab|a|b}$` matches `aaab`. `expandPermutes`
  (`lib/re/transforms/expand_permutes.cpp`) checks each term by a lookbehind.
  For distinct terms of one length, the lookbehind requires the term to fill
  one of the k slots of the match, which is exact. With a repeated term, one
  occurrence satisfies both lookbehinds. With terms of different lengths, the
  slots are not fixed, and a term found across two others satisfies its
  lookbehind. Exact matching of mixed lengths is NP-complete in general, so
  the choice is between refusing such permutations and accepting the
  approximation (parabix-regex.md §7.1).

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

## xlit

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
  `printf 'ት' | xlit --capture-strings=0 d0-morse-t-am-Ethi` aborts with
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
