# PXRE: Parabix regular expressions

PXRE (Parabix RE) is the regular expression syntax and semantics of the
Parabix regular expression engine. It is the default syntax of the tools built
on the engine.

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
choices, summarized below and gathered in §8.1. PXRE also has extensions that
are rare or absent in other regular expression engines (§7):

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
  fixed length at a fixed distance (§5), and recursion and conditionals are
  not part of PXRE (§8.1).
- **Matching within regions.** The input is divided into match regions, such as
  lines, records or fields. A match never crosses the boundary of a region, `^`
  and `$` are the start and end of the region, and `.` matches any character within it, so
  the flags that concern multi-line matching are unneeded (§3.4, §3.6, §6.6).
- **Matching finds matches, not paths.** Lazy and possessive quantifiers are
  accepted, but which regions match does not depend on an order of trying
  alternatives, except within an atomic group `(?>…)`, whose meaning is that
  order (§3.5).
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

**Examples.** icgrep is used for the examples. Each is a row with four columns:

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
| `(.*a){10}b` | | `aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa` | no match |

On 20,000 lines like the first two rows, GNU grep's PCRE mode stops with
"exceeded PCRE's backtracking limit". PXRE answers in about 10 ms once the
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
- Bounded repetitions `X{m,n}` are counted in about log₂(n) steps when X has a
  fixed length, or a characteristic subexpression: characters that occur exactly
  once in every match of X, such as the comma of `[^,]*,`. Otherwise X is
  copied n times, and n is limited (§8.3).
- A permutation phrase of k terms is compiled in size quadratic in k, not
  k! (§7.1).

**Restrictions that keep the guarantee.** Some constructs would make matching
super-linear or NP-hard, and they are restricted or refused:

- **Back-references** must refer to a capture of fixed length at a fixed
  distance (§5). General back-references make matching NP-complete.
- **Lookaheads** may have almost any body (§4), in linear time, but some need the
  whole text in memory (§8.3).
- **Bounded repetitions** that have to be expanded are limited to 10 copies, others to
  bounds of about a million, and nested repetitions to a depth of 5 (§8.3), so that a
  short expression cannot stand for a very large one.
- **Atomic groups** are rewritten with lookaheads that depend on the position
  alone, whose total size is limited (§8.3).
- **Recursion, conditionals and callouts** are not part of PXRE (§8.1).

The guarantee covers matching. The costs of compiling an expression, and of the
memory that a few lookaheads need, are described in §8.3.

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
  Where the regions are lines, `.` never matches the line break that ends one;
  in a region that holds line breaks, it matches them.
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

- `^` and `$` are the start and end of the match region (§6.6). A match never
  crosses the boundary of a region, so `(?m)` is accepted and has no effect.
  Within a region that holds line breaks, `^` and `$` do not match at them.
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
    the same regions as the greedy forms and differ only in the spans of
    the matches.
  - Possessive forms (`*+`, `++`, `?+`, `{m,n}+`) take the longest repetition,
    with no backtracking into it: `X*+` is compiled as `X*(?!X)`. Each repetition
    takes the longest match of X that leaves one for the others required:
    `^(?:a+b?){2}+` matches all of `aab`, by `a` and `ab`. It is an error if the longest
    match of X is not found, as in `(?:a+b|a+[bc]+)*+`, where alternatives of variable
    length begin with the same character, if the limits of atomic groups are passed, or
    if three or more (in some cases, two) such repetitions of an item with a
    possessive part are required, `(?:a{1,2}+a*){3}+`.
  - A lower bound greater than the upper bound is an error.
- **Atomic groups** `(?>…)` match in one way only: the first in the order in
  which PCRE tries them, an earlier alternative before a later one, more
  repetitions before fewer (fewer before more in a lazy form). What follows the
  group cannot make it match in another way.
  - Only the group itself decides: `(?>a|ab)c` does not match `abc`, but
    `(?>(?:a|ab)c)` does, as the choice is followed by the `c` within the group.
  - A possessive quantifier takes the *longest* repetition, where PCRE defines
    `X*+` as `(?>X*)`. The two differ if an earlier alternative of X is a prefix of
    a later one: on `abc`, `(?:a|ab)*+c` matches, and `(?>(?:a|ab)*)c` does not. In
    an atomic group, too, a possessive quantifier takes the longest repetition.
  - Some groups are errors: an unbounded repetition of what may match the empty
    string (`(?>(?:a*|b)*)`), a permutation phrase of terms of variable length, a
    back-reference that would be copied into a lookahead, and groups over the
    limits of §8.3.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `t(-?\| ?)t` | | `t-t` | match |
| `(([wxy]{2}){3}){2}` | | `wxywxywxywxy` | match |
| `^c{1,3}b$` | | `cccb` | match |
| `a*+a` | | `aaa` | no match |
| `[ab]*+c` | | `abc` | match |
| `(?>a\|ab)c` | | `abc` | no match |
| `(?>ab\|a)c` | | `abc` | match |
| `(?>(?:a\|ab)c)` | | `abc` | match |
| `(?>a*)a` | | `aaa` | no match |
| `^(?>a*?)b` | | `ab` | no match |
| `^(?:a\|ab)*+c` | | `abc` | match |
| `^(?>(?:a\|ab)*)c` | | `abc` | no match |
| `(?>(?:a*\|b)*)c` | | `abc` | error |
| `(?\|(a)b\|(c)d)` | | `cd` | match |
| `a(?#comment)c` | | `ac` | match |
| `.{1,3}` | | `abc` | match |
| `\w{2,3}!` | | `ab !` | no match |

### 3.6 Modes

Mode flags apply to the rest of the enclosing group: `(?i)`, `(?-i)`, or to a
group of their own: `(?i:…)`.
The rest of the group includes the alternatives after the flag, as in Perl and PCRE: `a(?i)b|c` is `a(?i:b)|(?i:c)`.

| Flag | Meaning |
|---|---|
| `i` | ignore case (simple case folding, §6.4); also the option `-i` |
| `g` | grapheme cluster mode: each character class matches a whole cluster (§6.2) |
| `K` | compatibility equivalence within the group (§6.5) |
| `m` | accepted; no effect: `^` and `$` are always the start and end of the match region |
| `d` | accepted; no effect |
| `x` | extended: white space is ignored and `#` starts a comment to the end of the line (outside bracket expressions; `\ ` or `[ ]` is a space) |
| `s` | not a PXRE flag: an error ("Unsupported mode flag"). `.` already matches every character of the match region, line breaks within the region included, so `(?s)` would add nothing. |

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `(?i)abc` | | `ABC` | match |
| `(?i:a)B` | | `Ab` | no match |
| `a(?i)b` | | `aB` | match |
| `a(?i)b\|c` | | `C` | match |
| `(?:(?i)a\|b)c` | | `BC` | no match |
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

The body of a lookaround can be any expression, including other lookarounds to
any depth. PCRE requires the body of a lookbehind to be of bounded length; PXRE
does not. In a lookahead, unbounded repetitions may be nested or overlap, as in
`(?:[^"]*"[^"]*")*[^"]*$` (an even number of quotes to the end). Matching stays
linear in the text for all of them; those that the engine has to match backward
have limits for very long lines and texts (§8.3). How each kind of lookaround is
matched is described in [re-modes.md](re-modes.md) §4 and §5.

**Captures and references.** Each lookaround body is a scope of its own:

- A back-reference or property reference (§5) within a lookaround must be to a
  capture in the same body. A nested lookaround is another scope.
- A reference outside a lookaround, or in the replacement of a search and
  replace, cannot be to a capture within one.
- A capture without a reference is an ordinary group. It still counts in the
  numbering of captures: in `(?=(a))(b)\2`, `\2` refers to `(b)`.

These lookaheads find a name before a parenthesis, a name
that begins with `foo` but is not that of a function call, a file name without the extension
`exe` or `dll`, and a password of at least 8 characters with a digit and letters of
both cases:

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `\w+(?=\()` | | `print(x)` | match |
| `\bfoo(?!\w*\()` | | `foo = 1` | match |
| `\bfoo(?!\w*\()` | | `foobar(1)` | no match |
| `\w+\.(?!exe\b\|dll\b)\w+$` | | `setup.txt` | match |
| `\w+\.(?!exe\b\|dll\b)\w+$` | | `setup.exe` | no match |
| `^(?=.*\d)(?=.*[a-z])(?=.*[A-Z]).{8,}$` | | `Passw0rd` | match |
| `^(?=.*\d)(?=.*[a-z])(?=.*[A-Z]).{8,}$` | | `password` | no match |

The bodies of these have nested repetitions. They find a comma that is not within quotes, a digit
that a thousands separator should follow, a quote that opens a string with escapes
(`\"`) and a closing quote, a host name outside a domain, and a line with a field that
begins with `foo` after fields that end in a digit:

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `,(?=(?:[^"]*"[^"]*")*[^"]*$)` | | `"a,b",c` | match |
| `,(?=(?:[^"]*"[^"]*")*[^"]*$)` | | `"a,b"` | no match |
| `\d(?=(?:\d{3})+$)` | | `1234567` | match |
| `\d(?=(?:\d{3})+$)` | | `123` | no match |
| `"(?=(?:[^"\\]\|\\.)*")` | | `"a\"b"` | match |
| `"(?=(?:[^"\\]\|\\.)*")` | | `"a\"b` | no match |
| `^(?!(?:[\w-]+\.)*example\.com$)[\w.-]+$` | | `www.example.org` | match |
| `^(?!(?:[\w-]+\.)*example\.com$)[\w.-]+$` | | `www.example.com` | no match |
| `^(?=(?:\w*\d\s?)*(?<=^\|\s)foo)` | | `a1 b2 foo` | match |
| `^(?=(?:\w*\d\s?)*(?<=^\|\s)foo)` | | `a1b2foo` | no match |

The lookbehinds below find an amount in dollars, but not in US dollars; an amount
with cents, by a lookahead within the lookbehind; a year that is not part of a longer
number; text indented by a multiple of two spaces; and `good` after any number of
`very `. The last two have unbounded bodies, which PCRE refuses.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `(?<=(?<!US)\$)\d+` | | `price: $20` | match |
| `(?<=(?<!US)\$)\d+` | | `price: US$20` | no match |
| `(?<=\$(?=\d+\.\d\d\b))\d+` | | `$12.50` | match |
| `(?<=\$(?=\d+\.\d\d\b))\d+` | | `$12` | no match |
| `(?<!\d)\d{4}(?!\d)` | | `in 2026` | match |
| `(?<!\d)\d{4}(?!\d)` | | `no. 12026` | no match |
| `(?<=^(?:  )*)\S` | | `    x = 1` | match |
| `(?<=^(?:  )*)\S` | | `   x` | no match |
| `(?<=(?:very )+)good` | | `very very good` | match |

References within a lookaround find a word with a doubled letter, a line with none,
and a word that follows a doubled word. The last rows cross the edge of a
lookaround, which is an error.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `\b(?=\w*(\w)\1)\w+` | | `a letter` | match |
| `\b(?=\w*(\w)\1)\w+` | | `a word` | no match |
| `^(?!.*(\w)\1)` | | `a word` | match |
| `^(?!.*(\w)\1)` | | `a letter` | no match |
| `(?<=\b(\w{3}) \1 )\w+` | | `the the cat` | match |
| `,(?=([^"]*"[^"]*")*[^"]*$)` | | `"a,b",c` | match |
| `(?=(\w))\w(\w)\2` | | `abb` | match |
| `(\w)(?=\1)` | | `aa` | error |
| `(?=(\w))\w\1` | | `aa` | error |

## 5. Back-references and property references

**A back-reference** `\n` matches the text captured by group n. It must refer
to a capture of **fixed length at a fixed distance** before the reference:
every path from the capture's start to the reference must have the same length.
The reference is then a comparison with the text a fixed number of characters
back, so it costs one stream operation per position. A reference that is repeated
after its capture must be at that distance each time, or follow another reference
that is: `(\w)(?:-\1)+` is accepted, `(\w)=(?:-\1)+` is not. A capture and its
references must be in the same lookaround body, or outside lookarounds (§4). Other
references are refused with the message "a back reference must be to a capture of fixed length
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
| `^(\w)(?:-\1)+$` | | `a-a-a` | match |
| `^(\w)=(?:-\1)+$` | | `a=-a-a` | error |

**With `-i` or `(?i)`,** a back-reference still compares the characters themselves:
`(?i)(\w)\1` matches `aa` and `AA`, but not `aA`, which PCRE matches. This is by
design: a reference is to the text captured, not to a pattern, and the caseless
comparison is available as a property reference. `\p{scf=\1}` (Simple_Case_Folding)
matches a character with the same simple case fold as the one captured, in
either case, with or without `-i`. It is for one character, so a longer capture
needs one capture and one property reference for each of its characters.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `(?i)(\w)\1` | | `AA` | match |
| `(?i)(\w)\1` | | `aA` | no match |
| `(\w)\p{scf=\1}` | | `aA` | match |
| `(\w)\p{scf=\1}` | | `aa` | match |
| `(\w)\p{scf=\1}` | | `ab` | no match |
| `(\w)\p{scf=\1}` | | `σς` | match |
| `^(\w)(\w)-\p{scf=\1}\p{scf=\2}$` | | `ab-AB` | match |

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
- "the same letter, in either case" (`(\p{L})\p{scf=\1}`).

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
  The start and end of the match region (`^`, `$`) are boundaries, whatever is
  outside it: where lines end with CR LF, the CR is the last cluster of the line.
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
- With `--grapheme-indexing=index` or `--grapheme-indexing=cluster`, icgrep and grepcsv match a pattern
  that is in grapheme mode throughout cluster by cluster. Bounded repetitions of whole
  clusters, as in `(?g)^.{1,20}$`, need one of them, and `--replace` needs `index`
  for most patterns with `.` or a negated class.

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

**`\N{name}`** is the one character with that name or name alias (UTS #18
RL2.5 and §2.5.1). Algorithmic names are included (`CJK UNIFIED
IDEOGRAPH-4E00`, `HANGUL SYLLABLE GA`, and the Tangut, Khitan, Nüshu and
Egyptian hieroglyph forms). Names are compared under the loose matching of UAX
#44 (UAX44-LM2): case, white space, underscores and medial hyphens are ignored,
so `\N{zero_width no-break space}` is U+FEFF. The one exception of the rule is
kept: `HANGUL JUNGSEONG O-E` (U+1180) and `HANGUL JUNGSEONG OE` (U+116C) are
different characters. The code point in an algorithmic name is written as in
the name, in four to six hex digits without further leading zeros, so `\N{CJK
UNIFIED IDEOGRAPH-04E00}` is not a name.

- **Code point labels** name the code points that have no name: `control-0009`,
  `private-use-E000`, `surrogate-D800` and `noncharacter-FFFE`, with or without
  the angle brackets of UAX #44 (`\N{<control-0009>}`), and under the same loose
  matching. The tag must be the code point's own (`\N{control-0041}` is an
  error). `reserved-XXXX` labels are not accepted, as RL2.5 requires: a
  reserved code point may be assigned in a later version of Unicode.
- **Errors:** a name that does not exist is an error, and so is anything in the
  braces but letters, digits, white space, hyphens, underscores and the angle
  brackets of a label. To match the characters whose names fit an expression,
  use `\p{name=/re/}`.
- `\p{name=…}` and `\p{Name_Alias=…}` compare their values in the same way,
  without the code point labels. Named sequences are not accepted.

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
| `\N{.*AIRPLANE}` | | `✈` | error |
| `\p{name=/AIRPLANE/}` | | `🛩` | match |
| `\p{Name_Alias=LATIN CAPITAL LETTER GHA}` | | `Ƣ` | match |
| `\N{LATIN CAPITAL LETTER GHA}` | | `Ƣ` | match |
| `\N{zero_width no-break space}` | | ⟨U+FEFF⟩ | match |
| `\N{CJK UNIFIED IDEOGRAPH-4E00}` | | `一` | match |
| `\N{hangul syllable gag}` | | `각` | match |
| `\N{NO SUCH NAME}` | | `x` | error |
| `\N{CJK UNIFIED IDEOGRAPH-04E00}` | | `一` | error |
| `\N{LATIN SMALL LETTER A` | | `a` | error |
| `\N{control-0009}` | | ⟨U+0009⟩ | match |
| `\N{<Control-0085>}` | | ⟨U+0085⟩ | match |
| `\N{private_use_10FFFD}` | | ⟨U+10FFFD⟩ | match |
| `\N{noncharacter-FDD0}` | | ⟨U+FDD0⟩ | match |
| `\N{surrogate-D800}` | | `x` | no match |
| `\N{control-0041}` | | `A` | error |
| `\N{control-110000}` | | `x` | error |
| `\N{reserved-0378}` | | ⟨U+0378⟩ | error |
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
- **Back-references** compare the characters themselves, also with `-i`;
  `\p{scf=\1}` compares them by case folding (§5).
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
- `^(?:R)$` requires the whole region to match R.

A region may be a line, a NUL-terminated record or a field. The tool that uses
the engine defines them: see [README-icgrep.md](../README-icgrep.md) and
[README-csv.md](../README-csv.md).

**`\R`** matches any line break within a region: CRLF, or one of LF, VT, FF,
CR, NEL, LS and PS, as UTS #18 RL1.6 recommends. It is
`\r\n|\r(?!\n)|[\n\v\f\x{85}\x{2028}\x{2029}]`: a CRLF is matched whole and
never split, so `\R\n` does not match CRLF, as in PCRE, where `\R` is atomic.
`\R` can match two characters, so it is an error in a bracket expression.
Where lines are the regions, LF never occurs within one, but the other line
breaks do (CR alone, VT, FF, NEL, LS, PS), unless the regions end at them too.
In the rows below with the flag `-z`, the text is one region, which can hold LF:
the LF that ends the text stays in it, so a text ending in ⟨U+000D⟩ ends in CRLF.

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
| RL2.5 Name Properties | met | `\N{name}` with aliases, algorithmic names and code point labels (not reserved), `\p{name=…}`, `\p{Name_Alias=…}`, all with loose matching; unknown names are errors; no named sequences (optional) |
| RL2.6 Wildcards in Property Values | met | `\p{prop=/re/}` with the full syntax; `\p{prop1=@prop2@}` |
| RL2.7 Full Properties | met | all the code point properties and the properties of strings of UTS #51 (§6.1) |

The optional properties of UTS #18 §2.8 are partly provided: `identity` is,
and Named_Sequence and the others are not.

## 7. PXRE extensions

These features go beyond PCRE; most are rare or absent in other regular
expression engines.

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
  lengths or full Unicode indexing, it is an error that says so.
- **Whole tokens.** A rule describes a whole token, and many match almost
  anything unanchored (`URI` matches `see: here`, as a scheme and an empty
  path). Use them with `^…$` or explicit delimiters.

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
| references to a capture across the edge of a lookaround (`(?=(a))\1`, `(a)(?=\1)`) | an error; each lookaround body is a scope of its own (§4) |
| caseless back-references under `(?i)` | a back-reference compares the characters themselves; `\p{scf=\1}` compares them caselessly (§5) |
| bounded repetitions of any expression | limited to 10 copies for those that have to be expanded, and to a bound of 1,048,576 for others, which protects against expressions that are costly to compile (§8.3) |
| repetitions nested to any depth | limited to a depth of 5, after simplification (§8.3) |
| possessive quantifiers as atomic groups | `X*+` takes the longest repetition of X, which `(?>X*)` may not (§3.5) |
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
group (§3.5), and the line and sentence breaks `\b{l}` and `\b{s}` (§6.2).

References to unambiguous captures of variable length or distance are not
presently supported, but potentially could be.

### 8.3 Implementation limits

**Expansion of bounded repetitions.** `X{m,n}` is counted in about log₂(n) steps
when X has a fixed length, or a characteristic subexpression (§1); n can then be
as large as 1,048,576, that is, **20 steps**. The steps of nested repetitions add up, as
their bounds multiply: 24 for `(?:a{3000}b){3000}`, which is an error. Each step
advances over a longer distance in the text, whose length has to be kept in memory.
`--max-log2-repetition-steps` sets another limit (0 for none). Any other X is copied n times (m times for `X{m,}`), and the copies of
nested repetitions multiply: 12 for `(?:(?:ab|bcd|ba){4}c?){3}`. More than
**10 copies** is an error. This is a design decision. Without it, an expression of a
few dozen characters could expand to millions of copies, which would make
compilation, rather than matching, the target of a denial-of-service attack.
`--max-repetition-expansion` sets another limit (0 for none), where the expressions
can be trusted.

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `^(?:[^,]*,){11}` | | `1,2,3,4,5,6,7,8,9,10,11,12` | match |
| `^(?:\w+\s){2,1000}end` | | `to the end` | match |
| `^(?:ab\|ba){3,1000}$` | | `abbaab` | match |
| `^(?:ab\|bcd\|ba){3,10}$` | | `abbcdba` | match |
| `^(?:ab\|bcd\|ba){3,11}$` | | `abbcdba` | error |
| `^(?:ab\|bcd\|ba){3,11}$` | `--max-repetition-expansion=11` | `abbcdba` | match |
| `^(?:(?:ab\|bcd\|ba){4}c?){3}$` | | `abababab` | error |
| `^a{2,1048576}$` | | `aaa` | match |
| `^a{2,1048577}$` | | `aaa` | error |
| `^(?:a{2,3000}b){2,3000}$` | | `aabaab` | error |
| `^(?:a{2,3000}b){2,3000}$` | `--max-log2-repetition-steps=24` | `aabaab` | match |

**Atomic groups.** Each choice within an atomic group (§3.5) may need a
lookahead that holds the rest of the group. A bounded repetition of what may end at several
places, such as `(?:a|ab){2}`, is copied for each repetition, but at most **2** copies are made in
all (`--max-atomic-group-copies`), and copies are never nested: a repetition or atomic group with choices
within a part to be copied is an error. The total size of the lookaheads and copies
is limited to **60** characters, classes and assertions. Other repetitions are not copied: `X*` and
`X+`, and bounded ones of what has one end, as of a fixed length, whose number is found in log₂ steps. No
lookahead is needed where the alternatives begin with different characters, as in
`(?>[^,]*,)`, nor for an alternative that is never taken, as an earlier one matches
wherever it does (`ab` in `(?>a|ab)`); an alternation of 21 keywords comes to about 50. `--max-atomic-group-size`
sets another limit (0 for none).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `^(?>(?:[^,]*,){11})` | | `1,2,3,4,5,6,7,8,9,10,11,12` | match |
| `^(?>(?:.*?,){11})` | | `1,2,3,4,5,6,7,8,9,10,11,12` | error |
| `^(?>(?:ab\|cd){0,300}a)b` | | `abcdab` | match |
| `^(?>(?:a\|ab){3}c)` | | `aabac` | error |
| `^(?>(?:a\|ab){3}c)` | `--max-atomic-group-copies=3` | `aabac` | match |
| `^(?>(?:(?:a\|ab){2}c){2}d)` | | `aacaacd` | error |
| `^(?>(?:a\|ab)(?:c\|cd)e)` | | `abcde` | match |
| `^(?>(?:a\|ab)(?:c\|cd)e)` | `--max-atomic-group-size=3` | `abcde` | error |

**Nested repetitions.** Repetitions may be nested up to **5 deep**: `(((a+b)+c)+d)+` is 4
deep. This counts `X*`, `X+` and any bounded repetition of more than one, of a single
class too, but not `X?`. It is counted after the expression is simplified, so that nesting
with no effect does not count: `(((((a*b*)*c*)*d*)*e*)*f*)*` is `[a-f]*`. The rules of a
named grammar (§7.5) count where they are used: `(?&RFC3986:URI)` is 2 deep.
`--max-star-height` sets another limit (0 for none).

| Pattern | Flags | Text | Result |
|---|---|---|---|
| `^(?:(?:(?:(?:a+b)+c)+d)+e)+$` | | `aabcde` | match |
| `^(?:(?:(?:(?:(?:a+b)+c)+d)+e)+f)+$` | | `aabcdef` | error |
| `^(?:(?:(?:(?:(?:a+b)+c)+d)+e)+f)+$` | `--max-star-height=6` | `aabcdef` | match |
| `^(?:(?:(?:(?:(?:a*b*)*c*)*d*)*e*)*f*)*$` | | `fedcba` | match |

**Compile time.** An expression is compiled to machine code before it is matched.
On an Apple M3, that takes about 0.1 s for most expressions, and up to about 0.7 s
for those with several Unicode properties. The code is kept in a cache, so later
uses of the same expression start without this cost. Compile time grows with the
size of the expression after expansion, and nested repetitions add to it:

- Nested `X*` and `X+`, as in `(((a+b)+c)+d)+`, add only the size of the
  expression, however deep the nesting.
- For nested bounded repetitions counted in log₂ steps, and `X{m,}`, the program
  grows about as the square of the number of levels. Where the limits
  above are raised, ten levels of `X{3,9}` take a few seconds to compile.
- The limits above do not cover the length of the expression itself. A service that
  accepts expressions from others should also limit their length or the time taken to
  compile them.

**Large texts.** Matching reads the text as it streams, in memory that does not
grow with it. The exception is a lookahead that has to be matched backward,
such as `,(?=(?:[^"]*"[^"]*")*[^"]*$)`: one that is neither of a fixed length, nor
begins with something that cannot recur in it, nor has another form that can be
matched forward ([re-modes.md](re-modes.md) §4).

- The part of the text that is matched backward goes from the position tested to
  the next character that the body cannot match, or the end of the line or other
  match region (§6.6). Parts of up to 1000 characters (`--reverse-region-limit`) are
  matched as the text streams.
- For longer parts, the whole text is held in memory, with up to about ten times
  its size in all. If that would exceed `--whole-text-reversal-limit` (by default,
  half of the physical memory), the search is refused with an error.
