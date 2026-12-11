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

`xlit --list-transforms` lists every name it knows (453 transforms, the built-in
ones marked `[built-in]`), one per line with its aliases.
`--rules-file=<file>` applies rules of your own (plain `tRule` text, in the syntax
of UTS #35) instead of a named transform.

Other options:

| Option | Effect |
|---|---|
| `--lines` | Transform each line as a text of its own (§2) |
| `--plan` | Report how the transform would be implemented, then exit |
| `--thread-num=<n>` | The number of threads |
| `--transforms-dir=<dir>` | Another directory of CLDR transform files |
| `--use-ICU=<regex>` | Apply the transforms whose names match by ICU (§4) |
| `--version` | The versions of xlit, CLDR, ICU, LLVM and Unicode |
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
9 s, and over a minute for the largest, such as Jpan-Latn). The compiled kernels
are kept in an object cache, so later runs of the same transform start in about
0.1 s. Kernels shared by several transforms are compiled once.

The cache is `~/.parabix/objcache`, or `$PARABIX_OBJECT_CACHE_DIR`. An installation
for all users can have a system-wide cache, filled when it is installed; see
[doc/install.md](doc/install.md). Entries not used for a week are removed. The
cache options are in [doc/using-the-tools.md](doc/using-the-tools.md).

## 4. Comparing with ICU

If xlit is built with ICU (found when it is configured), `--use-ICU=<regex>` applies
the transforms whose names match the regex by ICU instead, from the same rule
files. To compare a whole transform:

```
xlit Greek-Latin input.txt > xlit.txt
xlit --use-ICU='.*' Greek-Latin input.txt > icu.txt
cmp xlit.txt icu.txt
```

A bare `--use-ICU` does **not** select ICU (xlit stops with an error). Use
`--use-ICU='.*'` for every step, or name the steps you want
(`--use-ICU='Any-NFD|Greek-Latin'`). `--use-ICU=0` applies nothing by ICU, not even
the transforms that xlit does not implement, which it otherwise leaves to ICU.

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
[doc/ICU-uconv-CLDR-issues.md](doc/ICU-uconv-CLDR-issues.md).

**Speed.** On 20 MB of text in each transform's source script, xlit with 4
threads against `uconv -x` (ICU 79.1, one thread) on an Apple M3. The xlit times
are from 2026-12-02 and leave out the start-up time, which is about 0.1 s when the
transform is cached:

| Transform | Input | uconv, s | xlit, s | Ratio |
|---|---|---:|---:|---:|
| Any-NFC | mixed scripts | 0.42 | 0.011 | 38 |
| Latin-ASCII | English | 2.99 | 0.031 | 97 |
| Cyrl-Latn | Russian | 0.85 | 0.115 | 7.4 |
| Deva-Latn | Hindi words | 1.27 | 0.169 | 7.5 |
| Arab-Latn | Arabic | 1.25 | 0.208 | 6.0 |
| Hani-Latn | Chinese | 36.1 | 0.606 | 60 |
| Hang-Latn | Korean | 1.71 | 1.063 | 1.6 |
| fa-fa_FONIPA | Persian | 1.58 | 1.338 | 1.2 |

Over all 446 transforms timed both ways, xlit's median rate is about 280 MB/s
against uconv's 19 MB/s, and the median ratio is 17. The one transform where xlit
was slower, Kana-Latn, has since been made about three times faster. [doc/xlit.md](doc/xlit.md) §10 has the compile and run times of every
transform.

## 6. Building and installing

xlit alone, installed under `~/.local`:

```
cmake -DCMAKE_BUILD_TYPE=Release -DARTIFACT_MODE=Single -DPARABIX_BUILD_TESTS=OFF ..
make -j8 install-xlit
```

See [README.md](README.md) for the dependencies and [doc/install.md](doc/install.md)
for the other ways to install. The CLDR data is installed with xlit, under CLDR's
license ([third_party/cldr/LICENSE](third_party/cldr/LICENSE)).
