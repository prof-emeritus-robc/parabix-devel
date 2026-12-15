# xlit compared with ICU

xlit against ICU's three implementations of the CLDR transforms, on every
transform, each on a 20 MB input in its source script: ICU4C and ICU4J,
applying the CLDR rules through their APIs, and ICU's `uconv` command,
applying ICU's own data. §3 compares the outputs of all four, §4 the speed
of xlit and uconv, with long lines in §4.1; §5 has the figures of each
transform. uconv, ICU4C and ICU4J measured 2026-12-11/12, xlit 2026-12-14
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
  uconv on all 447 transforms: 8.2 times as fast (geometric mean), from
  1.7 times (ConjoiningJamo-Latin) to 25 times (Latin-ASCII); 396 are at
  least 5 times as fast, 139 at least 10 times. Run one after another, the
  447 take uconv 1079 s and xlit 108 s. With the start-up left out, where
  the run is long enough to tell (152 transforms), xlit is 13.4 times as
  fast: the speedup to expect on very large inputs, where the start-up
  becomes insignificant. Four threads are about twice as fast as one
  (geometric mean 1.96).
- **Long lines.** uconv takes each line as a text, and for transforms that
  change much of their text its time grows with about the square of the
  line length: Cyrl-Latn takes uconv 0.90 s on its 20 MB input and 265 s on
  the same text as one line, while xlit takes 0.17 s and 0.20 s. xlit's time
  does not depend on the line length (§4.1).
- **Start-up.** A warm start takes 0.066 s (median). A cold start, which
  compiles the transform's kernels, takes 5.1 s (median; up to 66 s for
  Hani-Latn), longer than uconv's whole run for 382 transforms; the
  compiled kernels are kept in the object cache, so this is paid once per
  transform and machine.

## 2. Method

### 2.1 Implementations

- **xlit**: the installed `/usr/local/bin/xlit`, revision f4192df1c (the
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
xlit's are those of three passes of 2026-12-14 (pass 2 09:44–10:33, pass 1
10:58–12:14, pass 3 12:16–12:48; the dates of §4's summary), made with the
xlit of §2.1 after the automatic thread counts (doc/command-line-options.md
§2.5); their outputs are identical to those of the 2026-12-11/12 passes for
every transform, so §3 stands. Two cold times are those of a check made
alone (the least of three runs), the passes' values being outliers:
am_Ethi-d0_Morse 28.1 s (40.1 s in pass 1), d0_Morse-am_Ethi 8.5 s (10.5 s).
The first pass compiled every transform twice (the cold run, then into the
default object cache) before its timed runs, and was the slowest pass for
most of the figures that differ by more than 10% between passes (of uconv,
72 times; of xlit, 139 of the 151 1t and 126 of the 157 4t figures that
differ); the second and third agree to a median of 1–3.5% (uconv) and 0.8%
(xlit), so these least times are of the last two passes. The outputs of the
three passes, and of 1 and 4 threads, are identical for every transform.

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
- pass 1: 2026-12-14 10:57:57 to 12:14
- pass 2: 2026-12-14 09:43:52 to 10:33
- pass 3: 2026-12-14 12:15:42 to 12:48

| mode | transforms | speedup 4t (geometric mean) | median | least | greatest | speedup limit (geometric mean, transforms) | cold (median) | warm (median) |
|---|---|---|---|---|---|---|---|---|
| all | 447 | 8.2 | 8.4 | 1.70 | 25.3 | 13.4 (152) | 5.07 s | 0.066 s |
| UTF-8 | 411 | 8.4 | 8.5 | 1.70 | 25.3 | 15.0 (125) | 5.02 s | 0.064 s |
| mixed | 36 | 6.3 | 7.2 | 1.71 | 24.2 | 8.0 (27) | 7.74 s | 0.098 s |

All the transforms both run, one after another: uconv 1079 s, xlit 4t 108 s (9.9 times as fast).
Not measured: Any-BreakInternal (§2.1).
<!-- /comparison:summary -->

Notes:

- *Mode* is that of `xlit --plan`: UTF-8 for a transform whose every step
  runs on the UTF-8 bytes, mixed for one with steps on code points (Unicode
  mode) or hybrid groups. No transform runs entirely in Unicode mode.
- *Lowest speedups.* The transforms under 2.05 times are of two kinds. Those
  with a step in Unicode mode, where the rules need code points:
  ConjoiningJamo-Latin (1.7; a conversion group with insertion rules), and
  through it Jamo-Latn (2.0); fa-fa_FONIPA (1.8) and Kana-Latn (2.0), with
  deferred rules. And transforms that do little to
  their input, so that start-up dominates: Any-Remove (uconv 0.045 s, xlit
  0.026 s), ko-ko_Latn/BGN and yo-yo_BJ (about 0.13 s against 0.07 s).
- *Correction loops.* Two changes to the correction kernels' loops
  (6ae7f209d, dd29902e7: classes that cannot change an item or a deletion
  are left out, doc/xlit.md §5.2), made after the passes of 2026-12-11/12
  and so in xlit's of 2026-12-14, speed up the three transforms through
  ConjoiningJamo-Latin. Their 4t times went from 0.534 s to 0.333 s
  (ConjoiningJamo-Latin), 1.076 s to 0.870 s (Hang-Latn) and 0.560 s to
  0.467 s (Jamo-Latn), their speedups from 1.07, 1.8 and 1.7 to 1.7, 2.2
  and 2.0. The other 83 transforms with correction kernels are unchanged
  (within ±2.3%, measured 2026-12-13), and the outputs of all 86 are
  identical before and after.
- *Greatest times.* uconv takes 35–37 s on Han-Latin/Names, Hani-Latn and
  Hant-Latn, which xlit runs in 1.5–1.8 s (their outputs differ: the filter
  issue of §3). These three also have the longest warm start-up (1.2–1.5 s)
  and cold start-up (up to 66 s).
- *Speedup limit.* xlit's start-up is a fixed cost, while uconv's time and
  xlit's run time both grow with the input. On a very large input the start-up
  becomes insignificant, and the speedup approaches uconv ÷ (4t − warm): the
  speedup limit is the most to expect there, the 4t speedup what a 20 MB input
  gives. On 20 MB, most inputs take xlit little longer than its start-up: for
  300 transforms 4t is less than twice the warm time, and uconv ÷ (4t − warm)
  would divide by a small, noisy difference. It is shown for the 152 others.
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
| Accents-Any | nat-en | UTF-8 | 0.962 | 3.8 | 0.064 | 0.115 | 0.084 | 11.5 |  |
| am-am_FONIPA | pool-am | UTF-8 | 3.520 | 1.9 | 0.076 | 0.368 | 0.152 | 23.2 | 45.4 |
| am-am_Latn/BGN | pool-am | UTF-8 | 0.510 | 1.1 | 0.061 | 0.203 | 0.099 | 5.2 |  |
| am-ar | pool-am | UTF-8 | 9.728 | 8.3 | 0.394 | 0.929 | 0.561 | 17.4 |  |
| am-chr | pool-am | UTF-8 | 6.265 | 7.8 | 0.224 | 0.837 | 0.428 | 14.6 |  |
| am-fa | pool-am | UTF-8 | 6.439 | 7.4 | 0.162 | 0.732 | 0.347 | 18.5 | 34.8 |
| am_Brai-am_Ethi | nat-en | UTF-8 | 0.362 | 0.7 | 0.044 | 0.127 | 0.087 | 4.2 |  |
| am_Ethi-am_Brai | pool-am_Ethi | UTF-8 | 0.369 | 0.4 | 0.038 | 0.134 | 0.064 | 5.8 |  |
| am_Ethi-am_Ethi/Geminate | pool-am_Ethi | UTF-8 | 7.972 | 14.8 | 0.347 | 1.846 | 0.787 | 10.1 | 18.3 |
| am_Ethi-d0_Morse | pool-am_Ethi | mixed | 2.416 | 28.1 | 0.076 | 2.045 | 0.654 | 3.7 | 4.2 |
| am_FONIPA-am | pool-am_FONIPA | UTF-8 | 3.993 | 9.8 | 0.222 | 1.085 | 0.491 | 8.1 | 14.8 |
| Any-Accents | nat-mix | UTF-8 | 0.801 | 4.3 | 0.061 | 0.256 | 0.138 | 5.8 | 10.4 |
| Any-CaseFold | nat-mix | UTF-8 | – | 0.5 | 0.028 | 0.101 | 0.049 |  |  |
| Any-FCC | nat-mix | UTF-8 | 0.378 | 1.5 | 0.050 | 0.135 | 0.082 | 4.6 |  |
| Any-FCD | nat-mix | UTF-8 | 0.400 | 1.4 | 0.036 | 0.073 | 0.051 | 7.8 |  |
| Any-Hex/C | nat-mix | UTF-8 | 0.779 | 0.3 | 0.026 | 0.184 | 0.079 | 9.9 | 15.0 |
| Any-Hex/Java | nat-mix | UTF-8 | 0.773 | 0.3 | 0.026 | 0.151 | 0.064 | 12.1 | 20.7 |
| Any-Hex/Perl | nat-mix | UTF-8 | 0.680 | 0.3 | 0.026 | 0.188 | 0.079 | 8.6 | 13.0 |
| Any-Hex/Unicode | nat-mix | UTF-8 | 0.795 | 0.2 | 0.027 | 0.145 | 0.070 | 11.4 | 18.4 |
| Any-Hex/XML | nat-mix | UTF-8 | 0.679 | 0.3 | 0.027 | 0.188 | 0.079 | 8.6 | 13.0 |
| Any-Hex/XML10 | nat-mix | UTF-8 | 0.725 | 0.3 | 0.027 | 0.300 | 0.125 | 5.8 | 7.4 |
| Any-Lower | nat-mix | UTF-8 | 0.151 | 0.6 | 0.031 | 0.080 | 0.044 | 3.4 |  |
| Any-Name | nat-mix | UTF-8 | 1.970 | 10.2 | 0.035 | 0.250 | 0.158 | 12.5 | 16.1 |
| Any-NFC | nat-mix | UTF-8 | 0.382 | 3.4 | 0.048 | 0.081 | 0.060 | 6.4 |  |
| Any-NFD | nat-mix | UTF-8 | 0.418 | 1.3 | 0.034 | 0.109 | 0.062 | 6.8 |  |
| Any-NFKC | nat-mix | UTF-8 | 0.388 | 4.0 | 0.058 | 0.232 | 0.130 | 3.0 | 5.4 |
| Any-NFKD | nat-mix | UTF-8 | 0.427 | 3.1 | 0.041 | 0.122 | 0.073 | 5.9 |  |
| Any-Null | nat-mix | UTF-8 | 0.079 | 0.1 | 0.024 | 0.036 | 0.032 | 2.5 |  |
| Any-Publishing | nat-mix | UTF-8 | 0.218 | 0.6 | 0.040 | 0.128 | 0.070 | 3.1 |  |
| Any-Remove | nat-mix | UTF-8 | 0.045 | 0.1 | 0.024 | 0.026 | 0.026 | 1.7 |  |
| Any-Title | nat-mix | UTF-8 | 0.219 | 1.1 | 0.036 | 0.176 | 0.089 | 2.5 | 4.2 |
| Any-Upper | nat-mix | UTF-8 | 0.397 | 0.5 | 0.028 | 0.099 | 0.049 | 8.1 |  |
| ar-ar_Latn/BGN | nat-ar | UTF-8 | 1.006 | 6.0 | 0.073 | 0.310 | 0.154 | 6.5 | 12.4 |
| Arab-Latn | nat-ar | UTF-8 | 1.155 | 5.9 | 0.071 | 0.598 | 0.258 | 4.5 | 6.2 |
| Armn-Latn | gen-Latn-Armn-from-nat-en | UTF-8 | 0.859 | 4.1 | 0.058 | 0.103 | 0.071 | 12.0 |  |
| ASCII-Latin | nat-en | UTF-8 | 0.208 | 0.1 | 0.031 | 0.043 | 0.039 | 5.3 |  |
| az-Lower | nat-tr | UTF-8 | 0.246 | 1.0 | 0.050 | 0.160 | 0.092 | 2.7 |  |
| az-Title | nat-tr | UTF-8 | 4.597 | 21.4 | 0.344 | 0.740 | 0.543 | 8.5 |  |
| az-Upper | nat-tr | UTF-8 | 0.692 | 0.5 | 0.043 | 0.100 | 0.058 | 11.9 |  |
| az_Cyrl-az/BGN | pool-az_Cyrl | UTF-8 | 0.642 | 0.6 | 0.039 | 0.125 | 0.062 | 10.4 |  |
| be-be_Latn/BGN | pool-be | UTF-8 | 0.713 | 4.6 | 0.057 | 0.131 | 0.080 | 8.9 |  |
| Beng-Arab | pool-Beng | UTF-8 | 0.996 | 5.1 | 0.073 | 0.255 | 0.122 | 8.2 |  |
| Beng-Deva | pool-Beng | UTF-8 | 0.878 | 4.7 | 0.061 | 0.227 | 0.105 | 8.4 |  |
| Beng-Gujr | pool-Beng | UTF-8 | 0.853 | 4.7 | 0.063 | 0.213 | 0.103 | 8.2 |  |
| Beng-Guru | pool-Beng | UTF-8 | 0.862 | 4.8 | 0.061 | 0.253 | 0.112 | 7.7 |  |
| Beng-Knda | pool-Beng | UTF-8 | 0.866 | 4.7 | 0.062 | 0.217 | 0.103 | 8.4 |  |
| Beng-Latn | pool-Beng | UTF-8 | 1.269 | 5.3 | 0.084 | 0.594 | 0.218 | 5.8 | 9.5 |
| Beng-Mlym | pool-Beng | UTF-8 | 0.879 | 4.7 | 0.060 | 0.273 | 0.117 | 7.5 |  |
| Beng-Orya | pool-Beng | UTF-8 | 0.875 | 4.9 | 0.064 | 0.268 | 0.118 | 7.4 |  |
| Beng-Taml | pool-Beng | UTF-8 | 0.892 | 4.9 | 0.060 | 0.280 | 0.119 | 7.5 |  |
| Beng-Telu | pool-Beng | UTF-8 | 0.874 | 5.1 | 0.060 | 0.216 | 0.102 | 8.6 |  |
| Beng-ur | pool-Beng | UTF-8 | 0.884 | 5.1 | 0.062 | 0.218 | 0.104 | 8.5 |  |
| Bengali-InterIndic | pool-Beng | UTF-8 | 0.258 | 0.2 | 0.033 | 0.052 | 0.040 | 6.5 |  |
| bg-bg_Latn/BGN | pool-bg | UTF-8 | 0.685 | 0.7 | 0.040 | 0.120 | 0.062 | 11.1 |  |
| blt-blt_FONIPA | pool-blt | mixed | 1.265 | 2.0 | 0.076 | 0.577 | 0.211 | 6.0 | 9.4 |
| Bopo-Latn | gen-Latn-Bopo-from-nat-en | UTF-8 | 2.016 | 11.3 | 0.143 | 0.678 | 0.293 | 6.9 | 13.5 |
| byn_Ethi-byn_Latn/Tekie_Alibekit | pool-byn_Ethi | UTF-8 | 0.659 | 1.3 | 0.068 | 0.219 | 0.108 | 6.1 |  |
| byn_Ethi-byn_Latn/Xaleget | pool-byn_Ethi | UTF-8 | 0.611 | 0.9 | 0.061 | 0.158 | 0.087 | 7.0 |  |
| byn_Latn-byn_Ethi/Tekie_Alibekit | nat-en | UTF-8 | 2.031 | 4.7 | 0.071 | 0.258 | 0.127 | 15.9 |  |
| byn_Latn-byn_Ethi/Xaleget | nat-en | mixed | 2.371 | 2.2 | 0.068 | 0.559 | 0.196 | 12.1 | 18.5 |
| Cans-Latn | gen-Latn-Cans-from-nat-en | UTF-8 | 0.322 | 0.4 | 0.039 | 0.086 | 0.059 | 5.4 |  |
| ch-am | pool-ch | UTF-8 | 8.749 | 9.0 | 0.246 | 1.367 | 0.752 | 11.6 | 17.3 |
| ch-ar | pool-ch | UTF-8 | 7.340 | 6.7 | 0.367 | 0.830 | 0.540 | 13.6 |  |
| ch-ch_FONIPA | pool-ch | UTF-8 | 1.746 | 4.8 | 0.078 | 0.310 | 0.140 | 12.4 |  |
| ch-chr | pool-ch | UTF-8 | 5.131 | 7.0 | 0.201 | 0.757 | 0.423 | 12.1 | 23.2 |
| ch-fa | pool-ch | UTF-8 | 4.733 | 6.4 | 0.139 | 0.630 | 0.328 | 14.4 | 25.1 |
| chr-chr_FONIPA | pool-chr | UTF-8 | 0.827 | 0.9 | 0.049 | 0.212 | 0.092 | 9.0 |  |
| ConjoiningJamo-Latin | gen-Any-NFD-from-nat-ko | mixed | 0.570 | 2.1 | 0.062 | 0.443 | 0.333 | 1.7 | 2.1 |
| cs-am | pool-cs | UTF-8 | 8.578 | 8.5 | 0.240 | 1.487 | 0.590 | 14.5 | 24.5 |
| cs-ar | pool-cs | UTF-8 | 6.904 | 6.6 | 0.361 | 0.831 | 0.565 | 12.2 |  |
| cs-chr | pool-cs | UTF-8 | 4.968 | 6.2 | 0.196 | 0.787 | 0.361 | 13.8 |  |
| cs-cs_FONIPA | pool-cs | UTF-8 | 1.227 | 4.4 | 0.070 | 0.197 | 0.105 | 11.7 |  |
| cs-fa | pool-cs | UTF-8 | 4.275 | 6.1 | 0.134 | 0.633 | 0.371 | 11.5 | 18.1 |
| cs-ja | pool-cs | UTF-8 | 2.640 | 4.9 | 0.077 | 0.496 | 0.189 | 14.0 | 23.6 |
| cs-ko | pool-cs | UTF-8 | 5.571 | 11.4 | 0.108 | 3.002 | 2.144 | 2.6 | 2.7 |
| cs_FONIPA-ja | pool-cs_FONIPA | UTF-8 | 1.141 | 1.2 | 0.040 | 0.272 | 0.102 | 11.2 | 18.6 |
| cs_FONIPA-ko | pool-cs_FONIPA | UTF-8 | 3.351 | 9.3 | 0.097 | 2.152 | 1.610 | 2.1 | 2.2 |
| cy-cy_FONIPA | pool-cy | mixed | 5.485 | 7.7 | 0.120 | 0.822 | 0.315 | 17.4 | 28.2 |
| Cyrl-Ethi/Gutgarts | nat-ru | UTF-8 | 1.315 | 3.8 | 0.068 | 0.228 | 0.114 | 11.5 |  |
| Cyrl-Latn | nat-ru | UTF-8 | 0.856 | 5.9 | 0.061 | 0.243 | 0.173 | 4.9 | 7.7 |
| d0_Morse-am_Ethi | nat-en | UTF-8 | 0.597 | 8.5 | 0.063 | 0.747 | 0.241 | 2.5 | 3.3 |
| de-ASCII | nat-de | UTF-8 | 2.915 | 6.2 | 0.092 | 0.209 | 0.129 | 22.6 |  |
| Deva-Arab | pool-Deva | UTF-8 | 0.989 | 5.5 | 0.076 | 0.236 | 0.120 | 8.2 |  |
| Deva-Beng | pool-Deva | UTF-8 | 0.846 | 4.9 | 0.066 | 0.279 | 0.123 | 6.9 |  |
| Deva-Gujr | pool-Deva | UTF-8 | 0.836 | 4.8 | 0.066 | 0.188 | 0.099 | 8.5 |  |
| Deva-Guru | pool-Deva | UTF-8 | 0.852 | 5.1 | 0.064 | 0.226 | 0.107 | 8.0 |  |
| Deva-Knda | pool-Deva | UTF-8 | 0.839 | 5.0 | 0.063 | 0.198 | 0.100 | 8.4 |  |
| Deva-Latn | pool-Deva | UTF-8 | 1.276 | 5.6 | 0.087 | 0.581 | 0.217 | 5.9 | 9.9 |
| Deva-Mlym | pool-Deva | UTF-8 | 0.851 | 4.9 | 0.064 | 0.251 | 0.114 | 7.5 |  |
| Deva-Orya | pool-Deva | UTF-8 | 0.847 | 5.1 | 0.066 | 0.245 | 0.114 | 7.5 |  |
| Deva-Taml | pool-Deva | UTF-8 | 0.871 | 4.9 | 0.063 | 0.260 | 0.116 | 7.5 |  |
| Deva-Telu | pool-Deva | UTF-8 | 0.842 | 5.1 | 0.063 | 0.194 | 0.099 | 8.5 |  |
| Deva-ur | pool-Deva | UTF-8 | 0.860 | 5.1 | 0.065 | 0.199 | 0.101 | 8.5 |  |
| Devanagari-InterIndic | pool-Deva | UTF-8 | 0.275 | 0.1 | 0.035 | 0.051 | 0.043 | 6.5 |  |
| dsb-dsb_FONIPA | nat-en | UTF-8 | 1.716 | 4.8 | 0.070 | 0.236 | 0.117 | 14.7 |  |
| dv-dv_Latn/BGN | pool-dv | UTF-8 | 1.310 | 1.2 | 0.053 | 0.150 | 0.078 | 16.7 |  |
| el-el_Latn/BGN | nat-el | mixed | 0.957 | 2.3 | 0.097 | 0.365 | 0.173 | 5.5 |  |
| el-Lower | nat-el | UTF-8 | 0.842 | 4.9 | 0.078 | 0.361 | 0.158 | 5.3 | 10.6 |
| el-Title | nat-el | UTF-8 | 4.013 | 24.0 | 0.372 | 0.957 | 0.548 | 7.3 |  |
| el-Upper | nat-el | UTF-8 | 1.142 | 4.5 | 0.071 | 0.232 | 0.116 | 9.8 |  |
| eo-am | pool-eo | UTF-8 | 9.311 | 7.8 | 0.240 | 1.361 | 0.565 | 16.5 | 28.6 |
| eo-ar | pool-eo | UTF-8 | 7.495 | 6.5 | 0.360 | 0.791 | 0.481 | 15.6 |  |
| eo-chr | pool-eo | UTF-8 | 5.342 | 5.7 | 0.195 | 0.712 | 0.338 | 15.8 |  |
| eo-eo_FONIPA | pool-eo | UTF-8 | 1.664 | 4.6 | 0.069 | 0.320 | 0.137 | 12.1 |  |
| eo-fa | pool-eo | UTF-8 | 4.951 | 6.0 | 0.133 | 0.596 | 0.263 | 18.8 |  |
| es-am | nat-es | UTF-8 | 3.374 | 5.5 | 0.086 | 0.472 | 0.206 | 16.4 | 28.1 |
| es-ar | nat-es | UTF-8 | 6.739 | 7.1 | 0.376 | 0.902 | 0.537 | 12.6 |  |
| es-chr | nat-es | UTF-8 | 5.020 | 6.3 | 0.203 | 0.700 | 0.359 | 14.0 |  |
| es-es_FONIPA | nat-es | UTF-8 | 2.081 | 5.0 | 0.079 | 0.315 | 0.145 | 14.3 |  |
| es-fa | nat-es | UTF-8 | 4.966 | 7.3 | 0.148 | 0.744 | 0.355 | 14.0 | 24.1 |
| es-ja | nat-es | UTF-8 | 3.418 | 5.7 | 0.087 | 0.503 | 0.218 | 15.7 | 25.9 |
| es-zh | nat-es | UTF-8 | 4.596 | 5.9 | 0.108 | 0.669 | 0.295 | 15.6 | 24.7 |
| es_419-am | nat-es | UTF-8 | 8.755 | 8.8 | 0.253 | 1.218 | 0.592 | 14.8 | 25.8 |
| es_419-ar | nat-es | UTF-8 | 6.860 | 7.1 | 0.380 | 0.939 | 0.551 | 12.5 |  |
| es_419-chr | nat-es | UTF-8 | 5.209 | 6.8 | 0.208 | 0.769 | 0.389 | 13.4 |  |
| es_419-fa | nat-es | UTF-8 | 5.073 | 7.2 | 0.151 | 0.787 | 0.368 | 13.8 | 23.4 |
| es_419-ja | nat-es | UTF-8 | 3.528 | 6.0 | 0.091 | 0.543 | 0.234 | 15.1 | 24.5 |
| es_419-zh | nat-es | UTF-8 | 4.763 | 6.2 | 0.111 | 0.711 | 0.311 | 15.3 | 23.9 |
| es_FONIPA-am | pool-es_FONIPA | UTF-8 | 1.344 | 4.2 | 0.060 | 0.216 | 0.106 | 12.7 |  |
| es_FONIPA-es_419_FONIPA | pool-es_FONIPA | UTF-8 | 0.230 | 0.4 | 0.038 | 0.090 | 0.052 | 4.4 |  |
| es_FONIPA-ja | pool-es_FONIPA | UTF-8 | 1.311 | 4.3 | 0.061 | 0.251 | 0.116 | 11.3 |  |
| es_FONIPA-zh | pool-es_FONIPA | UTF-8 | 2.571 | 4.8 | 0.082 | 0.422 | 0.175 | 14.7 | 27.6 |
| Ethi-Cyrl/Gutgarts | pool-Ethi | UTF-8 | 0.671 | 1.7 | 0.067 | 0.275 | 0.122 | 5.5 |  |
| Ethi-Latn | pool-Ethi | UTF-8 | 0.883 | 1.5 | 0.056 | 0.220 | 0.100 | 8.9 |  |
| Ethi-Latn/Aethiopi | pool-Ethi | UTF-8 | 0.888 | 1.4 | 0.055 | 0.217 | 0.098 | 9.1 |  |
| Ethi-Latn/Aethiopi_Geminate | pool-Ethi | UTF-8 | 9.333 | 11.1 | 0.388 | 2.203 | 0.920 | 10.1 | 17.6 |
| Ethi-Latn/ALALOC | pool-Ethi | UTF-8 | 0.887 | 1.5 | 0.054 | 0.221 | 0.098 | 9.0 |  |
| Ethi-Latn/ALALOC_Geminate | pool-Ethi | UTF-8 | 9.337 | 11.5 | 0.391 | 2.209 | 0.935 | 10.0 | 17.1 |
| Ethi-Latn/Beta_Metsehaf | pool-Ethi | UTF-8 | 0.889 | 1.5 | 0.055 | 0.222 | 0.099 | 9.0 |  |
| Ethi-Latn/Beta_Metsehaf_Geminate | pool-Ethi | UTF-8 | 9.360 | 11.7 | 0.391 | 2.291 | 0.948 | 9.9 | 16.8 |
| Ethi-Latn/ES3842 | pool-Ethi | UTF-8 | 0.425 | 1.3 | 0.061 | 0.182 | 0.093 | 4.6 |  |
| Ethi-Latn/IES_JES_1964 | pool-Ethi | UTF-8 | 0.890 | 1.4 | 0.055 | 0.214 | 0.097 | 9.2 |  |
| Ethi-Latn/IES_JES_1964_Geminate | pool-Ethi | UTF-8 | 9.152 | 11.7 | 0.388 | 2.265 | 0.946 | 9.7 | 16.4 |
| Ethi-Latn/Lambdin | pool-Ethi | UTF-8 | 0.867 | 1.4 | 0.054 | 0.210 | 0.095 | 9.2 |  |
| Ethi-Latn/SERA | pool-Ethi | UTF-8 | 0.357 | 1.3 | 0.051 | 0.152 | 0.078 | 4.6 |  |
| Ethi-Latn/Williamson | pool-Ethi | UTF-8 | 0.360 | 0.3 | 0.040 | 0.102 | 0.060 | 6.0 |  |
| Ethi-sgw_Ethi/Gurage_2013 | pool-Ethi | UTF-8 | 0.143 | 0.2 | 0.035 | 0.053 | 0.043 | 3.3 |  |
| fa-fa_FONIPA | nat-fa | mixed | 1.570 | 12.5 | 0.124 | 0.944 | 0.862 | 1.8 | 2.1 |
| fa-fa_Latn/BGN | nat-fa | UTF-8 | 1.015 | 8.2 | 0.073 | 0.257 | 0.190 | 5.3 | 8.7 |
| Fullwidth-Halfwidth | nat-ja | UTF-8 | 0.222 | 0.3 | 0.040 | 0.076 | 0.050 | 4.4 |  |
| Geor-Latn | gen-Latn-Geor-from-nat-en | UTF-8 | 0.258 | 0.3 | 0.035 | 0.062 | 0.043 | 6.0 |  |
| Grek-Latn | nat-el | mixed | 1.823 | 8.6 | 0.095 | 1.010 | 0.355 | 5.1 | 7.0 |
| Grek-Latn/UNGEGN | nat-el | mixed | 1.196 | 8.9 | 0.114 | 1.086 | 0.397 | 3.0 | 4.2 |
| Gujarati-InterIndic | pool-Gujr | UTF-8 | 0.262 | 0.1 | 0.034 | 0.051 | 0.042 | 6.2 |  |
| Gujr-Arab | pool-Gujr | UTF-8 | 1.006 | 5.3 | 0.075 | 0.227 | 0.116 | 8.7 |  |
| Gujr-Beng | pool-Gujr | UTF-8 | 0.868 | 4.8 | 0.065 | 0.265 | 0.118 | 7.3 |  |
| Gujr-Deva | pool-Gujr | UTF-8 | 0.887 | 4.9 | 0.063 | 0.190 | 0.096 | 9.2 |  |
| Gujr-Guru | pool-Gujr | UTF-8 | 0.859 | 4.7 | 0.063 | 0.217 | 0.104 | 8.3 |  |
| Gujr-Knda | pool-Gujr | UTF-8 | 0.858 | 5.2 | 0.063 | 0.184 | 0.096 | 9.0 |  |
| Gujr-Latn | pool-Gujr | UTF-8 | 1.274 | 5.6 | 0.086 | 0.565 | 0.212 | 6.0 | 10.2 |
| Gujr-Mlym | pool-Gujr | UTF-8 | 0.876 | 4.8 | 0.062 | 0.239 | 0.110 | 8.0 |  |
| Gujr-Orya | pool-Gujr | UTF-8 | 0.860 | 4.8 | 0.065 | 0.233 | 0.110 | 7.8 |  |
| Gujr-Taml | pool-Gujr | UTF-8 | 0.877 | 4.9 | 0.062 | 0.248 | 0.112 | 7.8 |  |
| Gujr-Telu | pool-Gujr | UTF-8 | 0.860 | 4.9 | 0.063 | 0.186 | 0.096 | 9.0 |  |
| Gujr-ur | pool-Gujr | UTF-8 | 0.872 | 4.8 | 0.063 | 0.189 | 0.098 | 8.9 |  |
| Gurmukhi-InterIndic | pool-Guru | UTF-8 | 0.264 | 0.2 | 0.032 | 0.057 | 0.040 | 6.6 |  |
| Guru-Arab | pool-Guru | UTF-8 | 0.961 | 5.7 | 0.072 | 0.240 | 0.118 | 8.2 |  |
| Guru-Beng | pool-Guru | UTF-8 | 0.861 | 4.9 | 0.063 | 0.261 | 0.116 | 7.4 |  |
| Guru-Deva | pool-Guru | UTF-8 | 0.885 | 5.0 | 0.060 | 0.198 | 0.097 | 9.1 |  |
| Guru-Gujr | pool-Guru | UTF-8 | 0.849 | 4.7 | 0.063 | 0.191 | 0.098 | 8.7 |  |
| Guru-Knda | pool-Guru | UTF-8 | 0.848 | 4.7 | 0.060 | 0.199 | 0.097 | 8.7 |  |
| Guru-Latn | pool-Guru | UTF-8 | 1.290 | 5.3 | 0.084 | 0.522 | 0.199 | 6.5 | 11.3 |
| Guru-Mlym | pool-Guru | UTF-8 | 0.860 | 5.0 | 0.060 | 0.228 | 0.105 | 8.2 |  |
| Guru-Orya | pool-Guru | UTF-8 | 0.854 | 4.7 | 0.063 | 0.228 | 0.107 | 8.0 |  |
| Guru-Taml | pool-Guru | UTF-8 | 0.864 | 4.8 | 0.060 | 0.230 | 0.105 | 8.2 |  |
| Guru-Telu | pool-Guru | UTF-8 | 0.843 | 4.9 | 0.060 | 0.191 | 0.096 | 8.8 |  |
| Guru-ur | pool-Guru | UTF-8 | 0.846 | 5.3 | 0.061 | 0.202 | 0.099 | 8.5 |  |
| gz_Ethi-Sarb | pool-gz_Ethi | UTF-8 | 0.552 | 0.6 | 0.038 | 0.146 | 0.067 | 8.2 |  |
| ha-ha_NE | nat-en | UTF-8 | 0.220 | 4.2 | 0.055 | 0.097 | 0.070 | 3.1 |  |
| Halfwidth-Fullwidth | nat-ja | UTF-8 | 0.262 | 0.5 | 0.035 | 0.080 | 0.049 | 5.4 |  |
| Han-Latin/Names | nat-zh | mixed | 36.819 | 35.8 | 1.199 | 2.220 | 1.520 | 24.2 |  |
| Han-Spacedhan | nat-zh | mixed | 1.257 | 5.3 | 0.083 | 0.283 | 0.142 | 8.9 |  |
| Hang-Latn | nat-ko | mixed | 1.928 | 7.1 | 0.098 | 1.437 | 0.870 | 2.2 | 2.5 |
| Hani-Latn | nat-zh | mixed | 34.760 | 66.5 | 1.457 | 2.132 | 1.715 | 20.3 |  |
| Hans-Hant | nat-zh | UTF-8 | 1.664 | 22.8 | 0.214 | 1.138 | 0.478 | 3.5 | 6.3 |
| Hant-Hans | nat-zh | UTF-8 | 1.725 | 30.5 | 0.255 | 1.104 | 0.500 | 3.4 |  |
| Hant-Latn | nat-zh | mixed | 34.839 | 65.0 | 1.481 | 2.237 | 1.757 | 19.8 |  |
| he-he_Latn/BGN | pool-he | UTF-8 | 0.652 | 0.5 | 0.035 | 0.112 | 0.056 | 11.7 |  |
| Hebr-Latn | gen-Latn-Hebr-from-nat-en | UTF-8 | 0.980 | 5.9 | 0.068 | 0.296 | 0.130 | 7.5 |  |
| Hex-Any | gen-Any-Hex%Java-from-nat-mix1 | UTF-8 | 0.209 | 0.5 | 0.026 | 0.084 | 0.051 | 4.1 |  |
| Hex-Any/C | gen-Any-Hex%C-from-nat-mix1 | UTF-8 | 0.199 | 0.2 | 0.026 | 0.047 | 0.032 | 6.1 |  |
| Hex-Any/Java | gen-Any-Hex%Java-from-nat-mix1 | UTF-8 | 0.198 | 0.2 | 0.025 | 0.045 | 0.032 | 6.2 |  |
| Hex-Any/Perl | gen-Any-Hex%Perl-from-nat-mix1 | UTF-8 | 0.201 | 0.2 | 0.026 | 0.054 | 0.034 | 5.9 |  |
| Hex-Any/Unicode | gen-Any-Hex%Unicode-from-nat-mix1 | UTF-8 | 0.211 | 0.2 | 0.026 | 0.052 | 0.034 | 6.3 |  |
| Hex-Any/XML | gen-Any-Hex%XML-from-nat-mix1 | UTF-8 | 0.200 | 0.2 | 0.026 | 0.054 | 0.034 | 5.9 |  |
| Hex-Any/XML10 | gen-Any-Hex%XML10-from-nat-mix1 | UTF-8 | 0.203 | 0.2 | 0.026 | 0.065 | 0.040 | 5.0 |  |
| Hira-Kana | nat-ja | UTF-8 | 0.664 | 7.1 | 0.074 | 0.263 | 0.134 | 5.0 |  |
| Hira-Latn | nat-ja | mixed | 1.364 | 12.5 | 0.105 | 0.708 | 0.317 | 4.3 | 6.4 |
| hy-am | pool-hy | UTF-8 | 4.413 | 7.9 | 0.240 | 0.952 | 0.498 | 8.9 | 17.1 |
| hy-ar | pool-hy | UTF-8 | 3.639 | 6.2 | 0.365 | 0.665 | 0.455 | 8.0 |  |
| hy-chr | pool-hy | UTF-8 | 2.605 | 6.2 | 0.197 | 0.565 | 0.314 | 8.3 |  |
| hy-fa | pool-hy | UTF-8 | 2.174 | 6.0 | 0.134 | 0.460 | 0.237 | 9.2 |  |
| hy-hy_FONIPA | pool-hy | UTF-8 | 0.429 | 1.2 | 0.050 | 0.178 | 0.084 | 5.1 |  |
| hy-hy_Latn/BGN | pool-hy | UTF-8 | 0.836 | 5.0 | 0.090 | 0.304 | 0.151 | 5.5 |  |
| hy_AREVMDA-am | pool-hy_AREVMDA | UTF-8 | 4.366 | 8.6 | 0.289 | 0.979 | 0.863 | 5.1 | 7.6 |
| hy_AREVMDA-ar | pool-hy_AREVMDA | UTF-8 | 4.027 | 7.0 | 0.411 | 0.726 | 0.593 | 6.8 |  |
| hy_AREVMDA-chr | pool-hy_AREVMDA | UTF-8 | 2.949 | 6.8 | 0.244 | 0.633 | 0.505 | 5.8 | 11.4 |
| hy_AREVMDA-fa | pool-hy_AREVMDA | UTF-8 | 2.427 | 6.9 | 0.185 | 0.520 | 0.390 | 6.2 | 11.8 |
| hy_AREVMDA-hy_AREVMDA_FONIPA | pool-hy_AREVMDA | UTF-8 | 0.673 | 1.6 | 0.101 | 0.260 | 0.143 | 4.7 |  |
| ia-am | pool-ia | UTF-8 | 9.226 | 7.9 | 0.245 | 1.223 | 0.580 | 15.9 | 27.8 |
| ia-ar | pool-ia | UTF-8 | 7.229 | 6.3 | 0.368 | 0.760 | 0.485 | 14.9 |  |
| ia-chr | pool-ia | UTF-8 | 5.277 | 5.8 | 0.201 | 0.679 | 0.349 | 15.1 |  |
| ia-fa | pool-ia | UTF-8 | 4.740 | 5.9 | 0.139 | 0.574 | 0.271 | 17.5 |  |
| ia-ia_FONIPA | pool-ia | UTF-8 | 1.579 | 4.2 | 0.073 | 0.188 | 0.107 | 14.8 |  |
| InterIndic-Arabic | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.389 | 1.0 | 0.042 | 0.149 | 0.071 | 5.5 |  |
| InterIndic-Bengali | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.269 | 0.3 | 0.036 | 0.068 | 0.046 | 5.9 |  |
| InterIndic-Devanagari | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.300 | 0.3 | 0.034 | 0.066 | 0.043 | 7.0 |  |
| InterIndic-Gujarati | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.258 | 0.3 | 0.036 | 0.058 | 0.045 | 5.8 |  |
| InterIndic-Gurmukhi | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.274 | 0.4 | 0.034 | 0.072 | 0.045 | 6.1 |  |
| InterIndic-Kannada | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.278 | 0.3 | 0.033 | 0.061 | 0.042 | 6.7 |  |
| InterIndic-Latin | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.579 | 1.6 | 0.053 | 0.217 | 0.096 | 6.0 |  |
| InterIndic-Malayalam | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.275 | 0.3 | 0.033 | 0.064 | 0.043 | 6.5 |  |
| InterIndic-Oriya | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.268 | 0.3 | 0.037 | 0.059 | 0.044 | 6.0 |  |
| InterIndic-Tamil | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.273 | 0.4 | 0.033 | 0.071 | 0.044 | 6.2 |  |
| InterIndic-Telugu | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.275 | 0.3 | 0.033 | 0.064 | 0.042 | 6.5 |  |
| InterIndic-ur | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.290 | 0.5 | 0.034 | 0.107 | 0.054 | 5.4 |  |
| it-am | pool-it | UTF-8 | 2.810 | 6.4 | 0.119 | 0.554 | 0.327 | 8.6 | 13.5 |
| it-ja | pool-it | UTF-8 | 2.902 | 8.8 | 0.126 | 0.690 | 0.411 | 7.1 | 10.2 |
| ja_Hrkt-ja_Latn/BGN | nat-ja | UTF-8 | 0.568 | 5.1 | 0.070 | 0.217 | 0.111 | 5.1 |  |
| ja_Latn-ko | pool-ja_Latn | UTF-8 | 2.256 | 5.7 | 0.083 | 0.845 | 0.588 | 3.8 | 4.5 |
| ja_Latn-ru | pool-ja_Latn | UTF-8 | 1.886 | 5.5 | 0.078 | 0.353 | 0.269 | 7.0 | 9.8 |
| Jamo-Latn | gen-Any-NFD-from-nat-ko | mixed | 0.946 | 6.4 | 0.094 | 0.622 | 0.467 | 2.0 | 2.5 |
| Jpan-Latn | nat-ja | mixed | – | 52.9 | 0.725 | 2.227 | 1.458 |  |  |
| ka-ka_Latn/BGN | pool-ka | UTF-8 | 0.440 | 4.7 | 0.055 | 0.127 | 0.078 | 5.6 |  |
| ka-ka_Latn/BGN_1981 | pool-ka | UTF-8 | 0.447 | 0.3 | 0.033 | 0.070 | 0.043 | 10.4 |  |
| Kana-Hira | nat-ja | UTF-8 | 0.589 | 7.1 | 0.073 | 0.286 | 0.141 | 4.2 |  |
| Kana-Latn | nat-ja | mixed | 0.378 | 6.6 | 0.078 | 0.411 | 0.186 | 2.0 | 3.5 |
| Kannada-InterIndic | pool-Knda | UTF-8 | 0.253 | 0.3 | 0.032 | 0.059 | 0.040 | 6.3 |  |
| Khmr-Latn/UNGEGN | nat-en | UTF-8 | – | 0.8 | 0.036 | 0.093 | 0.056 |  |  |
| kk-am | pool-kk | UTF-8 | 5.218 | 7.8 | 0.241 | 1.122 | 0.507 | 10.3 | 19.6 |
| kk-ar | pool-kk | UTF-8 | 4.092 | 6.2 | 0.363 | 0.715 | 0.464 | 8.8 |  |
| kk-chr | pool-kk | UTF-8 | 3.055 | 6.0 | 0.199 | 0.609 | 0.317 | 9.6 |  |
| kk-fa | pool-kk | UTF-8 | 2.630 | 6.0 | 0.136 | 0.514 | 0.242 | 10.9 |  |
| kk-kk_FONIPA | pool-kk | UTF-8 | 0.668 | 4.2 | 0.071 | 0.172 | 0.100 | 6.7 |  |
| kk-kk_Latn/BGN | pool-kk | UTF-8 | 0.719 | 0.8 | 0.038 | 0.135 | 0.064 | 11.2 |  |
| Knda-Arab | pool-Knda | UTF-8 | 1.056 | 5.5 | 0.074 | 0.268 | 0.126 | 8.4 |  |
| Knda-Beng | pool-Knda | UTF-8 | 0.941 | 4.4 | 0.064 | 0.318 | 0.131 | 7.2 | 14.0 |
| Knda-Deva | pool-Knda | UTF-8 | 0.946 | 4.9 | 0.061 | 0.245 | 0.110 | 8.6 |  |
| Knda-Gujr | pool-Knda | UTF-8 | 0.922 | 5.0 | 0.065 | 0.236 | 0.109 | 8.4 |  |
| Knda-Guru | pool-Knda | UTF-8 | 0.932 | 4.9 | 0.062 | 0.277 | 0.118 | 7.9 |  |
| Knda-Latn | pool-Knda | UTF-8 | 1.318 | 5.8 | 0.085 | 0.585 | 0.216 | 6.1 | 10.1 |
| Knda-Mlym | pool-Knda | UTF-8 | 0.946 | 4.8 | 0.061 | 0.292 | 0.122 | 7.8 |  |
| Knda-Orya | pool-Knda | UTF-8 | 0.926 | 4.7 | 0.064 | 0.286 | 0.122 | 7.6 |  |
| Knda-Taml | pool-Knda | UTF-8 | 0.938 | 5.1 | 0.061 | 0.299 | 0.123 | 7.6 | 15.0 |
| Knda-Telu | pool-Knda | UTF-8 | 0.925 | 4.9 | 0.061 | 0.241 | 0.109 | 8.5 |  |
| Knda-ur | pool-Knda | UTF-8 | 0.945 | 5.3 | 0.061 | 0.228 | 0.107 | 8.8 |  |
| ko-ko_Latn/BGN | nat-ko | UTF-8 | 0.128 | 1.2 | 0.057 | 0.102 | 0.070 | 1.8 |  |
| ky-am | pool-ky | UTF-8 | 5.096 | 8.0 | 0.244 | 1.012 | 0.549 | 9.3 | 16.8 |
| ky-ar | pool-ky | UTF-8 | 3.983 | 6.5 | 0.366 | 0.759 | 0.496 | 8.0 |  |
| ky-chr | pool-ky | UTF-8 | 2.921 | 6.0 | 0.200 | 0.642 | 0.347 | 8.4 |  |
| ky-fa | pool-ky | UTF-8 | 2.643 | 6.1 | 0.137 | 0.558 | 0.280 | 9.5 | 18.6 |
| ky-ky_FONIPA | pool-ky | UTF-8 | 0.822 | 4.4 | 0.073 | 0.287 | 0.151 | 5.4 | 10.5 |
| ky-ky_Latn/BGN | pool-ky | UTF-8 | 0.683 | 0.7 | 0.037 | 0.120 | 0.060 | 11.4 |  |
| la-la_FONIPA | nat-en | UTF-8 | 2.029 | 5.1 | 0.076 | 0.246 | 0.127 | 16.0 |  |
| Laoo-Latn/UNGEGN | nat-en | UTF-8 | – | 0.6 | 0.034 | 0.066 | 0.044 |  |  |
| Latin-ASCII | nat-en | UTF-8 | 2.817 | 6.7 | 0.083 | 0.167 | 0.111 | 25.3 |  |
| Latin-ConjoiningJamo | nat-en | UTF-8 | 2.901 | 6.0 | 0.051 | 0.578 | 0.450 | 6.4 | 7.3 |
| Latin-InterIndic | nat-en | UTF-8 | 4.099 | 3.4 | 0.136 | 0.981 | 0.438 | 9.4 | 13.6 |
| Latin-NumericPinyin | nat-en | UTF-8 | 1.021 | 5.7 | 0.067 | 0.198 | 0.126 | 8.1 |  |
| Latin-ThaiLogical | nat-en | mixed | 1.318 | 1.9 | 0.056 | 0.425 | 0.160 | 8.2 | 12.6 |
| Latin-ug | nat-en | UTF-8 | 2.283 | 52.7 | 0.118 | 1.190 | 1.077 | 2.1 | 2.4 |
| Latn-Arab | nat-en | mixed | 2.160 | 6.2 | 0.076 | 0.678 | 0.236 | 9.2 | 13.5 |
| Latn-Armn | nat-en | UTF-8 | 1.610 | 4.9 | 0.061 | 0.199 | 0.106 | 15.2 |  |
| Latn-Beng | nat-en | UTF-8 | 6.251 | 8.8 | 0.187 | 1.744 | 0.647 | 9.7 | 13.6 |
| Latn-Bopo | nat-en | UTF-8 | 6.101 | 8.2 | 0.124 | 0.694 | 0.426 | 14.3 | 20.2 |
| Latn-Cans | nat-en | UTF-8 | 1.479 | 0.7 | 0.037 | 0.158 | 0.069 | 21.3 |  |
| Latn-Cyrl | nat-en | UTF-8 | 1.854 | 7.9 | 0.091 | 0.343 | 0.166 | 11.1 |  |
| Latn-Deva | nat-en | UTF-8 | 6.135 | 8.3 | 0.183 | 1.611 | 0.619 | 9.9 | 14.1 |
| Latn-Ethi | nat-en | UTF-8 | 1.843 | 4.2 | 0.062 | 0.288 | 0.128 | 14.4 | 28.3 |
| Latn-Ethi/Aethiopi | nat-en | UTF-8 | 1.908 | 4.1 | 0.061 | 0.304 | 0.132 | 14.5 | 27.1 |
| Latn-Ethi/ALALOC | nat-en | UTF-8 | 1.788 | 4.2 | 0.061 | 0.250 | 0.113 | 15.8 |  |
| Latn-Ethi/Beta_Metsehaf | nat-en | UTF-8 | 1.847 | 4.2 | 0.060 | 0.286 | 0.126 | 14.6 | 28.2 |
| Latn-Ethi/IES_JES_1964 | nat-en | UTF-8 | 1.909 | 4.3 | 0.061 | 0.314 | 0.134 | 14.2 | 26.2 |
| Latn-Ethi/Lambdin | nat-en | UTF-8 | 1.871 | 4.4 | 0.061 | 0.287 | 0.126 | 14.8 | 28.5 |
| Latn-Ethi/SERA | nat-en | UTF-8 | 1.308 | 1.0 | 0.053 | 0.411 | 0.148 | 8.8 | 13.8 |
| Latn-Ethi/Williamson | nat-en | UTF-8 | 1.360 | 0.9 | 0.037 | 0.144 | 0.065 | 20.8 |  |
| Latn-Geor | nat-en | UTF-8 | 0.681 | 0.3 | 0.032 | 0.124 | 0.059 | 11.5 |  |
| Latn-Grek | nat-en | mixed | 3.360 | 9.2 | 0.233 | 1.882 | 0.720 | 4.7 | 6.9 |
| Latn-Grek/UNGEGN | nat-en | mixed | 2.908 | 12.1 | 0.101 | 1.254 | 0.412 | 7.1 | 9.4 |
| Latn-Gujr | nat-en | UTF-8 | 6.146 | 7.6 | 0.187 | 1.605 | 0.618 | 9.9 | 14.2 |
| Latn-Guru | nat-en | UTF-8 | 6.147 | 8.2 | 0.185 | 1.669 | 0.634 | 9.7 | 13.7 |
| Latn-Hang | nat-en | UTF-8 | 4.115 | 9.7 | 0.092 | 1.239 | 0.505 | 8.1 | 10.0 |
| Latn-Hebr | nat-en | UTF-8 | 2.254 | 8.2 | 0.099 | 0.723 | 0.266 | 8.5 | 13.5 |
| Latn-Hira | nat-en | mixed | 5.402 | 15.5 | 0.131 | 1.576 | 0.575 | 9.4 | 12.2 |
| Latn-Jamo | nat-en | UTF-8 | 3.974 | 10.1 | 0.092 | 0.785 | 0.505 | 7.9 | 9.6 |
| Latn-Kana | nat-en | mixed | 3.121 | 7.9 | 0.096 | 0.758 | 0.291 | 10.7 | 16.0 |
| Latn-Knda | nat-en | UTF-8 | 6.143 | 7.8 | 0.183 | 1.595 | 0.614 | 10.0 | 14.2 |
| Latn-Mlym | nat-en | UTF-8 | 6.129 | 8.1 | 0.184 | 1.595 | 0.630 | 9.7 | 13.8 |
| Latn-Orya | nat-en | UTF-8 | 6.182 | 7.9 | 0.187 | 1.607 | 0.629 | 9.8 | 14.0 |
| Latn-Syrc | nat-en | UTF-8 | 0.604 | 0.3 | 0.032 | 0.081 | 0.046 | 13.1 |  |
| Latn-Taml | nat-en | UTF-8 | 6.176 | 8.0 | 0.183 | 1.601 | 0.620 | 10.0 | 14.2 |
| Latn-Telu | nat-en | UTF-8 | 6.099 | 7.7 | 0.184 | 1.598 | 0.636 | 9.6 | 13.5 |
| Latn-Thaa | nat-en | UTF-8 | 1.851 | 2.3 | 0.051 | 0.354 | 0.154 | 12.0 | 18.0 |
| Latn-Thai | nat-en | mixed | 3.461 | 8.0 | 0.086 | 0.729 | 0.274 | 12.6 | 18.4 |
| lt-Lower | nat-en | UTF-8 | 1.132 | 5.3 | 0.075 | 0.151 | 0.101 | 11.2 |  |
| lt-Title | nat-en | UTF-8 | 5.589 | 24.2 | 0.412 | 0.934 | 0.650 | 8.6 |  |
| lt-Upper | nat-en | UTF-8 | 1.537 | 4.4 | 0.070 | 0.131 | 0.090 | 17.0 |  |
| Malayalam-InterIndic | pool-Mlym | UTF-8 | 0.268 | 0.2 | 0.036 | 0.061 | 0.043 | 6.2 |  |
| mk-mk_Latn/BGN | pool-mk | UTF-8 | 0.706 | 0.5 | 0.038 | 0.122 | 0.061 | 11.6 |  |
| Mlym-Arab | pool-Mlym | UTF-8 | 1.037 | 5.7 | 0.078 | 0.254 | 0.124 | 8.4 |  |
| Mlym-Beng | pool-Mlym | UTF-8 | 0.905 | 4.9 | 0.066 | 0.290 | 0.125 | 7.2 |  |
| Mlym-Deva | pool-Mlym | UTF-8 | 0.923 | 5.0 | 0.064 | 0.221 | 0.106 | 8.7 |  |
| Mlym-Gujr | pool-Mlym | UTF-8 | 0.880 | 5.4 | 0.066 | 0.222 | 0.108 | 8.1 |  |
| Mlym-Guru | pool-Mlym | UTF-8 | 0.896 | 5.2 | 0.064 | 0.261 | 0.117 | 7.7 |  |
| Mlym-Knda | pool-Mlym | UTF-8 | 0.891 | 5.0 | 0.064 | 0.217 | 0.105 | 8.5 |  |
| Mlym-Latn | pool-Mlym | UTF-8 | 1.306 | 5.7 | 0.087 | 0.587 | 0.220 | 5.9 | 9.9 |
| Mlym-Orya | pool-Mlym | UTF-8 | 0.904 | 5.7 | 0.066 | 0.291 | 0.126 | 7.2 |  |
| Mlym-Taml | pool-Mlym | UTF-8 | 0.920 | 5.1 | 0.063 | 0.289 | 0.124 | 7.4 |  |
| Mlym-Telu | pool-Mlym | UTF-8 | 0.891 | 5.7 | 0.064 | 0.215 | 0.104 | 8.5 |  |
| Mlym-ur | pool-Mlym | UTF-8 | 0.911 | 5.2 | 0.064 | 0.211 | 0.105 | 8.7 |  |
| mn-mn_Latn/BGN | pool-mn | UTF-8 | 0.689 | 5.4 | 0.056 | 0.125 | 0.105 | 6.5 |  |
| mn-mn_Latn/MNS | pool-mn | UTF-8 | 0.373 | 0.5 | 0.043 | 0.109 | 0.061 | 6.1 |  |
| my-am | pool-my | mixed | 4.801 | 8.8 | 0.257 | 1.225 | 0.549 | 8.8 | 16.4 |
| my-ar | pool-my | mixed | 4.814 | 6.8 | 0.381 | 1.040 | 0.591 | 8.1 |  |
| my-chr | pool-my | mixed | 3.542 | 6.5 | 0.211 | 1.010 | 0.443 | 8.0 | 15.2 |
| my-fa | pool-my | mixed | 3.455 | 6.6 | 0.149 | 0.820 | 0.367 | 9.4 | 15.8 |
| my-my_FONIPA | pool-my | mixed | 1.993 | 5.4 | 0.086 | 0.793 | 0.293 | 6.8 | 9.6 |
| my-my_Latn | pool-my | mixed | 2.875 | 12.6 | 0.144 | 0.898 | 0.345 | 8.3 | 14.5 |
| my-Zawgyi | pool-my | mixed | 2.445 | 14.8 | 0.129 | 1.688 | 0.627 | 3.9 | 4.9 |
| Name-Any | gen-Any-Name-from-nat-mix1 | UTF-8 | 2.649 | 0.6 | 0.056 | 0.257 | 0.157 | 16.9 | 25.8 |
| nl-Title | nat-de | UTF-8 | 0.342 | 1.4 | 0.058 | 0.227 | 0.113 | 3.0 |  |
| NumericPinyin-Latin | gen-Latin-NumericPinyin-from-gen-Han-Latin-from-nat-zh | UTF-8 | 2.563 | 6.9 | 0.107 | 0.914 | 0.374 | 6.8 | 9.6 |
| NumericPinyin-Pinyin | gen-Latin-NumericPinyin-from-gen-Han-Latin-from-nat-zh | UTF-8 | 0.239 | 0.3 | 0.035 | 0.069 | 0.045 | 5.4 |  |
| nv-nv_FONIPA | pool-nv | UTF-8 | 1.105 | 4.6 | 0.077 | 0.316 | 0.147 | 7.5 |  |
| Oriya-InterIndic | pool-Orya | UTF-8 | 0.274 | 0.3 | 0.032 | 0.052 | 0.040 | 6.8 |  |
| Orya-Arab | pool-Orya | UTF-8 | 1.005 | 5.6 | 0.073 | 0.262 | 0.123 | 8.2 |  |
| Orya-Beng | pool-Orya | UTF-8 | 0.896 | 5.0 | 0.064 | 0.316 | 0.130 | 6.9 | 13.4 |
| Orya-Deva | pool-Orya | UTF-8 | 0.913 | 5.4 | 0.060 | 0.256 | 0.114 | 8.0 |  |
| Orya-Gujr | pool-Orya | UTF-8 | 0.886 | 5.0 | 0.063 | 0.254 | 0.114 | 7.8 |  |
| Orya-Guru | pool-Orya | UTF-8 | 0.892 | 5.3 | 0.061 | 0.286 | 0.121 | 7.4 |  |
| Orya-Knda | pool-Orya | UTF-8 | 0.883 | 5.3 | 0.061 | 0.250 | 0.111 | 8.0 |  |
| Orya-Latn | pool-Orya | UTF-8 | 1.229 | 5.8 | 0.084 | 0.546 | 0.205 | 6.0 | 10.2 |
| Orya-Mlym | pool-Orya | UTF-8 | 0.890 | 5.6 | 0.060 | 0.283 | 0.119 | 7.5 |  |
| Orya-Taml | pool-Orya | UTF-8 | 0.904 | 5.2 | 0.060 | 0.285 | 0.120 | 7.6 |  |
| Orya-Telu | pool-Orya | UTF-8 | 0.892 | 5.7 | 0.060 | 0.248 | 0.111 | 8.1 |  |
| Orya-ur | pool-Orya | UTF-8 | 0.893 | 5.0 | 0.062 | 0.225 | 0.105 | 8.5 |  |
| Pinyin-NumericPinyin | gen-Han-Latin-from-nat-zh | UTF-8 | 0.147 | 0.2 | 0.033 | 0.048 | 0.041 | 3.6 |  |
| pl-am | pool-pl | UTF-8 | 8.830 | 8.0 | 0.252 | 1.404 | 0.634 | 13.9 | 22.9 |
| pl-ar | pool-pl | UTF-8 | 7.281 | 6.2 | 0.374 | 0.864 | 0.560 | 13.0 |  |
| pl-chr | pool-pl | UTF-8 | 5.262 | 5.9 | 0.201 | 0.785 | 0.376 | 14.0 |  |
| pl-fa | pool-pl | UTF-8 | 4.719 | 5.8 | 0.141 | 0.661 | 0.353 | 13.4 | 22.2 |
| pl-ja | pool-pl | UTF-8 | 3.167 | 4.7 | 0.082 | 0.508 | 0.203 | 15.6 | 26.2 |
| pl-pl_FONIPA | pool-pl | UTF-8 | 1.687 | 4.2 | 0.075 | 0.255 | 0.125 | 13.5 |  |
| pl_FONIPA-ja | pool-pl_FONIPA | UTF-8 | 1.286 | 1.5 | 0.041 | 0.249 | 0.097 | 13.2 | 23.0 |
| ps-ps_Latn/BGN | nat-ar | UTF-8 | 0.790 | 1.5 | 0.055 | 0.189 | 0.090 | 8.7 |  |
| Publishing-Any | nat-en | UTF-8 | 0.179 | 0.3 | 0.036 | 0.056 | 0.044 | 4.1 |  |
| rm_SURSILV-am | pool-rm_SURSILV | UTF-8 | 8.560 | 7.6 | 0.252 | 1.578 | 0.637 | 13.4 | 21.9 |
| rm_SURSILV-ar | pool-rm_SURSILV | UTF-8 | 6.995 | 6.1 | 0.368 | 0.906 | 0.513 | 13.6 |  |
| rm_SURSILV-chr | pool-rm_SURSILV | UTF-8 | 4.942 | 6.6 | 0.201 | 0.838 | 0.382 | 12.9 |  |
| rm_SURSILV-fa | pool-rm_SURSILV | UTF-8 | 4.386 | 6.1 | 0.140 | 0.710 | 0.298 | 14.7 | 27.5 |
| rm_SURSILV-rm_FONIPA_SURSILV | pool-rm_SURSILV | UTF-8 | 1.344 | 0.9 | 0.054 | 0.252 | 0.107 | 12.6 |  |
| ro-am | pool-ro | UTF-8 | 8.935 | 8.3 | 0.269 | 1.497 | 0.652 | 13.7 | 22.9 |
| ro-ar | pool-ro | UTF-8 | 7.805 | 6.1 | 0.382 | 0.985 | 0.620 | 12.6 |  |
| ro-chr | pool-ro | UTF-8 | 5.671 | 5.7 | 0.216 | 0.922 | 0.428 | 13.3 |  |
| ro-fa | pool-ro | UTF-8 | 5.190 | 5.9 | 0.154 | 0.788 | 0.411 | 12.6 | 20.1 |
| ro-ja | pool-ro | UTF-8 | 3.124 | 4.7 | 0.094 | 0.605 | 0.241 | 13.0 | 21.3 |
| ro-ro_FONIPA | pool-ro | UTF-8 | 2.058 | 4.5 | 0.089 | 0.379 | 0.204 | 10.1 | 17.8 |
| ro_FONIPA-ja | pool-ro_FONIPA | UTF-8 | 1.096 | 0.9 | 0.037 | 0.250 | 0.094 | 11.7 | 19.5 |
| ru-ja | nat-ru | UTF-8 | 1.517 | 4.6 | 0.083 | 0.348 | 0.161 | 9.4 |  |
| ru-ru_Latn/BGN | nat-ru | mixed | 0.730 | 6.2 | 0.091 | 0.344 | 0.163 | 4.5 |  |
| ru-zh | nat-ru | UTF-8 | 2.495 | 5.0 | 0.112 | 0.438 | 0.212 | 11.8 |  |
| ru_Latn-ru/BGN | pool-ru_Latn | UTF-8 | 1.306 | 4.3 | 0.073 | 0.327 | 0.146 | 9.0 |  |
| Sarb-gz_Ethi | nat-en | UTF-8 | 0.137 | 0.4 | 0.037 | 0.074 | 0.048 | 2.9 |  |
| sat-am | pool-sat | UTF-8 | 3.147 | 7.7 | 0.245 | 0.721 | 0.622 | 5.1 | 8.3 |
| sat-ar | pool-sat | UTF-8 | 2.710 | 6.0 | 0.364 | 0.593 | 0.441 | 6.1 |  |
| sat-chr | pool-sat | UTF-8 | 1.990 | 6.0 | 0.192 | 0.467 | 0.295 | 6.8 |  |
| sat-fa | pool-sat | UTF-8 | 1.728 | 5.8 | 0.131 | 0.367 | 0.214 | 8.1 |  |
| sat_Olck-sat_FONIPA | pool-sat_Olck | UTF-8 | 0.597 | 0.8 | 0.044 | 0.159 | 0.074 | 8.1 |  |
| sgw_Ethi-Ethi/Gurage_2013 | pool-sgw_Ethi | UTF-8 | 0.173 | 0.2 | 0.033 | 0.076 | 0.046 | 3.8 |  |
| si-am | pool-si | UTF-8 | 4.508 | 8.6 | 0.304 | 0.998 | 0.509 | 8.9 |  |
| si-ar | pool-si | UTF-8 | 4.076 | 6.9 | 0.433 | 0.800 | 0.534 | 7.6 |  |
| si-chr | pool-si | UTF-8 | 3.286 | 6.7 | 0.254 | 0.694 | 0.380 | 8.6 |  |
| si-fa | pool-si | UTF-8 | 2.989 | 6.8 | 0.195 | 0.603 | 0.305 | 9.8 |  |
| si-si_FONIPA | pool-si | UTF-8 | 1.563 | 1.7 | 0.098 | 0.336 | 0.163 | 9.6 |  |
| si-si_Latn | pool-si | UTF-8 | 0.996 | 5.6 | 0.072 | 0.383 | 0.158 | 6.3 | 11.4 |
| Sinh-Latn/UNGEGN | nat-en | UTF-8 | – | 3.7 | 0.041 | 0.073 | 0.050 |  |  |
| sk-am | pool-sk | UTF-8 | 9.365 | 8.1 | 0.249 | 1.496 | 0.649 | 14.4 | 23.2 |
| sk-ar | pool-sk | UTF-8 | 6.988 | 6.0 | 0.367 | 0.860 | 0.508 | 13.8 |  |
| sk-chr | pool-sk | UTF-8 | 5.258 | 6.0 | 0.203 | 0.811 | 0.383 | 13.7 |  |
| sk-fa | pool-sk | UTF-8 | 4.623 | 5.7 | 0.139 | 0.669 | 0.295 | 15.7 | 29.4 |
| sk-ja | pool-sk | UTF-8 | 3.343 | 4.6 | 0.079 | 0.521 | 0.203 | 16.5 | 26.9 |
| sk-sk_FONIPA | pool-sk | UTF-8 | 1.588 | 4.2 | 0.074 | 0.262 | 0.127 | 12.5 |  |
| sk_FONIPA-ja | pool-sk_FONIPA | UTF-8 | 1.491 | 1.1 | 0.037 | 0.247 | 0.094 | 15.9 | 26.8 |
| Spacedhan-Han | gen-Han-Spacedhan-from-nat-zh | UTF-8 | 0.700 | 4.0 | 0.061 | 0.203 | 0.105 | 6.7 |  |
| sr-sr_Latn/BGN | pool-sr | UTF-8 | 0.702 | 0.4 | 0.037 | 0.095 | 0.053 | 13.3 |  |
| Syrc-Latn | gen-Latn-Syrc-from-nat-en | UTF-8 | 0.365 | 0.3 | 0.035 | 0.063 | 0.043 | 8.5 |  |
| ta-ta_FONIPA | pool-ta | UTF-8 | 0.833 | 4.0 | 0.066 | 0.293 | 0.126 | 6.6 |  |
| Tamil-InterIndic | pool-Taml | UTF-8 | 0.259 | 0.3 | 0.033 | 0.059 | 0.041 | 6.3 |  |
| Taml-Arab | pool-Taml | UTF-8 | 0.989 | 6.1 | 0.073 | 0.254 | 0.123 | 8.1 |  |
| Taml-Beng | pool-Taml | UTF-8 | 0.880 | 5.3 | 0.064 | 0.310 | 0.129 | 6.8 | 13.6 |
| Taml-Deva | pool-Taml | UTF-8 | 0.894 | 5.7 | 0.061 | 0.229 | 0.105 | 8.5 |  |
| Taml-Gujr | pool-Taml | UTF-8 | 0.861 | 5.5 | 0.064 | 0.236 | 0.110 | 7.9 |  |
| Taml-Guru | pool-Taml | UTF-8 | 0.871 | 5.6 | 0.061 | 0.272 | 0.118 | 7.4 |  |
| Taml-Knda | pool-Taml | UTF-8 | 0.864 | 5.8 | 0.061 | 0.227 | 0.105 | 8.2 |  |
| Taml-Latn | pool-Taml | UTF-8 | 1.247 | 6.5 | 0.084 | 0.590 | 0.216 | 5.8 | 9.4 |
| Taml-Mlym | pool-Taml | UTF-8 | 0.885 | 5.0 | 0.061 | 0.274 | 0.117 | 7.5 |  |
| Taml-Orya | pool-Taml | UTF-8 | 0.868 | 6.3 | 0.064 | 0.289 | 0.124 | 7.0 |  |
| Taml-Telu | pool-Taml | UTF-8 | 0.862 | 5.3 | 0.061 | 0.223 | 0.104 | 8.3 |  |
| Taml-ur | pool-Taml | UTF-8 | 0.873 | 6.0 | 0.062 | 0.216 | 0.103 | 8.5 |  |
| Telu-Arab | pool-Telu | UTF-8 | 1.032 | 6.0 | 0.075 | 0.245 | 0.120 | 8.6 |  |
| Telu-Beng | pool-Telu | UTF-8 | 0.900 | 5.6 | 0.064 | 0.294 | 0.125 | 7.2 |  |
| Telu-Deva | pool-Telu | UTF-8 | 0.910 | 5.3 | 0.061 | 0.216 | 0.102 | 8.9 |  |
| Telu-Gujr | pool-Telu | UTF-8 | 0.874 | 5.8 | 0.064 | 0.211 | 0.103 | 8.5 |  |
| Telu-Guru | pool-Telu | UTF-8 | 0.893 | 5.6 | 0.061 | 0.253 | 0.112 | 8.0 |  |
| Telu-Knda | pool-Telu | UTF-8 | 0.898 | 5.5 | 0.061 | 0.217 | 0.102 | 8.8 |  |
| Telu-Latn | pool-Telu | UTF-8 | 1.287 | 6.5 | 0.084 | 0.569 | 0.211 | 6.1 | 10.2 |
| Telu-Mlym | pool-Telu | UTF-8 | 0.903 | 5.7 | 0.061 | 0.264 | 0.115 | 7.9 |  |
| Telu-Orya | pool-Telu | UTF-8 | 0.889 | 5.4 | 0.064 | 0.262 | 0.116 | 7.6 |  |
| Telu-Taml | pool-Telu | UTF-8 | 0.905 | 5.3 | 0.061 | 0.272 | 0.117 | 7.7 |  |
| Telu-ur | pool-Telu | UTF-8 | 0.896 | 5.7 | 0.061 | 0.208 | 0.102 | 8.8 |  |
| Telugu-InterIndic | pool-Telu | UTF-8 | 0.267 | 0.3 | 0.032 | 0.057 | 0.041 | 6.5 |  |
| Thaa-Latn | gen-Latn-Thaa-from-nat-en | UTF-8 | 0.617 | 1.9 | 0.040 | 0.185 | 0.079 | 7.8 |  |
| Thai-Latn | nat-th | mixed | 1.270 | 6.4 | 0.075 | 0.800 | 0.274 | 4.6 | 6.4 |
| Thai-ThaiLogical | nat-th | mixed | 0.192 | 0.6 | 0.037 | 0.098 | 0.055 | 3.5 |  |
| Thai-ThaiSemi | nat-th | UTF-8 | 0.114 | 0.2 | 0.032 | 0.058 | 0.040 | 2.8 |  |
| ThaiLogical-Latin | gen-Thai-ThaiLogical-from-nat-th | UTF-8 | 0.282 | 0.3 | 0.036 | 0.078 | 0.048 | 5.9 |  |
| ThaiLogical-Thai | gen-Thai-ThaiLogical-from-nat-th | mixed | 0.402 | 0.7 | 0.035 | 0.106 | 0.055 | 7.3 |  |
| ThaiSemi-Thai | gen-Thai-ThaiSemi-from-nat-th | UTF-8 | 0.096 | 0.1 | 0.030 | 0.042 | 0.037 | 2.6 |  |
| tk_Cyrl-tk/BGN | pool-tk_Cyrl | UTF-8 | 0.660 | 1.8 | 0.052 | 0.134 | 0.085 | 7.8 |  |
| tlh-am | pool-tlh | UTF-8 | 9.917 | 7.0 | 0.233 | 1.798 | 0.692 | 14.3 | 21.4 |
| tlh-ar | pool-tlh | UTF-8 | 7.637 | 5.5 | 0.350 | 0.866 | 0.492 | 15.5 |  |
| tlh-chr | pool-tlh | UTF-8 | 5.745 | 5.3 | 0.185 | 0.829 | 0.365 | 15.8 |  |
| tlh-fa | pool-tlh | UTF-8 | 5.023 | 5.3 | 0.125 | 0.673 | 0.277 | 18.1 | 32.6 |
| tlh-tlh_FONIPA | pool-tlh | UTF-8 | 1.687 | 4.2 | 0.059 | 0.378 | 0.145 | 11.7 | 19.7 |
| tr-Lower | nat-tr | UTF-8 | 0.246 | 1.0 | 0.050 | 0.159 | 0.091 | 2.7 |  |
| tr-Title | nat-tr | UTF-8 | 4.590 | 20.4 | 0.345 | 0.742 | 0.541 | 8.5 |  |
| tr-Upper | nat-tr | UTF-8 | 0.689 | 0.5 | 0.042 | 0.100 | 0.059 | 11.7 |  |
| ug-Latin | pool-ug | UTF-8 | 1.201 | 4.2 | 0.067 | 0.185 | 0.102 | 11.7 |  |
| ug-ug_FONIPA | pool-ug | UTF-8 | 0.493 | 0.5 | 0.042 | 0.105 | 0.059 | 8.3 |  |
| uk-uk_Latn/BGN | pool-uk | UTF-8 | 0.687 | 5.6 | 0.058 | 0.144 | 0.084 | 8.2 |  |
| und_FONIPA-ar | pool-und_FONIPA | UTF-8 | 4.276 | 5.3 | 0.273 | 0.575 | 0.396 | 10.8 |  |
| und_FONIPA-chr | pool-und_FONIPA | UTF-8 | 2.686 | 5.2 | 0.176 | 0.519 | 0.294 | 9.1 |  |
| und_FONIPA-fa | pool-und_FONIPA | UTF-8 | 2.174 | 5.1 | 0.107 | 0.425 | 0.240 | 9.0 | 16.3 |
| und_FONIPA-und_FONXSAMP | pool-und_FONIPA | UTF-8 | 1.154 | 5.3 | 0.064 | 0.193 | 0.105 | 11.0 |  |
| und_FONXSAMP-und_FONIPA | pool-und_FONXSAMP | UTF-8 | 1.569 | 5.1 | 0.069 | 0.282 | 0.269 | 5.8 | 7.9 |
| uz_Cyrl-uz/BGN | pool-uz_Cyrl | UTF-8 | 0.789 | 1.2 | 0.046 | 0.130 | 0.068 | 11.5 |  |
| uz_Cyrl-uz_Latn | pool-uz_Cyrl | UTF-8 | 0.883 | 5.0 | 0.087 | 0.255 | 0.149 | 5.9 |  |
| uz_Latn-uz_Cyrl | nat-tr | UTF-8 | 1.526 | 4.8 | 0.067 | 0.382 | 0.159 | 9.6 | 16.4 |
| vec-vec_FONIPA | pool-vec | UTF-8 | 3.914 | 4.6 | 0.098 | 0.447 | 0.194 | 20.2 |  |
| xh-am | pool-xh | UTF-8 | 7.404 | 7.2 | 0.237 | 1.497 | 0.618 | 12.0 | 19.5 |
| xh-ar | pool-xh | UTF-8 | 6.231 | 5.6 | 0.357 | 0.829 | 0.491 | 12.7 |  |
| xh-chr | pool-xh | UTF-8 | 4.649 | 5.6 | 0.192 | 0.786 | 0.366 | 12.7 |  |
| xh-fa | pool-xh | UTF-8 | 3.963 | 5.3 | 0.132 | 0.630 | 0.273 | 14.5 | 28.0 |
| xh-xh_FONIPA | pool-xh | UTF-8 | 1.000 | 0.7 | 0.049 | 0.207 | 0.115 | 8.7 | 15.2 |
| yo-yo_BJ | nat-en | UTF-8 | 0.138 | 4.2 | 0.054 | 0.095 | 0.070 | 2.0 |  |
| Zawgyi-my | pool-Zawgyi | mixed | 3.665 | 20.3 | 0.106 | 1.249 | 0.469 | 7.8 | 10.1 |
| zh_Latn_PINYIN-ru | pool-zh_Latn_PINYIN | UTF-8 | 2.496 | 4.9 | 0.075 | 0.430 | 0.272 | 9.2 | 12.6 |
| zu-am | pool-zu | UTF-8 | 7.557 | 7.2 | 0.240 | 1.504 | 0.625 | 12.1 | 19.6 |
| zu-ar | pool-zu | UTF-8 | 6.358 | 5.7 | 0.363 | 0.806 | 0.489 | 13.0 |  |
| zu-chr | pool-zu | UTF-8 | 4.534 | 5.6 | 0.194 | 0.752 | 0.360 | 12.6 |  |
| zu-fa | pool-zu | UTF-8 | 3.967 | 5.5 | 0.133 | 0.609 | 0.271 | 14.7 | 28.9 |
| zu-zu_FONIPA | pool-zu | UTF-8 | 0.922 | 0.8 | 0.049 | 0.167 | 0.081 | 11.4 |  |
<!-- /comparison:table -->
