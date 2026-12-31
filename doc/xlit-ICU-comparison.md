# xlit compared with ICU

xlit against ICU's three implementations of the CLDR transforms, on every
transform, each on a 20 MB input in its source script: ICU4C and ICU4J,
applying the CLDR rules through their APIs, and ICU's `uconv` command,
applying ICU's own data. §3 compares the outputs of all four, §4 the speed
of xlit and uconv, with long lines in §4.1; §5 has the figures of each
transform. uconv, ICU4C and ICU4J measured 2026-12-11/12, xlit 2026-12-31
(§2.3); §4.1, 2026-12-13.

## 1. Summary

- **Correctness.** Of the 452 transforms measured, xlit gives the output of
  ICU4C or of ICU4J, or both, for 442; ICU4C and ICU4J agree on 447 of the
  451 both have. Every other difference is a documented ICU issue, where
  ICU's output is not what the rules specify (doc/ICU-uconv-CLDR-issues.md):
  10 transforms where both ICUs depart from the rules, and Hira-Latn,
  Latn-Ethi/SERA (ICU4C) and Thai-Latn (ICU4J), where one does. Against
  uconv, the outputs are identical for 388 of the 447 transforms uconv
  knows; the other 59 differ by uconv's lines mode (36), ICU's own data
  where `third_party/cldr` has local fixes (13), and the ICU issues (10).
  No difference is unexplained.
- **Speed.** xlit with 4 threads, warm start-up included, is faster than
  uconv on all 447 transforms: 8.4 times as fast (geometric mean), from
  1.6 times (ConjoiningJamo-Latin) to 26 times (Han-Latin/Names); 398 are at
  least 5 times as fast, 155 at least 10 times. Run one after another, the
  447 take uconv 1079 s and xlit 107 s. With the start-up left out, where
  the run is long enough to tell (128 transforms), xlit is 13.5 times as
  fast: the speedup to expect on very large inputs, where the start-up
  becomes insignificant. Four threads are about twice as fast as one
  (geometric mean 1.89).
- **Long lines.** uconv takes each line as a text, and for transforms that
  change much of their text its time grows with about the square of the
  line length: Cyrl-Latn takes uconv 0.90 s on its 20 MB input and 265 s on
  the same text as one line, while xlit takes 0.17 s and 0.20 s. xlit's time
  does not depend on the line length (§4.1).
- **Start-up.** A warm start takes 0.067 s (median). A cold start, which
  compiles the transform's kernels, takes 5.0 s (median; up to 65 s for
  Hant-Latn), longer than uconv's whole run for 380 transforms; the
  compiled kernels are kept in the object cache, so this is paid once per
  transform and machine.

## 2. Method

### 2.1 Implementations

- **xlit**: the installed `/usr/local/bin/xlit`, revision efe80ca1f (the
  single-library build of an installation, which starts a little faster than
  a build directory's xlit), LLVM 23.1.4, with the CLDR transforms of
  `third_party/cldr` (CLDR release-49-12-g267bae66b and the `cldr-local:`
  fixes). xlit implements every CLDR transform except Any-BreakInternal,
  ICU's dictionary-based word breaking, which it does not offer as a
  transform of its own: Thai-Latin's use of it is implemented natively
  (doc/xlit.md §8), so Thai-Latn is measured, and Any-BreakInternal is not.
- **ICU4C** 79.1 (`Transliterator::createFromRules`,
  `tools/ldml/ICU4CRun.cpp`) and **ICU4J** 79.1
  (`Transliterator.createFromRules`, `tools/ldml/ICU4JRun.java`), with the
  rules of `third_party/cldr`; the transforms a transform's rules invoke are
  registered from their rules first. Not timed.
- **uconv**: `uconv v2.1` of ICU 79.1 with the fix of ICU-22413
  (`~/icu-79.1/uconv-fixed/uconv`), run as `uconv -x <ID> <input>`, which
  applies ICU 79.1's own data for the transform. An unmodified uconv cuts the
  text after one BMP character in eight and transliterates the pieces
  separately (doc/ICU-uconv-CLDR-issues.md, "uconv"), which changes the
  output of many transforms on kana, CJK and fullwidth text. (The runs passed
  `-f utf-8 -t utf-8`, uconv's default encodings here; with and without them
  the outputs are identical and the times the same within the variation
  between runs, 3%.)

#### 2.1.1 What each takes as a text

xlit transliterates the whole input as one text. ICU4C and ICU4J were
applied in *lines mode*, to each line as a text of its own, as the CLDR test
data are (ICU on the whole 20 MB as one string takes minutes for some
transforms); their outputs are compared with xlit's whole-text output and,
where these differ, with xlit in lines mode (`--lines`: each line, without
its line feed, a text). uconv also works in lines mode, with two
differences: its lines end at each of Unicode's line ends (UAX #13: CR, LF,
CR LF, U+0085, U+2028, U+2029), not only at LF; and each line keeps its line
end, so a line ends a text only if it is the last. Rules that look at the
start or end of the text, or at a word boundary, can apply differently at
the starts and ends of lines in lines mode than in the whole text. Neither
output is wrong: they differ in what the text is.

### 2.2 Inputs and machine

Each transform runs on a 20,000,000-byte input in its source
(`QA/xlit/TestData/inputs.json`, made by `QA/xlit/TestData/xlit_corpora.py`):
natural text in the source language or script where there is some (Twain for
English and Latin, Wikibooks for 15 languages, a mix of these for `Any-`),
else the sources of the transform's CLDR test files, text of a related
language, or text made by a transform into the source.

The machine: iMac (Mac15,4), Apple M3 (4 performance and 4 efficiency
cores), 24 GB, macOS 14.6.1, with nothing else running.

### 2.3 Timings

| column | measurement |
|---|---|
| uconv | `uconv -x <ID> <input>`, wall time |
| cold | xlit on the input's first line with an empty object cache (`-thread-num=4`, and the compile threads automatic: 8 on this machine, doc/command-line-options.md §2.5): start-up with the compilation of every kernel |
| warm | the same with the kernels in the object cache |
| 1t, 4t | xlit `-thread-num=1` / `4` on the input, wall time (warm start-up included) |
| speedup 4t | uconv ÷ 4t |
| speedup limit | uconv ÷ (4t − the warm time of 4 threads): the speedup with the start-up left out, the most to expect on very large inputs, where the start-up becomes insignificant; shown where 4t is more than twice the warm time |

Three passes, each measuring every transform once with the programs run
back to back (uconv, then xlit), so that a busy period of the machine would
affect only one of them. Each figure is the least of the three; the cold
time is measured in the first pass only (it is mostly compilation). uconv's
figures are those of the passes of 2026-12-11/12, at 22:00, 01:00 and 02:30.
xlit's are those of three passes of 2026-12-31 (05:27–07:00, 07:00–07:31 and
07:32–08:01; the dates of §4's summary), made with the xlit of §2.1. In these
passes uconv was run too, but an unmodified uconv 79.1, whose times and
outputs are not used here. The outputs of xlit are identical to those of the
passes of 2026-12-11/12 for every transform but Bopo-Latn (§3), so §3 stands.

The first pass compiled every transform twice (the cold run, then into the
default object cache) before its timed runs, and was the slowest pass for
most of the figures that differ by more than 10% between passes (of uconv,
72 times; of xlit, 259 of the 278 1t and 238 of the 364 4t figures that
differ). The second and third agree to a median of 1–3.5% (uconv), and of
2.3% (1t) and 4.4% (4t) (xlit), so differences of a few percent between
xlit's figures mean little. The outputs of the three passes, and of 1 and 4
threads, are identical for every transform.

### 2.4 Reproduction

From the source tree:

```
A=(--out <dir> --xlit /usr/local/bin/xlit --icu4j-jar ~/icu4j/icu4j-79.1.jar
   --icu4c-prefix ~/icu-79.1/install
   --uconv ~/icu-79.1/uconv-fixed/uconv --uconv-tag ICU-22413)
python3 tools/ldml/xlit_survey.py run --pass 1 "${A[@]}"     # also 2, 3
python3 tools/ldml/xlit_survey.py compare --compare-threads 4 "${A[@]}"
python3 tools/ldml/xlit_survey.py report "${A[@]}" --doc doc/xlit-ICU-comparison.md
```

`ICU4CRun.cpp` and `ICU4JRun.java` take the same commands; the survey
compiles them against the ICU of `--icu4c-prefix` and `--icu4j-jar`. (The
ICU4C runs of December 2026 were made through xlit's former ICU back end;
ICU4CRun gives the same outputs, checked on 26 transforms.)

The outputs of uconv, ICU4C and ICU4J (SHA-256, sizes, times) are recorded
in `QA/xlit/TestOutput` (`uconv-79.1+ICU-22413`, `ICU4C-79.1`,
`ICU4J-79.1`), and the survey takes them from there.

## 3. Correctness and consistency

The outputs are compared by SHA-256, each pair of the four. Where two
differ, `xlit_survey.py compare` looks for the cause by trying other
outputs until two match: xlit with `--lines`; ICU4J in place of ICU4C; and
ICU on uconv's lines or with ICU's own data in place of the rules. The
table counts the transforms of each comparison by the cause found:

- *identical*: the same output;
- *lines mode*: the same once both take each line as a text (§2.1.1):
  xlit `--lines` matches ICU4C or ICU4J; for uconv, ICU on uconv's lines
  matches uconv;
- *ICU's own data*: uconv's data for the transform differs from the rules of
  `third_party/cldr`;
- *ICU issue*: a documented case where an ICU implementation's output is not
  what the rules specify (doc/ICU-uconv-CLDR-issues.md, "ICU"), listed in
  the second table;
- *not available*: the transform is unknown to one of the two.

<!-- comparison:correctness -->
| comparison | identical | lines mode (§2.1.1) | ICU's own data | ICU issue | not available |
|---|---|---|---|---|---|
| xlit – ICU4C | 360 | 79 | 0 | 12 | 1 |
| xlit – ICU4J | 362 | 79 | 0 | 11 | 0 |
| xlit – uconv | 388 | 36 | 13 | 10 | 5 |
| ICU4J – ICU4C | 447 | 0 | 0 | 4 | 1 |
| uconv – ICU4C | 359 | 74 | 13 | 1 | 5 |

| ICU issue (doc/ICU-uconv-CLDR-issues.md) | transforms | affects |
|---|---|---|
| the filter of a `::` transform also applies to the `::` transforms after it | Han-Latin/Names, Han-Spacedhan, Hani-Latn, Hant-Latn, Jpan-Latn | ICU4C, ICU4J, uconv |
| backward order of `::` transforms | Bopo-Latn, Spacedhan-Han | ICU4C, ICU4J, uconv |
| ICU4C ignores the global filter of a single rule set | Latn-Ethi/SERA | ICU4C, uconv |
| Any-Title not at word boundaries | Any-Title, nl-Title | ICU4C, ICU4J, uconv |
| two of Any-Name's code point labels | Any-Name | ICU4C, ICU4J, uconv |
| ICU4C's copies of transliterators keep stale segment positions | Hira-Latn, Jpan-Latn | ICU4C |
| ICU4J segments Thai text differently | Thai-Latn | ICU4J |
<!-- /comparison:correctness -->

Notes:

- **xlit and ICU4C, ICU4J.** Taking each line as a text, xlit gives ICU4C's
  output for 439 of the 451 transforms ICU4C has, and ICU4J's for 441 of
  452 (79 of these only line by line). Ten transforms differ from both ICUs,
  by issues shared by ICU4C, ICU4J and uconv: the filter of a `::` transform
  carried to the `::` transforms after it (Han-Latin/Names, Han-Spacedhan,
  Hani-Latn, Hant-Latn, Jpan-Latn), the backward order of `::` transforms
  (Bopo-Latn, Spacedhan-Han), Any-Title not at word boundaries (Any-Title,
  nl-Title), and two of Any-Name's code point labels. Three differ from one:
  ICU4C ignores the global filter of a single rule set (Latn-Ethi/SERA) and
  uses copies of the invoked transforms that keep stale segment positions
  (Hira-Latn, 18 lines of iteration marks); ICU4J segments Thai text
  differently (Thai-Latn), where xlit's word breaks give ICU4C's output.
- **Bopo-Latn.** Until d33e3c681 (2026-12-20), xlit wrote three U+0000 after
  the end of the text here (a position after the text was kept, in UTF-8 mode).
  The comparisons before then did not show it, as the output differs from
  ICU's in any case, by the backward order issue. The rest of xlit's output
  is unchanged.
- **ICU4C and ICU4J** agree on 447 of the 451 transforms both have: the
  four exceptions are these one-sided issues (Jpan-Latn by its use of
  Hira-Latin). Any-CaseFold is in ICU4J only. uconv, also ICU4C but with
  ICU's own transliterators, which are not copies of this kind, gives
  xlit's output for Hira-Latn: the one ICU issue between uconv and ICU4C.
- **xlit and uconv.** uconv's lines mode (36 transforms) shows at the starts
  of lines: on the first lines that differ, ky-am writes `ጊም` (uconv) or
  `ኪም` (xlit) for a word at the start of a line, cy-cy_FONIPA `w` or `ʊ`,
  Any-Publishing an opening or a closing quotation mark for `"`, and
  my-my_FONIPA a syllable separator `.` before the first syllable or not.
  In 30 of the 36, xlit `--lines` gives ICU's output for each line and
  uconv ICU's output for each of its lines; in the other 6, xlit `--lines`
  gives uconv's output. ICU's own data (13) differs from
  `third_party/cldr` where it has local fixes (`git diff cldr-upstream --
  third_party/cldr`): Gurmukhi-InterIndic (the backslash-digit escapes,
  doc/ICU-uconv-CLDR-issues.md, "Backslash-digit escapes replaced by
  hexadecimal escapes") and the ten Guru-X transforms that invoke it, and
  ug-Latin and Latin-ug (the ug-Latin entries of the same document); with
  the rules of `third_party/cldr`, ICU4C and ICU4J give xlit's output.
  uconv does not know Any-CaseFold, Jpan-Latn, Khmr-Latn/UNGEGN,
  Laoo-Latn/UNGEGN or Sinh-Latn/UNGEGN.

## 4. Speed

xlit against uconv; ICU4C and ICU4J were not timed.

<!-- comparison:summary -->
- pass 1: 2026-12-31 05:27:25 to 07:00
- pass 2: 2026-12-31 07:00:40 to 07:31
- pass 3: 2026-12-31 07:32:08 to 08:01

| mode | transforms | speedup 4t (geometric mean) | median | least | greatest | speedup limit (geometric mean, transforms) | cold (median) | warm (median) |
|---|---|---|---|---|---|---|---|---|
| all | 447 | 8.4 | 8.6 | 1.61 | 25.6 | 13.5 (128) | 5.03 s | 0.067 s |
| UTF-8 | 414 | 8.6 | 8.7 | 1.62 | 25.0 | 15.2 (105) | 4.97 s | 0.065 s |
| mixed | 33 | 6.6 | 7.9 | 1.61 | 25.6 | 7.9 (23) | 7.67 s | 0.104 s |

All the transforms both run, one after another: uconv 1079 s, xlit 4t 107 s (10.1 times as fast).
Not measured: Any-BreakInternal (§2.1).
<!-- /comparison:summary -->

Notes:

- *Mode* is that of `xlit --plan`: UTF-8 for a transform whose every step
  runs on the UTF-8 bytes, mixed for one with steps on code points (Unicode
  mode) or hybrid groups. No transform runs entirely in Unicode mode.
- *Lowest speedups.* The transforms under 2.05 times are of three kinds.
  Those with a step in Unicode mode, where the rules need code points:
  ConjoiningJamo-Latin (1.6; a conversion group with insertion rules), and
  through it Jamo-Latn (2.0); and fa-fa_FONIPA (1.7), with deferred rules.
  Transforms that do little to their input, so that start-up dominates:
  Any-Remove (uconv 0.045 s, xlit 0.028 s), ko-ko_Latn/BGN and yo-yo_BJ
  (about 0.13 s against 0.07 s). And cs_FONIPA-ko (1.8), in UTF-8 mode, whose
  run is long (1.8 s) and gains little from threads (2.3 s with one).
- *Changes since 2026-12-14* (f4192df1c, on the same inputs). The 4t times are
  2% lower and the 1t times 6% lower (geometric means), and warm starts 3%
  longer. The greatest changes of 4t:
  ja_Latn-ru (0.269 s to 0.184 s), ja_Latn-ko (0.588 s to 0.406 s), my-Zawgyi
  (0.627 s to 0.436 s) and am_Ethi-d0_Morse (0.654 s to 0.508 s) are faster;
  cy-cy_FONIPA (0.315 s to 0.465 s), cs-ko (2.144 s to 2.607 s),
  am-am_FONIPA (0.152 s to 0.182 s) and Any-Hex/XML10 (0.125 s to 0.144 s)
  are slower. The plans of cy-cy_FONIPA (now wholly in UTF-8 mode) and
  am-am_FONIPA changed, and both were already slower on 2026-12-24; those of
  the other two did not, and they were not slower then. The causes were not
  investigated. Thai-Latn and Thai-ThaiLogical are now also in UTF-8 mode.
- *Correction loops.* Two changes to the correction kernels' loops
  (6ae7f209d, dd29902e7: classes that cannot change an item or a deletion
  are left out, doc/xlit.md §5.2), made after the passes of 2026-12-11/12
  and so in xlit's of 2026-12-14, sped up the three transforms through
  ConjoiningJamo-Latin. Their 4t times went from 0.534 s to 0.333 s
  (ConjoiningJamo-Latin), 1.076 s to 0.870 s (Hang-Latn) and 0.560 s to
  0.467 s (Jamo-Latn), their speedups from 1.07, 1.8 and 1.7 to 1.7, 2.2
  and 2.0. The other 83 transforms with correction kernels are unchanged
  (within ±2.3%, measured 2026-12-13), and the outputs of all 86 are
  identical before and after.
- *Greatest times.* uconv takes 35–37 s on Han-Latin/Names, Hani-Latn and
  Hant-Latn, which xlit runs in 1.4–1.8 s (their outputs differ: the filter
  issue of §3). These three also have the longest warm start-up (1.2–1.5 s).
  The longest cold start-ups are those of Hant-Latn (65 s), Hani-Latn (64 s)
  and Jpan-Latn (57 s).
- *Speedup limit.* xlit's start-up is a fixed cost, while uconv's time and
  xlit's run time both grow with the input. On a very large input the start-up
  becomes insignificant, and the speedup approaches uconv ÷ (4t − warm): the
  speedup limit is the most to expect there, the 4t speedup what a 20 MB input
  gives. On 20 MB, most inputs take xlit little longer than its start-up: for
  324 transforms 4t is less than twice the warm time, and uconv ÷ (4t − warm)
  would divide by a small, noisy difference. It is shown for the 128 others.
- The speed of a transform whose outputs differ (§3) compares what each
  program does with the transform, not the same output.

### 4.1 Long lines

uconv takes each line as a text (§2.1.1). On long lines, its time grows with
about the square of the line length for transforms that change much of their
text, while xlit, which takes the whole input as one text, takes the same time
whatever the line lengths. The table shows the same text with different line
lengths, made by replacing line feeds with spaces: the first 2 MB of the
input with its own lines and as one line of 0.5, 1 and 2 MB, and the whole
20 MB input with its own lines, lines of about 10 KB and 100 KB, and as one
line. Measured 2026-12-13 with uconv as in §2.1 and the installed xlit with
4 threads (code of revision f7665246b), each the least of two runs (one run
over 5 s), output to /dev/null. The outputs of uconv and xlit are identical
in every case except Hani-Latn, where they differ by the filter issue of §3.

| transform | input | lines | uconv s | xlit 4t s |
|---|---|---|---|---|
| Cyrl-Latn | nat-ru, 2 MB | own (217 bytes on average) | 0.095 | 0.075 |
| | | one of 0.5 MB | 0.187 | 0.067 |
| | | one of 1 MB | 0.711 | 0.070 |
| | | one of 2 MB | 2.606 | 0.075 |
| | nat-ru, 20 MB | own | 0.896 | 0.172 |
| | | 10 KB | 0.967 | 0.172 |
| | | 100 KB | 1.789 | 0.172 |
| | | one of 20 MB | 265.090 | 0.203 |
| Hang-Latn | nat-ko, 2 MB | own (195 bytes on average) | 0.169 | 0.179 |
| | | one of 0.5 MB | 1.100 | 0.122 |
| | | one of 1 MB | 3.926 | 0.140 |
| | | one of 2 MB | 10.887 | 0.181 |
| | nat-ko, 20 MB | own (up to 150 KB) | 1.965 | 1.040 |
| | | 10 KB | 2.575 | 0.924 |
| | | 100 KB | 7.848 | 0.917 |
| Hani-Latn | nat-zh, 2 MB | own | 3.581 | 1.469 |
| | | one of 2 MB | 24.455 | 1.542 |
| Latin-ASCII | nat-en, 20 MB | own | 2.832 | 0.114 |
| | | one of 20 MB | 2.827 | 0.112 |
| Hira-Kana | nat-ja, 20 MB | own | 0.656 | 0.154 |
| | | one of 20 MB | 0.729 | 0.146 |

- Doubling the line about quadruples uconv's time (Cyrl-Latn ×3.8, ×3.7;
  Hang-Latn ×3.6, ×2.8). The 20 MB line of Cyrl-Latn takes 100 times as
  long as the 2 MB line, 1,300 times as long as xlit; for Hang-Latn this
  would be about 1,000 s, not measured.
- Latin-ASCII and Hira-Kana do not slow down. On English text, Latin-ASCII
  changes few characters, and Hira-Kana replaces each character by one of
  the same length. The cause within ICU was not investigated.
- The survey's inputs are almost all short lines, so the slowdown hardly
  affects §4's figures. Lines over 10 KB make up at most 4.5% of an input
  (nat-ko: 9 lines, up to 150 KB), except in Any-Name's input (18%, up to
  81 KB).

## 5. Per transform

<!-- comparison:table -->
| transform | input | mode | uconv s | cold s | warm s | 1t s | 4t s | speedup 4t | speedup limit |
|---|---|---|---|---|---|---|---|---|---|
| Accents-Any | nat-en | UTF-8 | 0.962 | 3.7 | 0.066 | 0.115 | 0.085 | 11.3 |  |
| am-am_FONIPA | pool-am | UTF-8 | 3.520 | 1.7 | 0.079 | 0.453 | 0.182 | 19.4 | 34.3 |
| am-am_Latn/BGN | pool-am | UTF-8 | 0.510 | 1.1 | 0.062 | 0.182 | 0.094 | 5.4 |  |
| am-ar | pool-am | UTF-8 | 9.728 | 7.9 | 0.412 | 0.991 | 0.590 | 16.5 |  |
| am-chr | pool-am | UTF-8 | 6.265 | 8.0 | 0.232 | 0.863 | 0.436 | 14.4 |  |
| am-fa | pool-am | UTF-8 | 6.439 | 7.5 | 0.172 | 0.774 | 0.358 | 18.0 | 34.6 |
| am_Brai-am_Ethi | nat-en | UTF-8 | 0.362 | 0.6 | 0.045 | 0.122 | 0.088 | 4.1 |  |
| am_Ethi-am_Brai | pool-am_Ethi | UTF-8 | 0.369 | 0.3 | 0.038 | 0.122 | 0.061 | 6.1 |  |
| am_Ethi-am_Ethi/Geminate | pool-am_Ethi | UTF-8 | 7.972 | 13.6 | 0.368 | 1.957 | 0.824 | 9.7 | 17.4 |
| am_Ethi-d0_Morse | pool-am_Ethi | mixed | 2.416 | 35.3 | 0.079 | 1.280 | 0.508 | 4.8 | 5.6 |
| am_FONIPA-am | pool-am_FONIPA | UTF-8 | 3.993 | 8.1 | 0.233 | 1.074 | 0.490 | 8.2 | 15.6 |
| Any-Accents | nat-mix | UTF-8 | 0.801 | 4.0 | 0.062 | 0.243 | 0.133 | 6.0 | 11.3 |
| Any-CaseFold | nat-mix | UTF-8 | – | 0.4 | 0.031 | 0.082 | 0.045 |  |  |
| Any-FCC | nat-mix | UTF-8 | 0.378 | 1.5 | 0.054 | 0.136 | 0.082 | 4.6 |  |
| Any-FCD | nat-mix | UTF-8 | 0.400 | 1.4 | 0.038 | 0.076 | 0.054 | 7.5 |  |
| Any-Hex/C | nat-mix | UTF-8 | 0.779 | 0.2 | 0.028 | 0.150 | 0.070 | 11.1 | 18.5 |
| Any-Hex/Java | nat-mix | UTF-8 | 0.773 | 0.2 | 0.028 | 0.124 | 0.061 | 12.7 | 23.6 |
| Any-Hex/Perl | nat-mix | UTF-8 | 0.680 | 0.2 | 0.028 | 0.155 | 0.070 | 9.6 | 16.0 |
| Any-Hex/Unicode | nat-mix | UTF-8 | 0.795 | 0.2 | 0.027 | 0.118 | 0.058 | 13.6 | 25.7 |
| Any-Hex/XML | nat-mix | UTF-8 | 0.679 | 0.2 | 0.028 | 0.156 | 0.069 | 9.8 | 16.4 |
| Any-Hex/XML10 | nat-mix | UTF-8 | 0.725 | 0.2 | 0.028 | 0.272 | 0.144 | 5.0 | 6.3 |
| Any-Lower | nat-mix | UTF-8 | 0.151 | 0.5 | 0.033 | 0.086 | 0.048 | 3.1 |  |
| Any-Name | nat-mix | UTF-8 | 1.970 | 10.1 | 0.037 | 0.267 | 0.174 | 11.4 | 14.5 |
| Any-NFC | nat-mix | UTF-8 | 0.382 | 3.5 | 0.052 | 0.081 | 0.063 | 6.0 |  |
| Any-NFD | nat-mix | UTF-8 | 0.418 | 1.2 | 0.036 | 0.107 | 0.062 | 6.7 |  |
| Any-NFKC | nat-mix | UTF-8 | 0.388 | 3.9 | 0.062 | 0.235 | 0.129 | 3.0 | 5.8 |
| Any-NFKD | nat-mix | UTF-8 | 0.427 | 3.0 | 0.045 | 0.125 | 0.073 | 5.8 |  |
| Any-Null | nat-mix | UTF-8 | 0.079 | 0.1 | 0.025 | 0.041 | 0.033 | 2.4 |  |
| Any-Publishing | nat-mix | UTF-8 | 0.218 | 0.6 | 0.041 | 0.116 | 0.070 | 3.1 |  |
| Any-Remove | nat-mix | UTF-8 | 0.045 | 0.1 | 0.026 | 0.027 | 0.028 | 1.6 |  |
| Any-Title | nat-mix | UTF-8 | 0.219 | 1.0 | 0.038 | 0.173 | 0.084 | 2.6 | 4.8 |
| Any-Upper | nat-mix | UTF-8 | 0.397 | 0.4 | 0.031 | 0.082 | 0.045 | 8.9 |  |
| ar-ar_Latn/BGN | nat-ar | UTF-8 | 1.006 | 5.6 | 0.075 | 0.292 | 0.146 | 6.9 |  |
| Arab-Latn | nat-ar | UTF-8 | 1.155 | 5.7 | 0.072 | 0.542 | 0.231 | 5.0 | 7.3 |
| Armn-Latn | gen-Latn-Armn-from-nat-en | UTF-8 | 0.859 | 4.3 | 0.058 | 0.100 | 0.072 | 12.0 |  |
| ASCII-Latin | nat-en | UTF-8 | 0.208 | 0.1 | 0.032 | 0.043 | 0.040 | 5.3 |  |
| az-Lower | nat-tr | UTF-8 | 0.246 | 1.0 | 0.051 | 0.156 | 0.079 | 3.1 |  |
| az-Title | nat-tr | UTF-8 | 4.597 | 22.4 | 0.397 | 0.793 | 0.598 | 7.7 |  |
| az-Upper | nat-tr | UTF-8 | 0.692 | 0.5 | 0.043 | 0.091 | 0.056 | 12.3 |  |
| az_Cyrl-az/BGN | pool-az_Cyrl | UTF-8 | 0.642 | 0.4 | 0.041 | 0.110 | 0.059 | 10.8 |  |
| be-be_Latn/BGN | pool-be | UTF-8 | 0.713 | 4.3 | 0.059 | 0.123 | 0.081 | 8.8 |  |
| Beng-Arab | pool-Beng | UTF-8 | 0.996 | 4.8 | 0.075 | 0.236 | 0.118 | 8.5 |  |
| Beng-Deva | pool-Beng | UTF-8 | 0.878 | 4.4 | 0.062 | 0.216 | 0.103 | 8.5 |  |
| Beng-Gujr | pool-Beng | UTF-8 | 0.853 | 4.3 | 0.065 | 0.211 | 0.102 | 8.4 |  |
| Beng-Guru | pool-Beng | UTF-8 | 0.862 | 4.4 | 0.062 | 0.235 | 0.108 | 8.0 |  |
| Beng-Knda | pool-Beng | UTF-8 | 0.866 | 4.4 | 0.062 | 0.207 | 0.101 | 8.6 |  |
| Beng-Latn | pool-Beng | UTF-8 | 1.269 | 4.9 | 0.088 | 0.555 | 0.211 | 6.0 | 10.4 |
| Beng-Mlym | pool-Beng | UTF-8 | 0.879 | 4.4 | 0.062 | 0.256 | 0.114 | 7.7 |  |
| Beng-Orya | pool-Beng | UTF-8 | 0.875 | 4.5 | 0.065 | 0.254 | 0.115 | 7.6 |  |
| Beng-Taml | pool-Beng | UTF-8 | 0.892 | 4.4 | 0.061 | 0.263 | 0.114 | 7.8 |  |
| Beng-Telu | pool-Beng | UTF-8 | 0.874 | 4.4 | 0.062 | 0.204 | 0.100 | 8.7 |  |
| Beng-ur | pool-Beng | UTF-8 | 0.884 | 4.6 | 0.063 | 0.201 | 0.100 | 8.8 |  |
| Bengali-InterIndic | pool-Beng | UTF-8 | 0.258 | 0.2 | 0.033 | 0.053 | 0.041 | 6.3 |  |
| bg-bg_Latn/BGN | pool-bg | UTF-8 | 0.685 | 0.6 | 0.041 | 0.110 | 0.060 | 11.5 |  |
| blt-blt_FONIPA | pool-blt | mixed | 1.265 | 2.0 | 0.079 | 0.502 | 0.219 | 5.8 | 9.0 |
| Bopo-Latn | gen-Latn-Bopo-from-nat-en | UTF-8 | 2.016 | 10.7 | 0.150 | 0.607 | 0.281 | 7.2 |  |
| byn_Ethi-byn_Latn/Tekie_Alibekit | pool-byn_Ethi | UTF-8 | 0.659 | 1.3 | 0.070 | 0.197 | 0.103 | 6.4 |  |
| byn_Ethi-byn_Latn/Xaleget | pool-byn_Ethi | UTF-8 | 0.611 | 1.1 | 0.063 | 0.151 | 0.087 | 7.0 |  |
| byn_Latn-byn_Ethi/Tekie_Alibekit | nat-en | UTF-8 | 2.031 | 4.8 | 0.073 | 0.231 | 0.121 | 16.8 |  |
| byn_Latn-byn_Ethi/Xaleget | nat-en | mixed | 2.371 | 2.3 | 0.070 | 0.538 | 0.201 | 11.8 | 18.2 |
| Cans-Latn | gen-Latn-Cans-from-nat-en | UTF-8 | 0.322 | 0.3 | 0.039 | 0.082 | 0.060 | 5.4 |  |
| ch-am | pool-ch | UTF-8 | 8.749 | 8.5 | 0.260 | 1.360 | 0.669 | 13.1 | 21.3 |
| ch-ar | pool-ch | UTF-8 | 7.340 | 7.1 | 0.381 | 0.774 | 0.509 | 14.4 |  |
| ch-ch_FONIPA | pool-ch | UTF-8 | 1.746 | 5.3 | 0.078 | 0.277 | 0.134 | 13.1 |  |
| ch-chr | pool-ch | UTF-8 | 5.131 | 7.1 | 0.205 | 0.664 | 0.358 | 14.3 |  |
| ch-fa | pool-ch | UTF-8 | 4.733 | 6.9 | 0.144 | 0.561 | 0.280 | 16.9 |  |
| chr-chr_FONIPA | pool-chr | UTF-8 | 0.827 | 0.9 | 0.050 | 0.183 | 0.085 | 9.7 |  |
| ConjoiningJamo-Latin | gen-Any-NFD-from-nat-ko | mixed | 0.570 | 2.3 | 0.063 | 0.422 | 0.354 | 1.6 | 2.0 |
| cs-am | pool-cs | UTF-8 | 8.578 | 8.6 | 0.252 | 1.468 | 0.615 | 13.9 | 23.6 |
| cs-ar | pool-cs | UTF-8 | 6.904 | 6.4 | 0.377 | 0.784 | 0.547 | 12.6 |  |
| cs-chr | pool-cs | UTF-8 | 4.968 | 6.3 | 0.199 | 0.701 | 0.340 | 14.6 |  |
| cs-cs_FONIPA | pool-cs | UTF-8 | 1.227 | 4.5 | 0.070 | 0.188 | 0.104 | 11.8 |  |
| cs-fa | pool-cs | UTF-8 | 4.275 | 6.7 | 0.138 | 0.598 | 0.335 | 12.7 | 21.7 |
| cs-ja | pool-cs | UTF-8 | 2.640 | 5.4 | 0.079 | 0.449 | 0.179 | 14.8 | 26.5 |
| cs-ko | pool-cs | UTF-8 | 5.571 | 12.9 | 0.111 | 3.079 | 2.607 | 2.1 | 2.2 |
| cs_FONIPA-ja | pool-cs_FONIPA | UTF-8 | 1.141 | 1.2 | 0.043 | 0.243 | 0.096 | 11.9 | 21.5 |
| cs_FONIPA-ko | pool-cs_FONIPA | UTF-8 | 3.351 | 10.6 | 0.101 | 2.263 | 1.826 | 1.8 | 1.9 |
| cy-cy_FONIPA | pool-cy | UTF-8 | 5.485 | 10.6 | 0.153 | 1.226 | 0.465 | 11.8 | 17.6 |
| Cyrl-Ethi/Gutgarts | nat-ru | UTF-8 | 1.315 | 4.4 | 0.070 | 0.204 | 0.111 | 11.8 |  |
| Cyrl-Latn | nat-ru | UTF-8 | 0.856 | 5.6 | 0.063 | 0.225 | 0.160 | 5.3 | 8.8 |
| d0_Morse-am_Ethi | nat-en | UTF-8 | 0.597 | 9.1 | 0.066 | 0.745 | 0.251 | 2.4 | 3.2 |
| de-ASCII | nat-de | UTF-8 | 2.915 | 6.4 | 0.098 | 0.186 | 0.127 | 23.0 |  |
| Deva-Arab | pool-Deva | UTF-8 | 0.989 | 5.0 | 0.078 | 0.223 | 0.118 | 8.4 |  |
| Deva-Beng | pool-Deva | UTF-8 | 0.846 | 4.6 | 0.067 | 0.263 | 0.120 | 7.1 |  |
| Deva-Gujr | pool-Deva | UTF-8 | 0.836 | 4.6 | 0.067 | 0.186 | 0.099 | 8.4 |  |
| Deva-Guru | pool-Deva | UTF-8 | 0.852 | 4.7 | 0.065 | 0.218 | 0.106 | 8.0 |  |
| Deva-Knda | pool-Deva | UTF-8 | 0.839 | 4.8 | 0.065 | 0.193 | 0.101 | 8.3 |  |
| Deva-Latn | pool-Deva | UTF-8 | 1.276 | 5.3 | 0.091 | 0.548 | 0.213 | 6.0 | 10.5 |
| Deva-Mlym | pool-Deva | UTF-8 | 0.851 | 4.9 | 0.065 | 0.241 | 0.112 | 7.6 |  |
| Deva-Orya | pool-Deva | UTF-8 | 0.847 | 4.8 | 0.067 | 0.237 | 0.113 | 7.5 |  |
| Deva-Taml | pool-Deva | UTF-8 | 0.871 | 4.9 | 0.065 | 0.244 | 0.113 | 7.7 |  |
| Deva-Telu | pool-Deva | UTF-8 | 0.842 | 5.0 | 0.065 | 0.190 | 0.099 | 8.5 |  |
| Deva-ur | pool-Deva | UTF-8 | 0.860 | 5.0 | 0.066 | 0.190 | 0.102 | 8.4 |  |
| Devanagari-InterIndic | pool-Deva | UTF-8 | 0.275 | 0.1 | 0.035 | 0.051 | 0.043 | 6.4 |  |
| dsb-dsb_FONIPA | nat-en | UTF-8 | 1.716 | 4.6 | 0.071 | 0.225 | 0.116 | 14.8 |  |
| dv-dv_Latn/BGN | pool-dv | UTF-8 | 1.310 | 1.3 | 0.053 | 0.129 | 0.074 | 17.7 |  |
| el-el_Latn/BGN | nat-el | mixed | 0.957 | 2.2 | 0.098 | 0.318 | 0.160 | 6.0 |  |
| el-Lower | nat-el | UTF-8 | 0.842 | 5.0 | 0.079 | 0.362 | 0.158 | 5.3 |  |
| el-Title | nat-el | UTF-8 | 4.013 | 25.2 | 0.422 | 0.977 | 0.591 | 6.8 |  |
| el-Upper | nat-el | UTF-8 | 1.142 | 4.6 | 0.072 | 0.215 | 0.113 | 10.1 |  |
| eo-am | pool-eo | UTF-8 | 9.311 | 8.4 | 0.253 | 1.368 | 0.593 | 15.7 | 27.6 |
| eo-ar | pool-eo | UTF-8 | 7.495 | 7.0 | 0.377 | 0.749 | 0.480 | 15.6 |  |
| eo-chr | pool-eo | UTF-8 | 5.342 | 6.8 | 0.199 | 0.641 | 0.325 | 16.4 |  |
| eo-eo_FONIPA | pool-eo | UTF-8 | 1.664 | 5.0 | 0.071 | 0.297 | 0.133 | 12.5 |  |
| eo-fa | pool-eo | UTF-8 | 4.951 | 7.0 | 0.137 | 0.546 | 0.253 | 19.6 |  |
| es-am | nat-es | UTF-8 | 3.374 | 6.4 | 0.089 | 0.433 | 0.199 | 16.9 | 30.4 |
| es-ar | nat-es | UTF-8 | 6.739 | 8.1 | 0.391 | 0.838 | 0.530 | 12.7 |  |
| es-chr | nat-es | UTF-8 | 5.020 | 7.0 | 0.205 | 0.622 | 0.342 | 14.7 |  |
| es-es_FONIPA | nat-es | UTF-8 | 2.081 | 5.5 | 0.080 | 0.285 | 0.142 | 14.6 |  |
| es-fa | nat-es | UTF-8 | 4.966 | 7.8 | 0.154 | 0.670 | 0.343 | 14.5 | 26.2 |
| es-ja | nat-es | UTF-8 | 3.418 | 6.2 | 0.088 | 0.452 | 0.207 | 16.5 | 28.9 |
| es-zh | nat-es | UTF-8 | 4.596 | 6.6 | 0.112 | 0.592 | 0.282 | 16.3 | 27.1 |
| es_419-am | nat-es | UTF-8 | 8.755 | 9.6 | 0.264 | 1.190 | 0.606 | 14.4 | 25.7 |
| es_419-ar | nat-es | UTF-8 | 6.860 | 8.0 | 0.396 | 0.870 | 0.545 | 12.6 |  |
| es_419-chr | nat-es | UTF-8 | 5.209 | 6.9 | 0.212 | 0.681 | 0.372 | 14.0 |  |
| es_419-fa | nat-es | UTF-8 | 5.073 | 7.5 | 0.156 | 0.700 | 0.357 | 14.2 | 25.4 |
| es_419-ja | nat-es | UTF-8 | 3.528 | 5.8 | 0.093 | 0.486 | 0.226 | 15.6 | 26.5 |
| es_419-zh | nat-es | UTF-8 | 4.763 | 6.8 | 0.115 | 0.623 | 0.296 | 16.1 | 26.4 |
| es_FONIPA-am | pool-es_FONIPA | UTF-8 | 1.344 | 4.4 | 0.061 | 0.202 | 0.103 | 13.0 |  |
| es_FONIPA-es_419_FONIPA | pool-es_FONIPA | UTF-8 | 0.230 | 0.3 | 0.038 | 0.080 | 0.050 | 4.6 |  |
| es_FONIPA-ja | pool-es_FONIPA | UTF-8 | 1.311 | 4.4 | 0.062 | 0.229 | 0.111 | 11.8 |  |
| es_FONIPA-zh | pool-es_FONIPA | UTF-8 | 2.571 | 5.1 | 0.084 | 0.375 | 0.168 | 15.3 |  |
| Ethi-Cyrl/Gutgarts | pool-Ethi | UTF-8 | 0.671 | 1.8 | 0.069 | 0.264 | 0.121 | 5.6 |  |
| Ethi-Latn | pool-Ethi | UTF-8 | 0.883 | 1.8 | 0.059 | 0.218 | 0.101 | 8.7 |  |
| Ethi-Latn/Aethiopi | pool-Ethi | UTF-8 | 0.888 | 1.7 | 0.058 | 0.212 | 0.099 | 9.0 |  |
| Ethi-Latn/Aethiopi_Geminate | pool-Ethi | UTF-8 | 9.333 | 13.3 | 0.410 | 2.285 | 0.973 | 9.6 | 16.6 |
| Ethi-Latn/ALALOC | pool-Ethi | UTF-8 | 0.887 | 1.8 | 0.059 | 0.218 | 0.102 | 8.7 |  |
| Ethi-Latn/ALALOC_Geminate | pool-Ethi | UTF-8 | 9.337 | 14.5 | 0.411 | 2.410 | 0.981 | 9.5 | 16.7 |
| Ethi-Latn/Beta_Metsehaf | pool-Ethi | UTF-8 | 0.889 | 1.8 | 0.058 | 0.217 | 0.101 | 8.8 |  |
| Ethi-Latn/Beta_Metsehaf_Geminate | pool-Ethi | UTF-8 | 9.360 | 15.0 | 0.412 | 2.320 | 0.985 | 9.5 | 16.4 |
| Ethi-Latn/ES3842 | pool-Ethi | UTF-8 | 0.425 | 1.6 | 0.062 | 0.176 | 0.091 | 4.6 |  |
| Ethi-Latn/IES_JES_1964 | pool-Ethi | UTF-8 | 0.890 | 1.7 | 0.058 | 0.209 | 0.098 | 9.1 |  |
| Ethi-Latn/IES_JES_1964_Geminate | pool-Ethi | UTF-8 | 9.152 | 14.5 | 0.412 | 2.305 | 1.008 | 9.1 | 15.4 |
| Ethi-Latn/Lambdin | pool-Ethi | UTF-8 | 0.867 | 1.7 | 0.057 | 0.205 | 0.096 | 9.1 |  |
| Ethi-Latn/SERA | pool-Ethi | UTF-8 | 0.357 | 1.5 | 0.051 | 0.144 | 0.075 | 4.8 |  |
| Ethi-Latn/Williamson | pool-Ethi | UTF-8 | 0.360 | 0.3 | 0.040 | 0.091 | 0.060 | 6.0 |  |
| Ethi-sgw_Ethi/Gurage_2013 | pool-Ethi | UTF-8 | 0.143 | 0.2 | 0.035 | 0.053 | 0.044 | 3.3 |  |
| fa-fa_FONIPA | nat-fa | mixed | 1.570 | 14.4 | 0.129 | 0.965 | 0.913 | 1.7 | 2.0 |
| fa-fa_Latn/BGN | nat-fa | UTF-8 | 1.015 | 6.9 | 0.075 | 0.242 | 0.185 | 5.5 | 9.2 |
| Fullwidth-Halfwidth | nat-ja | UTF-8 | 0.222 | 0.2 | 0.040 | 0.070 | 0.049 | 4.5 |  |
| Geor-Latn | gen-Latn-Geor-from-nat-en | UTF-8 | 0.258 | 0.2 | 0.036 | 0.059 | 0.042 | 6.1 |  |
| Grek-Latn | nat-el | mixed | 1.823 | 8.4 | 0.097 | 0.926 | 0.348 | 5.2 | 7.3 |
| Grek-Latn/UNGEGN | nat-el | mixed | 1.196 | 9.4 | 0.125 | 0.815 | 0.323 | 3.7 | 6.1 |
| Gujarati-InterIndic | pool-Gujr | UTF-8 | 0.262 | 0.1 | 0.035 | 0.051 | 0.043 | 6.1 |  |
| Gujr-Arab | pool-Gujr | UTF-8 | 1.006 | 5.5 | 0.077 | 0.213 | 0.113 | 8.9 |  |
| Gujr-Beng | pool-Gujr | UTF-8 | 0.868 | 5.1 | 0.066 | 0.250 | 0.115 | 7.6 |  |
| Gujr-Deva | pool-Gujr | UTF-8 | 0.887 | 5.0 | 0.064 | 0.183 | 0.096 | 9.2 |  |
| Gujr-Guru | pool-Gujr | UTF-8 | 0.859 | 5.0 | 0.064 | 0.208 | 0.103 | 8.4 |  |
| Gujr-Knda | pool-Gujr | UTF-8 | 0.858 | 5.0 | 0.064 | 0.181 | 0.096 | 9.0 |  |
| Gujr-Latn | pool-Gujr | UTF-8 | 1.274 | 5.4 | 0.090 | 0.534 | 0.208 | 6.1 | 10.8 |
| Gujr-Mlym | pool-Gujr | UTF-8 | 0.876 | 5.1 | 0.064 | 0.229 | 0.108 | 8.1 |  |
| Gujr-Orya | pool-Gujr | UTF-8 | 0.860 | 4.6 | 0.066 | 0.224 | 0.108 | 7.9 |  |
| Gujr-Taml | pool-Gujr | UTF-8 | 0.877 | 4.9 | 0.064 | 0.233 | 0.109 | 8.1 |  |
| Gujr-Telu | pool-Gujr | UTF-8 | 0.860 | 4.6 | 0.064 | 0.180 | 0.095 | 9.0 |  |
| Gujr-ur | pool-Gujr | UTF-8 | 0.872 | 4.9 | 0.065 | 0.179 | 0.097 | 9.0 |  |
| Gurmukhi-InterIndic | pool-Guru | UTF-8 | 0.264 | 0.2 | 0.033 | 0.056 | 0.041 | 6.5 |  |
| Guru-Arab | pool-Guru | UTF-8 | 0.961 | 5.1 | 0.075 | 0.224 | 0.128 | 7.5 |  |
| Guru-Beng | pool-Guru | UTF-8 | 0.861 | 4.7 | 0.064 | 0.243 | 0.112 | 7.7 |  |
| Guru-Deva | pool-Guru | UTF-8 | 0.885 | 5.3 | 0.061 | 0.191 | 0.096 | 9.2 |  |
| Guru-Gujr | pool-Guru | UTF-8 | 0.849 | 4.7 | 0.064 | 0.184 | 0.097 | 8.8 |  |
| Guru-Knda | pool-Guru | UTF-8 | 0.848 | 4.9 | 0.062 | 0.191 | 0.097 | 8.8 |  |
| Guru-Latn | pool-Guru | UTF-8 | 1.290 | 5.8 | 0.088 | 0.492 | 0.196 | 6.6 | 12.0 |
| Guru-Mlym | pool-Guru | UTF-8 | 0.860 | 4.9 | 0.061 | 0.219 | 0.104 | 8.3 |  |
| Guru-Orya | pool-Guru | UTF-8 | 0.854 | 4.6 | 0.064 | 0.217 | 0.105 | 8.1 |  |
| Guru-Taml | pool-Guru | UTF-8 | 0.864 | 4.6 | 0.061 | 0.221 | 0.104 | 8.3 |  |
| Guru-Telu | pool-Guru | UTF-8 | 0.843 | 4.8 | 0.062 | 0.186 | 0.095 | 8.9 |  |
| Guru-ur | pool-Guru | UTF-8 | 0.846 | 4.6 | 0.063 | 0.190 | 0.098 | 8.7 |  |
| gz_Ethi-Sarb | pool-gz_Ethi | UTF-8 | 0.552 | 0.6 | 0.038 | 0.137 | 0.065 | 8.5 |  |
| ha-ha_NE | nat-en | UTF-8 | 0.220 | 4.4 | 0.056 | 0.092 | 0.071 | 3.1 |  |
| Halfwidth-Fullwidth | nat-ja | UTF-8 | 0.262 | 0.5 | 0.035 | 0.075 | 0.048 | 5.4 |  |
| Han-Latin/Names | nat-zh | mixed | 36.819 | 33.0 | 1.188 | 1.884 | 1.441 | 25.6 |  |
| Han-Spacedhan | nat-zh | mixed | 1.257 | 5.6 | 0.084 | 0.227 | 0.128 | 9.8 |  |
| Hang-Latn | nat-ko | mixed | 1.928 | 7.3 | 0.101 | 1.359 | 0.905 | 2.1 | 2.4 |
| Hani-Latn | nat-zh | mixed | 34.760 | 64.5 | 1.442 | 2.039 | 1.704 | 20.4 |  |
| Hans-Hant | nat-zh | UTF-8 | 1.664 | 21.6 | 0.220 | 1.107 | 0.477 | 3.5 | 6.5 |
| Hant-Hans | nat-zh | UTF-8 | 1.725 | 28.4 | 0.265 | 1.122 | 0.515 | 3.3 |  |
| Hant-Latn | nat-zh | mixed | 34.839 | 64.9 | 1.470 | 2.124 | 1.757 | 19.8 |  |
| he-he_Latn/BGN | pool-he | UTF-8 | 0.652 | 0.4 | 0.036 | 0.105 | 0.054 | 12.0 |  |
| Hebr-Latn | gen-Latn-Hebr-from-nat-en | UTF-8 | 0.980 | 6.0 | 0.070 | 0.277 | 0.126 | 7.8 |  |
| Hex-Any | gen-Any-Hex%Java-from-nat-mix1 | UTF-8 | 0.209 | 0.5 | 0.027 | 0.083 | 0.051 | 4.1 |  |
| Hex-Any/C | gen-Any-Hex%C-from-nat-mix1 | UTF-8 | 0.199 | 0.2 | 0.027 | 0.046 | 0.033 | 6.1 |  |
| Hex-Any/Java | gen-Any-Hex%Java-from-nat-mix1 | UTF-8 | 0.198 | 0.1 | 0.027 | 0.043 | 0.033 | 6.1 |  |
| Hex-Any/Perl | gen-Any-Hex%Perl-from-nat-mix1 | UTF-8 | 0.201 | 0.2 | 0.027 | 0.053 | 0.035 | 5.7 |  |
| Hex-Any/Unicode | gen-Any-Hex%Unicode-from-nat-mix1 | UTF-8 | 0.211 | 0.2 | 0.027 | 0.050 | 0.033 | 6.3 |  |
| Hex-Any/XML | gen-Any-Hex%XML-from-nat-mix1 | UTF-8 | 0.200 | 0.2 | 0.027 | 0.053 | 0.035 | 5.8 |  |
| Hex-Any/XML10 | gen-Any-Hex%XML10-from-nat-mix1 | UTF-8 | 0.203 | 0.2 | 0.027 | 0.063 | 0.041 | 5.0 |  |
| Hira-Kana | nat-ja | UTF-8 | 0.664 | 6.9 | 0.077 | 0.253 | 0.133 | 5.0 |  |
| Hira-Latn | nat-ja | mixed | 1.364 | 12.2 | 0.112 | 0.621 | 0.292 | 4.7 | 7.6 |
| hy-am | pool-hy | UTF-8 | 4.413 | 8.4 | 0.253 | 0.960 | 0.511 | 8.6 | 17.1 |
| hy-ar | pool-hy | UTF-8 | 3.639 | 6.4 | 0.378 | 0.659 | 0.461 | 7.9 |  |
| hy-chr | pool-hy | UTF-8 | 2.605 | 6.5 | 0.200 | 0.529 | 0.299 | 8.7 |  |
| hy-fa | pool-hy | UTF-8 | 2.174 | 6.4 | 0.138 | 0.441 | 0.229 | 9.5 |  |
| hy-hy_FONIPA | pool-hy | UTF-8 | 0.429 | 1.3 | 0.050 | 0.180 | 0.085 | 5.1 |  |
| hy-hy_Latn/BGN | pool-hy | UTF-8 | 0.836 | 4.6 | 0.092 | 0.276 | 0.144 | 5.8 |  |
| hy_AREVMDA-am | pool-hy_AREVMDA | UTF-8 | 4.366 | 9.9 | 0.302 | 0.968 | 0.882 | 5.0 | 7.5 |
| hy_AREVMDA-ar | pool-hy_AREVMDA | UTF-8 | 4.027 | 7.7 | 0.428 | 0.703 | 0.585 | 6.9 |  |
| hy_AREVMDA-chr | pool-hy_AREVMDA | UTF-8 | 2.949 | 7.4 | 0.248 | 0.580 | 0.463 | 6.4 |  |
| hy_AREVMDA-fa | pool-hy_AREVMDA | UTF-8 | 2.427 | 7.5 | 0.188 | 0.479 | 0.366 | 6.6 |  |
| hy_AREVMDA-hy_AREVMDA_FONIPA | pool-hy_AREVMDA | UTF-8 | 0.673 | 2.0 | 0.100 | 0.242 | 0.137 | 4.9 |  |
| ia-am | pool-ia | UTF-8 | 9.226 | 8.5 | 0.256 | 1.228 | 0.613 | 15.1 | 25.9 |
| ia-ar | pool-ia | UTF-8 | 7.229 | 7.2 | 0.381 | 0.723 | 0.483 | 15.0 |  |
| ia-chr | pool-ia | UTF-8 | 5.277 | 6.3 | 0.203 | 0.610 | 0.328 | 16.1 |  |
| ia-fa | pool-ia | UTF-8 | 4.740 | 6.7 | 0.142 | 0.523 | 0.257 | 18.4 |  |
| ia-ia_FONIPA | pool-ia | UTF-8 | 1.579 | 4.5 | 0.074 | 0.180 | 0.106 | 14.9 |  |
| InterIndic-Arabic | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.389 | 1.0 | 0.043 | 0.137 | 0.068 | 5.7 |  |
| InterIndic-Bengali | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.269 | 0.2 | 0.037 | 0.064 | 0.045 | 5.9 |  |
| InterIndic-Devanagari | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.300 | 0.4 | 0.034 | 0.066 | 0.043 | 7.0 |  |
| InterIndic-Gujarati | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.258 | 0.2 | 0.037 | 0.058 | 0.045 | 5.7 |  |
| InterIndic-Gurmukhi | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.274 | 0.4 | 0.034 | 0.071 | 0.045 | 6.1 |  |
| InterIndic-Kannada | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.278 | 0.3 | 0.034 | 0.061 | 0.042 | 6.6 |  |
| InterIndic-Latin | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.579 | 1.7 | 0.055 | 0.215 | 0.096 | 6.0 |  |
| InterIndic-Malayalam | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.275 | 0.3 | 0.034 | 0.065 | 0.043 | 6.5 |  |
| InterIndic-Oriya | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.268 | 0.2 | 0.037 | 0.059 | 0.045 | 5.9 |  |
| InterIndic-Tamil | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.273 | 0.4 | 0.034 | 0.066 | 0.043 | 6.4 |  |
| InterIndic-Telugu | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.275 | 0.3 | 0.034 | 0.063 | 0.043 | 6.5 |  |
| InterIndic-ur | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.290 | 0.5 | 0.034 | 0.099 | 0.052 | 5.6 |  |
| it-am | pool-it | UTF-8 | 2.810 | 7.2 | 0.121 | 0.524 | 0.316 | 8.9 | 14.4 |
| it-ja | pool-it | UTF-8 | 2.902 | 9.6 | 0.128 | 0.646 | 0.408 | 7.1 | 10.4 |
| ja_Hrkt-ja_Latn/BGN | nat-ja | UTF-8 | 0.568 | 5.5 | 0.072 | 0.204 | 0.111 | 5.1 |  |
| ja_Latn-ko | pool-ja_Latn | UTF-8 | 2.256 | 6.1 | 0.085 | 0.792 | 0.406 | 5.6 | 7.0 |
| ja_Latn-ru | pool-ja_Latn | UTF-8 | 1.886 | 6.5 | 0.079 | 0.324 | 0.184 | 10.3 | 18.1 |
| Jamo-Latn | gen-Any-NFD-from-nat-ko | mixed | 0.946 | 6.8 | 0.096 | 0.608 | 0.472 | 2.0 | 2.5 |
| Jpan-Latn | nat-ja | mixed | – | 57.0 | 0.732 | 1.853 | 1.370 |  |  |
| ka-ka_Latn/BGN | pool-ka | UTF-8 | 0.440 | 4.7 | 0.056 | 0.115 | 0.076 | 5.8 |  |
| ka-ka_Latn/BGN_1981 | pool-ka | UTF-8 | 0.447 | 0.3 | 0.033 | 0.064 | 0.042 | 10.7 |  |
| Kana-Hira | nat-ja | UTF-8 | 0.589 | 7.2 | 0.078 | 0.275 | 0.140 | 4.2 |  |
| Kana-Latn | nat-ja | mixed | 0.378 | 7.0 | 0.080 | 0.359 | 0.170 | 2.2 | 4.2 |
| Kannada-InterIndic | pool-Knda | UTF-8 | 0.253 | 0.2 | 0.033 | 0.060 | 0.041 | 6.1 |  |
| Khmr-Latn/UNGEGN | nat-en | UTF-8 | – | 0.8 | 0.036 | 0.093 | 0.057 |  |  |
| kk-am | pool-kk | UTF-8 | 5.218 | 8.1 | 0.253 | 1.106 | 0.502 | 10.4 |  |
| kk-ar | pool-kk | UTF-8 | 4.092 | 7.0 | 0.379 | 0.692 | 0.465 | 8.8 |  |
| kk-chr | pool-kk | UTF-8 | 3.055 | 6.4 | 0.200 | 0.557 | 0.303 | 10.1 |  |
| kk-fa | pool-kk | UTF-8 | 2.630 | 6.5 | 0.139 | 0.477 | 0.233 | 11.3 |  |
| kk-kk_FONIPA | pool-kk | UTF-8 | 0.668 | 4.4 | 0.070 | 0.169 | 0.100 | 6.7 |  |
| kk-kk_Latn/BGN | pool-kk | UTF-8 | 0.719 | 0.8 | 0.039 | 0.123 | 0.062 | 11.6 |  |
| Knda-Arab | pool-Knda | UTF-8 | 1.056 | 5.4 | 0.075 | 0.244 | 0.121 | 8.7 |  |
| Knda-Beng | pool-Knda | UTF-8 | 0.941 | 4.8 | 0.065 | 0.292 | 0.125 | 7.5 |  |
| Knda-Deva | pool-Knda | UTF-8 | 0.946 | 5.2 | 0.062 | 0.228 | 0.106 | 8.9 |  |
| Knda-Gujr | pool-Knda | UTF-8 | 0.922 | 4.8 | 0.065 | 0.221 | 0.107 | 8.6 |  |
| Knda-Guru | pool-Knda | UTF-8 | 0.932 | 5.4 | 0.062 | 0.254 | 0.113 | 8.2 |  |
| Knda-Latn | pool-Knda | UTF-8 | 1.318 | 5.5 | 0.088 | 0.545 | 0.213 | 6.2 | 10.6 |
| Knda-Mlym | pool-Knda | UTF-8 | 0.946 | 5.1 | 0.062 | 0.272 | 0.117 | 8.0 |  |
| Knda-Orya | pool-Knda | UTF-8 | 0.926 | 4.9 | 0.065 | 0.267 | 0.119 | 7.8 |  |
| Knda-Taml | pool-Knda | UTF-8 | 0.938 | 5.6 | 0.062 | 0.274 | 0.118 | 7.9 |  |
| Knda-Telu | pool-Knda | UTF-8 | 0.925 | 5.1 | 0.062 | 0.225 | 0.105 | 8.8 |  |
| Knda-ur | pool-Knda | UTF-8 | 0.945 | 5.4 | 0.063 | 0.209 | 0.103 | 9.2 |  |
| ko-ko_Latn/BGN | nat-ko | UTF-8 | 0.128 | 1.3 | 0.058 | 0.103 | 0.071 | 1.8 |  |
| ky-am | pool-ky | UTF-8 | 5.096 | 8.9 | 0.255 | 0.998 | 0.530 | 9.6 | 18.5 |
| ky-ar | pool-ky | UTF-8 | 3.983 | 7.1 | 0.379 | 0.736 | 0.488 | 8.2 |  |
| ky-chr | pool-ky | UTF-8 | 2.921 | 6.2 | 0.201 | 0.594 | 0.322 | 9.1 |  |
| ky-fa | pool-ky | UTF-8 | 2.643 | 6.7 | 0.141 | 0.524 | 0.257 | 10.3 |  |
| ky-ky_FONIPA | pool-ky | UTF-8 | 0.822 | 5.2 | 0.073 | 0.281 | 0.150 | 5.5 | 10.6 |
| ky-ky_Latn/BGN | pool-ky | UTF-8 | 0.683 | 0.7 | 0.038 | 0.109 | 0.058 | 11.9 |  |
| la-la_FONIPA | nat-en | UTF-8 | 2.029 | 5.3 | 0.076 | 0.225 | 0.122 | 16.6 |  |
| Laoo-Latn/UNGEGN | nat-en | UTF-8 | – | 0.6 | 0.035 | 0.067 | 0.044 |  |  |
| Latin-ASCII | nat-en | UTF-8 | 2.817 | 6.8 | 0.088 | 0.154 | 0.113 | 25.0 |  |
| Latin-ConjoiningJamo | nat-en | UTF-8 | 2.901 | 6.3 | 0.053 | 0.563 | 0.480 | 6.0 | 6.8 |
| Latin-InterIndic | nat-en | UTF-8 | 4.099 | 3.4 | 0.143 | 0.793 | 0.349 | 11.8 | 19.9 |
| Latin-NumericPinyin | nat-en | UTF-8 | 1.021 | 6.0 | 0.069 | 0.184 | 0.124 | 8.3 |  |
| Latin-ThaiLogical | nat-en | mixed | 1.318 | 1.9 | 0.056 | 0.413 | 0.158 | 8.4 | 13.1 |
| Latin-ug | nat-en | UTF-8 | 2.283 | 53.5 | 0.123 | 1.200 | 1.108 | 2.1 | 2.3 |
| Latn-Arab | nat-en | mixed | 2.160 | 5.8 | 0.078 | 0.629 | 0.225 | 9.6 | 14.8 |
| Latn-Armn | nat-en | UTF-8 | 1.610 | 4.9 | 0.062 | 0.194 | 0.105 | 15.3 |  |
| Latn-Beng | nat-en | UTF-8 | 6.251 | 8.9 | 0.195 | 1.466 | 0.595 | 10.5 | 15.6 |
| Latn-Bopo | nat-en | UTF-8 | 6.101 | 7.9 | 0.138 | 0.650 | 0.440 | 13.9 | 20.2 |
| Latn-Cans | nat-en | UTF-8 | 1.479 | 0.7 | 0.038 | 0.150 | 0.068 | 21.8 |  |
| Latn-Cyrl | nat-en | UTF-8 | 1.854 | 6.9 | 0.090 | 0.328 | 0.161 | 11.5 |  |
| Latn-Deva | nat-en | UTF-8 | 6.135 | 8.3 | 0.192 | 1.376 | 0.563 | 10.9 | 16.6 |
| Latn-Ethi | nat-en | UTF-8 | 1.843 | 5.2 | 0.063 | 0.267 | 0.124 | 14.9 |  |
| Latn-Ethi/Aethiopi | nat-en | UTF-8 | 1.908 | 5.0 | 0.062 | 0.284 | 0.127 | 15.0 | 29.6 |
| Latn-Ethi/ALALOC | nat-en | UTF-8 | 1.788 | 5.3 | 0.062 | 0.245 | 0.112 | 15.9 |  |
| Latn-Ethi/Beta_Metsehaf | nat-en | UTF-8 | 1.847 | 5.1 | 0.062 | 0.264 | 0.122 | 15.2 |  |
| Latn-Ethi/IES_JES_1964 | nat-en | UTF-8 | 1.909 | 5.0 | 0.062 | 0.295 | 0.131 | 14.6 | 28.0 |
| Latn-Ethi/Lambdin | nat-en | UTF-8 | 1.871 | 5.0 | 0.062 | 0.265 | 0.123 | 15.2 |  |
| Latn-Ethi/SERA | nat-en | UTF-8 | 1.308 | 1.1 | 0.054 | 0.351 | 0.138 | 9.5 | 15.4 |
| Latn-Ethi/Williamson | nat-en | UTF-8 | 1.360 | 0.9 | 0.037 | 0.137 | 0.064 | 21.3 |  |
| Latn-Geor | nat-en | UTF-8 | 0.681 | 0.3 | 0.033 | 0.116 | 0.060 | 11.3 |  |
| Latn-Grek | nat-en | mixed | 3.360 | 8.9 | 0.240 | 1.812 | 0.770 | 4.4 | 6.4 |
| Latn-Grek/UNGEGN | nat-en | mixed | 2.908 | 12.0 | 0.107 | 1.264 | 0.446 | 6.5 | 8.6 |
| Latn-Gujr | nat-en | UTF-8 | 6.146 | 8.0 | 0.196 | 1.366 | 0.566 | 10.9 | 16.6 |
| Latn-Guru | nat-en | UTF-8 | 6.147 | 8.3 | 0.193 | 1.422 | 0.573 | 10.7 | 16.1 |
| Latn-Hang | nat-en | UTF-8 | 4.115 | 10.0 | 0.094 | 1.195 | 0.539 | 7.6 | 9.3 |
| Latn-Hebr | nat-en | UTF-8 | 2.254 | 7.8 | 0.099 | 0.695 | 0.261 | 8.6 | 13.9 |
| Latn-Hira | nat-en | mixed | 5.402 | 14.6 | 0.139 | 1.445 | 0.537 | 10.1 | 13.6 |
| Latn-Jamo | nat-en | UTF-8 | 3.974 | 10.1 | 0.095 | 0.768 | 0.527 | 7.5 | 9.2 |
| Latn-Kana | nat-en | mixed | 3.121 | 7.7 | 0.099 | 0.693 | 0.282 | 11.1 | 17.0 |
| Latn-Knda | nat-en | UTF-8 | 6.143 | 8.2 | 0.192 | 1.349 | 0.562 | 10.9 | 16.6 |
| Latn-Mlym | nat-en | UTF-8 | 6.129 | 8.6 | 0.192 | 1.348 | 0.557 | 11.0 | 16.8 |
| Latn-Orya | nat-en | UTF-8 | 6.182 | 8.4 | 0.195 | 1.370 | 0.564 | 11.0 | 16.8 |
| Latn-Syrc | nat-en | UTF-8 | 0.604 | 0.2 | 0.033 | 0.074 | 0.045 | 13.5 |  |
| Latn-Taml | nat-en | UTF-8 | 6.176 | 8.9 | 0.192 | 1.361 | 0.556 | 11.1 | 17.0 |
| Latn-Telu | nat-en | UTF-8 | 6.099 | 8.6 | 0.193 | 1.346 | 0.554 | 11.0 | 16.9 |
| Latn-Thaa | nat-en | UTF-8 | 1.851 | 2.3 | 0.051 | 0.327 | 0.155 | 12.0 | 17.9 |
| Latn-Thai | nat-en | mixed | 3.461 | 8.0 | 0.088 | 0.719 | 0.284 | 12.2 | 17.7 |
| lt-Lower | nat-en | UTF-8 | 1.132 | 5.9 | 0.074 | 0.155 | 0.102 | 11.1 |  |
| lt-Title | nat-en | UTF-8 | 5.589 | 26.2 | 0.455 | 0.975 | 0.694 | 8.1 |  |
| lt-Upper | nat-en | UTF-8 | 1.537 | 4.4 | 0.071 | 0.130 | 0.091 | 16.8 |  |
| Malayalam-InterIndic | pool-Mlym | UTF-8 | 0.268 | 0.2 | 0.036 | 0.059 | 0.044 | 6.1 |  |
| mk-mk_Latn/BGN | pool-mk | UTF-8 | 0.706 | 0.5 | 0.041 | 0.107 | 0.059 | 12.0 |  |
| Mlym-Arab | pool-Mlym | UTF-8 | 1.037 | 5.4 | 0.078 | 0.235 | 0.121 | 8.6 |  |
| Mlym-Beng | pool-Mlym | UTF-8 | 0.905 | 4.8 | 0.067 | 0.270 | 0.121 | 7.5 |  |
| Mlym-Deva | pool-Mlym | UTF-8 | 0.923 | 5.0 | 0.065 | 0.212 | 0.104 | 8.9 |  |
| Mlym-Gujr | pool-Mlym | UTF-8 | 0.880 | 5.1 | 0.067 | 0.209 | 0.106 | 8.3 |  |
| Mlym-Guru | pool-Mlym | UTF-8 | 0.896 | 5.0 | 0.065 | 0.246 | 0.114 | 7.9 |  |
| Mlym-Knda | pool-Mlym | UTF-8 | 0.891 | 5.1 | 0.065 | 0.207 | 0.104 | 8.6 |  |
| Mlym-Latn | pool-Mlym | UTF-8 | 1.306 | 5.4 | 0.091 | 0.549 | 0.218 | 6.0 | 10.3 |
| Mlym-Orya | pool-Mlym | UTF-8 | 0.904 | 4.8 | 0.067 | 0.269 | 0.121 | 7.4 |  |
| Mlym-Taml | pool-Mlym | UTF-8 | 0.920 | 4.8 | 0.065 | 0.269 | 0.119 | 7.7 |  |
| Mlym-Telu | pool-Mlym | UTF-8 | 0.891 | 5.2 | 0.065 | 0.206 | 0.103 | 8.7 |  |
| Mlym-ur | pool-Mlym | UTF-8 | 0.911 | 5.0 | 0.066 | 0.196 | 0.101 | 9.0 |  |
| mn-mn_Latn/BGN | pool-mn | UTF-8 | 0.689 | 4.6 | 0.058 | 0.118 | 0.100 | 6.9 |  |
| mn-mn_Latn/MNS | pool-mn | UTF-8 | 0.373 | 0.5 | 0.043 | 0.092 | 0.056 | 6.6 |  |
| my-am | pool-my | mixed | 4.801 | 9.1 | 0.267 | 1.133 | 0.522 | 9.2 |  |
| my-ar | pool-my | mixed | 4.814 | 6.9 | 0.392 | 0.967 | 0.559 | 8.6 |  |
| my-chr | pool-my | mixed | 3.542 | 7.0 | 0.213 | 0.874 | 0.399 | 8.9 |  |
| my-fa | pool-my | mixed | 3.455 | 7.1 | 0.153 | 0.709 | 0.323 | 10.7 | 20.4 |
| my-my_FONIPA | pool-my | mixed | 1.993 | 5.4 | 0.088 | 0.677 | 0.257 | 7.8 | 11.8 |
| my-my_Latn | pool-my | mixed | 2.875 | 11.1 | 0.156 | 0.886 | 0.341 | 8.4 | 15.2 |
| my-Zawgyi | pool-my | mixed | 2.445 | 7.6 | 0.120 | 1.136 | 0.436 | 5.6 | 7.7 |
| Name-Any | gen-Any-Name-from-nat-mix1 | UTF-8 | 2.649 | 0.6 | 0.056 | 0.256 | 0.159 | 16.6 | 25.7 |
| nl-Title | nat-de | UTF-8 | 0.342 | 1.4 | 0.058 | 0.214 | 0.108 | 3.2 |  |
| NumericPinyin-Latin | gen-Latin-NumericPinyin-from-gen-Han-Latin-from-nat-zh | UTF-8 | 2.563 | 6.5 | 0.112 | 0.808 | 0.354 | 7.2 | 10.6 |
| NumericPinyin-Pinyin | gen-Latin-NumericPinyin-from-gen-Han-Latin-from-nat-zh | UTF-8 | 0.239 | 0.2 | 0.035 | 0.062 | 0.043 | 5.5 |  |
| nv-nv_FONIPA | pool-nv | UTF-8 | 1.105 | 4.9 | 0.078 | 0.294 | 0.139 | 7.9 |  |
| Oriya-InterIndic | pool-Orya | UTF-8 | 0.274 | 0.2 | 0.033 | 0.053 | 0.041 | 6.7 |  |
| Orya-Arab | pool-Orya | UTF-8 | 1.005 | 5.1 | 0.075 | 0.242 | 0.120 | 8.4 |  |
| Orya-Beng | pool-Orya | UTF-8 | 0.896 | 4.5 | 0.065 | 0.291 | 0.125 | 7.2 |  |
| Orya-Deva | pool-Orya | UTF-8 | 0.913 | 4.6 | 0.063 | 0.243 | 0.109 | 8.3 |  |
| Orya-Gujr | pool-Orya | UTF-8 | 0.886 | 4.7 | 0.065 | 0.237 | 0.111 | 8.0 |  |
| Orya-Guru | pool-Orya | UTF-8 | 0.892 | 4.6 | 0.063 | 0.264 | 0.116 | 7.7 |  |
| Orya-Knda | pool-Orya | UTF-8 | 0.883 | 4.9 | 0.062 | 0.237 | 0.109 | 8.1 |  |
| Orya-Latn | pool-Orya | UTF-8 | 1.229 | 5.2 | 0.088 | 0.511 | 0.203 | 6.1 | 10.7 |
| Orya-Mlym | pool-Orya | UTF-8 | 0.890 | 4.6 | 0.062 | 0.267 | 0.116 | 7.7 |  |
| Orya-Taml | pool-Orya | UTF-8 | 0.904 | 4.7 | 0.062 | 0.268 | 0.116 | 7.8 |  |
| Orya-Telu | pool-Orya | UTF-8 | 0.892 | 4.6 | 0.062 | 0.234 | 0.108 | 8.2 |  |
| Orya-ur | pool-Orya | UTF-8 | 0.893 | 5.4 | 0.063 | 0.208 | 0.102 | 8.8 |  |
| Pinyin-NumericPinyin | gen-Han-Latin-from-nat-zh | UTF-8 | 0.147 | 0.2 | 0.034 | 0.053 | 0.043 | 3.5 |  |
| pl-am | pool-pl | UTF-8 | 8.830 | 8.9 | 0.258 | 1.387 | 0.621 | 14.2 | 24.3 |
| pl-ar | pool-pl | UTF-8 | 7.281 | 7.3 | 0.382 | 0.808 | 0.545 | 13.4 |  |
| pl-chr | pool-pl | UTF-8 | 5.262 | 6.7 | 0.205 | 0.698 | 0.352 | 15.0 |  |
| pl-fa | pool-pl | UTF-8 | 4.719 | 6.7 | 0.144 | 0.597 | 0.324 | 14.5 | 26.2 |
| pl-ja | pool-pl | UTF-8 | 3.167 | 5.1 | 0.083 | 0.458 | 0.187 | 16.9 | 30.5 |
| pl-pl_FONIPA | pool-pl | UTF-8 | 1.687 | 4.7 | 0.076 | 0.232 | 0.120 | 14.1 |  |
| pl_FONIPA-ja | pool-pl_FONIPA | UTF-8 | 1.286 | 1.5 | 0.041 | 0.229 | 0.091 | 14.2 | 25.9 |
| ps-ps_Latn/BGN | nat-ar | UTF-8 | 0.790 | 1.5 | 0.055 | 0.162 | 0.084 | 9.4 |  |
| Publishing-Any | nat-en | UTF-8 | 0.179 | 0.2 | 0.037 | 0.057 | 0.045 | 4.0 |  |
| rm_SURSILV-am | pool-rm_SURSILV | UTF-8 | 8.560 | 8.7 | 0.257 | 1.535 | 0.631 | 13.6 | 22.9 |
| rm_SURSILV-ar | pool-rm_SURSILV | UTF-8 | 6.995 | 6.9 | 0.383 | 0.834 | 0.504 | 13.9 |  |
| rm_SURSILV-chr | pool-rm_SURSILV | UTF-8 | 4.942 | 6.6 | 0.204 | 0.742 | 0.353 | 14.0 |  |
| rm_SURSILV-fa | pool-rm_SURSILV | UTF-8 | 4.386 | 6.5 | 0.143 | 0.627 | 0.274 | 16.0 |  |
| rm_SURSILV-rm_FONIPA_SURSILV | pool-rm_SURSILV | UTF-8 | 1.344 | 0.9 | 0.055 | 0.218 | 0.099 | 13.6 |  |
| ro-am | pool-ro | UTF-8 | 8.935 | 9.3 | 0.272 | 1.480 | 0.649 | 13.8 | 23.7 |
| ro-ar | pool-ro | UTF-8 | 7.805 | 7.0 | 0.395 | 0.923 | 0.608 | 12.8 |  |
| ro-chr | pool-ro | UTF-8 | 5.671 | 6.8 | 0.219 | 0.832 | 0.397 | 14.3 |  |
| ro-fa | pool-ro | UTF-8 | 5.190 | 6.5 | 0.157 | 0.709 | 0.394 | 13.2 | 21.9 |
| ro-ja | pool-ro | UTF-8 | 3.124 | 5.4 | 0.095 | 0.556 | 0.225 | 13.9 | 24.1 |
| ro-ro_FONIPA | pool-ro | UTF-8 | 2.058 | 4.9 | 0.090 | 0.350 | 0.204 | 10.1 | 18.2 |
| ro_FONIPA-ja | pool-ro_FONIPA | UTF-8 | 1.096 | 1.0 | 0.037 | 0.235 | 0.089 | 12.3 | 21.2 |
| ru-ja | nat-ru | UTF-8 | 1.517 | 5.3 | 0.086 | 0.339 | 0.160 | 9.5 |  |
| ru-ru_Latn/BGN | nat-ru | mixed | 0.730 | 5.6 | 0.094 | 0.302 | 0.152 | 4.8 |  |
| ru-zh | nat-ru | UTF-8 | 2.495 | 5.8 | 0.115 | 0.405 | 0.211 | 11.8 |  |
| ru_Latn-ru/BGN | pool-ru_Latn | UTF-8 | 1.306 | 4.6 | 0.074 | 0.307 | 0.139 | 9.4 |  |
| Sarb-gz_Ethi | nat-en | UTF-8 | 0.137 | 0.3 | 0.038 | 0.069 | 0.048 | 2.9 |  |
| sat-am | pool-sat | UTF-8 | 3.147 | 8.2 | 0.247 | 0.699 | 0.622 | 5.1 | 8.4 |
| sat-ar | pool-sat | UTF-8 | 2.710 | 6.7 | 0.373 | 0.562 | 0.436 | 6.2 |  |
| sat-chr | pool-sat | UTF-8 | 1.990 | 6.4 | 0.192 | 0.421 | 0.279 | 7.1 |  |
| sat-fa | pool-sat | UTF-8 | 1.728 | 6.6 | 0.133 | 0.333 | 0.203 | 8.5 |  |
| sat_Olck-sat_FONIPA | pool-sat_Olck | UTF-8 | 0.597 | 0.9 | 0.046 | 0.141 | 0.072 | 8.3 |  |
| sgw_Ethi-Ethi/Gurage_2013 | pool-sgw_Ethi | UTF-8 | 0.173 | 0.2 | 0.034 | 0.071 | 0.045 | 3.9 |  |
| si-am | pool-si | UTF-8 | 4.508 | 9.2 | 0.311 | 0.954 | 0.502 | 9.0 |  |
| si-ar | pool-si | UTF-8 | 4.076 | 7.8 | 0.437 | 0.741 | 0.521 | 7.8 |  |
| si-chr | pool-si | UTF-8 | 3.286 | 7.4 | 0.257 | 0.617 | 0.357 | 9.2 |  |
| si-fa | pool-si | UTF-8 | 2.989 | 7.6 | 0.197 | 0.521 | 0.286 | 10.4 |  |
| si-si_FONIPA | pool-si | UTF-8 | 1.563 | 1.9 | 0.101 | 0.297 | 0.153 | 10.2 |  |
| si-si_Latn | pool-si | UTF-8 | 0.996 | 6.0 | 0.074 | 0.353 | 0.149 | 6.7 | 13.1 |
| Sinh-Latn/UNGEGN | nat-en | UTF-8 | – | 3.2 | 0.042 | 0.074 | 0.051 |  |  |
| sk-am | pool-sk | UTF-8 | 9.365 | 8.8 | 0.256 | 1.480 | 0.652 | 14.4 | 23.6 |
| sk-ar | pool-sk | UTF-8 | 6.988 | 6.7 | 0.381 | 0.810 | 0.505 | 13.8 |  |
| sk-chr | pool-sk | UTF-8 | 5.258 | 6.7 | 0.203 | 0.726 | 0.359 | 14.7 |  |
| sk-fa | pool-sk | UTF-8 | 4.623 | 6.6 | 0.142 | 0.611 | 0.280 | 16.5 |  |
| sk-ja | pool-sk | UTF-8 | 3.343 | 5.5 | 0.080 | 0.479 | 0.192 | 17.4 | 30.2 |
| sk-sk_FONIPA | pool-sk | UTF-8 | 1.588 | 4.8 | 0.075 | 0.244 | 0.122 | 13.0 |  |
| sk_FONIPA-ja | pool-sk_FONIPA | UTF-8 | 1.491 | 1.1 | 0.038 | 0.228 | 0.088 | 16.9 | 30.1 |
| Spacedhan-Han | gen-Han-Spacedhan-from-nat-zh | UTF-8 | 0.700 | 4.0 | 0.062 | 0.188 | 0.102 | 6.9 |  |
| sr-sr_Latn/BGN | pool-sr | UTF-8 | 0.702 | 0.3 | 0.038 | 0.081 | 0.050 | 14.1 |  |
| Syrc-Latn | gen-Latn-Syrc-from-nat-en | UTF-8 | 0.365 | 0.2 | 0.035 | 0.059 | 0.043 | 8.5 |  |
| ta-ta_FONIPA | pool-ta | UTF-8 | 0.833 | 4.4 | 0.067 | 0.265 | 0.120 | 7.0 |  |
| Tamil-InterIndic | pool-Taml | UTF-8 | 0.259 | 0.3 | 0.033 | 0.059 | 0.042 | 6.2 |  |
| Taml-Arab | pool-Taml | UTF-8 | 0.989 | 5.8 | 0.075 | 0.233 | 0.119 | 8.3 |  |
| Taml-Beng | pool-Taml | UTF-8 | 0.880 | 4.5 | 0.065 | 0.288 | 0.124 | 7.1 |  |
| Taml-Deva | pool-Taml | UTF-8 | 0.894 | 5.0 | 0.062 | 0.216 | 0.103 | 8.7 |  |
| Taml-Gujr | pool-Taml | UTF-8 | 0.861 | 4.9 | 0.065 | 0.221 | 0.106 | 8.1 |  |
| Taml-Guru | pool-Taml | UTF-8 | 0.871 | 5.2 | 0.062 | 0.253 | 0.113 | 7.7 |  |
| Taml-Knda | pool-Taml | UTF-8 | 0.864 | 4.9 | 0.062 | 0.217 | 0.103 | 8.3 |  |
| Taml-Latn | pool-Taml | UTF-8 | 1.247 | 5.5 | 0.088 | 0.550 | 0.215 | 5.8 | 9.8 |
| Taml-Mlym | pool-Taml | UTF-8 | 0.885 | 5.0 | 0.062 | 0.260 | 0.115 | 7.7 |  |
| Taml-Orya | pool-Taml | UTF-8 | 0.868 | 4.9 | 0.065 | 0.267 | 0.118 | 7.3 |  |
| Taml-Telu | pool-Taml | UTF-8 | 0.862 | 5.2 | 0.062 | 0.213 | 0.102 | 8.4 |  |
| Taml-ur | pool-Taml | UTF-8 | 0.873 | 4.9 | 0.063 | 0.199 | 0.100 | 8.7 |  |
| Telu-Arab | pool-Telu | UTF-8 | 1.032 | 5.3 | 0.075 | 0.227 | 0.116 | 8.9 |  |
| Telu-Beng | pool-Telu | UTF-8 | 0.900 | 5.2 | 0.065 | 0.274 | 0.120 | 7.5 |  |
| Telu-Deva | pool-Telu | UTF-8 | 0.910 | 4.7 | 0.062 | 0.207 | 0.101 | 9.0 |  |
| Telu-Gujr | pool-Telu | UTF-8 | 0.874 | 5.1 | 0.065 | 0.201 | 0.102 | 8.6 |  |
| Telu-Guru | pool-Telu | UTF-8 | 0.893 | 4.6 | 0.062 | 0.234 | 0.108 | 8.3 |  |
| Telu-Knda | pool-Telu | UTF-8 | 0.898 | 4.8 | 0.062 | 0.207 | 0.101 | 8.9 |  |
| Telu-Latn | pool-Telu | UTF-8 | 1.287 | 5.8 | 0.088 | 0.534 | 0.210 | 6.1 | 10.6 |
| Telu-Mlym | pool-Telu | UTF-8 | 0.903 | 4.8 | 0.062 | 0.250 | 0.112 | 8.1 |  |
| Telu-Orya | pool-Telu | UTF-8 | 0.889 | 5.0 | 0.065 | 0.248 | 0.114 | 7.8 |  |
| Telu-Taml | pool-Telu | UTF-8 | 0.905 | 5.4 | 0.062 | 0.253 | 0.113 | 8.0 |  |
| Telu-ur | pool-Telu | UTF-8 | 0.896 | 5.0 | 0.063 | 0.193 | 0.099 | 9.1 |  |
| Telugu-InterIndic | pool-Telu | UTF-8 | 0.267 | 0.2 | 0.033 | 0.058 | 0.041 | 6.5 |  |
| Thaa-Latn | gen-Latn-Thaa-from-nat-en | UTF-8 | 0.617 | 1.8 | 0.042 | 0.183 | 0.079 | 7.8 |  |
| Thai-Latn | nat-th | UTF-8 | 1.270 | 6.2 | 0.078 | 0.751 | 0.270 | 4.7 | 6.6 |
| Thai-ThaiLogical | nat-th | UTF-8 | 0.192 | 0.6 | 0.038 | 0.099 | 0.055 | 3.5 |  |
| Thai-ThaiSemi | nat-th | UTF-8 | 0.114 | 0.2 | 0.032 | 0.055 | 0.041 | 2.8 |  |
| ThaiLogical-Latin | gen-Thai-ThaiLogical-from-nat-th | UTF-8 | 0.282 | 0.2 | 0.036 | 0.070 | 0.046 | 6.1 |  |
| ThaiLogical-Thai | gen-Thai-ThaiLogical-from-nat-th | mixed | 0.402 | 0.5 | 0.036 | 0.088 | 0.050 | 8.0 |  |
| ThaiSemi-Thai | gen-Thai-ThaiSemi-from-nat-th | UTF-8 | 0.096 | 0.1 | 0.030 | 0.043 | 0.038 | 2.5 |  |
| tk_Cyrl-tk/BGN | pool-tk_Cyrl | UTF-8 | 0.660 | 1.7 | 0.054 | 0.131 | 0.085 | 7.8 |  |
| tlh-am | pool-tlh | UTF-8 | 9.917 | 8.0 | 0.241 | 1.751 | 0.701 | 14.1 | 21.6 |
| tlh-ar | pool-tlh | UTF-8 | 7.637 | 6.6 | 0.366 | 0.815 | 0.488 | 15.6 |  |
| tlh-chr | pool-tlh | UTF-8 | 5.745 | 5.8 | 0.189 | 0.740 | 0.343 | 16.8 |  |
| tlh-fa | pool-tlh | UTF-8 | 5.023 | 6.2 | 0.127 | 0.611 | 0.286 | 17.6 | 31.8 |
| tlh-tlh_FONIPA | pool-tlh | UTF-8 | 1.687 | 4.5 | 0.060 | 0.344 | 0.137 | 12.3 | 21.9 |
| tr-Lower | nat-tr | UTF-8 | 0.246 | 1.0 | 0.051 | 0.156 | 0.079 | 3.1 |  |
| tr-Title | nat-tr | UTF-8 | 4.590 | 23.0 | 0.392 | 0.789 | 0.599 | 7.7 |  |
| tr-Upper | nat-tr | UTF-8 | 0.689 | 0.5 | 0.043 | 0.090 | 0.056 | 12.3 |  |
| ug-Latin | pool-ug | UTF-8 | 1.201 | 5.0 | 0.069 | 0.167 | 0.099 | 12.2 |  |
| ug-ug_FONIPA | pool-ug | UTF-8 | 0.493 | 0.4 | 0.042 | 0.090 | 0.056 | 8.9 |  |
| uk-uk_Latn/BGN | pool-uk | UTF-8 | 0.687 | 4.9 | 0.059 | 0.131 | 0.082 | 8.4 |  |
| und_FONIPA-ar | pool-und_FONIPA | UTF-8 | 4.276 | 6.1 | 0.287 | 0.550 | 0.384 | 11.1 |  |
| und_FONIPA-chr | pool-und_FONIPA | UTF-8 | 2.686 | 6.3 | 0.179 | 0.465 | 0.274 | 9.8 |  |
| und_FONIPA-fa | pool-und_FONIPA | UTF-8 | 2.174 | 6.2 | 0.110 | 0.392 | 0.218 | 10.0 |  |
| und_FONIPA-und_FONXSAMP | pool-und_FONIPA | UTF-8 | 1.154 | 5.1 | 0.065 | 0.182 | 0.102 | 11.3 |  |
| und_FONXSAMP-und_FONIPA | pool-und_FONXSAMP | UTF-8 | 1.569 | 5.2 | 0.071 | 0.257 | 0.244 | 6.4 | 9.1 |
| uz_Cyrl-uz/BGN | pool-uz_Cyrl | UTF-8 | 0.789 | 1.2 | 0.046 | 0.121 | 0.067 | 11.8 |  |
| uz_Cyrl-uz_Latn | pool-uz_Cyrl | UTF-8 | 0.883 | 6.2 | 0.087 | 0.232 | 0.137 | 6.5 |  |
| uz_Latn-uz_Cyrl | nat-tr | UTF-8 | 1.526 | 5.9 | 0.066 | 0.360 | 0.153 | 10.0 | 17.7 |
| vec-vec_FONIPA | pool-vec | UTF-8 | 3.914 | 5.7 | 0.113 | 0.412 | 0.195 | 20.1 |  |
| xh-am | pool-xh | UTF-8 | 7.404 | 8.6 | 0.249 | 1.506 | 0.642 | 11.5 | 18.8 |
| xh-ar | pool-xh | UTF-8 | 6.231 | 6.9 | 0.376 | 0.788 | 0.493 | 12.6 |  |
| xh-chr | pool-xh | UTF-8 | 4.649 | 7.0 | 0.197 | 0.710 | 0.347 | 13.4 |  |
| xh-fa | pool-xh | UTF-8 | 3.963 | 6.8 | 0.136 | 0.580 | 0.260 | 15.3 |  |
| xh-xh_FONIPA | pool-xh | UTF-8 | 1.000 | 0.9 | 0.049 | 0.199 | 0.115 | 8.7 | 15.1 |
| yo-yo_BJ | nat-en | UTF-8 | 0.138 | 5.2 | 0.056 | 0.089 | 0.071 | 2.0 |  |
| Zawgyi-my | pool-Zawgyi | mixed | 3.665 | 15.3 | 0.116 | 1.251 | 0.465 | 7.9 | 10.5 |
| zh_Latn_PINYIN-ru | pool-zh_Latn_PINYIN | UTF-8 | 2.496 | 6.0 | 0.076 | 0.391 | 0.262 | 9.5 | 13.4 |
| zu-am | pool-zu | UTF-8 | 7.557 | 8.8 | 0.251 | 1.507 | 0.665 | 11.4 | 18.2 |
| zu-ar | pool-zu | UTF-8 | 6.358 | 6.7 | 0.376 | 0.767 | 0.491 | 13.0 |  |
| zu-chr | pool-zu | UTF-8 | 4.534 | 6.3 | 0.198 | 0.673 | 0.345 | 13.1 |  |
| zu-fa | pool-zu | UTF-8 | 3.967 | 6.0 | 0.137 | 0.558 | 0.264 | 15.0 |  |
| zu-zu_FONIPA | pool-zu | UTF-8 | 0.922 | 1.1 | 0.051 | 0.160 | 0.081 | 11.4 |  |
<!-- /comparison:table -->
