# xlit

`xlit` applies the transforms of the [Unicode CLDR](https://cldr.unicode.org)
(transliterations such as Greek-Latin and Russian-Latin/BGN, script conversions,
Unicode normalization and case mappings), with results that agree with ICU's.
Each transform is compiled into a Parabix pipeline that works on SIMD bit streams,
over several threads.

```
$ echo 'Привет мир' | xlit Russian-Latin/BGN
Privet mir
```

How xlit turns rules into pipelines is in [doc/xlit.md](doc/xlit.md); this page is
about using it.

## 1. Usage

```
xlit [options] <transform> [input]
```

The input is a file, or the standard input if there is none or it is `-`. The
output goes to the standard output, or to a file with `--output=<file>`. The input
and output are UTF-8. Ill-formed input is replaced by U+FFFD unless
`--input-errors=drop` (removed) or `--input-errors=abort` is given. With `abort`,
xlit transforms the text before the first ill-formed byte, reports its offset
and exits with status 4. `--report-input-errors` also reports, on the standard
error, how many ill-formed subparts the input had and where the first is.
`xlit --check-input [<file>]` only checks the input: it prints whether it is
well-formed (exit status 0) or the count and first offset of its errors (4).

**Naming a transform.** A transform can be named by any of:

- its CLDR ID: `Greek-Latin`, `Russian-Latin/BGN`, `Any-NFD`;
- an alias given in its CLDR file: `Grek-Latn`, `ru-ru_Latn/BGN`;
- a BCP 47 transform ID (`-t-` extension): `und-Latn-t-und-cyrl`.

A name that is none of these falls back, as UTS #35 (Part 2, Inheritance)
describes: `ru_RU-Latn`, `ru-Latn` or `Latn-ru` find the Cyrillic transforms,
`ja-Latn` finds `Jpan-Latn`, `az_AZ-Lower` finds `az-Lower`, and a language may
be named in English (`Russian-Latin`, `Simplified Chinese-Latin`).  Each locale is
filled in by likely subtags and shortened step by step (`ru_RU`: `ru_Cyrl_RU`,
`ru_Cyrl`, `ru_RU`, `ru`), then replaced by its script and the language's other
scripts; the variant is dropped last.  xlit then says on stderr which
transform it used (`xlit: ru-Latn resolved as Cyrl-Latn by fallback`).
`--explain-name=<name>` prints each name tried, and `--name-fallback=icu`
follows ICU 79.1's order instead (as `uconv -x`; `off`: no fallback).

`xlit --list-transforms` lists every name it knows (453 transforms, the built-in
ones marked `[built-in]`), one per line with its aliases.
`--rules-file=<file>` applies rules of your own (plain `tRule` text, in the syntax
of UTS #35) instead of a named transform.

Other options:

| Option | Effect |
|---|---|
| `--lines` | Transform each line as a text of its own (§2) |
| `--explain-name=<name>` | Print how the name is resolved, then exit |
| `--name-fallback=spec\|icu\|off` | How an unknown name falls back (default `spec`, UTS #35) |
| `--plan` | Report how the transform would be implemented, then exit |
| `--thread-num=<n>` | The number of threads (by default the performance cores, at most 8; `PARABIX_THREADS` sets another default) |
| `--transforms-dir=<dir>` | Another directory of CLDR transform files |
| `--version` | The versions of xlit, CLDR, LLVM and Unicode |
| `--help`, `--help-hidden` | The options, and the options for developers too |

## 2. `--lines`

Without `--lines`, the whole input is one text, as `Transliterator::transliterate`
sees a string: a rule's context can look across a line break, and a rule anchored
at the start or end of the text (`[$]` in the rules) matches only at the start or
end of the input.

With `--lines`, each line is transformed as a text of its own: contexts stop at the
line's edges, and the start and end of each line are the start and end of a text.
The whole input is still transformed in one run, so this costs about the same.

Use `--lines` when each line is a separate item (a word list, names, the cases of
the CLDR test data), and to compare with `uconv -x`, which transforms its input
line by line. For running text, the default is usually what you want, and for most
transforms both give the same output.

## 3. The first run and the object cache

xlit compiles its pipeline when it starts. The first run of a transform compiles
all its kernels, which takes a few seconds for most transforms (a median of about
5 s, and about a minute for the largest, such as Hani-Latn). The compiled kernels
are kept in an object cache, so later runs of the same transform start in about
0.1 s. Kernels shared by several transforms are compiled once.

The cache is `~/.parabix/objcache`, or `$PARABIX_OBJECT_CACHE_DIR`. An installation
for all users can have a system-wide cache, filled when it is installed; see
[doc/install.md](doc/install.md). Entries not used for a week are removed. The
cache options are in [doc/using-the-tools.md](doc/using-the-tools.md).

## 4. Comparing with ICU

xlit does not apply ICU. To compare with ICU's own transforms, run `uconv -x`
on the same input, with `--lines`, as uconv transforms its input line by line:

```
xlit --lines Greek-Latin input.txt > xlit.txt
uconv -f utf-8 -t utf-8 -x Greek-Latin input.txt > icu.txt
cmp xlit.txt icu.txt
```

uconv applies the rules of ICU's own data, which may be from another CLDR release.
To apply ICU4C to the rules xlit reads, use `tools/ldml/ICU4CRun.cpp` (how to
build it and its commands are in its header), as `tools/ldml/xlit_survey.py` does.

When xlit and ICU differ, the cause may be in ICU, in `uconv`, or in the CLDR
rules: [doc/ICU-uconv-CLDR-issues.md](doc/ICU-uconv-CLDR-issues.md) lists the known
cases, and the differences from ICU that are intended. If you find another, please
open an issue with the transform, the input and both outputs.

## 5. CLDR version, speed and agreement

The transforms are those of CLDR 49 (release-49-12, `267bae66b`), in
[third_party/cldr](third_party/cldr), with a few local fixes
(`git diff cldr-upstream -- third_party/cldr`). They are installed with xlit; another
CLDR checkout can be used with `$PARABIX_CLDR_DIR` or `--transforms-dir`.
`xlit --version` names the directory and the release.

**Agreement.** xlit implements 424 of the 425 transforms defined by CLDR, and all
28 built-in ones. It gives the expected results of all the CLDR test files of the
transforms it implements. On up to 500 lines per transform of CLDR test data and
natural text, it agrees with ICU4C and ICU4J apart from the cases listed in
[doc/ICU-uconv-CLDR-issues.md](doc/ICU-uconv-CLDR-issues.md). On a 20 MB input
per transform, xlit gives the output of ICU4C or ICU4J, or both, for 442 of the 452
transforms measured; each of the other 10 is a documented ICU issue
([doc/xlit-ICU-comparison.md](doc/xlit-ICU-comparison.md) §3).

**Speed.** On 20 MB of text in each transform's source script, xlit with 4
threads against `uconv -x` (ICU 79.1, one thread) on an Apple M3 (uconv measured
2026-12-11/12, xlit 2026-12-14). The xlit times include the warm start-up (the transform's kernels
already in the object cache; 0.066 s at the median):

| Transform | Input | uconv, s | xlit, s | Ratio |
|---|---|---:|---:|---:|
| Any-NFC | mixed scripts | 0.38 | 0.060 | 6.4 |
| Latin-ASCII | English | 2.82 | 0.111 | 25 |
| Cyrl-Latn | Russian | 0.86 | 0.173 | 4.9 |
| Deva-Latn | Hindi words | 1.28 | 0.217 | 5.9 |
| Arab-Latn | Arabic | 1.16 | 0.258 | 4.5 |
| Hani-Latn | Chinese | 34.8 | 1.715 | 20 |
| Hang-Latn | Korean | 1.93 | 0.870 | 2.2 |
| fa-fa_FONIPA | Persian | 1.57 | 0.862 | 1.8 |
| ConjoiningJamo-Latin | Korean, NFD | 0.57 | 0.333 | 1.7 |

xlit is faster on all 447 transforms that both run: 8.2 times as fast (geometric
mean), from 1.7 times (ConjoiningJamo-Latin, whose insertion rules run on code
points) to 25 times (Latin-ASCII). Run one after another, the 447 take uconv
1079 s and xlit 108 s. With the start-up left out, where the run is long enough to
tell, xlit is 13.4 times as fast: the speedup to expect on very large inputs. A cold
start, which compiles the transform's kernels, takes 5.1 s at the median; it is paid
once per transform and machine. [doc/xlit-ICU-comparison.md](doc/xlit-ICU-comparison.md)
has the method and the figures of every transform, and [doc/xlit.md](doc/xlit.md)
§10 the compile times.

## 6. Building and installing

xlit alone, installed under `~/.local`:

```
cmake -DCMAKE_BUILD_TYPE=Release -DARTIFACT_MODE=Single -DPARABIX_BUILD_TESTS=OFF ..
make -j8 install-xlit
```

See [README.md](README.md) for the dependencies and [doc/install.md](doc/install.md)
for the other ways to install. The CLDR data is installed with xlit, under CLDR's
license ([third_party/cldr/LICENSE](third_party/cldr/LICENSE)).
