# Atomic groups: limits and known issues

Status: 2026-12-30, on the branch `atomic-groups`, with `master` merged in at `118218c72`. Atomic groups
`(?>…)` work in PXRE, icgrep and grepcsv. This document lists what is refused, what
differs from PCRE, what costs time, and the open bugs that atomic groups can meet.
Their meaning is in [pxre.md](../pxre.md) §3.5 and §8.3, and how they are compiled in
[re-modes.md](../re-modes.md) §1.3.

Each pattern below was run with build23 (LLVM 23, Apple M3) on that date.

## Summary

| Issue | Effect | Kind |
|---|---|---|
| [Unbounded repetition of what may be empty](#1-groups-that-are-refused) | error | limit |
| [Repetitions that need more than 2 copies](#1-groups-that-are-refused) | error | limit, with an option |
| [Nested copies](#1-groups-that-are-refused) | error | limit |
| [Lookaheads and copies over 60 in size](#1-groups-that-are-refused) | error | limit, with an option |
| [Back-references and permutations after a choice](#1-groups-that-are-refused) | error | limit |
| [Lookaheads that the engine has no strategy for](#1-groups-that-are-refused) | error that does not name the atomic group | limit |
| [`-o`, `--colors` and `--replace`](#3-matched-text-and-replacement) | error, or part of a match coloured | limit |
| [`X*+` is not `(?>X*)`](#2-differences-from-pcre) | other matches than PCRE | by design |
| [Nested choices](#4-compile-time) | seconds to compile, at most 6 s seen | cost |
| [Some possessive repetitions within a group](#5-open-bugs-that-affect-atomic-groups) | **matches too much** | bug |

No wrong choice of lines is known for a group that is accepted, apart from the
possessive bug.

## 1. Groups that are refused

| Refused | Example | Way round |
|---|---|---|
| an unbounded repetition of what may match the empty string | `(?>(?:a*\|b)*)c` | write the body so that it is never empty: `(?>(?:a+\|b)*)c`. A bounded one is accepted: `(?>(?:a?){2,3})b` |
| bounded repetitions with choices in the body, of more than 2 copies in all | `(?>(?:a\|ab){3}c)` | `--max-atomic-group-copies=N` |
| copies within copies | `(?>(?:(?:a\|ab){2}c){2}d)`, `(?>(?:a\|ab)c)*+d` | none; write the choices so that only one is possible |
| lookaheads and copies of a total size over 60 | several choices in a row | `--max-atomic-group-size=N` (0: no limit); it may then compile slowly (§4) |
| a back-reference after a choice in the group | `(a)(?>(?:b\|bc)\1)` | a reference after the group is accepted: `(a)(?>b\|bc)\1` |
| a permutation phrase with terms of variable length | `(?>\A{a+\|b})` | terms of fixed length are accepted |

`-ShowREs` prints the size of the lookaheads and copies, as `size: N, copies: N` after `ResolveAtomicGroups`.

**Errors that do not name the group.** The rewriting makes lookaheads, and the engine has
no strategy for some lookaheads of variable length. The error is then the general one: "a lookahead of
variable length must have a unique prefix or be a lookahead chain". An example is
`(?>(?:(?>(?:ba)*|aa){2}){1,2}|a{2,})b`. In random patterns this is rare; all those seen
have nested groups with bounded repetitions.

**Back-references to a capture in a group** have the usual restriction, a capture
of fixed length at a fixed distance. `(?>(a)b)\1` is accepted, and `(?>(a)|b)\1` is an error, although the group makes
one choice.

**Syntax.** Atomic groups are in PXRE only: with `-E`, `(?>` is an error, and with `-G`
it is literal text.

## 2. Differences from PCRE

- **Possessive quantifiers take the longest repetition**, and PCRE defines `X*+` as
  `(?>X*)`. On `abc`, `^(?:a|ab)*+c` matches here, and not in PCRE. A possessive quantifier
  within an atomic group is the same. This is by design; to have PCRE's meaning, write `(?>X*)`.
- **Sets of strings and rules of a grammar have no order.** A property of strings
  or a `(?&RFCnnnn:rule)` with alternatives takes the longest if all the alternatives have
  a fixed length, and otherwise the choice is not defined. PCRE has neither.
- **PCRE's own bugs.** `ggrep -P` answers wrongly for some atomic groups, unless two of its
  optimizations are off: `^[ab]*(?>(?:éa)*)ab` with auto-possessification, and
  `(?>ba.{2,}|a)é` with the start optimization. A comparison should begin
  the pattern with `(*NO_AUTO_POSSESS)(*NO_START_OPT)`, as `QA/lookaround_fuzz.py --kind=atomic` does.

## 3. Matched text and replacement

Selecting lines works for every group that is accepted. Finding where a match *starts* needs
a strategy, which the lookaheads made for a group can rule out:

| Option | Example | Result |
|---|---|---|
| `-o` | `(?>(?:a\|ab)*c)` | an error; nothing is written |
| `--colors` | the same | the line is written, but only the end of the match is coloured |
| `--replace` | `(?>ab\|a)b` | an error: a match may end within another |
| `--replace` with `$1` | `(?>a\|(ab))` | an error: `(ab)` is never taken, and its capture is dropped with it |

`-o` works where no lookahead is needed, as in `(?>[ab]*?b)[ac]`, or where the
match has few lengths, as in `(?>ab|a)`. `--replace` refuses more: about two thirds of the cases tried.
The errors for `-o` and `--replace` are those of ordinary lookaheads.

## 4. Compile time

Matching is linear, but the lookaheads for choices copy the rest of the group, and copies within copies
multiply. They are prohibited, as `^(?>(?:(?:(?:ba)+é?a|.{2}?a*?){2}?){2,}?)b` had not finished compiling
after 3 minutes, with a size of 67. The limits on copies and size are from random patterns with
an empty object cache, three at once and with nested copies refused already. The slowest seen within
the limits, `^(?>(?:(?:ba)+é?a|.{2}a*?){0,2}(?:e|ef)g)b`, took 5.7 s, and nine in ten under 1.5 s.
Beyond them there were time-outs of 12 s.

Only a bounded repetition of what may end at several positions is copied. `X*` and `X+` are loops,
and a bounded one of what has a single end (as of a fixed length) takes log₂ steps:
`^(?>.{0,300}b)a` compiles in 0.6 s.

**Alternatives never taken** are dropped first, which avoids many lookaheads. The
test for them misses these, which cost a lookahead but match correctly:

- an alternative covered only by several earlier ones together: `[ab]d` in `(?>a|b|[ab]d)`;
- alternatives within a repetition with a lower bound of 2 or more, or a bounded one
  followed by something that cannot be empty;
- alternatives after one that has a back-reference, or of strings in an unordered set;
- in grapheme mode, `ab` in `(?g)(?>a|ab)c`, as a boundary lies between its characters.

## 5. Open bugs that affect atomic groups

- **Some possessive repetitions give characters back**, without an atomic group too
  ([known-bugs.md](../known-bugs.md)): those of two or more required items, of which one may have to
  be shorter for the next, and of items with alternatives of variable length that can begin with
  the same character. `^(?>(?:a+b?){2,3}+b)` selects `aab`, and `^(?>(?:a+c|ab?)?+)b` selects `ab`.
  With an atomic group in place of the possessive quantifier they are right:
  `^(?>(?:a+b?){2,3})b` and `^(?>(?:a+c|ab?)?)b`.
- **"Alphabet Unicode has no CC compiler"** was seen for some nested lookaheads while atomic
  groups were being written. `(?>(?:a(?:(?:éa)*|é))+b{1,2}é)a`, which showed it, now works, and
  there is no pattern at present that does.

Fixed in `master` (#56) and here: missing line breaks in byte mode, possessive repetitions of what may
be empty, and grepcsv writing the wrong records where the RE needed Unicode indexing. Tools installed
before that have these bugs; atomic groups with `.*` meet the last one often.

## 6. How it was checked

- `QA/atomic_groups_test.py`: icgrep against stored results of PCRE, in the three indexing
  modes; errors and options. grepcsv has cases in `QA/csv/csv_tools_test.py`.
- Random patterns against `ggrep -P`, by `QA/lookaround_fuzz.py --kind=atomic`, which is run by hand.
- The six ReDoS patterns with atomic groups: five are accepted and linear up to 64 MiB,
  and the sixth needs 11 copies ([QA/ReDoS/README.md](../../QA/ReDoS/README.md)).

Not checked: the extended tier of the tests on this branch, processors other than the Apple M3,
and atomic groups in xlit. In a property value, only one case was tried, which works:
`\p{name=/(?>CAT|CATS) FACE/}` on `😺`.

## 7. Possible next steps

1. Resolve the possessive repetitions of §5 by the choices of `AtomicGroupResolver`, taking the
   longest alternative and not the first.
2. Name the atomic group in the errors for lookaheads without a strategy (§1).
3. Give the repetition of what may be empty PCRE's meaning, in place of an error.
4. Multiply out fewer alternations within lookaheads. `standardizeAssertions` splits a lookahead by the
   alternatives of variable length in it (`variableAltPromotion`), which multiply: the 5 lookaheads of
   `^(?>(?:a*[bé]|é*b){0,2}(?:a|ab)é)` become 33, and it takes 3.8 s to compile alone. In a trial on 7
   patterns, leaving a lookahead of unbounded length whole where it would become more than 8 (it is then matched
   by region reversal) took this one from 3.5 s to 2.1 s, slowed none, and gave the same counts. A limit of 3 slowed two of them. It
   would apply to all lookaheads, with the limit on the region reversed, and xlit does not use reversal.
