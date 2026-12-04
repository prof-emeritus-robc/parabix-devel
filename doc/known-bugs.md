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

## Tools

- **`xch` writes wrong UTF-8 for a 4-byte target in its UTF-8 path.**
  `xch -src=a -tgt=𐍈 FILE` on `banana` gives `b` then `E0 F0 8D 88` for each `a`
  (U+10348 is `F0 90 8D 88`); `-src=é -tgt=𐍈` gives `C0 F0 8D 88` for `é`. The
  lead byte is wrong and the bytes after it shifted. With `-U21` the output is
  correct, and so is a 3-byte target (`-src=a -tgt=€`) or a same-length one.
  xch's in-place XOR translation is the technique xlit's UTF-8 character maps
  extend (`kernel::UTF8_CharMapPipeline`), which handle 4-byte replacements
  correctly. *Last confirmed:* 2026-12-04 with build22's xch
  (`tools/transcoders/xch.cpp` last changed in `2f19d4783`).

## Pablo

- **`While` loops cannot recompute their state** (issue
  [#21](https://github.com/prof-emeritus-robc/parabix-devel/issues/21)). The
  carries of an `Advance` inside a `While` loop take the previous block's
  carry only in the first iteration, so a loop whose Vars are recomputed in
  each iteration (a fixpoint that may lose bits) loses its carry-in. Loops
  must accumulate (known-in / known-out Vars); every loop in the code base
  does. *Last confirmed:* 2026-10-12 (the issue).

## xlit

- **it-ja and it-am match some before contexts against the source text**
  (issue
  [#35](https://github.com/prof-emeritus-robc/parabix-devel/issues/35)). When
  a subgroup yields to a string rule (`wholeGroup &= !yields(g)` in
  `tools/ldml/xlit.cpp`), the group gets no whole-group correction kernel,
  and contexts such as `[:^Letter:] { sa → サ ;` and `ッ { cia → チャ ;` are
  matched against the text before conversion. `--plan` still reports them as
  matched against the converted text, without a warning. Reproduce:

  ```
  printf 'àsa\nfaccia\n' | xlit --use-ICU=0 it-ja      # アサ, ファッチア
  printf 'àsa\nfaccia\n' | xlit '--use-ICU=.*' it-ja   # アザ, ファッチャ (ICU)
  ```

  *Last confirmed:* 2026-12-02 at `459433eb7`: on 5,000 random Italian-like
  lines, it-ja differs from ICU on 169 lines and it-am on 140, all of them
  these two cases.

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
  `--capture-strings=1` it gives `ፍːኦ`, as ICU does (`--use-ICU=.*`, with
  the transform named `am_FONIPA-am`). Without the filter, both settings give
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

- **`--lines`: a final line without a line break does not end at the end of
  the text** (issue
  [#50](https://github.com/prof-emeritus-robc/parabix-devel/issues/50)). A
  rule whose pattern ends in a repetition, with an after context holding at
  the end of the text, does not apply on the last line when no line break
  follows it. With the rules file `a+ } [$] → X ;`,
  `printf 'ba' | xlit --lines --rules-file=RULES` gives `ba` (ICU `bX`), and
  `ba\nba` gives `bX`, `ba` (ICU `bX`, `bX`), in both modes. With a final
  line break, or without `--lines`, the output is ICU's. `a } [$]`,
  `(a) } [$]` and `(a b*) } [$]` are correct. In CLDR:
  `printf 'thrais' | xlit --lines cy-fonipa-t-cy` gives `θrais` (ICU
  `ˈθrais`). *Last confirmed:* 2026-12-04 with build22's xlit, and as the
  10 cy-fonipa-t-cy tester anomalies listed in the issue.

- **`--capture-strings=0` cannot build d0-morse-t-am-Ethi in mixed modes**
  (issue
  [#51](https://github.com/prof-emeritus-robc/parabix-devel/issues/51)).
  `printf 'ት' | xlit --capture-strings=0 d0-morse-t-am-Ethi` aborts with
  `LLVM ERROR: xlit: a hybrid group with the external xlitFilterRunEnd`;
  the default gives `- .`, as does `--mixed-modes=0`. *Last confirmed:*
  2026-12-04 with build22's xlit (tester anomaly `9f5fc06ae1`).
