# PXRE: Parabix regular expressions

PXRE (Parabix RE) is the regular expression syntax and semantics of the
Parabix regular expression engine. It is the default syntax of icgrep, grepcsv
and the other tools built on the engine, chosen by `-P` (or `--PXRE`) when
another syntax has been selected. icgrep is used for the examples.

PXRE implements regular expressions by **bitwise data parallelism**: an
expression is compiled to operations on bit streams, with one bit for each
position of the text, so that every position is matched at once. There is no
backtracking, and the time to match grows linearly with the text. No
expression and no input, however crafted, can make matching exponential, so
the regular expression denial-of-service attacks (ReDoS) that threaten
backtracking matchers do not apply (§1).

The syntax is in the Perl style: PXRE supports many of the features of PCRE
and of modern Unicode regular expressions, with the Unicode support measured
requirement by requirement against UTS #18 (§6). Where a PCRE construct needs
backtracking, or where a uniform rule serves better, PXRE makes its own design
choices, summarized below and gathered in §8.1. PXRE also has features that
other regular expression engines lack (§7):

- **permutation expressions**: `\A{x|y|z}` matches the terms in any order (§7.1);
- **property references**: `(\p{bpt=o})…\p{bpb=\1}` matches the bracket that
  pairs with the captured one (§5);
- **expressions as property values**: `\p{name=/AIRPLANE/}` matches every
  character whose name holds AIRPLANE (§6.3);
- **property boundaries**: `\b{script}` separates two scripts (§7.3);
- **compatibility equivalence**: `(?K)fi` matches `ﬁ` (§6.5);
- **radical wildcards**: `人` matches every ideograph with the radical 人 (§7.4);
- **named RFC regexes**: `(?&RFC3986:URI)` matches a rule of an RFC's ABNF
  grammar (§7.5).

**Design choices in brief.**

- **Linear-time matching.** Constructs that would need backtracking or
  super-linear time are restricted or refused: back-references must be of
  fixed length at a fixed distance (§5), and atomic groups, recursion and
  conditionals are not part of PXRE (§8.1).
- **Matching within regions.** Each tool divides its input into match
  regions: icgrep's lines (or NUL-terminated records with `-z`), grepcsv's
  fields. A match never crosses the boundary of a region, `^` and `$` are the
  start and end of the region, and `.` matches any character within it, so
  the flags that concern multi-line matching are unneeded (§3.4, §3.6, §6.6).
- **Matching finds matches, not paths.** Lazy and possessive quantifiers are
  accepted, but which regions match does not depend on an order of trying
  alternatives (§3.5).
- **Uniform escaping.** The metacharacters `\ . ^ $ | ? * + ( ) [ {` always
  have their special meaning when written bare, and a backslash makes any of
  them, or any other ASCII punctuation character, literal. In particular `{`
  never stands for itself: `\{` is the brace, and `a{` is an error. A
  backslash before a letter must form a PXRE escape: `\z` is an error, not
  `z` (§3.1).
- **Locale independence.** The meaning of an expression is given by Unicode
  data alone, never by a locale (§3.3, §6).

The document covers the following topics:

- the guarantee against exponential matching (§1);
- the syntaxes (§2);
- the classical constructs (§3);
- lookaround assertions (§4);
- back-references and property references (§5);
- Unicode support measured against UTS #18 (§6);
- the PXRE extensions (§7), among them the named RFC regexes (§7.5);
- the design choices and the limitations (§8).

How the engine compiles an expression (indexing modes, strategies, region
reversal) is described in [re-modes.md](re-modes.md). The output conventions of
icgrep (`-o`, `--colors`, context lines) are described in
[README-icgrep.md](../README-icgrep.md).

The Unicode data is from Unicode 18.0.0 (`scripts/UCD/UCD_config.py`). The
conformance statements in §6 refer to UTS #18 revision 25 (2025-01-16).

**Examples.** Each example is a row with four columns:

- **Pattern**: the expression.
- **Flags**: icgrep options, if any.
- **Text**: one input line, as it is: icgrep decodes no escapes in the text
  it scans. Characters that cannot be seen, or would be taken for others, are
  written outside the code font as ⟨U+HHHH⟩ (several in one bracket:
  ⟨U+1F1E8 U+1F1E6⟩); `e`⟨U+0301⟩ is `e` followed by U+0301 COMBINING
  ACUTE ACCENT.
- **Result**: `match`, `no match` or `error`.

`QA/regex_doc_examples.py <icgrep>` checks every row of this document against
an actual icgrep.

## 1. Matching without exponential behaviour

A design goal of PXRE is that **matching time grows linearly with the
text**. The time is O(m·n) in the worst case, where n is the length of the
text and m is the size of the expression after expansion. No expression, and
no input crafted against one, can make matching exponential. The usual attacks
on backtracking matchers ("ReDoS") therefore do not apply:

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `^(a+)+$` | | `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaa!` | no match |
| `^(\w+\s?)*$` | | `a a a a a a a a a a a a a a a a a a a a a a a a a a a!` | no match |
| `^(a\|aa)*c` | | `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa` | no match |
| `(.*a){12}b` | | `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa` | no match |

On 20,000 lines like the first two rows, GNU grep's PCRE mode stops with
"exceeded PCRE's backtracking limit". icgrep answers in about 10 ms once the
expression is compiled.

**How.** An expression is compiled to operations on bit streams, with one bit
per position of the text. All the positions are matched at once, and there is
no backtracking.

- A sequence, an alternation or a character class costs a fixed number of
  operations per block of positions.
- A repetition of a character class (`[a-z]*`) is a single `MatchStar`.
- Other unbounded repetitions are loops that add newly reached positions until
  none are added. Each pass adds at least one position, so the number of passes
  is bounded by the block size, not by the text.
- Bounded repetitions `X{m,n}` are compiled in one of three ways:
  - in about log₂(n) steps, when X has a fixed length or a characteristic
    subexpression: characters that occur exactly once in every match of X,
    such as `b` in `b[ac]?`, or the first character `[ac]` of `ab|c`; with a
    characteristic subexpression and a bound of 64 or more, the steps count
    its occurrences, with the text filtered down to them
    ([re-modes.md](re-modes.md) §1.1);
  - by expanding the bound in groups otherwise;
  - by plain expansion for bounds of at most 2.
- A permutation phrase of k terms is compiled in size quadratic in k, not
  k! (§7.1).

**Restrictions that keep the guarantee.** Some constructs would make matching
super-linear or NP-hard, and they are restricted or refused:

- **Back-references** must refer to a capture of fixed length at a fixed
  distance (§5). General back-references make matching NP-complete.
- **Lookaheads** must fit one of the forward strategies, or else are matched by
  reversing the parts of each match region in which they are tested (§6.6).
  Parts of at most `--reverse-region-limit` characters (default 1000) are
  reversed as the text streams. For longer ones, icgrep reverses the whole text,
  held in memory, with no limit of length (grepcsv does so for all of them); for
  a text too large for that, or with `--reversal=region`, they are a run-time error naming the option
  ([re-modes.md](re-modes.md) §5).
- **Atomic groups, recursion, conditionals and callouts** are not part of
  PXRE (§8.1).

**Costs outside matching.** The guarantee covers matching. It does not cover
the following costs:

- **Compilation.** An expression is compiled to machine code when it is first
  used. The result is cached in `~/.parabix/objcache`, so the cost is paid once
  per expression ([using-the-tools.md](using-the-tools.md)). A cold compilation
  takes from tens of milliseconds to a few seconds. Large bounds on a body of
  variable length cost the most: `(\w{2,100}\s){2,100}!` took 10.6 s to compile
  cold and 0.01 s warm. A service that compiles expressions supplied by its
  users should limit their size, or the bounds of their repetitions.
- **Property values given by expressions** (`\p{name=/…/}`, §6.3) are
  evaluated by a nested search over the property's value list, once per
  compilation. The cost depends on the list, not on the text.
- **Very large bounds.** On a body of fixed length or with a characteristic
  subexpression, a bound is compiled in about log₂(n) steps, so compilation
  time hardly grows with it: `a{100}` and `a{1000000}` both compile cold in
  under 0.1 s, and `(ab|c){10000}` in 0.12 s. The storage grows in
  proportion to the bound: each step keeps a buffer of the positions it
  advances over, a few bits per unit of the bound in all. Otherwise the bound
  is expanded, and compilation grows at least in proportion to it:
  `(ab|ba){100}` compiled cold in 0.16 s, `(ab|ba){1000}` in 1.85 s, using
  390 MB. Inverted bounds (`a{3,2}`) are refused.

## 2. Syntaxes

| Option | Syntax |
|---|---|
| `-P`, `--PXRE` (default) | PXRE: the syntax in the Perl style, with the Unicode support and extensions of §6 and §7. All the examples use it unless a row gives a flag. |
| `-E` | POSIX extended (ERE), with GNU extensions |
| `-G` | POSIX basic (BRE), with GNU extensions |
| `-F` | fixed strings, one per line of the pattern |
| `--GLOB` | file name patterns |
| `--PROSITE` | PROSITE protein patterns |

Several patterns can be given with `-e` or with `-f FILE`. A line matches if it
matches any of them.

**ERE (`-E`).** The following constructs are supported:

- `.` `[…]` `[^…]` `[[:class:]]`
- `^` `$`
- `*` `+` `?` `{m}` `{m,}` `{m,n}` `{,n}`
- `|`, groups `(…)`, back-references `\1`–`\9`
- `\b` `\B` `\s` `\S` `\w` `\W` `\<` `\>`, and `` \` `` `\'` (start and end of
  the line)

A bracket expression takes no escapes, as POSIX specifies. `\<` requires a
word character after and none before, and `\>` one before and none after, as
in GNU grep. ERE differs from GNU grep in these ways:

- Collating symbols and equivalence classes (`[[.hyphen.]]`, `[[=e=]]`) are
  errors, since they depend on a locale (§3.3).
- `a{1`, which GNU grep takes literally, is an error: as in PXRE, `{` after
  an item always begins a bound.
- A quantifier (`*`, `+`, `?`, `{`) with nothing to repeat, at the start of
  the expression, of a group or of an alternative, is an error. POSIX leaves
  it undefined (§9.4.3 of the Base Definitions of POSIX.1-2024); GNU grep
  warns and ignores it, and takes a `{` that begins no bound literally.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `\<foo` | `-E` | `foo bar` | match |
| `fo{2}\|xf` | `-E` | `xfoo` | match |
| `(foo)\1` | `-E` | `foofoo` | match |
| `\w+` | `-E` | `ab` | match |
| `\<-` | `-E` | `a -` | no match |
| `*a` | `-E` | `*a` | error |
| `x\|+a` | `-E` | `+a` | error |
| `\*a` | `-E` | `*a` | match |

**BRE (`-G`).** In BRE, `\(…\)`, `\{m,n\}` and `\|` are the grouping,
repetition and alternation operators, and `\+` and `\?` are the GNU
extensions; `+`, `?`, `{` and `|` stand for themselves. A `*` with nothing to
repeat stands for itself: at the start of the expression, of a group `\(` or
of an alternative `\|`, or after a leading `^` (POSIX.1-2024, Base
Definitions §9.3.3). A leading `\?`, `\+` or `\{` is likewise the character,
as in GNU grep.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `\(ab\)*c` | `-G` | `abc` | match |
| `fo\{2\}` | `-G` | `foo` | match |
| `fo\+` | `-G` | `foo` | match |
| `a\\|b` | `-G` | `xb` | match |
| `a+` | `-G` | `aa` | no match |
| `*a` | `-G` | `*a` | match |
| `^*a` | `-G` | `*a` | match |
| `\(*a\)` | `-G` | `*a` | match |
| `x\\|*a` | `-G` | `*a` | match |
| `\{1\}a` | `-G` | `{1}a` | match |

**Fixed strings (`-F`)** match literally: `.` is not a wildcard, and a radical
character is not a wildcard either (§3.2).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `a.b` | `-F` | `axb` | no match |
| `一` | `-F` | `丁` | no match |

**PROSITE** patterns are written with `-` between elements, `x` for any
residue, `(n)` or `(m,n)` for repetition, and `[…]`/`{…}` for allowed or
excluded residues:

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `C-x(2)-K` | `--PROSITE` | `MAKCAGKT` | match |
| `C-x(2)-K` | `--PROSITE` | `MAKCGKT` | no match |

## 3. Classical constructs (PXRE)

### 3.1 Literals and escapes

A character other than a metacharacter stands for itself. The metacharacters
are `\ . ^ $ | ? * + ( ) [ {`. PXRE treats them uniformly:

- **A bare metacharacter always has its special meaning.** PXRE never guesses
  that a metacharacter was meant literally because its special meaning does
  not fit. A quantifier (`*`, `+`, `?`, `{`) with nothing before it to repeat
  is an error, and `{` after an item must begin a bound `{m}`, `{m,}`, `{m,n}`
  or `{,n}`: `a{x}`, `a{` and `{` alone are errors, where PCRE would take the
  brace literally.
- **A backslash makes a metacharacter, or any other ASCII punctuation
  character, literal**: `\.`, `\*`, `\{`, `\-`. Writing `\}` and `\]` for the
  closing brackets is good practice, though a bare `}` or `]` outside a
  bracket expression is the character itself.
- **A backslash before a letter or digit is an escape** with a meaning of its
  own (below, §3.3, §5). A backslash before a letter that forms no PXRE
  escape is an error ("Undefined escape sequence"), inside a bracket
  expression or out, so a PCRE escape that PXRE does not provide (`\z`, `\h`,
  `\K`, `\k<n>`, …) is refused, never read as a letter. A backslash
  before a non-ASCII character is an error too ("Illegal escape sequence"),
  except before a radical character: `\一` is the character 一 itself, not
  its radical set (§3.2).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `a\{2\}` | | `a{2}` | match |
| `a{2}` | | `a{2}` | no match |
| `a{x}` | | `a{x}` | error |
| `{x}` | | `{x}` | error |
| `x\|*y` | | `*y` | error |
| `x\|\*y` | | `*y` | match |
| `a}` | | `a}` | match |

These escapes denote characters:

- `\a` `\e` `\f` `\n` `\r` `\t` `\v` (`\v` is U+000B, not a class of vertical
  space);
- `\cX` for a control character;
- `\xHH`, `\x{H…}`, `\uHHHH`, `\u{H…}`, `\UHHHHHHHH`;
- `\o{O…}` and `\0OO` for octal;
- `\N{name}` (§6.3).

Some escapes have a PXRE meaning of their own, or none:

- `\A` is the permutation operator (§7.1). PXRE matches within regions
  (§6.6), and the start and end of a region are `^` and `$`.
- `\N` takes braces (`\N{name}`); it is never "any character but newline".
  `.` matches any character of the region, and `[^\n]` excludes a line break
  where a region can hold one.
- `\R` matches any line break (§6.6).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `a\.c` | | `a.c` | match |
| `a\.c` | | `abc` | no match |
| `\x{1F600}` | | `😀` | match |
| `Å` | | `Å` | match |
| `\o{17040}` | | `Ḡ` | match |
| `\y` | | `y` | error |
| `[\y]` | | `y` | error |
| `abc\z` | | `abc` | error |
| `\y` | `-E` | `y` | match |

### 3.2 Wildcards and precise matching: `.` and the radicals

Two kinds of character are wildcards when they are written bare in an
expression:

- **`.`** matches any character (a code point) of the match region (§6.6).
  In icgrep's default mode the regions are lines, so `.` never matches the
  line break that ends one; with `-z`, or in a quoted grepcsv field, it
  matches a line break within the region.
- **A radical character** matches every ideograph with that radical. The
  radical characters are the 478 listed in `CJKRadicals.txt`: two for each of
  239 radicals. The radicals are the 214 Kangxi radicals and 25 simplified
  ones. Each has a character in the Kangxi Radicals block (U+2F00–U+2FD5) or
  the CJK Radicals Supplement (U+2E80–U+2EFF), and a unified ideograph that is
  the same radical (一 U+4E00, 人 U+4EBA, 水 U+6C34, 见 U+89C1, …). This lets
  a radical wildcard be typed with a standard input method: `人` finds 人 and
  also 仁, 他 and 你.

The same forms match either kind exactly:

| Exact form | `.` | 一 (radical 1) |
|---|---|---|
| bare | wildcard | wildcard |
| in a bracket expression | `[.]` | `[一]` |
| by code point | `\x{2E}`, `\u{2E}` | `\x{4E00}`, `\u{4E00}` |
| backslash | `\.` | `\一` |
| fixed strings | `-F` | `-F` |

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `a.c` | | `aXc` | match |
| `a[.]c` | | `aXc` | no match |
| `人` | | `仁` | match |
| `一` | | `丁` | match |
| `[一]` | | `丁` | no match |
| `\一` | | `丁` | no match |
| `\一` | | `一` | match |
| `[\一]` | | `一` | match |
| `\丁` | | `丁` | error |
| `\u{4E00}` | | `丁` | no match |
| `[^一]` | | `丁` | match |
| `\u{2F00}` | | `丁` | no match |
| `⼀` | | `丁` | match |

`.` matches one code point. To match one user-perceived character (an extended
grapheme cluster), use `\X` (§6.2).

### 3.3 Character classes

A bracket expression `[…]` holds characters, ranges `a-z`, escapes, nested
bracket expressions, POSIX classes `[:name:]`, and property classes `\p{…}`.
`[^…]` is the complement.

- **Set operations:** `&&` gives the intersection and `--` the difference:
  `[\p{L}&&\p{Greek}]`, `[a-z--[aeiou]]`, the operators of UTS #18 RL1.3.
  PXRE has no symmetric difference operator: `~` is taken literally.
- **Strings:** `\q{…}` adds strings to a class (UTS #18 RL2.2):
  `[a-z\q{ch|ll}]` matches `ch` and `ll` as well as single letters, as the
  alternation `ch|ll|[a-z]` does. A literal holds characters and code point
  escapes (`\x{…}`, `\u{…}`, but not `\N{…}`), and `\q{}` is the empty string.
  `&&` and `--` act on the strings as on the characters, and a complement
  `[^…]` is the code point complement of UTS #18, which drops the strings.
  `\q` outside a bracket expression is an error. Under `-i` each string
  matches case-insensitively, after the set operations:
  `[[a-z\q{ch}]--\q{ch}]` matches neither `ch` nor `CH`.
- **`]` and `-`:** `]` first in the expression, and `-` first or last, stand
  for themselves: `[]]`, `[-]`, `[]^-]`.
- **Class escapes**, inside or outside a bracket expression:
  - `\d` `\D`, `\s` `\S`, `\w` `\W`
  - `\p{…}` `\P{…}` (§6.1)
  - `\N{…}` (§6.3)
- **POSIX classes** `[:alpha:]`, `[:digit:]`, `[:punct:]`, … follow the
  Standard definitions of UTS #18 Annex C (§6.1).
- **Equivalence classes and collating symbols** (`[[=e=]]`, `[[.ch.]]`) are
  errors. Their meaning depends on a locale's collation, and PXRE is
  locale-independent; canonical and compatibility equivalence are provided
  by `--U2` and `(?K)` instead (§6.5).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `[]^-]` | | `^` | match |
| `[\u{1234}-\u{1245}]` | | `ቀ` | match |
| `[\p{L}--\p{Ll}]` | | `abc` | no match |
| `[\p{L}&&\p{Greek}]` | | `xσ` | match |
| `[a-z--[aeiou]]{3}` | | `strength` | match |
| `^[a-c\q{ch\|sch}]$` | | `sch` | match |
| `^[[a-z\q{ch}]--\q{ch}]$` | | `ch` | no match |
| `^[[a-z\q{ch\|ab}]&&[\q{ab}b]]+$` | | `abb` | match |
| `^[^a\q{ch}]$` | | `ch` | no match |
| `^[\q{ch}]$` | `-i` | `Ch` | match |
| `\q{ch}` | | `ch` | error |
| `[[:alpha:]]+\d` | | `x1` | match |

### 3.4 Anchors and boundaries

- `^` and `$` are the start and end of the match region (§6.6): in icgrep's
  default mode, of a line. A match never crosses the boundary of a region, so
  `(?m)` is accepted and has no effect. Within a region that holds line breaks
  (with `-z`, or in a grepcsv field), `^` and `$` do not match at them.
- `\b` and `\B` test for a word boundary, by `\w`.
- `\b{g}` `\B{g}` and `\b{w}` `\B{w}` are the grapheme cluster and word
  boundaries of UAX #29 (§6.2).
- `\b{prop}` is a boundary of a property's value (§7.3).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `\bfoo\b` | | `foo bar` | match |
| `\Bfoo` | | `foofoo` | match |
| `^.....\b` | | `hello world` | match |
| `le$` | | `simple` | match |

### 3.5 Grouping, alternation, repetition

- **Groups:**
  - `(…)` captures;
  - `(?:…)` does not capture;
  - `(?|…)` is a branch reset group (a limitation: back-references into one
    are not supported);
  - `(?#…)` is a comment.
- **Alternation:** `a|b`.
- **Quantifiers:** `*` `+` `?` `{m}` `{m,}` `{m,n}` `{,n}`.
  - Lazy forms (`*?`, `{m,n}?`) are accepted. Since PXRE considers all the
    ways of matching at once, rather than trying them in order, they select
    the same regions as the greedy forms and differ only in the spans written
    by `-o` and `--colors`.
  - Possessive forms (`*+`, `++`, `?+`, `{m,n}+`) take the longest repetition,
    with no backtracking into it: `X*+` is compiled as `X*(?!X)`.
  - A lower bound greater than the upper bound is an error.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `t(-?\| ?)t` | | `t-t` | match |
| `(([wxy]{2}){3}){2}` | | `wxywxywxywxy` | match |
| `^c{1,3}b$` | | `cccb` | match |
| `a*+a` | | `aaa` | no match |
| `[ab]*+c` | | `abc` | match |
| `(?\|(a)b\|(c)d)` | | `cd` | match |
| `a(?#comment)c` | | `ac` | match |
| `.{1,3}` | | `abc` | match |
| `\w{2,3}!` | | `ab !` | no match |

### 3.6 Modes

Mode flags apply to the rest of the enclosing group: `(?i)`, `(?-i)`, or to a
group of their own: `(?i:…)`.

| Flag | Meaning |
|---|---|
| `i` | ignore case (simple case folding, §6.4); also the option `-i` |
| `g` | grapheme cluster mode: each character class matches a whole cluster (§6.2) |
| `K` | compatibility equivalence within the group (§6.5) |
| `m` | accepted; no effect: `^` and `$` are always the start and end of the match region |
| `d` | accepted; no effect |
| `x` | extended: white space is ignored and `#` starts a comment to the end of the line (outside bracket expressions; `\ ` or `[ ]` is a space) |
| `s` | not a PXRE flag: an error ("Unsupported mode flag"). `.` already matches every character of the match region, line breaks within the region included, so `(?s)` would add nothing. |

The icgrep options `-w` (whole words), `-x` (whole lines) and `-v` (select
non-matching lines) apply to the whole expression.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `(?i)abc` | | `ABC` | match |
| `(?i:a)B` | | `Ab` | no match |
| `a(?i)b` | | `aB` | match |
| `(?-i)a` | `-i` | `A` | no match |
| `foo` | `-w` | `foobar` | no match |
| `foo\|bar` | `-x` | `foo bar` | no match |
| `(?x)a b c # comment` | | `abc` | match |
| `(?x)a\ b` | | `a b` | match |

## 4. Lookaround assertions

| Form | Meaning |
|---|---|
| `(?=R)` | lookahead: R matches starting here |
| `(?!R)` | negative lookahead |
| `(?<=R)` | lookbehind: R matches ending here |
| `(?<!R)` | negative lookbehind |

The body of a lookaround can be any expression without captures, including
other lookarounds. A limitation: captures inside lookarounds, and
back-references into or out of them, are errors.

**Lookbehinds** have no length limit: unlike PCRE, which requires a bounded
body, PXRE accepts any lookbehind. A lookbehind is compiled forward, in the
same pass as the rest of the expression.

**Lookaheads.** A lookahead of zero width or one character is compiled inline.
A longer body uses the first of these strategies that applies
([re-modes.md](re-modes.md) §4):

1. a fixed length;
2. a unique prefix of fixed length;
3. a chain of maximal runs (`B* C D* E …`);
4. a repetition of a class of strings;
5. matching backward over the reversed text, from each position where the
   lookahead is tested to the next character that it cannot match (or the end of
   the match region), for at most `--reverse-region-limit` characters.

Some strategies require positions to be characters (full Unicode indexing),
which costs more than UTF-8 indexing. A lookahead whose body refers to `^`
within a nested lookahead cannot be reversed.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `foo(?=ba[rz])` | | `foobaz` | match |
| `foo(?!bar)` | | `foobar` | no match |
| `foo(?![a-z]*r)` | | `foobaz` | match |
| `x(?=(?:9)+y)` | | `x99y` | match |
| `^(?=.*bar)(?!.*baz).*foo` | | `foo bar` | match |
| `a(?=b*(?!c)[a-z]\d)` | | `abbd1` | match |
| `(?<=\$)\d+` | | `price: $100` | match |
| `(?<=\$\d*)0` | | `price: $100` | match |
| `(?<=(?:ab\|c)+)ab` | | `cabab` | match |
| `(?<=(?<!ə)[ʃk])j` | | `kj` | match |
| `(?<!x)1` | | `x1` | no match |
| `(?<=😀(?=[é😀][é😀]))` | | `😀é😀` | match |
| `(\w)(?=\w*\1)` | | `abca` | error |

The second and third lookbehinds have unbounded bodies; PCRE refuses them.

## 5. Back-references and property references

**A back-reference** `\n` matches the text captured by group n. It must refer
to a capture of **fixed length at a fixed distance** before the reference:
every path from the capture's start to the reference must have the same length.
The reference is then a comparison with the text a fixed number of characters
back, so it costs one stream operation per position. Other references are
refused with the message "a back reference must be to a capture of fixed length
at a fixed distance": general back-references make matching NP-complete, and
PXRE keeps its linear-time guarantee instead.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `(ab)\1` | | `abab` | match |
| `(.)(.).\2\1` | | `racecar` | match |
| `\b(\p{Letter})(\p{Letter})\p{Letter}\2\1\b` | | `level` | match |
| `(你好)X\1` | | `你好X你好` | match |
| `(a\|b)\1` | | `bb` | match |
| `(\w{3})\1` | | `abcabc` | match |
| `(\w+)\1` | | `abab` | error |
| `(a\|bc)\1` | | `aa` | error |
| `^(\w)\w*\1$` | | `deed` | error |

**A property reference** `\p{prop=\n}` matches a character whose value of
property `prop` equals the value for the character captured by group n.
`\P{prop=\n}` matches a character whose value differs. The capture must be one
character, at a fixed distance. The property must be enumerated (Script,
General_Category, Bidi_Paired_Bracket_Type, …) or map code points to code
points (Bidi_Paired_Bracket, Bidi_Mirroring_Glyph, Simple_Lowercase_Mapping,
…). Properties with string or numeric values, such as `lc` or `nv`, and the
multi-valued properties (Script_Extensions, Identifier_Type, §6.1) are
refused.

Property references express constraints that a back-reference cannot:

- "the next letter is in the same script" (`\b(\w)\p{script=\1}`);
- "the closing bracket that pairs with this one" (`(\p{bpt=o})…\p{bpb=\1}`);
- "the same letter in the other case" (`(\p{L})\p{scf=\1}`).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `\b(\w)\p{script=\1}` | | `aé` | match |
| `\b(\w)\P{script=\1}` | | `aα` | match |
| `(\p{bpt=o})..\p{bpb=\1}` | | `(ab)` | match |
| `(\p{bpt=o})..\p{bpb=\1}` | | `(ab]` | no match |
| `(.).\p{bmg=\1}` | | `«x»` | match |
| `(\p{L})\p{scf=\1}` | | `aA` | match |
| `(\p{L})\p{lc=\1}` | | `aA` | error |

## 6. Unicode

### 6.1 Properties

`\p{prop=value}` and `\p{prop:value}` match characters with the given value.
The negations are `\P{prop=value}` and `\p{prop!=value}`.

- **Names are loose:** case, spaces, hyphens and underscores are ignored in
  property names and values (UAX #44 LM3), and every alias in the UCD is
  accepted.
- **Binary properties:** `\p{Alphabetic}` or `\p{Alphabetic=No}`.
- **Bare values:** a General_Category or Script value can be given alone
  (`\p{Lu}`, `\p{Greek}`).
- **Special names:** `\p{Any}`, `\p{ASCII}` and `\p{Assigned}`.
- **Multi-valued properties:** Script_Extensions and Identifier_Type map a
  character to a set of values, and `\p{prop=value}` matches the characters
  whose set holds the value: ƍ (U+018D) is both `\p{ID_Type=Technical}` and
  `\p{ID_Type=Obsolete}`.
- **Identifier properties of UTS #39:** Identifier_Status (`ID_Status`:
  `Allowed`, `Restricted`) and Identifier_Type (`ID_Type`), from the files
  `IdentifierStatus.txt` and `IdentifierType.txt` of the Unicode security
  data.
- **Properties of strings** (UTS #18 RL2.7, UTS #51): `\p{Basic_Emoji}`,
  `\p{Emoji_Keycap_Sequence}`, `\p{RGI_Emoji_Flag_Sequence}`,
  `\p{RGI_Emoji_Tag_Sequence}`, `\p{RGI_Emoji_Modifier_Sequence}`,
  `\p{RGI_Emoji_ZWJ_Sequence}` and `\p{RGI_Emoji}`, their union (3,972
  members, 2,770 of them sequences), from the Unicode Emoji 18.0 data. Each is
  a class with strings (§3.3): it matches its sequences as well as its single
  code points, in bracket expressions and set operations too
  (`[\p{RGI_Emoji}--\p{RGI_Emoji_Flag_Sequence}]`). They take no value
  (`\p{RGI_Emoji=Yes}` is an error), and `\P{RGI_Emoji}` and
  `[^\p{RGI_Emoji}]` are code point complements, without the sequences.

**Values compared with another property or the code point.**
`\p{prop1=@prop2@}` matches the characters whose values of the two properties
are equal. `\p{prop=@identity@}` matches the characters that `prop` maps to
themselves. `\p{identity=a}` is the character `a`.

**Values given by an expression.** `\p{prop=/re/}` matches the characters
whose value matches the expression `re` (§6.3).

**Unsupported properties.** The Unihan properties (`kTotalStrokes`, …) are not
supported, as UTS #18 permits; the radical sets of Unihan are available as
radical wildcards (§7.4).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `\p{Lu}` | | `Å` | match |
| `\p{General_Category: lu}` | | `A` | match |
| `\p{SCRIPT = Greek}` | | `σ` | match |
| `\p{scx=Grek}` | | ⟨U+0342⟩ | match |
| `\p{Uppercase=No}` | | `A` | no match |
| `\P{Assigned}` | | ⟨U+0378⟩ | match |
| `\p{nv=12}` | | `Ⅻ` | match |
| `\p{Extended_Pictographic}` | | `😀` | match |
| `^\p{RGI_Emoji}$` | | ⟨U+1F1E8 U+1F1E6⟩ | match |
| `^\p{RGI_Emoji}$` | | ⟨U+1F468 U+200D U+1F469 U+200D U+1F467⟩ | match |
| `^\p{RGI_Emoji_Flag_Sequence}$` | | ⟨U+1F1E8⟩ | no match |
| `^\P{RGI_Emoji}$` | | ⟨U+1F1E8 U+1F1E6⟩ | no match |
| `^[\p{RGI_Emoji}--\p{RGI_Emoji_Flag_Sequence}]$` | | ⟨U+1F1E8 U+1F1E6⟩ | no match |
| `^(?g)[^\p{RGI_Emoji_Flag_Sequence}]$` | | `e`⟨U+0301⟩ | match |
| `\p{RGI_Emoji=Yes}` | | `a` | error |
| `\p{Identifier_Status=Allowed}` | | `a` | match |
| `\p{ID_Status=Allowed}` | | `ĸ` | no match |
| `\p{ID_Type=Obsolete}` | | `ĸ` | match |
| `\p{ID_Type=Technical}` | | `ƍ` | match |
| `\p{ID_Type=Obsolete}` | | `ƍ` | match |
| `\p{ID_Type=Not_Character}` | | ⟨U+0378⟩ | match |
| `\p{scf=@identity@}` | | `A` | no match |
| `\p{slc!=@lc@}` | | `İ` | match |
| `\p{L&}` | | `a` | error |

### 6.2 Grapheme clusters and boundaries

- `\X` matches one extended grapheme cluster (UAX #29, revision 49 for
  Unicode 18.0, including GB9c: a consonant after a linker and its extenders,
  `\p{InCB=Linker} \p{InCB=Extend}* × \p{InCB=Consonant}`). It is `.` followed
  by the shortest run of characters up to the next `\b{g}`.
- `\b{g}` and `\B{g}` test for a cluster boundary, and `\b{w}` and `\B{w}` for
  a word boundary under the UAX #29 word rules.
- In **grapheme mode** `(?g)`, `.` matches a whole cluster, as `\X` does, and
  each literal, range, bracket expression or property class (`\w`, `\p{L}`)
  matches whole clusters only: it must begin and end at cluster boundaries,
  as a match never begins or ends within a UTF-8 character. `(?g)e` does not
  match the `e` of `e`⟨U+0301⟩ (`e` and U+0301 COMBINING ACUTE ACCENT), and
  `(?g)\u{301}` and `(?g)\p{Mn}` do not match its accent: a mark is never
  matched apart from its base. A class matches a cluster of one character:
  `(?g)\w` matches `é` (U+00E9) but not `e`⟨U+0301⟩, which `.` and
  `(?g)e\u{301}` match. A negated class matches every cluster of more than
  one character as well (`(?g)[^x]` matches `e`⟨U+0301⟩), and `&&` and `--`
  act on both parts: `(?g)[a-z&&[^x]]` is `(?g)[a-wyz]`, and
  `(?g)[[^x]&&[^q]]` is `(?g)[^xq]`. A string of a class (`\q{…}`, §3.3)
  matches as whole clusters, and the complement of a class is the complement
  among clusters, which leaves out the strings of the class that are
  clusters: `(?g)[^a\q{x\u{323}}]` matches every cluster but `a` and
  `x`⟨U+0323⟩.

A limitation: `\b{l}` and `\b{s}` (the line and sentence breaks of UAX #14 and
UAX #29) are not provided. `\b{lb}` and `\b{sb}` are boundaries where the
Line_Break or Sentence_Break value changes (§7.3), not break opportunities.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `^\X$` | | `e`⟨U+0301⟩ | match |
| `^\X$` | | `👨`⟨U+200D⟩`👩` | match |
| `^\X$` | | ⟨U+1F1E8 U+1F1E6⟩ | match |
| `^\X\X$` | | `x`⟨U+200D⟩`y` | match |
| `^\u{AC00}\B{g}\u{0308}\b{g}\u{1F1E6}\b{g}$` | | `가`⟨U+0308 U+1F1E6⟩ | match |
| `(?g)e` | | `e`⟨U+0301⟩ | no match |
| `(?g)^.$` | | `e`⟨U+0301⟩ | match |
| `(?g)\u{301}` | | `e`⟨U+0301⟩ | no match |
| `(?g)\p{Mn}` | | `e`⟨U+0301⟩ | no match |
| `(?g)e\u{301}` | | `e`⟨U+0301⟩ | match |
| `(?g)^[^x]$` | | `e`⟨U+0301⟩ | match |
| `(?g)^[a-z&&[^x]]$` | | `e`⟨U+0301⟩ | no match |
| `(?g)^[[^x]&&[^q]]$` | | `e`⟨U+0301⟩ | match |
| `(?g)^[\q{ch}x]$` | | `ch` | match |
| `(?g)^[^a\q{x\u{323}}]$` | | `x`⟨U+0323⟩ | no match |
| `(?g)^[\q{x\u{323}}--[^a]]$` | | `x`⟨U+0323⟩ | no match |
| `(?g)^[\q{ch}--[^a]]$` | | `ch` | match |
| `a\b{w}1` | | `a1` | no match |
| `\b{l}` | | `a b` | error |

### 6.3 Names and expressions as property values

**`\N{name}`** is the character with that name or name alias. Algorithmic
names are included (`CJK UNIFIED IDEOGRAPH-4E00`, `HANGUL SYLLABLE GA`, and the
Tangut, Khitan, Nüshu and Egyptian hieroglyph forms). Names are compared under
the loose matching of UAX #44 (UAX44-LM2): case, spaces, underscores and medial
hyphens are ignored, so `\N{zero_width no-break space}` is U+FEFF. The one
exception of the rule is kept: `HANGUL JUNGSEONG O-E` (U+1180) and `HANGUL
JUNGSEONG OE` (U+116C) are different characters. A name that does not exist
is an error. `\p{name=…}` and `\p{Name_Alias=…}` compare their values in the
same way. Named sequences and code point labels (`<control-0009>`) are not
accepted.

**`\N{…}` with an expression (PXRE extension).** If the braces hold anything but
letters, digits, spaces, hyphens and underscores, their contents are converted
to upper case and matched as an expression against whole names and name
aliases. `\N{.*AIRPLANE}` therefore finds every character whose name ends with
AIRPLANE.

**`\p{prop=/re/}`** matches the characters whose value of `prop` matches the
expression `re` anywhere. Anchor it with `^…$` to match the whole value.

- **Values matched:** for enumerated properties, `re` is matched against the
  long names, the short names and the aliases of the values. For `name`, it is
  matched against the explicit name of every character (not the algorithmic
  names), and for `Name_Alias`, against every alias. For numeric and string
  properties, it is matched against the value written as text
  (`\p{nv=/^1\/2$/}`).
- **The full syntax is available in `re`**, including properties and
  boundaries: `\p{name=/^[\p{Lu} ]+ A$/}`.
- The group values of General_Category (`L`, `N`, `Number`, …) are matched
  too: `\p{gc=/^N/}` is every number, and also Nonspacing_Mark.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `\N{GREEK SMALL LETTER ALPHA}` | | `α` | match |
| `\N{latin capital letter a with ring above}` | | `Å` | match |
| `[\N{GREEK CAPITAL LETTER ALPHA}-\N{Greek capital letter UPSILON with DIALYTIKA}]` | | `Δ` | match |
| `\N{.*AIRPLANE}` | | `✈` | match |
| `\p{name=/AIRPLANE/}` | | `🛩` | match |
| `\p{Name_Alias=LATIN CAPITAL LETTER GHA}` | | `Ƣ` | match |
| `\N{LATIN CAPITAL LETTER GHA}` | | `Ƣ` | match |
| `\N{zero_width no-break space}` | | ⟨U+FEFF⟩ | match |
| `\N{CJK UNIFIED IDEOGRAPH-4E00}` | | `一` | match |
| `\N{hangul syllable gag}` | | `각` | match |
| `\N{NO SUCH NAME}` | | `x` | error |
| `\p{name=latin capital letter oi}` | | `Ƣ` | match |
| `\p{script=/Hir./}` | | `ひらがな` | match |
| `\p{script=/(Kata\|Hira).ana/}` | | `カタカナ` | match |
| `\p{name=/\bLETTER A$/}` | | `a` | match |
| `\p{nv=/^1\/2$/}` | | `½` | match |
| `\p{gc=/^N/}` | | `5` | match |
| `\p{gc=/punct/}` | | `.` | match |

### 6.4 Case-insensitive matching

`(?i)` and `-i` use **simple case folding**: a character matches every
character with the same simple case fold.

- `(?i)k` matches `K` and the Kelvin sign U+212A.
- Full folding is not used, so `(?i)ss` does not match `ß` and `(?i)ﬁ` does not
  match `fi`.
- **Closure under case:** literals, ranges and bracket expressions are closed
  under case. Property classes keep their meaning: `\p{Lu}` with `-i` matches
  only uppercase letters, as in PCRE, since a property names a set of
  characters, not a spelling.
- **Grammar rules** (§7.5) fold by their grammar's own folding, ASCII for
  the RFC grammars: `(?i)(?&RFC3986:scheme)` does not match `ſftp` (U+017F
  LONG S for `s`).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `(?i)k` | | ⟨U+212A⟩ | match |
| `(?i)ǆ` | | `Ǆ` | match |
| `(?i)ß` | | `ẞ` | match |
| `(?i)ss` | | `ß` | no match |
| `[A-Z]` | `-i` | `k` | match |
| `\p{Lu}` | `-i` | `a` | no match |
| `(?i)σ` | | `Σ` | match |
| `(?i)а` | | `А` | match |
| `[а-я]` | `-i` | `Я` | match |

### 6.5 Canonical and compatibility equivalence (`--U2`, `(?K)`)

With `--U2`, literals and classes also match the canonically equivalent
sequences, so `é` matches both U+00E9 and `e` + U+0301. The equivalence applies
to what the expression names, not to the text: `e.` matches `e` + U+0301 but
not U+00E9.

Compatibility equivalence (NFKD) is chosen by the mode `(?K)`, with or without
`--U2`: within the group, what the expression names also matches its
compatibility equivalents, so `(?K)fi` matches the ligature `ﬁ` and `(?K)XII`
matches `Ⅻ`. Outside such a group, `fi` matches only `fi`.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `é` | `--U2` | `e`⟨U+0301⟩ | match |
| `Å` | `--U2` | ⟨U+212B⟩ | match |
| `e\u{301}` | `--U2` | `é` | match |
| `fi` | `--U2` | `ﬁ` | no match |
| `(?K)fi` | | `ﬁ` | match |
| `(?K)XII` | | ⟨U+216B⟩ | match |
| `(?K:x)2` | | `x²` | no match |

### 6.6 Match regions and input

PXRE matches within **match regions**, which the tool using the engine
defines. Every match, lookaround and anchor is confined to one region:

- a match never crosses the boundary of a region, and the characters that
  delimit regions are never part of a match;
- `^` and `$` are the start and end of the region;
- `.`, and any class, match any character within the region, including a
  line break when the region holds one;
- `-x` (icgrep) and `--field-match` (grepcsv) require the whole region to be
  matched.

The regions of the tools:

- **icgrep, by default:** lines. Lines end at LF, and a CRLF pair is one line
  break; any other character, CR alone included, is part of a line.
  - With `--unicode-lines`, lines end at any of LF, VT, FF, CR, NEL, LS, PS and
    CRLF, which meets UTS #18 RL1.6.
  - With `-z` (null-delimited mode), the regions end at NUL: a region can hold
    LF, which `.`, `\n` and `\s` then match, while `^` and `$` match only at
    its start and end.
- **grepcsv:** each selected field of each row is a region of its own, its
  contents without the enclosing quotes. A quoted field can hold line breaks:
  in the field `"ab⏎cd"`, `b.c` and `b\nc` match, `^cd` does not.

**`\R`** matches any line break within a region: CRLF, or one of LF, VT, FF,
CR, NEL, LS and PS, as UTS #18 RL1.6 recommends. It is
`\r\n|\r(?!\n)|[\n\v\f\x{85}\x{2028}\x{2029}]`: a CRLF is matched whole and
never split, so `\R\n` does not match CRLF, as in PCRE, where `\R` is atomic.
`\R` can match two characters, so it is an error in a bracket expression.
Where lines are the regions, LF never occurs within one, but the other line
breaks do (CR alone, VT, FF, NEL, LS, PS) unless `--unicode-lines` is given.
In the `-z` rows below, the LF that ends the text stays in the region, so a
text ending in ⟨U+000D⟩ ends in CRLF.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `a\Rb` | | `a`⟨U+000D⟩`b` | match |
| `a\Rb` | | `a`⟨U+2028⟩`b` | match |
| `a\Rb` | | `axb` | no match |
| `a\R$` | `-z` | `a`⟨U+000D⟩ | match |
| `a\R\n` | `-z` | `a`⟨U+000D⟩ | no match |
| `a\R{2}$` | `-z` | `a`⟨U+000D⟩ | no match |
| `[\R]` | | `a` | error |

**Input.**

- **Ill-formed UTF-8:** each maximal ill-formed subpart of the input is read as
  U+FFFD (`--input-errors=replace`, the default). It can instead be dropped or
  stop the input.
- **Surrogates:** `\x{D800}`–`\x{DFFF}` are accepted and match nothing, since
  well-formed UTF-8 has no surrogates.

### 6.7 Conformance to UTS #18

Level 1 (C1):

| Requirement | Status | How |
|---|---|---|
| RL1.1 Hex Notation | met | `\x{…}`, `\u{…}` up to 10FFFF; also `\uHHHH`, `\UHHHHHHHH` |
| RL1.2 Properties | met | all the required properties, with UCD aliases and loose matching (§6.1) |
| RL1.2a Compatibility Properties | met, Standard column | `\d` = Nd; `[:punct:]` = gc=P; `[:xdigit:]` includes fullwidth hex digits; `[:blank:]` = Zs + tab; `\w` = alpha, marks, digits, Pc, Join_Control |
| RL1.3 Subtraction and Intersection | met | `[…&&…]`, `[…--…]` (no symmetric difference) |
| RL1.4 Simple Word Boundaries | met | `\b` by `\w`, which includes marks (never separated from their base) and ZWJ/ZWNJ |
| RL1.5 Simple Loose Matches | met | simple case folding; literals, ranges and bracket expressions are closed under case, property classes are not (§6.4) |
| RL1.6 Line Boundaries | met with `--unicode-lines` | lines end at every line break of RL1.6, CRLF as one; `\R` matches any of them (§6.6) |
| RL1.7 Supplementary Code Points | met | code points, never code units |

Level 2 (C2):

| Requirement | Status | How |
|---|---|---|
| RL2.1 Canonical Equivalents | met | full matching under canonical equivalence with `--U2` (§6.5) |
| RL2.2 Extended Grapheme Clusters and Character Classes with Strings | met | `\X`, `\b{g}`, `\B{g}`, grapheme mode, `\q{…}` (§3.3); properties of strings: RL2.7 |
| RL2.3 Default Word Boundaries | met | `\b{w}` |
| RL2.4 Default Case Conversion | not applicable | no case conversion is offered; matching uses simple folding (§6.4) |
| RL2.5 Name Properties | partial | `\N{name}` with aliases and algorithmic names, `\p{name=…}`, `\p{Name_Alias=…}`, all with loose matching; unknown names are errors; no named sequences or code point labels |
| RL2.6 Wildcards in Property Values | met | `\p{prop=/re/}` with the full syntax; `\p{prop1=@prop2@}` |
| RL2.7 Full Properties | met | all the code point properties and the properties of strings of UTS #51 (§6.1) |

The optional properties of UTS #18 §2.8 are partly provided: `identity` is,
and Named_Sequence and the others are not.

## 7. PXRE extensions

These features are not found in other regular expression engines.

### 7.1 Permutation phrases

`\A{t1|t2|…|tk}` matches the terms in any order, each exactly once:
`\A{x|y|z}` matches `xyz`, `zxy`, …. Inside a term, `a<b` requires `a` before
`b` while the other terms may come between them: `\A{a<b|c}` matches `abc`,
`acb` and `cab` but not `bac`.

- **Terms:** every term is a concatenation of character classes: a string
  (`ab`), a class (`[ab]`), a sequence of them (`[ab]c`) or a fixed
  repetition of one (`a{3}`). A term of variable length (`y*`) or with an
  alternation (`ab|c`) is rejected ("is not a concatenation of character
  classes"). Terms may differ in length. Under `-i` a term becomes its
  case-insensitive classes, so `\A{ab|c}` with `-i` matches `CaB`.
- **Suffix-disjoint terms:** for any two terms t and u with t no longer
  than u, no string may match t and also the last |t| characters of u: at
  some position, the class of t and the class at the same place in the end
  of u must have no character in common. For terms of one length, this
  means no string matches both. A repeated term (`[[|aab|]]`), a term that
  ends another (`\A{ab|b}`), and overlapping classes of one length
  (`\A{[ab]|[bc]|a}`) are rejected ("are not suffix-disjoint"). A term may
  occur inside another term or across other terms: `\A{xax|a}` and
  `\A{abc|b|ca}` are matched exactly.
- **Classes:** `[[|abc|]]` is a permutation of single characters, here a, b and
  c. A bare `[|abc|]` is an ordinary class of `|`, `a`, `b`, `c`.
- **Compilation:** with D the alternation of the k terms (those of `a<b`
  counted separately), a permutation becomes `D{k}` followed by one
  lookbehind per term, `(?<= t D{0,k-1})`. For a term after the first of an
  ordered group, the pieces after it exclude the terms before it in the
  group: `(?<= b (D(?<!a)){0,k-1})` in `\A{a<b|c}`.
- **Why it is exact:** with suffix-disjoint terms, at most one term matches
  the text ending at any position, so the text before a position divides
  into terms in only one way, read back from that position. `D{k}` matches
  the last k pieces of that division, and each lookbehind requires its term
  to be one of them; k pieces holding k distinct terms hold each term once.
  For `b` in `a<b`, no piece after `b` is `a`, so `a`, which is one of the
  pieces, comes before `b`.
- **Size:** the k lookbehinds each repeat D up to k-1 times, so the
  expansion has about k² occurrences of D, not k!. The terms of two or more
  characters are grouped by length into named pieces, matched once each as
  separate streams, so that each occurrence of D costs a few operations per
  length: `\A{a|b|c|d|e|f|g|h}` and `\A{a|bc|def|gh|ijkl|m|no|pqr}` compile
  in well under a second.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `\A{x\|y\|z}` | | `zxy` | match |
| `\A{xy\|wz}` | | `wzxy` | match |
| `\A{xy\|wz}` | | `xwzy` | no match |
| `\A{x\|yz}` | | `yzx` | match |
| `\A{a<b\|c}` | | `cab` | match |
| `\A{a<b\|c}` | | `bac` | no match |
| `\A{[ab]\|c}` | | `cb` | match |
| `\A{[ab]c\|d}` | | `dbc` | match |
| `\A{ab\|c}` | `-i` | `CaB` | match |
| `[[\|abc\|]]` | | `cab` | match |
| `[[\|abc\|]]` | | `aab` | no match |
| `\A{x\|y*}` | | `x` | error |
| `^\A{ab\|ba}$` | | `abab` | no match |
| `^\A{xax\|a}$` | | `axax` | match |
| `^\A{xax\|a}$` | | `xaxxax` | no match |
| `^\A{abc\|b\|ca}$` | | `abcab` | no match |
| `^[[\|aab\|]]$` | | `abb` | error |
| `^\A{ab\|b}$` | | `bab` | error |
| `^\A{[ab]\|[bc]\|a}$` | | `acc` | error |

### 7.2 Property references and expressions as values

Property references `\p{prop=\n}` (§5) and expressions as property values
`\p{prop=/re/}`, `\p{prop=@prop2@}` (§6.1, §6.3) are PXRE extensions;
UTS #18 RL2.6 describes the last two.

### 7.3 Boundaries of a property

`\b{prop}` holds between two characters whose values of `prop` differ, and at
the start or end of a line next to any character. `\B{prop}` is its complement.
`\b{gc}` separates a letter from a digit. `\b{sc}` (or `\b{script}`) separates
two scripts. `\b{script=hira}` is a boundary of Hiragana: one side is Hiragana
and the other side is not.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `a\b{sc}α` | | `aα` | match |
| `α\B{sc}b` | | `αb` | no match |
| `1\b{gc}\x{E9}` | | `1é` | match |
| `\b{script=hira}a` | | `ひa` | match |

### 7.4 Radical wildcards

A bare radical character matches all the ideographs with that radical (§3.2).
The sets come from the Unihan `kRSUnicode` field: the ideographs listed under
the radical. A simplified form of a radical (`'` in `kRSUnicode`) has its own
set, reached by the radical characters that `CJKRadicals.txt` gives for that
form. The non-Chinese forms (`''`, `'''`) are left out. The sets are generated
by `scripts/UCD/Unihan_parser.py` into `lib/ucd/data/RadicalSets.cpp`. `(?i)` does
not change them.

### 7.5 Named RFC regexes: the grammar rules of RFCs

`(?&RFCnnnn:rule)` matches the rule `rule` of the ABNF grammar of RFC nnnn
(RFC 5234), as a regular expression: alone, or within a larger pattern. The
grammars are those of the grammar directory (`third_party/ietf-abnf`,
installed with the tools; `$PARABIX_ABNF_DIR` chooses another): RFC 3986
(URIs), RFC 3987 (IRIs), RFC 3629 (UTF-8), RFC 4647, RFC 5234 (with its core
rules: `ALPHA`, `DIGIT`, `HEXDIG`, …), RFC 5322, RFC 8259 (JSON) and RFC 9110
(HTTP). `abnf_re --grammars` lists them, and `abnf_re RFCnnnn` prints the
rules of one, as regular expressions. How they are translated:
[abnf-grammars.md](abnf-grammars.md).

- **Names.** Grammar IDs and rule names are case-insensitive, as in ABNF.
  `(?&name)` without a grammar ID (PCRE's call of a named group, a form of
  recursion, §8.1) is an error.
- **Meaning.** A rule means what the grammar says: ABNF has no ordered
  choice, so a rule's translation matches exactly the strings of the rule,
  within the O(m·n) guarantee (§1). A rule recursive other than at its
  leftmost or rightmost item, such as nested comments (RFC 5322) or JSON's
  `value`, is not a regular language: the rule, and every rule using it, is
  **unavailable**, an error that names the cycle. An unknown grammar or
  rule is an error too.
- **Case.** Quoted strings of ABNF are ASCII case-insensitive, and `%s"…"`
  strings and `%x` values are not. Within `(?i)` or with `-i`, a rule
  folds by ASCII case only (§6.4): U+017F LONG S `ſ`, a case partner of
  `s`, is not an `s` within the rule (`ſftp` is not the scheme `sftp`),
  though it is one in the rest of the pattern.
- **Octets.** RFC 3629 is a grammar of bytes: its rules match the bytes of
  the input, ill-formed UTF-8 included, and a pattern using them must be
  matched in byte mode. With `.`, a class of characters of several UTF-8
  lengths or `-UnicodeIndexing`, it is an error that says so.
- **Whole tokens.** A rule describes a whole token, and many match almost
  anything unanchored (`URI` matches `see: here`, as a scheme and an empty
  path). Use them with `-x`, grepcsv fields or explicit delimiters.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `(?&RFC3986:URI)` | `-x` | `https://example.com/a?b#c` | match |
| `(?&RFC3986:URI)` | `-x` | `https://exa mple.com/` | no match |
| `(?&RFC3986:URI)` | | `see: here` | match |
| `(?&rfc3986:ipv4ADDRESS)` | `-x` | `192.168.0.1` | match |
| `(?&RFC3986:IPv4address)` | `-x` | `256.1.1.1` | no match |
| `host=(?&RFC3986:IPv6address);` | | `host=::1;` | match |
| `(?&RFC3986:scheme)` | `-x -i` | `ſftp` | no match |
| `[a-z]+` | `-x -i` | `ſftp` | match |
| `(?i)s=(?&RFC3986:scheme)` | `-x` | `ſ=sftp` | match |
| `(?i)s=(?&RFC3986:scheme)` | `-x` | `s=ſftp` | no match |
| `(?&RFC9110:HTTP-date)` | `-x` | `sun, 06 Nov 1994 08:49:37 GMT` | no match |
| `(?&RFC9110:HTTP-date)` | `-x -i` | `sun, 06 Nov 1994 08:49:37 GMT` | match |
| `(?&RFC8259:number)` | `-x` | `-1.5e10` | match |
| `(?&RFC8259:number)` | `-x` | `012` | no match |
| `(?&RFC8259:value)` | | `1` | error |
| `(?&RFC3629:UTF8-2)` | | `é` | match |
| `é(?&RFC3629:UTF8-1)` | | `éa` | match |
| `(?&RFC3629:UTF8-2).` | | `éa` | error |
| `(?&RFC9999:x)` | | `x` | error |
| `(?&RFC3986:nosuchrule)` | | `x` | error |
| `(?&URI)` | | `x` | error |

## 8. Design choices and limitations

### 8.1 Differences from PCRE

These PCRE constructs are not part of PXRE, by design. Most cannot be matched
in O(m·n) time (§1); the others make no sense for matching within regions
(§6.6), or give way to a uniform rule.

| Construct | In PXRE |
|---|---|
| general back-references (to captures of variable length or distance) | an error; references to captures of fixed length at a fixed distance, and property references, are provided (§5) |
| atomic groups `(?>…)` | an error ("Atomic grouping not supported"); possessive quantifiers are provided (§3.5) |
| recursion `(?R)`, `(?1)`, subroutine calls `(?&name)` | an error; named RFC regexes (§7.5) are calls of a kind, limited to regular rules |
| conditionals `(?(1)…\|…)` | an error |
| callouts, backtracking control verbs | not provided; they control a backtracking search |
| `\K` (reset the start of the match), `\G` (the end of the previous match) | not provided; they assume a search that proceeds one match after another, while PXRE matches all positions at once (`\K` and `\G` are errors, §3.1) |
| `{` as a literal character | an error unless escaped: `\{` (§3.1) |
| `\Q…\E` | not provided; escape each metacharacter (§3.1), or use `-F` (§2) |
| `\A`, `\z`, `\Z` as anchors | `^` and `$` are the start and end of the match region; `\A` is the permutation operator (§7.1) |
| `\N` as "any character but newline" | `[^\n]`; `\N` takes a name (§6.3) |
| `(?s)` | an error; `.` matches every character of the region, line breaks within it included |
| `(?m)` | accepted, with no effect: `^` and `$` are always the start and end of the region |
| lookbehinds of bounded length only | lookbehinds of any length (§4) |
| `[[=e=]]`, `[[.ch.]]` (locale collation) | errors; canonical and compatibility equivalence by `--U2` and `(?K)` (§6.5) |
| symmetric difference `~~` | not an operator; `&&` and `--` (§3.3) |
| `\p{L&}` | `\p{LC}` (§6.1) |
| named captures and references (`(?<n>…)`, `\k<n>`) | errors; numbered captures and references (§5) |
| `\h` (horizontal space) | an error; an explicit class such as `[\t\p{Zs}]` |

### 8.2 Limitations

See §6.7 for the limitations of PXRE with respect to UTS #18. Other
limitations are noted where they arise: back-references into a branch reset
group (§3.5), captures inside lookarounds (§4) and the line and sentence
breaks `\b{l}` and `\b{s}` (§6.2).

References to unambiguous captures of variable length or distance are not
presently supported, but potentially could be.

Lookaheads that fit none of the forward strategies are matched by reversing
the text. More than `--reverse-region-limit` characters from where they are tested
take several times the size of the text in memory, and are refused for a text too
large for that (§1); compilation time, unlike matching time, is not linear in the
size of an expression (§1).
