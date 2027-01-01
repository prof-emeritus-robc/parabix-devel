# icgrep on the ReDoS examples

How icgrep's time grows on the regular expressions that the ReDoS
(regular expression denial of service) literature cites, beside three other
engines: Python's `re` and PCRE2 (`grep -P`), which backtrack, and ripgrep,
which, like icgrep, does not.

The 461 patterns are those of [redos-examples.md](redos-examples.md) (41
sources, 2013 to 2026; each entry names where it is printed).  Each pattern is
labelled by its sources as `vulnerable` (359), `fixed` (73, a repair printed
beside a vulnerable one), `other` (24, a contrast case) or `schema` (5, a
template such as `(.*a){x}`).  About 110 entries were rebuilt from damaged PDF
text; their notes say so.

## Findings

Measured on 2026-12-28 on a cloud machine with 4 cores (Intel Xeon at
2.3 GHz, AVX-512), icgrep built in Release from master `ab26376` with LLVM 18
(the branch starts at `afef4c1`, which changes only the test scripts).

1. **icgrep is linear on every pattern it accepts.**  It accepts 410 of the
   461.  On each of them its time grows linearly from 64 bytes to 256 MiB,
   also on the inputs that blow up a backtracking engine at 64 bytes.  Its slowest case
   takes 5.6 s at 256 MiB; the median runs at 5.3 GB/s with its default
   threads (4 here) and 4.1 GB/s with one.
2. **The backtracking engines are not.**  Python's `re` takes 2 s or more,
   or does not finish in 10 s, on 204 patterns (171 of them vulnerable); 96
   do so at 4 KiB or less, and 74 at 256 bytes or less.  `grep -P` stops
   with "exceeded PCRE's backtracking limit" on 158 patterns (38 at 64 bytes),
   and takes 2 s or more on 62.  Between them, they fail on 210 of the 359
   vulnerable patterns.
3. **Several "fixed" patterns are still slow when searched.**  22 of the 73
   repairs take Python 2 s or more, nearly all quadratically: a repair that
   is linear when matched at one place is quadratic when searched for at
   every start (`a[^b]*b[^c]*c`, `x{2,}y`, `[^;]*[;].*`).  One,
   `D[oD]?(\[[^\[\]]*\]|\s+){0,10}MMMM?` (R333, the bounded-quantifier
   mitigation that Snyk suggests for moment.js, R188), still blows up at 64
   bytes: the bound of 10 leaves up to ten `\s+` in a row.
4. **ripgrep is linear too, with one exception.**  It accepts 377 patterns
   and is linear on 376.  On `(a{1,1000}){1,1000}$` (R338) it takes 0.5 s
   on an empty file and does not finish 1 KiB in 10 s; icgrep takes 0.23 s at
   256 MiB.
5. **icgrep against ripgrep.**  At 16 MiB, where both finished 372 patterns,
   icgrep's start-up of about 40 ms (with a warm object cache), against about
   4 ms for ripgrep, decides most cases: icgrep is faster in wall time on
   129, and on 289 once each engine's empty-file time is taken off.  ripgrep
   is far faster on the patterns where icgrep is slowest (item 6), and icgrep
   is far faster on large bounded repetitions (`ab*\w{1024}c`: 0.07 s against
   0.36 s) and on some repetitions that ripgrep's DFA handles badly
   (`^(a?)+a{100}$`, `a*a*`, `.*.*`).
6. **icgrep's slow cases are linear but 100 times below its median.**  The
   slowest dozen run at 50 to 170 MB/s at 256 MiB, most with the same shape: a
   repetition of an alternation or a group whose body can end in several
   places, on a long run that the body keeps matching:
   `^(\d+|(\d*\.\d+))+$` (49 MB/s), `^("(\\["\\]|[^"])*"|[^\n])*$` (54),
   `D[oD]?(\[[^\[\]]*\]|\s+)+MMMM?` (65), `\"(?:\\.|[^\"\\\r\n])*\"|…`
   (94), `^(\w+\s)*\w*$` (127), `a(ba*)+$` (141).  ripgrep runs the same
   inputs at 500 MB/s or more.  More threads do not help them: with one
   thread they run at the same speed.  These are worth a look for the PXRE
   compiler.
7. **icgrep rejects 51 patterns, nearly all by design.**  20 have
   back-references to captures of varying length or distance
   (`(a*)b\1`, `<([a-z]+)>…</\1>`), which PXRE refuses (doc/pxre.md §5);
   6 have atomic groups (§8.1) and 2 have back-references to captures inside
   lookarounds, which PXRE does not support;
   2 need a bounded repetition expanded past
   `--max-repetition-expansion=10`, among them the classic `^(.*?,){11}P`
   (R308; doc/pxre.md §8.3).  The other 21 are syntax that PCRE accepts and
   PXRE does not, or text damaged in the sources:
   - a `{` that starts no quantifier, read by PCRE as a literal (`{([^{]+?)}`,
     `\${(\w+)`): 7 patterns;
   - `\Z` (2), the `(?s)` and `(?ims)` mode flags (2), and the named group
     `(?<word>…)` (1);
   - an escaped typographic quote, `\’` or `\”` (3), which PCRE reads as the
     quote itself;
   - `[^[?*{]+` (R419), where PCRE reads `[` inside a class as itself;
   - the 3 schemas (`(.*a){x}`, `.*a.{k}`, `(a|b)*a(a|b){2^n}`) and 2 patterns
     whose source text is damaged.
8. **icgrep and Python agree on every match.**  On the 338 patterns where
   both finished at least one size, they agree at every size on whether the
   attack line matches.  The
   only disagreements are PCRE2's: it reads `{,10}` as literal text where
   Python 3.13, icgrep and the sources mean `{0,10}` (5 patterns).

**Since the study** (2026-12-30), PXRE has atomic groups.  icgrep now accepts five of
the six patterns with them, R307, R311, R312, R314 and R334, and is linear on
their attack lines from 64 bytes to 64 MiB (on an Apple M3).  R310, `^(?>(.*?,){11})P`,
is rejected as R308 is, for its 11 copies.  The figures above and the tables are
those of the study.

The tables behind these figures are in [summary.md](summary.md), and every
time is in [results.json](results.json) and [results.tsv](results.tsv).

## How the study was made

**Attack inputs.**  `attacks.py` builds, for each pattern, a line of the form
*prefix* + *pump*×k + *suffix*.  The candidates come from the pattern (for
each repetition: a short string that reaches it, a string one pass of its body
matches, and one character that makes the match fail) and from the attack
strings the sources print (their longest run of a short repeated unit).  Each
candidate is timed with Python's `re.search` from 32 bytes to 4 KiB, and the
one that is slowest earliest is kept.  The same line is given to every engine.
For 154 of the 359 vulnerable patterns this finds an input that blows up
`re.search` within 4 KiB; for most of the rest no candidate is super-linear
in Python, either because the pattern is slow only for an automaton engine
(the Snort rules with large `{n}` counts, about 60) or because its attack
needs a string the generator does not build.  icgrep's guarantee does not
depend on the input, but a stronger input would show more of the backtracking
engines' cost.

**Timing.**  `run_study.py` writes the line at 64 bytes to 16 MiB, growing by
four (to 256 MiB for icgrep, which is too fast to time below that), and times
each engine counting the matching lines (`-c`):

| engine | command | what is timed |
|---|---|---|
| icgrep | `icgrep -c -f PATTERN FILE` | wall time; its time on an empty file (start-up, warm object cache) is taken off for throughput |
| icgrep, 1 thread | the same with `--thread-num=1`, at 64 and 256 MiB only | as above |
| python | `re.compile(p).search(line)`, Python 3.13 | the search alone, in a child process |
| pcre2 | GNU grep 3.11 `grep -c -P -f PATTERN FILE` | wall time |
| ripgrep | ripgrep 14.1 `rg -c --no-config -f PATTERN FILE` | wall time |

Runs under 0.5 s are repeated three times and the fastest kept.  An engine
stops at the first size that takes 2 s or more, or that does not finish in
10 s.  The growth exponent b (t ~ n^b) is taken between the last two sizes
whose time, less the engine's empty-file time, is above 20 ms; "linear
(below floor)" means that fewer than two sizes got that far (for icgrep, it
was still near its start-up time at 64 MiB).  Classes: b below 1.4 linear,
below 2.5 quadratic, below 4.5 "cubic+", and "exponential" for a blow-up at
256 bytes or less.  When icgrep or ripgrep does not come out linear, the sizes
are timed once more and the faster time kept: a pause of the cloud machine
once made several patterns look super-linear for icgrep, and they were linear
when timed again.

Patterns with a line break in the attack (R045, R177, R377, R385, R407) give
the grep tools many short lines and Python one string, so their counts are not
compared.

## Running it

    python3 attacks.py                         # attacks.json (about 5 minutes, 4 jobs)
    python3 run_study.py --icgrep ../../build/bin/icgrep --engines icgrep -o icgrep.json
    python3 run_study.py --icgrep ../../build/bin/icgrep --engines icgrep \
        --icgrep-arg=--thread-num=1 --min-size 26 -o icgrep-1t.json
    python3 run_study.py --icgrep ../../build/bin/icgrep --engines python,pcre2,ripgrep -o others.json
    python3 report.py icgrep.json others.json --one-thread icgrep-1t.json --json results.json

`--only R001,R046` runs some patterns; `--max-size` and `--icgrep-max-size`
set the largest size (2^N bytes).  The full icgrep run takes about 35 minutes,
the other engines about an hour (most of it the 10 s timeouts).  The study is
not part of the test tiers: its times depend on the machine, and the files
it writes reach 256 MiB.

## Files

| file | what it holds |
|---|---|
| `redos-examples.md`, `redos-examples.json` | the 461 patterns with their sources |
| `attacks.py`, `attacks.json` | the attack input of each pattern, and how it was chosen |
| `run_study.py` | the timing runs |
| `report.py` | merges the runs into `results.json`, `results.tsv` and `summary.md` |
| `results.json` | every time of every engine, per pattern and size |
| `results.tsv` | one line per pattern: each engine's class, growth, largest size and time, and icgrep's throughput |
| `summary.md` | the tables behind the findings |
