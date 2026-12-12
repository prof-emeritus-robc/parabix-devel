# Working plan: xlit compared with the modified uconv

Status: plan, 2026-12-11. Step 1 (the survey changes) is done; pass 1 is
scheduled for the night of 2026-12-11 with passes 2 and 3
(`~/xlit-icu-comparison-2026-12/overnight.sh`: 22:00, 01:00, 02:30, then
compare). When the work is done, fold what remains
true into `doc/xlit-ICU-comparison.md` (the result) and the summary documents,
and remove this plan (see CLAUDE.md, Documentation).

## Goal

A document, `doc/xlit-ICU-comparison.md`, comparing xlit with uconv over every
CLDR transform both support, on the 20 MB corpus of each transform
(`QA/xlit/TestData/inputs.json`):

- speed: uconv against xlit's cold and warm start-up and its run times with
  1 and 4 threads;
- correctness: a short prose section on the differences, explained by cause,
  not columns of two-way comparisons between tools.

## The uconv

`~/icu-79.1/uconv-fixed/uconv`: uconv of ICU 79.1 with the fix of ICU-22413
(`uconv -x` ends a chunk only at LS and PS among the characters with the bits
of 0x2028, not after one BMP character in eight; doc/ICU-uconv-CLDR-issues.md,
"uconv"), linked with `~/icu-79.1/install/lib`. The same fix is the commit
2a5e91c4cf of `~/icu-fork` (branch `ICU-22413-uconv-chunk`), on ICU trunk
(80.0.1), not built. The 79.1 build is used so that the fix is the only
difference from the uconv of `QA/xlit/TestOutput/uconv-79.1` and the ICU4C 79.1
that `xlit --use-ICU` loads; trunk would also bring other ICU changes and its
own transform data.

uconv still transliterates the text a paragraph at a time: each chunk ends
after CR, LF, CR LF, U+0085, U+2028 or U+2029, the end included. So a chunk's
start is a text start but its end is a text end only on the last line.

## Measurements

A *pass* (`xlit_icu_survey.py run --pass N`) measures each transform once, back
to back so that both tools see the same state of the machine:

| column | measurement |
|---|---|
| uconv | `uconv -f utf-8 -t utf-8 -x <ID> <corpus>`, wall time |
| cold | pass 1 only: xlit on the corpus's first line, an emptied object cache of its own (`--compile-threads=3 -thread-num=4`) |
| warm | the same in the default object cache, after an untimed run of each thread count that compiles what the cache lacks |
| 1t, 4t | xlit `-thread-num=1` / `4` on the corpus, full wall time (warm start-up included); the warm time of that thread count is also measured |

Three passes, spaced through one night (22:00, 01:00, 02:30), so that a period
of a busy machine affects at most one of the three. The cold time is measured
once: it is dominated by compilation, which varies little (the cold times of
`~/xlit-icu-survey-2026-12-10A` are an earlier measurement of them). The other
runs use the default object cache, as an installed xlit does. Each other
measurement is the least over the passes (best of 3); the
raw times are kept (`pass<N>.jsonl`; the uconv times also in the run cache's
`times`) to show the spread. Each pass checks the 4-thread output against the
1-thread one, and outputs that differ between passes are reported
(`pass_differ`).

Derived columns:

- **speedup 4t** = uconv ÷ 4t;
- **speedup limit** = uconv ÷ (4t − warm₄): the speedup with the start-up
  removed. Noisy where the run is close to the warm time; shown only where 4t
  exceeds about 2 × warm.

Conditions: the installed xlit (`/usr/local/bin/xlit`, revision 8e70c9913:
segment stride cap on; ICU 79.1; its CLDR transforms in
`/usr/local/share/parabix/cldr`, identical to `third_party/cldr`), nothing else
running, the four performance cores (M3). The installed xlit is the single-library
build, as an installation is, and starts up a little faster than a build
directory's xlit with its many dylibs (warm Hira-Kana: 0.076 s against
0.087 s for build23). Before each pass, check that the installed xlit is
still the one of the earlier passes (`xlit --version`); one reinstalled
between passes makes them incomparable.

Time (from 2026-12-10A): uconv on all 448 transforms it knows takes about 23
minutes (Han-Latin/Names, Hani-Latn and Hant-Latn about 40 s each), xlit's
warm and timed runs about 10 minutes, the cold compilations about 55 minutes.
Pass 1 (cold, then compiling again into the default cache) takes about
2.5 hours, passes 2 and 3 about 35 minutes each. `compare` runs after pass 3,
untimed, with `--compare-threads 4` (xlit in the default object cache, the JVM
on all processors): under an hour, the ICU4J runs on each line having been
made ahead by `prefill` (ICU4J 79.1's cache was empty).

## Correctness

The outputs of xlit (whole text) and the modified uconv, by SHA-256. A
difference is explained, by `compare`, by:

- **data**: uconv uses ICU 79.1's own data for the transform, xlit the CLDR
  rules of `third_party/cldr` (CLDR 49+12 and the `cldr-local:` commits);
  shown by ICU applying ICU's data instead of the rules (`uconv=data`);
- **paragraphs**: uconv's chunking (above); shown by ICU applying the rules to
  each chunk, its end included (ICU4JRun mode `paragraphs`, code
  `uconv=paragraphs`), and by xlit `--lines`;
- **an issue** of doc/ICU-uconv-CLDR-issues.md (`#code`);
- otherwise unexplained: each one investigated, and confirmed bugs go to
  doc/known-bugs.md.

ICU4C and ICU4J serve only as these explainers (untimed). Their timed columns,
the `pieces` distinction of the unpatched uconv, and the `--with-lines`
timings are dropped. The document gives the number of transforms in each
class, the transforms of each issue, and the unexplained ones.

The explainers use ICU4J 79.1 (`~/icu4j/icu4j-79.1.jar`, from Maven Central,
SHA-1 checked), so `uconv=data` uses the same version of ICU's data as the
uconv.

## Survey changes (step 1, done)

- `icu_run_cache.py`: `--uconv-tag` gives a modified uconv a directory of its
  own (`uconv-79.1+ICU-22413`); a uconv directory records its binary
  (`uconv.json`, path and digest) and refuses the runs of another (the patched
  uconv reports ICU 79.1, so it would otherwise have taken the unpatched runs
  from `uconv-79.1`); each run records its raw times.
- `xlit_icu_survey.py run --pass N`, as above; `compare` and `report` combine
  the passes; with `--uconv-tag`, compare explains by `paragraphs` instead of
  `pieces`.
- `ICU4JRun.java`: mode `paragraphs`.
- `compare` uses the default object cache (it measures no compilation) and
  takes `--compare-threads N`; `prefill --from <earlier survey>` makes ahead,
  untimed, the ICU4J runs compare will likely need.

## Steps

1. Survey changes (done).
2. Passes 1, 2 and 3 overnight, then `compare`.
3. Check the passes' spread and `pass_differ`.
4. Report: the per-transform table (transform, mode, uconv, cold, warm, 1t,
   4t, speedup 4t, speedup limit) and summaries (geometric means by mode);
   the correctness prose. Write `doc/xlit-ICU-comparison.md`, list it in
   CLAUDE.md, and note in doc/ICU-uconv-CLDR-issues.md that the comparison
   uses the patched uconv.
5. Unify `xlit_icu_survey.py` and `xlit_perf_survey.py`: one module for
   inputs, transform lists, timed runs, passes and resumption, behind one
   front end (`pass`, `compare`, `report`); the perf survey's plan digests,
   `--update-changed-plans`, kernel counts and `--reference-args` become
   options of `pass`. Retire `xlit_perf_survey.py`.

## Commands

From the source tree (`A` the common arguments):

```
A=(--out ~/xlit-icu-comparison-2026-12 --xlit /usr/local/bin/xlit
   --icu4j-jar ~/icu4j/icu4j-79.1.jar
   --uconv ~/icu-79.1/uconv-fixed/uconv --uconv-tag ICU-22413)
python3 tools/ldml/xlit_icu_survey.py prefill "${A[@]}" --from ~/xlit-icu-survey-2026-12-10A --stop-at 21:30
python3 tools/ldml/xlit_icu_survey.py run --pass 1 "${A[@]}"
python3 tools/ldml/xlit_icu_survey.py run --pass 2 "${A[@]}"
python3 tools/ldml/xlit_icu_survey.py run --pass 3 "${A[@]}"
python3 tools/ldml/xlit_icu_survey.py compare --compare-threads 4 "${A[@]}"
```
