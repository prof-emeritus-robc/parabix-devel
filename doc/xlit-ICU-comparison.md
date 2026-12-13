# xlit compared with ICU

xlit against ICU's three implementations of the CLDR transforms, on every
transform, each on a 20 MB input in its source script: ICU4C and ICU4J,
applying the CLDR rules through their APIs, and ICU's `uconv` command,
applying ICU's own data. §3 compares the outputs of all four, §4 the speed
of xlit and uconv, with long lines in §4.1; §5 has the figures of each
transform. Measured 2026-12-11/12; §4.1 and the correction-loop note of §4,
2026-12-13.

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
  uconv on all 447 transforms: 8.3 times as fast (geometric mean), from
  1.07 times (ConjoiningJamo-Latin) to 25 times (Latin-ASCII); 396 are at
  least 5 times as fast, 151 at least 10 times. Run one after another, the
  447 take uconv 1079 s and xlit 107 s. With the start-up left out, where
  the run is long enough to tell (149 transforms), xlit is 13.7 times as
  fast: the speedup to expect on very large inputs, where the start-up
  becomes insignificant. Four threads are about twice as fast as one
  (geometric mean 1.97). Since the survey, faster correction loops have
  brought ConjoiningJamo-Latin, still the least, to 1.6 times (§4).
- **Long lines.** uconv takes each line as a text, and for transforms that
  change much of their text its time grows with about the square of the
  line length: Cyrl-Latn takes uconv 0.90 s on its 20 MB input and 265 s on
  the same text as one line, while xlit takes 0.17 s and 0.20 s. xlit's time
  does not depend on the line length (§4.1).
- **Start-up.** A warm start takes 0.066 s (median). A cold start, which
  compiles the transform's kernels, takes 5.7 s (median; up to 70 s for
  Hant-Latn), longer than uconv's whole run for 406 transforms; the
  compiled kernels are kept in the object cache, so this is paid once per
  transform and machine.

## 2. Method

### 2.1 Implementations

- **xlit**: the installed `/usr/local/bin/xlit`, revision 8e70c9913 (the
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
| cold | xlit on the input's first line with an empty object cache (`--compile-threads=3 -thread-num=4`): start-up with the compilation of every kernel |
| warm | the same with the kernels in the object cache |
| 1t, 4t | xlit `-thread-num=1` / `4` on the input, wall time (warm start-up included) |
| speedup 4t | uconv ÷ 4t |
| speedup limit | uconv ÷ (4t − the warm time of 4 threads): the speedup with the start-up left out, the most to expect on very large inputs, where the start-up becomes insignificant; shown where 4t is more than twice the warm time |

Three passes, each measuring every transform once with the programs run
back to back (uconv, then xlit), at 22:00, 01:00 and 02:30, so that a busy
period of the machine would affect only one of them. Each figure is the
least of the three; the cold time is measured in the first pass only (it is
mostly compilation). The first pass compiled every transform twice (the cold
run, then into the default object cache) before its timed runs, and was the
slowest pass for most of the figures that differ by more than 10% between
passes (72 uconv times, 40 of 1t, 41 of 4t); the second and third agree to a
median of 1–3.5%, so these least times are of the last two passes. The
outputs of the three passes, and of 1 and 4 threads, are identical for every
transform.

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
- pass 1: 2026-12-11 22:00:41 to 23:37
- pass 2: 2026-12-12 01:00:16 to 01:29
- pass 3: 2026-12-12 02:30:15 to 02:59

| mode | transforms | speedup 4t (geometric mean) | median | least | greatest | speedup limit (geometric mean, transforms) | cold (median) | warm (median) |
|---|---|---|---|---|---|---|---|---|
| all | 447 | 8.3 | 8.5 | 1.07 | 25.2 | 13.7 (149) | 5.66 s | 0.066 s |
| UTF-8 | 411 | 8.5 | 8.5 | 1.74 | 25.2 | 15.4 (122) | 5.60 s | 0.064 s |
| mixed | 36 | 6.3 | 7.4 | 1.07 | 24.5 | 8.0 (27) | 9.43 s | 0.097 s |

All the transforms both run, one after another: uconv 1079 s, xlit 4t 107 s (10.0 times as fast).
Not measured: Any-BreakInternal (§2.1).
<!-- /comparison:summary -->

Notes:

- *Mode* is that of `xlit --plan`: UTF-8 for a transform whose every step
  runs on the UTF-8 bytes, mixed for one with steps on code points (Unicode
  mode) or hybrid groups. No transform runs entirely in Unicode mode.
- *Lowest speedups.* The transforms under 2.1 times are of two kinds. Those
  with a step in Unicode mode, where the rules need code points:
  ConjoiningJamo-Latin (1.07; a conversion group with insertion rules), and
  through it Jamo-Latn (1.7) and Hang-Latn (1.8); fa-fa_FONIPA (1.8) and
  Kana-Latn (2.0), with deferred rules. And transforms that do little to
  their input, so that start-up dominates: Any-Remove (uconv 0.045 s, xlit
  0.026 s), ko-ko_Latn/BGN and yo-yo_BJ (about 0.13 s against 0.07 s).
- *Correction loops since the survey.* Two changes to the correction kernels'
  loops (6ae7f209d, dd29902e7: classes that cannot change an item or a
  deletion are left out, doc/xlit.md §5.2) speed up the three transforms
  through ConjoiningJamo-Latin. Measured 2026-12-13 with xlit built just
  before them (d8c23d54a) and at dd29902e7, 4 threads, the least of three
  runs: ConjoiningJamo-Latin from 0.643 s to 0.398 s (−38%), Hang-Latn from
  1.358 s to 1.097 s (−19%), Jamo-Latn from 0.700 s to 0.577 s (−18%). The
  other 83 transforms with correction kernels are unchanged (within ±2.3%),
  and the outputs of all 86 are identical before and after. These were
  build-directory xlits; the installed xlit with both changes takes 0.36 s,
  0.88 s and 0.51 s, which makes the three 1.6, 2.2 and 1.9 times as fast
  as uconv (1.07, 1.8 and 1.7 in the tables).
- *Greatest times.* uconv takes 35–37 s on Han-Latin/Names, Hani-Latn and
  Hant-Latn, which xlit runs in 1.5–1.7 s (their outputs differ: the filter
  issue of §3). These three also have the longest warm start-up (1.2–1.5 s)
  and cold start-up (up to 70 s).
- *Speedup limit.* xlit's start-up is a fixed cost, while uconv's time and
  xlit's run time both grow with the input. On a very large input the start-up
  becomes insignificant, and the speedup approaches uconv ÷ (4t − warm): the
  speedup limit is the most to expect there, the 4t speedup what a 20 MB input
  gives. On 20 MB, most inputs take xlit little longer than its start-up: for
  298 transforms 4t is less than twice the warm time, and uconv ÷ (4t − warm)
  would divide by a small, noisy difference. It is shown for the 149 others.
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
| Accents-Any | nat-en | UTF-8 | 0.962 | 4.6 | 0.063 | 0.109 | 0.081 | 11.9 |  |
| am-am_FONIPA | pool-am | UTF-8 | 3.520 | 2.1 | 0.075 | 0.369 | 0.151 | 23.2 | 45.8 |
| am-am_Latn/BGN | pool-am | UTF-8 | 0.510 | 1.2 | 0.057 | 0.190 | 0.094 | 5.4 |  |
| am-ar | pool-am | UTF-8 | 9.728 | 9.0 | 0.395 | 0.931 | 0.562 | 17.3 |  |
| am-chr | pool-am | UTF-8 | 6.265 | 8.9 | 0.225 | 0.833 | 0.431 | 14.5 |  |
| am-fa | pool-am | UTF-8 | 6.439 | 8.4 | 0.164 | 0.732 | 0.350 | 18.4 | 34.6 |
| am_Brai-am_Ethi | nat-en | UTF-8 | 0.362 | 0.7 | 0.044 | 0.126 | 0.086 | 4.2 |  |
| am_Ethi-am_Brai | pool-am_Ethi | UTF-8 | 0.369 | 0.3 | 0.037 | 0.133 | 0.063 | 5.9 |  |
| am_Ethi-am_Ethi/Geminate | pool-am_Ethi | UTF-8 | 7.972 | 18.2 | 0.346 | 1.818 | 0.734 | 10.9 | 20.6 |
| am_Ethi-d0_Morse | pool-am_Ethi | mixed | 2.416 | 28.1 | 0.077 | 2.004 | 0.625 | 3.9 | 4.4 |
| am_FONIPA-am | pool-am_FONIPA | UTF-8 | 3.993 | 10.0 | 0.223 | 1.083 | 0.478 | 8.3 | 15.7 |
| Any-Accents | nat-mix | UTF-8 | 0.801 | 5.4 | 0.059 | 0.240 | 0.135 | 5.9 | 10.5 |
| Any-CaseFold | nat-mix | UTF-8 | – | 0.5 | 0.028 | 0.098 | 0.048 |  |  |
| Any-FCC | nat-mix | UTF-8 | 0.378 | 1.9 | 0.050 | 0.133 | 0.082 | 4.6 |  |
| Any-FCD | nat-mix | UTF-8 | 0.400 | 1.6 | 0.036 | 0.076 | 0.051 | 7.8 |  |
| Any-Hex/C | nat-mix | UTF-8 | 0.779 | 0.3 | 0.025 | 0.174 | 0.077 | 10.2 | 15.4 |
| Any-Hex/Java | nat-mix | UTF-8 | 0.773 | 0.3 | 0.025 | 0.143 | 0.063 | 12.2 | 20.7 |
| Any-Hex/Perl | nat-mix | UTF-8 | 0.680 | 0.3 | 0.025 | 0.178 | 0.077 | 8.8 | 13.3 |
| Any-Hex/Unicode | nat-mix | UTF-8 | 0.795 | 0.2 | 0.025 | 0.138 | 0.064 | 12.4 | 20.6 |
| Any-Hex/XML | nat-mix | UTF-8 | 0.679 | 0.3 | 0.025 | 0.178 | 0.077 | 8.8 | 13.3 |
| Any-Hex/XML10 | nat-mix | UTF-8 | 0.725 | 0.3 | 0.025 | 0.281 | 0.124 | 5.8 | 7.4 |
| Any-Lower | nat-mix | UTF-8 | 0.151 | 0.6 | 0.029 | 0.077 | 0.043 | 3.5 |  |
| Any-Name | nat-mix | UTF-8 | 1.970 | 10.1 | 0.036 | 0.239 | 0.154 | 12.8 | 16.5 |
| Any-NFC | nat-mix | UTF-8 | 0.382 | 4.1 | 0.047 | 0.078 | 0.061 | 6.3 |  |
| Any-NFD | nat-mix | UTF-8 | 0.418 | 1.6 | 0.034 | 0.106 | 0.061 | 6.8 |  |
| Any-NFKC | nat-mix | UTF-8 | 0.388 | 5.5 | 0.060 | 0.234 | 0.132 | 2.9 | 5.3 |
| Any-NFKD | nat-mix | UTF-8 | 0.427 | 3.4 | 0.041 | 0.124 | 0.072 | 5.9 |  |
| Any-Null | nat-mix | UTF-8 | 0.079 | 0.1 | 0.025 | 0.036 | 0.032 | 2.5 |  |
| Any-Publishing | nat-mix | UTF-8 | 0.218 | 0.7 | 0.037 | 0.125 | 0.067 | 3.3 |  |
| Any-Remove | nat-mix | UTF-8 | 0.045 | 0.1 | 0.024 | 0.026 | 0.026 | 1.7 |  |
| Any-Title | nat-mix | UTF-8 | 0.219 | 1.4 | 0.036 | 0.171 | 0.087 | 2.5 | 4.3 |
| Any-Upper | nat-mix | UTF-8 | 0.397 | 0.5 | 0.028 | 0.100 | 0.048 | 8.2 |  |
| ar-ar_Latn/BGN | nat-ar | UTF-8 | 1.006 | 7.4 | 0.072 | 0.297 | 0.151 | 6.7 | 12.5 |
| Arab-Latn | nat-ar | UTF-8 | 1.155 | 7.5 | 0.068 | 0.570 | 0.255 | 4.5 | 6.2 |
| Armn-Latn | gen-Latn-Armn-from-nat-en | UTF-8 | 0.859 | 5.0 | 0.058 | 0.102 | 0.071 | 12.0 |  |
| ASCII-Latin | nat-en | UTF-8 | 0.208 | 0.1 | 0.031 | 0.042 | 0.039 | 5.4 |  |
| az-Lower | nat-tr | UTF-8 | 0.246 | 1.2 | 0.050 | 0.158 | 0.091 | 2.7 |  |
| az-Title | nat-tr | UTF-8 | 4.597 | 19.7 | 0.341 | 0.737 | 0.540 | 8.5 |  |
| az-Upper | nat-tr | UTF-8 | 0.692 | 0.5 | 0.042 | 0.100 | 0.057 | 12.1 |  |
| az_Cyrl-az/BGN | pool-az_Cyrl | UTF-8 | 0.642 | 0.6 | 0.037 | 0.121 | 0.060 | 10.8 |  |
| be-be_Latn/BGN | pool-be | UTF-8 | 0.713 | 4.8 | 0.055 | 0.129 | 0.078 | 9.1 |  |
| Beng-Arab | pool-Beng | UTF-8 | 0.996 | 5.6 | 0.072 | 0.251 | 0.119 | 8.4 |  |
| Beng-Deva | pool-Beng | UTF-8 | 0.878 | 5.2 | 0.059 | 0.220 | 0.103 | 8.6 |  |
| Beng-Gujr | pool-Beng | UTF-8 | 0.853 | 5.2 | 0.062 | 0.205 | 0.101 | 8.5 |  |
| Beng-Guru | pool-Beng | UTF-8 | 0.862 | 5.2 | 0.059 | 0.250 | 0.110 | 7.8 |  |
| Beng-Knda | pool-Beng | UTF-8 | 0.866 | 5.3 | 0.059 | 0.212 | 0.101 | 8.6 |  |
| Beng-Latn | pool-Beng | UTF-8 | 1.269 | 6.1 | 0.084 | 0.592 | 0.217 | 5.9 | 9.4 |
| Beng-Mlym | pool-Beng | UTF-8 | 0.879 | 5.2 | 0.059 | 0.269 | 0.116 | 7.6 |  |
| Beng-Orya | pool-Beng | UTF-8 | 0.875 | 5.3 | 0.063 | 0.265 | 0.117 | 7.5 |  |
| Beng-Taml | pool-Beng | UTF-8 | 0.892 | 5.3 | 0.060 | 0.278 | 0.118 | 7.6 |  |
| Beng-Telu | pool-Beng | UTF-8 | 0.874 | 5.5 | 0.059 | 0.213 | 0.101 | 8.7 |  |
| Beng-ur | pool-Beng | UTF-8 | 0.884 | 5.5 | 0.060 | 0.216 | 0.102 | 8.6 |  |
| Bengali-InterIndic | pool-Beng | UTF-8 | 0.258 | 0.2 | 0.030 | 0.051 | 0.038 | 6.7 |  |
| bg-bg_Latn/BGN | pool-bg | UTF-8 | 0.685 | 0.7 | 0.037 | 0.117 | 0.059 | 11.7 |  |
| blt-blt_FONIPA | pool-blt | mixed | 1.265 | 2.2 | 0.077 | 0.576 | 0.211 | 6.0 | 9.4 |
| Bopo-Latn | gen-Latn-Bopo-from-nat-en | UTF-8 | 2.016 | 12.7 | 0.144 | 0.676 | 0.293 | 6.9 | 13.5 |
| byn_Ethi-byn_Latn/Tekie_Alibekit | pool-byn_Ethi | UTF-8 | 0.659 | 1.2 | 0.067 | 0.217 | 0.106 | 6.2 |  |
| byn_Ethi-byn_Latn/Xaleget | pool-byn_Ethi | UTF-8 | 0.611 | 0.9 | 0.061 | 0.157 | 0.087 | 7.0 |  |
| byn_Latn-byn_Ethi/Tekie_Alibekit | nat-en | UTF-8 | 2.031 | 4.8 | 0.072 | 0.255 | 0.124 | 16.4 |  |
| byn_Latn-byn_Ethi/Xaleget | nat-en | mixed | 2.371 | 2.4 | 0.069 | 0.552 | 0.196 | 12.1 | 18.6 |
| Cans-Latn | gen-Latn-Cans-from-nat-en | UTF-8 | 0.322 | 0.3 | 0.037 | 0.085 | 0.058 | 5.6 |  |
| ch-am | pool-ch | UTF-8 | 8.749 | 10.7 | 0.247 | 1.361 | 0.751 | 11.7 | 17.4 |
| ch-ar | pool-ch | UTF-8 | 7.340 | 8.1 | 0.368 | 0.831 | 0.542 | 13.5 |  |
| ch-ch_FONIPA | pool-ch | UTF-8 | 1.746 | 5.7 | 0.078 | 0.309 | 0.141 | 12.4 |  |
| ch-chr | pool-ch | UTF-8 | 5.131 | 7.8 | 0.201 | 0.756 | 0.421 | 12.2 | 23.4 |
| ch-fa | pool-ch | UTF-8 | 4.733 | 8.2 | 0.141 | 0.631 | 0.329 | 14.4 | 25.2 |
| chr-chr_FONIPA | pool-chr | UTF-8 | 0.827 | 1.2 | 0.048 | 0.212 | 0.091 | 9.1 |  |
| ConjoiningJamo-Latin | gen-Any-NFD-from-nat-ko | mixed | 0.570 | 3.2 | 0.056 | 0.633 | 0.534 | 1.1 | 1.2 |
| cs-am | pool-cs | UTF-8 | 8.578 | 10.4 | 0.242 | 1.470 | 0.587 | 14.6 | 24.9 |
| cs-ar | pool-cs | UTF-8 | 6.904 | 7.7 | 0.362 | 0.825 | 0.566 | 12.2 |  |
| cs-chr | pool-cs | UTF-8 | 4.968 | 7.5 | 0.197 | 0.787 | 0.359 | 13.8 |  |
| cs-cs_FONIPA | pool-cs | UTF-8 | 1.227 | 5.0 | 0.069 | 0.197 | 0.106 | 11.6 |  |
| cs-fa | pool-cs | UTF-8 | 4.275 | 8.2 | 0.135 | 0.633 | 0.370 | 11.5 | 18.2 |
| cs-ja | pool-cs | UTF-8 | 2.640 | 6.1 | 0.078 | 0.495 | 0.189 | 13.9 | 23.7 |
| cs-ko | pool-cs | UTF-8 | 5.571 | 14.4 | 0.108 | 2.991 | 2.128 | 2.6 | 2.8 |
| cs_FONIPA-ja | pool-cs_FONIPA | UTF-8 | 1.141 | 1.3 | 0.040 | 0.273 | 0.102 | 11.2 | 18.7 |
| cs_FONIPA-ko | pool-cs_FONIPA | UTF-8 | 3.351 | 9.7 | 0.098 | 2.148 | 1.572 | 2.1 | 2.3 |
| cy-cy_FONIPA | pool-cy | mixed | 5.485 | 8.8 | 0.122 | 0.819 | 0.310 | 17.7 | 29.4 |
| Cyrl-Ethi/Gutgarts | nat-ru | UTF-8 | 1.315 | 4.8 | 0.070 | 0.228 | 0.115 | 11.4 |  |
| Cyrl-Latn | nat-ru | UTF-8 | 0.856 | 7.0 | 0.061 | 0.244 | 0.172 | 5.0 | 7.7 |
| d0_Morse-am_Ethi | nat-en | UTF-8 | 0.597 | 8.4 | 0.061 | 0.742 | 0.239 | 2.5 | 3.4 |
| de-ASCII | nat-de | UTF-8 | 2.915 | 7.1 | 0.093 | 0.209 | 0.129 | 22.5 |  |
| Deva-Arab | pool-Deva | UTF-8 | 0.989 | 6.1 | 0.075 | 0.236 | 0.120 | 8.2 |  |
| Deva-Beng | pool-Deva | UTF-8 | 0.846 | 5.5 | 0.065 | 0.277 | 0.122 | 6.9 |  |
| Deva-Gujr | pool-Deva | UTF-8 | 0.836 | 5.5 | 0.066 | 0.188 | 0.099 | 8.4 |  |
| Deva-Guru | pool-Deva | UTF-8 | 0.852 | 5.7 | 0.064 | 0.221 | 0.106 | 8.0 |  |
| Deva-Knda | pool-Deva | UTF-8 | 0.839 | 5.6 | 0.063 | 0.196 | 0.099 | 8.5 |  |
| Deva-Latn | pool-Deva | UTF-8 | 1.276 | 6.1 | 0.088 | 0.580 | 0.217 | 5.9 | 9.8 |
| Deva-Mlym | pool-Deva | UTF-8 | 0.851 | 5.6 | 0.063 | 0.250 | 0.113 | 7.5 |  |
| Deva-Orya | pool-Deva | UTF-8 | 0.847 | 5.6 | 0.066 | 0.244 | 0.113 | 7.5 |  |
| Deva-Taml | pool-Deva | UTF-8 | 0.871 | 5.6 | 0.064 | 0.259 | 0.115 | 7.6 |  |
| Deva-Telu | pool-Deva | UTF-8 | 0.842 | 5.7 | 0.063 | 0.193 | 0.099 | 8.5 |  |
| Deva-ur | pool-Deva | UTF-8 | 0.860 | 5.6 | 0.064 | 0.200 | 0.100 | 8.6 |  |
| Devanagari-InterIndic | pool-Deva | UTF-8 | 0.275 | 0.1 | 0.034 | 0.054 | 0.042 | 6.6 |  |
| dsb-dsb_FONIPA | nat-en | UTF-8 | 1.716 | 5.3 | 0.071 | 0.234 | 0.117 | 14.7 |  |
| dv-dv_Latn/BGN | pool-dv | UTF-8 | 1.310 | 1.3 | 0.052 | 0.148 | 0.077 | 17.0 |  |
| el-el_Latn/BGN | nat-el | mixed | 0.957 | 2.7 | 0.095 | 0.363 | 0.171 | 5.6 |  |
| el-Lower | nat-el | UTF-8 | 0.842 | 5.8 | 0.080 | 0.361 | 0.159 | 5.3 |  |
| el-Title | nat-el | UTF-8 | 4.013 | 22.9 | 0.372 | 0.949 | 0.541 | 7.4 |  |
| el-Upper | nat-el | UTF-8 | 1.142 | 5.0 | 0.072 | 0.231 | 0.117 | 9.8 |  |
| eo-am | pool-eo | UTF-8 | 9.311 | 10.1 | 0.241 | 1.357 | 0.552 | 16.9 | 30.0 |
| eo-ar | pool-eo | UTF-8 | 7.495 | 7.6 | 0.361 | 0.792 | 0.481 | 15.6 |  |
| eo-chr | pool-eo | UTF-8 | 5.342 | 7.5 | 0.195 | 0.708 | 0.338 | 15.8 |  |
| eo-eo_FONIPA | pool-eo | UTF-8 | 1.664 | 5.4 | 0.070 | 0.318 | 0.137 | 12.1 |  |
| eo-fa | pool-eo | UTF-8 | 4.951 | 7.8 | 0.135 | 0.601 | 0.265 | 18.7 |  |
| es-am | nat-es | UTF-8 | 3.374 | 7.0 | 0.087 | 0.470 | 0.206 | 16.3 | 28.2 |
| es-ar | nat-es | UTF-8 | 6.739 | 9.6 | 0.375 | 0.899 | 0.537 | 12.6 |  |
| es-chr | nat-es | UTF-8 | 5.020 | 7.6 | 0.204 | 0.698 | 0.356 | 14.1 |  |
| es-es_FONIPA | nat-es | UTF-8 | 2.081 | 5.8 | 0.079 | 0.313 | 0.145 | 14.3 |  |
| es-fa | nat-es | UTF-8 | 4.966 | 10.0 | 0.150 | 0.745 | 0.356 | 14.0 | 24.1 |
| es-ja | nat-es | UTF-8 | 3.418 | 7.1 | 0.087 | 0.505 | 0.218 | 15.7 | 26.2 |
| es-zh | nat-es | UTF-8 | 4.596 | 7.6 | 0.109 | 0.669 | 0.294 | 15.6 | 24.7 |
| es_419-am | nat-es | UTF-8 | 8.755 | 11.7 | 0.254 | 1.212 | 0.589 | 14.9 | 26.1 |
| es_419-ar | nat-es | UTF-8 | 6.860 | 9.9 | 0.380 | 0.941 | 0.551 | 12.5 |  |
| es_419-chr | nat-es | UTF-8 | 5.209 | 8.7 | 0.209 | 0.767 | 0.387 | 13.5 |  |
| es_419-fa | nat-es | UTF-8 | 5.073 | 9.5 | 0.153 | 0.784 | 0.368 | 13.8 | 23.5 |
| es_419-ja | nat-es | UTF-8 | 3.528 | 7.5 | 0.091 | 0.545 | 0.235 | 15.0 | 24.6 |
| es_419-zh | nat-es | UTF-8 | 4.763 | 8.1 | 0.112 | 0.709 | 0.311 | 15.3 | 24.0 |
| es_FONIPA-am | pool-es_FONIPA | UTF-8 | 1.344 | 4.9 | 0.060 | 0.216 | 0.105 | 12.8 |  |
| es_FONIPA-es_419_FONIPA | pool-es_FONIPA | UTF-8 | 0.230 | 0.4 | 0.037 | 0.090 | 0.051 | 4.5 |  |
| es_FONIPA-ja | pool-es_FONIPA | UTF-8 | 1.311 | 5.2 | 0.062 | 0.254 | 0.116 | 11.3 |  |
| es_FONIPA-zh | pool-es_FONIPA | UTF-8 | 2.571 | 6.0 | 0.082 | 0.425 | 0.176 | 14.6 | 27.4 |
| Ethi-Cyrl/Gutgarts | pool-Ethi | UTF-8 | 0.671 | 1.8 | 0.066 | 0.275 | 0.121 | 5.6 |  |
| Ethi-Latn | pool-Ethi | UTF-8 | 0.883 | 1.6 | 0.057 | 0.222 | 0.100 | 8.8 |  |
| Ethi-Latn/Aethiopi | pool-Ethi | UTF-8 | 0.888 | 1.4 | 0.055 | 0.218 | 0.098 | 9.1 |  |
| Ethi-Latn/Aethiopi_Geminate | pool-Ethi | UTF-8 | 9.333 | 16.9 | 0.390 | 2.183 | 0.862 | 10.8 | 19.8 |
| Ethi-Latn/ALALOC | pool-Ethi | UTF-8 | 0.887 | 1.5 | 0.055 | 0.222 | 0.099 | 9.0 |  |
| Ethi-Latn/ALALOC_Geminate | pool-Ethi | UTF-8 | 9.337 | 17.7 | 0.391 | 2.198 | 0.861 | 10.8 | 19.8 |
| Ethi-Latn/Beta_Metsehaf | pool-Ethi | UTF-8 | 0.889 | 1.6 | 0.055 | 0.219 | 0.099 | 9.0 |  |
| Ethi-Latn/Beta_Metsehaf_Geminate | pool-Ethi | UTF-8 | 9.360 | 18.5 | 0.390 | 2.184 | 0.867 | 10.8 | 19.6 |
| Ethi-Latn/ES3842 | pool-Ethi | UTF-8 | 0.425 | 1.4 | 0.060 | 0.182 | 0.093 | 4.6 |  |
| Ethi-Latn/IES_JES_1964 | pool-Ethi | UTF-8 | 0.890 | 1.5 | 0.055 | 0.213 | 0.097 | 9.2 |  |
| Ethi-Latn/IES_JES_1964_Geminate | pool-Ethi | UTF-8 | 9.152 | 18.5 | 0.390 | 2.180 | 0.861 | 10.6 | 19.4 |
| Ethi-Latn/Lambdin | pool-Ethi | UTF-8 | 0.867 | 1.4 | 0.054 | 0.209 | 0.095 | 9.1 |  |
| Ethi-Latn/SERA | pool-Ethi | UTF-8 | 0.357 | 1.3 | 0.050 | 0.151 | 0.077 | 4.6 |  |
| Ethi-Latn/Williamson | pool-Ethi | UTF-8 | 0.360 | 0.3 | 0.040 | 0.101 | 0.060 | 6.0 |  |
| Ethi-sgw_Ethi/Gurage_2013 | pool-Ethi | UTF-8 | 0.143 | 0.2 | 0.035 | 0.057 | 0.043 | 3.4 |  |
| fa-fa_FONIPA | nat-fa | mixed | 1.570 | 13.9 | 0.127 | 0.940 | 0.856 | 1.8 | 2.2 |
| fa-fa_Latn/BGN | nat-fa | UTF-8 | 1.015 | 8.7 | 0.075 | 0.258 | 0.191 | 5.3 | 8.7 |
| Fullwidth-Halfwidth | nat-ja | UTF-8 | 0.222 | 0.3 | 0.038 | 0.075 | 0.049 | 4.5 |  |
| Geor-Latn | gen-Latn-Geor-from-nat-en | UTF-8 | 0.258 | 0.3 | 0.034 | 0.061 | 0.042 | 6.2 |  |
| Grek-Latn | nat-el | mixed | 1.823 | 10.6 | 0.096 | 1.008 | 0.355 | 5.1 | 7.1 |
| Grek-Latn/UNGEGN | nat-el | mixed | 1.196 | 11.2 | 0.116 | 1.083 | 0.397 | 3.0 | 4.3 |
| Gujarati-InterIndic | pool-Gujr | UTF-8 | 0.262 | 0.1 | 0.034 | 0.051 | 0.042 | 6.2 |  |
| Gujr-Arab | pool-Gujr | UTF-8 | 1.006 | 6.4 | 0.077 | 0.228 | 0.116 | 8.7 |  |
| Gujr-Beng | pool-Gujr | UTF-8 | 0.868 | 5.2 | 0.066 | 0.265 | 0.119 | 7.3 |  |
| Gujr-Deva | pool-Gujr | UTF-8 | 0.887 | 5.8 | 0.063 | 0.189 | 0.097 | 9.2 |  |
| Gujr-Guru | pool-Gujr | UTF-8 | 0.859 | 5.5 | 0.064 | 0.215 | 0.104 | 8.3 |  |
| Gujr-Knda | pool-Gujr | UTF-8 | 0.858 | 5.4 | 0.064 | 0.184 | 0.096 | 9.0 |  |
| Gujr-Latn | pool-Gujr | UTF-8 | 1.274 | 6.6 | 0.087 | 0.568 | 0.213 | 6.0 | 10.2 |
| Gujr-Mlym | pool-Gujr | UTF-8 | 0.876 | 5.5 | 0.063 | 0.238 | 0.110 | 8.0 |  |
| Gujr-Orya | pool-Gujr | UTF-8 | 0.860 | 5.8 | 0.066 | 0.232 | 0.110 | 7.9 |  |
| Gujr-Taml | pool-Gujr | UTF-8 | 0.877 | 5.4 | 0.063 | 0.247 | 0.112 | 7.9 |  |
| Gujr-Telu | pool-Gujr | UTF-8 | 0.860 | 5.6 | 0.063 | 0.186 | 0.096 | 9.0 |  |
| Gujr-ur | pool-Gujr | UTF-8 | 0.872 | 5.6 | 0.064 | 0.189 | 0.097 | 8.9 |  |
| Gurmukhi-InterIndic | pool-Guru | UTF-8 | 0.264 | 0.2 | 0.031 | 0.062 | 0.040 | 6.7 |  |
| Guru-Arab | pool-Guru | UTF-8 | 0.961 | 6.7 | 0.075 | 0.241 | 0.118 | 8.1 |  |
| Guru-Beng | pool-Guru | UTF-8 | 0.861 | 5.7 | 0.064 | 0.260 | 0.116 | 7.4 |  |
| Guru-Deva | pool-Guru | UTF-8 | 0.885 | 5.9 | 0.061 | 0.197 | 0.097 | 9.1 |  |
| Guru-Gujr | pool-Guru | UTF-8 | 0.849 | 5.8 | 0.064 | 0.191 | 0.098 | 8.7 |  |
| Guru-Knda | pool-Guru | UTF-8 | 0.848 | 5.5 | 0.061 | 0.198 | 0.097 | 8.7 |  |
| Guru-Latn | pool-Guru | UTF-8 | 1.290 | 6.8 | 0.085 | 0.524 | 0.200 | 6.5 | 11.2 |
| Guru-Mlym | pool-Guru | UTF-8 | 0.860 | 5.7 | 0.061 | 0.226 | 0.105 | 8.2 |  |
| Guru-Orya | pool-Guru | UTF-8 | 0.854 | 5.5 | 0.064 | 0.227 | 0.108 | 7.9 |  |
| Guru-Taml | pool-Guru | UTF-8 | 0.864 | 6.0 | 0.061 | 0.229 | 0.106 | 8.2 |  |
| Guru-Telu | pool-Guru | UTF-8 | 0.843 | 5.6 | 0.061 | 0.191 | 0.096 | 8.8 |  |
| Guru-ur | pool-Guru | UTF-8 | 0.846 | 6.1 | 0.061 | 0.202 | 0.099 | 8.5 |  |
| gz_Ethi-Sarb | pool-gz_Ethi | UTF-8 | 0.552 | 0.6 | 0.037 | 0.145 | 0.066 | 8.4 |  |
| ha-ha_NE | nat-en | UTF-8 | 0.220 | 4.8 | 0.055 | 0.096 | 0.070 | 3.1 |  |
| Halfwidth-Fullwidth | nat-ja | UTF-8 | 0.262 | 0.5 | 0.035 | 0.079 | 0.048 | 5.5 |  |
| Han-Latin/Names | nat-zh | mixed | 36.819 | 31.7 | 1.184 | 2.208 | 1.504 | 24.5 |  |
| Han-Spacedhan | nat-zh | mixed | 1.257 | 7.4 | 0.086 | 0.284 | 0.142 | 8.8 |  |
| Hang-Latn | nat-ko | mixed | 1.928 | 10.9 | 0.095 | 1.635 | 1.076 | 1.8 | 2.0 |
| Hani-Latn | nat-zh | mixed | 34.760 | 63.9 | 1.440 | 2.117 | 1.699 | 20.5 |  |
| Hans-Hant | nat-zh | UTF-8 | 1.664 | 21.9 | 0.210 | 1.130 | 0.455 | 3.7 | 6.8 |
| Hant-Hans | nat-zh | UTF-8 | 1.725 | 28.6 | 0.255 | 1.099 | 0.481 | 3.6 |  |
| Hant-Latn | nat-zh | mixed | 34.839 | 70.0 | 1.472 | 2.225 | 1.740 | 20.0 |  |
| he-he_Latn/BGN | pool-he | UTF-8 | 0.652 | 0.5 | 0.034 | 0.114 | 0.055 | 11.9 |  |
| Hebr-Latn | gen-Latn-Hebr-from-nat-en | UTF-8 | 0.980 | 9.0 | 0.070 | 0.296 | 0.131 | 7.5 |  |
| Hex-Any | gen-Any-Hex%Java-from-nat-mix1 | UTF-8 | 0.209 | 0.5 | 0.025 | 0.082 | 0.049 | 4.2 |  |
| Hex-Any/C | gen-Any-Hex%C-from-nat-mix1 | UTF-8 | 0.199 | 0.2 | 0.025 | 0.045 | 0.031 | 6.3 |  |
| Hex-Any/Java | gen-Any-Hex%Java-from-nat-mix1 | UTF-8 | 0.198 | 0.2 | 0.025 | 0.041 | 0.031 | 6.4 |  |
| Hex-Any/Perl | gen-Any-Hex%Perl-from-nat-mix1 | UTF-8 | 0.201 | 0.3 | 0.025 | 0.051 | 0.033 | 6.1 |  |
| Hex-Any/Unicode | gen-Any-Hex%Unicode-from-nat-mix1 | UTF-8 | 0.211 | 0.3 | 0.025 | 0.049 | 0.032 | 6.6 |  |
| Hex-Any/XML | gen-Any-Hex%XML-from-nat-mix1 | UTF-8 | 0.200 | 0.3 | 0.025 | 0.051 | 0.033 | 6.1 |  |
| Hex-Any/XML10 | gen-Any-Hex%XML10-from-nat-mix1 | UTF-8 | 0.203 | 0.3 | 0.025 | 0.061 | 0.039 | 5.2 |  |
| Hira-Kana | nat-ja | UTF-8 | 0.664 | 10.3 | 0.075 | 0.266 | 0.135 | 4.9 |  |
| Hira-Latn | nat-ja | mixed | 1.364 | 16.3 | 0.106 | 0.704 | 0.315 | 4.3 | 6.5 |
| hy-am | pool-hy | UTF-8 | 4.413 | 9.8 | 0.243 | 0.948 | 0.495 | 8.9 | 17.5 |
| hy-ar | pool-hy | UTF-8 | 3.639 | 7.8 | 0.362 | 0.665 | 0.457 | 8.0 |  |
| hy-chr | pool-hy | UTF-8 | 2.605 | 8.0 | 0.197 | 0.563 | 0.314 | 8.3 |  |
| hy-fa | pool-hy | UTF-8 | 2.174 | 7.7 | 0.136 | 0.462 | 0.238 | 9.1 |  |
| hy-hy_FONIPA | pool-hy | UTF-8 | 0.429 | 1.3 | 0.048 | 0.176 | 0.082 | 5.2 |  |
| hy-hy_Latn/BGN | pool-hy | UTF-8 | 0.836 | 5.8 | 0.086 | 0.298 | 0.145 | 5.7 |  |
| hy_AREVMDA-am | pool-hy_AREVMDA | UTF-8 | 4.366 | 11.8 | 0.291 | 0.973 | 0.861 | 5.1 | 7.7 |
| hy_AREVMDA-ar | pool-hy_AREVMDA | UTF-8 | 4.027 | 8.7 | 0.411 | 0.731 | 0.596 | 6.8 |  |
| hy_AREVMDA-chr | pool-hy_AREVMDA | UTF-8 | 2.949 | 9.0 | 0.247 | 0.632 | 0.499 | 5.9 | 11.6 |
| hy_AREVMDA-fa | pool-hy_AREVMDA | UTF-8 | 2.427 | 8.8 | 0.185 | 0.521 | 0.388 | 6.3 | 11.9 |
| hy_AREVMDA-hy_AREVMDA_FONIPA | pool-hy_AREVMDA | UTF-8 | 0.673 | 2.4 | 0.099 | 0.258 | 0.140 | 4.8 |  |
| ia-am | pool-ia | UTF-8 | 9.226 | 10.8 | 0.246 | 1.202 | 0.568 | 16.2 | 28.5 |
| ia-ar | pool-ia | UTF-8 | 7.229 | 7.8 | 0.365 | 0.758 | 0.484 | 14.9 |  |
| ia-chr | pool-ia | UTF-8 | 5.277 | 7.8 | 0.199 | 0.673 | 0.345 | 15.3 |  |
| ia-fa | pool-ia | UTF-8 | 4.740 | 7.8 | 0.138 | 0.570 | 0.271 | 17.5 |  |
| ia-ia_FONIPA | pool-ia | UTF-8 | 1.579 | 5.2 | 0.074 | 0.187 | 0.107 | 14.8 |  |
| InterIndic-Arabic | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.389 | 1.1 | 0.041 | 0.148 | 0.070 | 5.6 |  |
| InterIndic-Bengali | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.269 | 0.3 | 0.036 | 0.070 | 0.045 | 5.9 |  |
| InterIndic-Devanagari | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.300 | 0.4 | 0.033 | 0.068 | 0.043 | 7.0 |  |
| InterIndic-Gujarati | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.258 | 0.3 | 0.036 | 0.060 | 0.044 | 5.8 |  |
| InterIndic-Gurmukhi | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.274 | 0.5 | 0.035 | 0.073 | 0.044 | 6.2 |  |
| InterIndic-Kannada | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.278 | 0.4 | 0.033 | 0.062 | 0.042 | 6.6 |  |
| InterIndic-Latin | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.579 | 1.7 | 0.053 | 0.216 | 0.096 | 6.0 |  |
| InterIndic-Malayalam | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.275 | 0.3 | 0.033 | 0.064 | 0.042 | 6.5 |  |
| InterIndic-Oriya | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.268 | 0.3 | 0.036 | 0.060 | 0.044 | 6.1 |  |
| InterIndic-Tamil | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.273 | 0.4 | 0.033 | 0.072 | 0.044 | 6.2 |  |
| InterIndic-Telugu | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.275 | 0.4 | 0.033 | 0.064 | 0.042 | 6.5 |  |
| InterIndic-ur | gen-Deva-InterIndic-from-pool-Deva | UTF-8 | 0.290 | 0.6 | 0.034 | 0.107 | 0.053 | 5.4 |  |
| it-am | pool-it | UTF-8 | 2.810 | 8.9 | 0.119 | 0.540 | 0.310 | 9.1 | 14.7 |
| it-ja | pool-it | UTF-8 | 2.902 | 10.0 | 0.126 | 0.677 | 0.394 | 7.4 | 10.8 |
| ja_Hrkt-ja_Latn/BGN | nat-ja | UTF-8 | 0.568 | 6.5 | 0.071 | 0.218 | 0.112 | 5.1 |  |
| ja_Latn-ko | pool-ja_Latn | UTF-8 | 2.256 | 7.8 | 0.084 | 0.841 | 0.584 | 3.9 | 4.5 |
| ja_Latn-ru | pool-ja_Latn | UTF-8 | 1.886 | 7.1 | 0.079 | 0.352 | 0.272 | 6.9 | 9.8 |
| Jamo-Latn | gen-Any-NFD-from-nat-ko | mixed | 0.946 | 9.3 | 0.090 | 0.714 | 0.560 | 1.7 | 2.0 |
| Jpan-Latn | nat-ja | mixed | – | 57.2 | 0.726 | 2.211 | 1.463 |  |  |
| ka-ka_Latn/BGN | pool-ka | UTF-8 | 0.440 | 5.3 | 0.055 | 0.126 | 0.077 | 5.7 |  |
| ka-ka_Latn/BGN_1981 | pool-ka | UTF-8 | 0.447 | 0.3 | 0.031 | 0.070 | 0.042 | 10.7 |  |
| Kana-Hira | nat-ja | UTF-8 | 0.589 | 10.3 | 0.075 | 0.288 | 0.143 | 4.1 |  |
| Kana-Latn | nat-ja | mixed | 0.378 | 8.1 | 0.079 | 0.409 | 0.186 | 2.0 | 3.5 |
| Kannada-InterIndic | pool-Knda | UTF-8 | 0.253 | 0.3 | 0.032 | 0.059 | 0.040 | 6.3 |  |
| Khmr-Latn/UNGEGN | nat-en | UTF-8 | – | 0.9 | 0.035 | 0.093 | 0.055 |  |  |
| kk-am | pool-kk | UTF-8 | 5.218 | 10.9 | 0.243 | 1.107 | 0.487 | 10.7 | 21.3 |
| kk-ar | pool-kk | UTF-8 | 4.092 | 7.7 | 0.361 | 0.715 | 0.461 | 8.9 |  |
| kk-chr | pool-kk | UTF-8 | 3.055 | 7.9 | 0.197 | 0.608 | 0.311 | 9.8 |  |
| kk-fa | pool-kk | UTF-8 | 2.630 | 8.1 | 0.136 | 0.514 | 0.241 | 10.9 |  |
| kk-kk_FONIPA | pool-kk | UTF-8 | 0.668 | 5.0 | 0.070 | 0.172 | 0.100 | 6.7 |  |
| kk-kk_Latn/BGN | pool-kk | UTF-8 | 0.719 | 0.8 | 0.037 | 0.136 | 0.063 | 11.4 |  |
| Knda-Arab | pool-Knda | UTF-8 | 1.056 | 7.1 | 0.075 | 0.269 | 0.127 | 8.3 |  |
| Knda-Beng | pool-Knda | UTF-8 | 0.941 | 6.2 | 0.065 | 0.317 | 0.132 | 7.2 | 14.2 |
| Knda-Deva | pool-Knda | UTF-8 | 0.946 | 6.2 | 0.062 | 0.245 | 0.111 | 8.5 |  |
| Knda-Gujr | pool-Knda | UTF-8 | 0.922 | 6.4 | 0.065 | 0.235 | 0.110 | 8.4 |  |
| Knda-Guru | pool-Knda | UTF-8 | 0.932 | 6.2 | 0.063 | 0.276 | 0.119 | 7.8 |  |
| Knda-Latn | pool-Knda | UTF-8 | 1.318 | 7.4 | 0.087 | 0.585 | 0.217 | 6.1 | 10.0 |
| Knda-Mlym | pool-Knda | UTF-8 | 0.946 | 5.8 | 0.062 | 0.291 | 0.122 | 7.7 |  |
| Knda-Orya | pool-Knda | UTF-8 | 0.926 | 6.6 | 0.064 | 0.285 | 0.123 | 7.5 |  |
| Knda-Taml | pool-Knda | UTF-8 | 0.938 | 5.9 | 0.062 | 0.298 | 0.124 | 7.6 | 15.0 |
| Knda-Telu | pool-Knda | UTF-8 | 0.925 | 5.8 | 0.062 | 0.241 | 0.109 | 8.5 |  |
| Knda-ur | pool-Knda | UTF-8 | 0.945 | 6.1 | 0.062 | 0.229 | 0.108 | 8.7 |  |
| ko-ko_Latn/BGN | nat-ko | UTF-8 | 0.128 | 1.3 | 0.057 | 0.102 | 0.069 | 1.9 |  |
| ky-am | pool-ky | UTF-8 | 5.096 | 11.5 | 0.245 | 0.993 | 0.532 | 9.6 | 17.8 |
| ky-ar | pool-ky | UTF-8 | 3.983 | 8.4 | 0.363 | 0.756 | 0.487 | 8.2 |  |
| ky-chr | pool-ky | UTF-8 | 2.921 | 7.8 | 0.199 | 0.637 | 0.338 | 8.6 |  |
| ky-fa | pool-ky | UTF-8 | 2.643 | 8.4 | 0.138 | 0.554 | 0.268 | 9.9 |  |
| ky-ky_FONIPA | pool-ky | UTF-8 | 0.822 | 5.2 | 0.072 | 0.286 | 0.150 | 5.5 | 10.6 |
| ky-ky_Latn/BGN | pool-ky | UTF-8 | 0.683 | 0.7 | 0.036 | 0.121 | 0.059 | 11.6 |  |
| la-la_FONIPA | nat-en | UTF-8 | 2.029 | 5.7 | 0.076 | 0.244 | 0.128 | 15.9 |  |
| Laoo-Latn/UNGEGN | nat-en | UTF-8 | – | 0.5 | 0.034 | 0.066 | 0.044 |  |  |
| Latin-ASCII | nat-en | UTF-8 | 2.817 | 7.9 | 0.083 | 0.165 | 0.112 | 25.2 |  |
| Latin-ConjoiningJamo | nat-en | UTF-8 | 2.901 | 6.5 | 0.051 | 0.577 | 0.448 | 6.5 | 7.3 |
| Latin-InterIndic | nat-en | UTF-8 | 4.099 | 3.4 | 0.135 | 0.969 | 0.412 | 9.9 | 14.8 |
| Latin-NumericPinyin | nat-en | UTF-8 | 1.021 | 7.3 | 0.068 | 0.197 | 0.125 | 8.2 |  |
| Latin-ThaiLogical | nat-en | mixed | 1.318 | 2.1 | 0.056 | 0.424 | 0.160 | 8.3 | 12.8 |
| Latin-ug | nat-en | UTF-8 | 2.283 | 64.5 | 0.119 | 1.184 | 1.082 | 2.1 | 2.4 |
| Latn-Arab | nat-en | mixed | 2.160 | 7.1 | 0.076 | 0.636 | 0.232 | 9.3 | 13.7 |
| Latn-Armn | nat-en | UTF-8 | 1.610 | 5.7 | 0.062 | 0.201 | 0.107 | 15.1 |  |
| Latn-Beng | nat-en | UTF-8 | 6.251 | 11.1 | 0.186 | 1.698 | 0.635 | 9.8 | 13.9 |
| Latn-Bopo | nat-en | UTF-8 | 6.101 | 9.6 | 0.126 | 0.691 | 0.425 | 14.4 | 20.4 |
| Latn-Cans | nat-en | UTF-8 | 1.479 | 0.7 | 0.036 | 0.156 | 0.068 | 21.8 |  |
| Latn-Cyrl | nat-en | UTF-8 | 1.854 | 9.4 | 0.092 | 0.341 | 0.166 | 11.2 |  |
| Latn-Deva | nat-en | UTF-8 | 6.135 | 10.2 | 0.183 | 1.594 | 0.604 | 10.2 | 14.6 |
| Latn-Ethi | nat-en | UTF-8 | 1.843 | 5.1 | 0.063 | 0.287 | 0.128 | 14.4 | 28.3 |
| Latn-Ethi/Aethiopi | nat-en | UTF-8 | 1.908 | 5.0 | 0.062 | 0.305 | 0.132 | 14.5 | 27.4 |
| Latn-Ethi/ALALOC | nat-en | UTF-8 | 1.788 | 5.4 | 0.062 | 0.250 | 0.113 | 15.8 |  |
| Latn-Ethi/Beta_Metsehaf | nat-en | UTF-8 | 1.847 | 5.1 | 0.062 | 0.285 | 0.126 | 14.6 | 28.4 |
| Latn-Ethi/IES_JES_1964 | nat-en | UTF-8 | 1.909 | 5.2 | 0.062 | 0.314 | 0.134 | 14.2 | 26.4 |
| Latn-Ethi/Lambdin | nat-en | UTF-8 | 1.871 | 5.1 | 0.062 | 0.285 | 0.127 | 14.8 | 28.6 |
| Latn-Ethi/SERA | nat-en | UTF-8 | 1.308 | 1.3 | 0.051 | 0.409 | 0.146 | 8.9 | 13.8 |
| Latn-Ethi/Williamson | nat-en | UTF-8 | 1.360 | 0.9 | 0.036 | 0.146 | 0.065 | 21.0 |  |
| Latn-Geor | nat-en | UTF-8 | 0.681 | 0.3 | 0.031 | 0.123 | 0.058 | 11.8 |  |
| Latn-Grek | nat-en | mixed | 3.360 | 11.3 | 0.231 | 1.863 | 0.715 | 4.7 | 7.0 |
| Latn-Grek/UNGEGN | nat-en | mixed | 2.908 | 17.7 | 0.103 | 1.252 | 0.410 | 7.1 | 9.5 |
| Latn-Gujr | nat-en | UTF-8 | 6.146 | 10.1 | 0.186 | 1.585 | 0.606 | 10.1 | 14.7 |
| Latn-Guru | nat-en | UTF-8 | 6.147 | 10.3 | 0.183 | 1.641 | 0.619 | 9.9 | 14.1 |
| Latn-Hang | nat-en | UTF-8 | 4.115 | 9.7 | 0.093 | 1.234 | 0.502 | 8.2 | 10.1 |
| Latn-Hebr | nat-en | UTF-8 | 2.254 | 11.0 | 0.101 | 0.725 | 0.267 | 8.5 | 13.6 |
| Latn-Hira | nat-en | mixed | 5.402 | 20.9 | 0.133 | 1.563 | 0.539 | 10.0 | 13.3 |
| Latn-Jamo | nat-en | UTF-8 | 3.974 | 10.2 | 0.093 | 0.782 | 0.506 | 7.9 | 9.6 |
| Latn-Kana | nat-en | mixed | 3.121 | 9.7 | 0.097 | 0.751 | 0.281 | 11.1 | 17.0 |
| Latn-Knda | nat-en | UTF-8 | 6.143 | 10.1 | 0.183 | 1.572 | 0.599 | 10.3 | 14.8 |
| Latn-Mlym | nat-en | UTF-8 | 6.129 | 10.2 | 0.184 | 1.573 | 0.599 | 10.2 | 14.8 |
| Latn-Orya | nat-en | UTF-8 | 6.182 | 10.5 | 0.186 | 1.586 | 0.610 | 10.1 | 14.6 |
| Latn-Syrc | nat-en | UTF-8 | 0.604 | 0.3 | 0.032 | 0.081 | 0.046 | 13.2 |  |
| Latn-Taml | nat-en | UTF-8 | 6.176 | 10.6 | 0.184 | 1.578 | 0.599 | 10.3 | 14.9 |
| Latn-Telu | nat-en | UTF-8 | 6.099 | 10.2 | 0.183 | 1.573 | 0.602 | 10.1 | 14.6 |
| Latn-Thaa | nat-en | UTF-8 | 1.851 | 2.1 | 0.050 | 0.351 | 0.151 | 12.3 | 18.3 |
| Latn-Thai | nat-en | mixed | 3.461 | 9.4 | 0.087 | 0.721 | 0.269 | 12.9 | 19.1 |
| lt-Lower | nat-en | UTF-8 | 1.132 | 6.7 | 0.074 | 0.151 | 0.100 | 11.3 |  |
| lt-Title | nat-en | UTF-8 | 5.589 | 25.2 | 0.407 | 0.887 | 0.642 | 8.7 |  |
| lt-Upper | nat-en | UTF-8 | 1.537 | 5.1 | 0.071 | 0.131 | 0.091 | 16.9 |  |
| Malayalam-InterIndic | pool-Mlym | UTF-8 | 0.268 | 0.2 | 0.035 | 0.061 | 0.043 | 6.2 |  |
| mk-mk_Latn/BGN | pool-mk | UTF-8 | 0.706 | 0.6 | 0.039 | 0.122 | 0.061 | 11.6 |  |
| Mlym-Arab | pool-Mlym | UTF-8 | 1.037 | 6.1 | 0.077 | 0.254 | 0.125 | 8.3 |  |
| Mlym-Beng | pool-Mlym | UTF-8 | 0.905 | 5.7 | 0.067 | 0.288 | 0.126 | 7.2 |  |
| Mlym-Deva | pool-Mlym | UTF-8 | 0.923 | 5.4 | 0.064 | 0.220 | 0.106 | 8.7 |  |
| Mlym-Gujr | pool-Mlym | UTF-8 | 0.880 | 5.6 | 0.067 | 0.222 | 0.108 | 8.1 |  |
| Mlym-Guru | pool-Mlym | UTF-8 | 0.896 | 5.6 | 0.065 | 0.261 | 0.117 | 7.6 |  |
| Mlym-Knda | pool-Mlym | UTF-8 | 0.891 | 5.5 | 0.064 | 0.217 | 0.105 | 8.5 |  |
| Mlym-Latn | pool-Mlym | UTF-8 | 1.306 | 6.9 | 0.089 | 0.591 | 0.221 | 5.9 | 9.9 |
| Mlym-Orya | pool-Mlym | UTF-8 | 0.904 | 5.5 | 0.066 | 0.292 | 0.126 | 7.2 |  |
| Mlym-Taml | pool-Mlym | UTF-8 | 0.920 | 5.5 | 0.064 | 0.289 | 0.124 | 7.4 |  |
| Mlym-Telu | pool-Mlym | UTF-8 | 0.891 | 5.6 | 0.065 | 0.215 | 0.105 | 8.5 |  |
| Mlym-ur | pool-Mlym | UTF-8 | 0.911 | 5.6 | 0.065 | 0.211 | 0.105 | 8.7 |  |
| mn-mn_Latn/BGN | pool-mn | UTF-8 | 0.689 | 5.1 | 0.057 | 0.127 | 0.106 | 6.5 |  |
| mn-mn_Latn/MNS | pool-mn | UTF-8 | 0.373 | 0.5 | 0.042 | 0.107 | 0.059 | 6.3 |  |
| my-am | pool-my | mixed | 4.801 | 12.0 | 0.255 | 1.211 | 0.526 | 9.1 | 17.8 |
| my-ar | pool-my | mixed | 4.814 | 9.1 | 0.376 | 1.031 | 0.575 | 8.4 |  |
| my-chr | pool-my | mixed | 3.542 | 8.4 | 0.210 | 0.994 | 0.423 | 8.4 | 16.6 |
| my-fa | pool-my | mixed | 3.455 | 9.2 | 0.148 | 0.813 | 0.353 | 9.8 | 16.9 |
| my-my_FONIPA | pool-my | mixed | 1.993 | 6.2 | 0.086 | 0.790 | 0.275 | 7.3 | 10.5 |
| my-my_Latn | pool-my | mixed | 2.875 | 11.1 | 0.143 | 0.898 | 0.346 | 8.3 | 14.2 |
| my-Zawgyi | pool-my | mixed | 2.445 | 17.2 | 0.129 | 1.679 | 0.569 | 4.3 | 5.6 |
| Name-Any | gen-Any-Name-from-nat-mix1 | UTF-8 | 2.649 | 0.6 | 0.053 | 0.241 | 0.156 | 17.0 | 25.8 |
| nl-Title | nat-de | UTF-8 | 0.342 | 1.9 | 0.057 | 0.222 | 0.111 | 3.1 |  |
| NumericPinyin-Latin | gen-Latin-NumericPinyin-from-gen-Han-Latin-from-nat-zh | UTF-8 | 2.563 | 7.9 | 0.109 | 0.915 | 0.374 | 6.8 | 9.6 |
| NumericPinyin-Pinyin | gen-Latin-NumericPinyin-from-gen-Han-Latin-from-nat-zh | UTF-8 | 0.239 | 0.3 | 0.034 | 0.072 | 0.044 | 5.4 |  |
| nv-nv_FONIPA | pool-nv | UTF-8 | 1.105 | 5.2 | 0.078 | 0.313 | 0.145 | 7.6 |  |
| Oriya-InterIndic | pool-Orya | UTF-8 | 0.274 | 0.2 | 0.032 | 0.052 | 0.040 | 6.9 |  |
| Orya-Arab | pool-Orya | UTF-8 | 1.005 | 6.1 | 0.074 | 0.263 | 0.124 | 8.1 |  |
| Orya-Beng | pool-Orya | UTF-8 | 0.896 | 5.2 | 0.064 | 0.315 | 0.131 | 6.9 | 13.5 |
| Orya-Deva | pool-Orya | UTF-8 | 0.913 | 5.5 | 0.061 | 0.256 | 0.113 | 8.1 |  |
| Orya-Gujr | pool-Orya | UTF-8 | 0.886 | 5.3 | 0.064 | 0.254 | 0.115 | 7.7 |  |
| Orya-Guru | pool-Orya | UTF-8 | 0.892 | 5.6 | 0.062 | 0.286 | 0.121 | 7.4 |  |
| Orya-Knda | pool-Orya | UTF-8 | 0.883 | 5.5 | 0.061 | 0.249 | 0.111 | 7.9 |  |
| Orya-Latn | pool-Orya | UTF-8 | 1.229 | 6.1 | 0.085 | 0.547 | 0.206 | 6.0 | 10.2 |
| Orya-Mlym | pool-Orya | UTF-8 | 0.890 | 5.4 | 0.061 | 0.282 | 0.120 | 7.4 |  |
| Orya-Taml | pool-Orya | UTF-8 | 0.904 | 5.6 | 0.061 | 0.284 | 0.120 | 7.5 |  |
| Orya-Telu | pool-Orya | UTF-8 | 0.892 | 5.4 | 0.061 | 0.248 | 0.111 | 8.0 |  |
| Orya-ur | pool-Orya | UTF-8 | 0.893 | 5.4 | 0.062 | 0.225 | 0.106 | 8.5 |  |
| Pinyin-NumericPinyin | gen-Han-Latin-from-nat-zh | UTF-8 | 0.147 | 0.2 | 0.033 | 0.048 | 0.041 | 3.6 |  |
| pl-am | pool-pl | UTF-8 | 8.830 | 10.7 | 0.247 | 1.392 | 0.590 | 15.0 | 25.8 |
| pl-ar | pool-pl | UTF-8 | 7.281 | 7.9 | 0.367 | 0.859 | 0.555 | 13.1 |  |
| pl-chr | pool-pl | UTF-8 | 5.262 | 8.0 | 0.201 | 0.784 | 0.369 | 14.3 |  |
| pl-fa | pool-pl | UTF-8 | 4.719 | 8.2 | 0.140 | 0.664 | 0.347 | 13.6 | 22.9 |
| pl-ja | pool-pl | UTF-8 | 3.167 | 6.6 | 0.082 | 0.503 | 0.195 | 16.2 | 28.1 |
| pl-pl_FONIPA | pool-pl | UTF-8 | 1.687 | 4.9 | 0.076 | 0.252 | 0.125 | 13.5 |  |
| pl_FONIPA-ja | pool-pl_FONIPA | UTF-8 | 1.286 | 1.5 | 0.040 | 0.249 | 0.094 | 13.6 | 23.6 |
| ps-ps_Latn/BGN | nat-ar | UTF-8 | 0.790 | 1.5 | 0.054 | 0.189 | 0.090 | 8.8 |  |
| Publishing-Any | nat-en | UTF-8 | 0.179 | 0.3 | 0.035 | 0.053 | 0.042 | 4.3 |  |
| rm_SURSILV-am | pool-rm_SURSILV | UTF-8 | 8.560 | 10.1 | 0.247 | 1.569 | 0.605 | 14.1 | 23.8 |
| rm_SURSILV-ar | pool-rm_SURSILV | UTF-8 | 6.995 | 7.8 | 0.367 | 0.908 | 0.510 | 13.7 |  |
| rm_SURSILV-chr | pool-rm_SURSILV | UTF-8 | 4.942 | 8.3 | 0.202 | 0.840 | 0.374 | 13.2 |  |
| rm_SURSILV-fa | pool-rm_SURSILV | UTF-8 | 4.386 | 7.7 | 0.140 | 0.712 | 0.292 | 15.0 | 28.7 |
| rm_SURSILV-rm_FONIPA_SURSILV | pool-rm_SURSILV | UTF-8 | 1.344 | 1.2 | 0.054 | 0.252 | 0.106 | 12.7 |  |
| ro-am | pool-ro | UTF-8 | 8.935 | 11.5 | 0.263 | 1.480 | 0.618 | 14.5 | 25.1 |
| ro-ar | pool-ro | UTF-8 | 7.805 | 8.6 | 0.379 | 0.985 | 0.614 | 12.7 |  |
| ro-chr | pool-ro | UTF-8 | 5.671 | 8.3 | 0.216 | 0.921 | 0.417 | 13.6 |  |
| ro-fa | pool-ro | UTF-8 | 5.190 | 8.7 | 0.153 | 0.788 | 0.404 | 12.8 | 20.7 |
| ro-ja | pool-ro | UTF-8 | 3.124 | 6.7 | 0.095 | 0.602 | 0.230 | 13.6 | 23.1 |
| ro-ro_FONIPA | pool-ro | UTF-8 | 2.058 | 5.7 | 0.090 | 0.378 | 0.203 | 10.1 | 18.2 |
| ro_FONIPA-ja | pool-ro_FONIPA | UTF-8 | 1.096 | 1.0 | 0.036 | 0.250 | 0.092 | 11.9 | 19.6 |
| ru-ja | nat-ru | UTF-8 | 1.517 | 6.9 | 0.084 | 0.336 | 0.156 | 9.7 |  |
| ru-ru_Latn/BGN | nat-ru | mixed | 0.730 | 7.3 | 0.093 | 0.348 | 0.162 | 4.5 |  |
| ru-zh | nat-ru | UTF-8 | 2.495 | 6.9 | 0.113 | 0.423 | 0.208 | 12.0 |  |
| ru_Latn-ru/BGN | pool-ru_Latn | UTF-8 | 1.306 | 5.4 | 0.073 | 0.326 | 0.142 | 9.2 |  |
| Sarb-gz_Ethi | nat-en | UTF-8 | 0.137 | 0.4 | 0.037 | 0.073 | 0.047 | 2.9 |  |
| sat-am | pool-sat | UTF-8 | 3.147 | 10.0 | 0.237 | 0.709 | 0.604 | 5.2 | 8.6 |
| sat-ar | pool-sat | UTF-8 | 2.710 | 7.7 | 0.356 | 0.583 | 0.434 | 6.2 |  |
| sat-chr | pool-sat | UTF-8 | 1.990 | 7.7 | 0.191 | 0.463 | 0.292 | 6.8 |  |
| sat-fa | pool-sat | UTF-8 | 1.728 | 7.5 | 0.130 | 0.365 | 0.212 | 8.1 |  |
| sat_Olck-sat_FONIPA | pool-sat_Olck | UTF-8 | 0.597 | 0.9 | 0.044 | 0.157 | 0.074 | 8.1 |  |
| sgw_Ethi-Ethi/Gurage_2013 | pool-sgw_Ethi | UTF-8 | 0.173 | 0.2 | 0.034 | 0.076 | 0.045 | 3.8 |  |
| si-am | pool-si | UTF-8 | 4.508 | 11.6 | 0.300 | 0.980 | 0.483 | 9.3 |  |
| si-ar | pool-si | UTF-8 | 4.076 | 8.9 | 0.420 | 0.787 | 0.519 | 7.9 |  |
| si-chr | pool-si | UTF-8 | 3.286 | 9.2 | 0.253 | 0.690 | 0.372 | 8.8 |  |
| si-fa | pool-si | UTF-8 | 2.989 | 8.6 | 0.192 | 0.581 | 0.296 | 10.1 |  |
| si-si_FONIPA | pool-si | UTF-8 | 1.563 | 2.2 | 0.100 | 0.336 | 0.161 | 9.7 |  |
| si-si_Latn | pool-si | UTF-8 | 0.996 | 7.0 | 0.073 | 0.383 | 0.157 | 6.3 | 11.8 |
| Sinh-Latn/UNGEGN | nat-en | UTF-8 | – | 3.1 | 0.040 | 0.073 | 0.050 |  |  |
| sk-am | pool-sk | UTF-8 | 9.365 | 10.9 | 0.245 | 1.485 | 0.614 | 15.2 | 25.4 |
| sk-ar | pool-sk | UTF-8 | 6.988 | 8.1 | 0.366 | 0.864 | 0.508 | 13.8 |  |
| sk-chr | pool-sk | UTF-8 | 5.258 | 7.8 | 0.200 | 0.813 | 0.375 | 14.0 |  |
| sk-fa | pool-sk | UTF-8 | 4.623 | 8.3 | 0.139 | 0.675 | 0.292 | 15.8 | 30.3 |
| sk-ja | pool-sk | UTF-8 | 3.343 | 6.3 | 0.080 | 0.520 | 0.197 | 17.0 | 28.6 |
| sk-sk_FONIPA | pool-sk | UTF-8 | 1.588 | 5.1 | 0.074 | 0.263 | 0.126 | 12.6 |  |
| sk_FONIPA-ja | pool-sk_FONIPA | UTF-8 | 1.491 | 1.1 | 0.037 | 0.247 | 0.092 | 16.3 | 27.2 |
| Spacedhan-Han | gen-Han-Spacedhan-from-nat-zh | UTF-8 | 0.700 | 4.7 | 0.062 | 0.203 | 0.105 | 6.7 |  |
| sr-sr_Latn/BGN | pool-sr | UTF-8 | 0.702 | 0.4 | 0.036 | 0.094 | 0.052 | 13.5 |  |
| Syrc-Latn | gen-Latn-Syrc-from-nat-en | UTF-8 | 0.365 | 0.3 | 0.035 | 0.062 | 0.043 | 8.5 |  |
| ta-ta_FONIPA | pool-ta | UTF-8 | 0.833 | 4.8 | 0.067 | 0.294 | 0.126 | 6.6 |  |
| Tamil-InterIndic | pool-Taml | UTF-8 | 0.259 | 0.3 | 0.032 | 0.060 | 0.041 | 6.4 |  |
| Taml-Arab | pool-Taml | UTF-8 | 0.989 | 6.1 | 0.074 | 0.255 | 0.123 | 8.0 |  |
| Taml-Beng | pool-Taml | UTF-8 | 0.880 | 5.4 | 0.064 | 0.309 | 0.129 | 6.8 |  |
| Taml-Deva | pool-Taml | UTF-8 | 0.894 | 5.5 | 0.061 | 0.226 | 0.105 | 8.5 |  |
| Taml-Gujr | pool-Taml | UTF-8 | 0.861 | 5.9 | 0.064 | 0.235 | 0.110 | 7.8 |  |
| Taml-Guru | pool-Taml | UTF-8 | 0.871 | 5.4 | 0.062 | 0.272 | 0.118 | 7.4 |  |
| Taml-Knda | pool-Taml | UTF-8 | 0.864 | 5.5 | 0.061 | 0.227 | 0.105 | 8.2 |  |
| Taml-Latn | pool-Taml | UTF-8 | 1.247 | 6.6 | 0.085 | 0.590 | 0.217 | 5.7 | 9.4 |
| Taml-Mlym | pool-Taml | UTF-8 | 0.885 | 5.5 | 0.061 | 0.274 | 0.118 | 7.5 |  |
| Taml-Orya | pool-Taml | UTF-8 | 0.868 | 5.8 | 0.064 | 0.287 | 0.123 | 7.0 |  |
| Taml-Telu | pool-Taml | UTF-8 | 0.862 | 5.6 | 0.061 | 0.225 | 0.105 | 8.2 |  |
| Taml-ur | pool-Taml | UTF-8 | 0.873 | 5.8 | 0.062 | 0.215 | 0.103 | 8.4 |  |
| Telu-Arab | pool-Telu | UTF-8 | 1.032 | 6.1 | 0.074 | 0.246 | 0.121 | 8.5 |  |
| Telu-Beng | pool-Telu | UTF-8 | 0.900 | 5.4 | 0.065 | 0.293 | 0.125 | 7.2 |  |
| Telu-Deva | pool-Telu | UTF-8 | 0.910 | 5.6 | 0.061 | 0.216 | 0.102 | 8.9 |  |
| Telu-Gujr | pool-Telu | UTF-8 | 0.874 | 5.4 | 0.064 | 0.210 | 0.103 | 8.5 |  |
| Telu-Guru | pool-Telu | UTF-8 | 0.893 | 5.4 | 0.062 | 0.253 | 0.113 | 7.9 |  |
| Telu-Knda | pool-Telu | UTF-8 | 0.898 | 5.5 | 0.062 | 0.216 | 0.103 | 8.7 |  |
| Telu-Latn | pool-Telu | UTF-8 | 1.287 | 6.5 | 0.086 | 0.572 | 0.213 | 6.0 | 10.1 |
| Telu-Mlym | pool-Telu | UTF-8 | 0.903 | 5.8 | 0.061 | 0.264 | 0.115 | 7.8 |  |
| Telu-Orya | pool-Telu | UTF-8 | 0.889 | 5.3 | 0.064 | 0.261 | 0.117 | 7.6 |  |
| Telu-Taml | pool-Telu | UTF-8 | 0.905 | 5.6 | 0.061 | 0.271 | 0.117 | 7.7 |  |
| Telu-ur | pool-Telu | UTF-8 | 0.896 | 5.5 | 0.063 | 0.209 | 0.102 | 8.7 |  |
| Telugu-InterIndic | pool-Telu | UTF-8 | 0.267 | 0.3 | 0.032 | 0.057 | 0.040 | 6.6 |  |
| Thaa-Latn | gen-Latn-Thaa-from-nat-en | UTF-8 | 0.617 | 1.6 | 0.040 | 0.185 | 0.078 | 7.9 |  |
| Thai-Latn | nat-th | mixed | 1.270 | 6.3 | 0.077 | 0.798 | 0.274 | 4.6 | 6.4 |
| Thai-ThaiLogical | nat-th | mixed | 0.192 | 0.5 | 0.036 | 0.098 | 0.054 | 3.6 |  |
| Thai-ThaiSemi | nat-th | UTF-8 | 0.114 | 0.2 | 0.032 | 0.058 | 0.040 | 2.9 |  |
| ThaiLogical-Latin | gen-Thai-ThaiLogical-from-nat-th | UTF-8 | 0.282 | 0.3 | 0.036 | 0.079 | 0.047 | 6.0 |  |
| ThaiLogical-Thai | gen-Thai-ThaiLogical-from-nat-th | mixed | 0.402 | 0.6 | 0.034 | 0.106 | 0.054 | 7.5 |  |
| ThaiSemi-Thai | gen-Thai-ThaiSemi-from-nat-th | UTF-8 | 0.096 | 0.1 | 0.029 | 0.042 | 0.037 | 2.6 |  |
| tk_Cyrl-tk/BGN | pool-tk_Cyrl | UTF-8 | 0.660 | 2.0 | 0.053 | 0.135 | 0.086 | 7.7 |  |
| tlh-am | pool-tlh | UTF-8 | 9.917 | 10.4 | 0.231 | 1.783 | 0.655 | 15.1 | 23.4 |
| tlh-ar | pool-tlh | UTF-8 | 7.637 | 7.5 | 0.350 | 0.870 | 0.492 | 15.5 |  |
| tlh-chr | pool-tlh | UTF-8 | 5.745 | 7.0 | 0.186 | 0.827 | 0.359 | 16.0 |  |
| tlh-fa | pool-tlh | UTF-8 | 5.023 | 7.1 | 0.124 | 0.672 | 0.273 | 18.4 | 33.8 |
| tlh-tlh_FONIPA | pool-tlh | UTF-8 | 1.687 | 5.0 | 0.060 | 0.377 | 0.145 | 11.6 | 19.9 |
| tr-Lower | nat-tr | UTF-8 | 0.246 | 1.1 | 0.050 | 0.158 | 0.091 | 2.7 |  |
| tr-Title | nat-tr | UTF-8 | 4.590 | 19.5 | 0.343 | 0.738 | 0.541 | 8.5 |  |
| tr-Upper | nat-tr | UTF-8 | 0.689 | 0.5 | 0.042 | 0.100 | 0.058 | 12.0 |  |
| ug-Latin | pool-ug | UTF-8 | 1.201 | 5.2 | 0.068 | 0.184 | 0.103 | 11.6 |  |
| ug-ug_FONIPA | pool-ug | UTF-8 | 0.493 | 0.5 | 0.042 | 0.104 | 0.058 | 8.5 |  |
| uk-uk_Latn/BGN | pool-uk | UTF-8 | 0.687 | 5.2 | 0.058 | 0.145 | 0.085 | 8.1 |  |
| und_FONIPA-ar | pool-und_FONIPA | UTF-8 | 4.276 | 6.5 | 0.275 | 0.576 | 0.398 | 10.7 |  |
| und_FONIPA-chr | pool-und_FONIPA | UTF-8 | 2.686 | 6.9 | 0.178 | 0.520 | 0.294 | 9.1 |  |
| und_FONIPA-fa | pool-und_FONIPA | UTF-8 | 2.174 | 6.4 | 0.109 | 0.427 | 0.242 | 9.0 | 16.3 |
| und_FONIPA-und_FONXSAMP | pool-und_FONIPA | UTF-8 | 1.154 | 6.1 | 0.064 | 0.194 | 0.106 | 10.9 |  |
| und_FONXSAMP-und_FONIPA | pool-und_FONXSAMP | UTF-8 | 1.569 | 7.4 | 0.070 | 0.282 | 0.269 | 5.8 | 7.9 |
| uz_Cyrl-uz/BGN | pool-uz_Cyrl | UTF-8 | 0.789 | 1.1 | 0.044 | 0.130 | 0.067 | 11.8 |  |
| uz_Cyrl-uz_Latn | pool-uz_Cyrl | UTF-8 | 0.883 | 6.9 | 0.088 | 0.254 | 0.150 | 5.9 |  |
| uz_Latn-uz_Cyrl | nat-tr | UTF-8 | 1.526 | 6.1 | 0.066 | 0.380 | 0.160 | 9.6 | 16.3 |
| vec-vec_FONIPA | pool-vec | UTF-8 | 3.914 | 6.1 | 0.099 | 0.447 | 0.192 | 20.4 |  |
| xh-am | pool-xh | UTF-8 | 7.404 | 10.0 | 0.240 | 1.499 | 0.620 | 11.9 | 19.4 |
| xh-ar | pool-xh | UTF-8 | 6.231 | 7.3 | 0.359 | 0.831 | 0.496 | 12.6 |  |
| xh-chr | pool-xh | UTF-8 | 4.649 | 7.2 | 0.195 | 0.787 | 0.366 | 12.7 |  |
| xh-fa | pool-xh | UTF-8 | 3.963 | 7.0 | 0.133 | 0.631 | 0.274 | 14.5 | 28.1 |
| xh-xh_FONIPA | pool-xh | UTF-8 | 1.000 | 0.8 | 0.046 | 0.206 | 0.113 | 8.8 | 15.1 |
| yo-yo_BJ | nat-en | UTF-8 | 0.138 | 4.9 | 0.055 | 0.095 | 0.070 | 2.0 |  |
| Zawgyi-my | pool-Zawgyi | mixed | 3.665 | 23.0 | 0.106 | 1.244 | 0.443 | 8.3 | 10.9 |
| zh_Latn_PINYIN-ru | pool-zh_Latn_PINYIN | UTF-8 | 2.496 | 6.9 | 0.076 | 0.435 | 0.274 | 9.1 | 12.5 |
| zu-am | pool-zu | UTF-8 | 7.557 | 10.1 | 0.241 | 1.504 | 0.626 | 12.1 | 19.7 |
| zu-ar | pool-zu | UTF-8 | 6.358 | 7.5 | 0.361 | 0.811 | 0.490 | 13.0 |  |
| zu-chr | pool-zu | UTF-8 | 4.534 | 7.2 | 0.196 | 0.753 | 0.361 | 12.6 |  |
| zu-fa | pool-zu | UTF-8 | 3.967 | 7.2 | 0.135 | 0.611 | 0.273 | 14.5 | 28.7 |
| zu-zu_FONIPA | pool-zu | UTF-8 | 0.922 | 0.8 | 0.049 | 0.167 | 0.080 | 11.5 |  |
<!-- /comparison:table -->
