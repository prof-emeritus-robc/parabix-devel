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
| [Repetitions that need more than 10 copies](#1-groups-that-are-refused) | error | limit, with an option |
| [Lookaheads and copies over 100 in size](#1-groups-that-are-refused) | error | limit, with an option |
| [Back-references and permutations after a choice](#1-groups-that-are-refused) | error | limit |
| [Lookaheads that the engine has no strategy for](#1-groups-that-are-refused) | error that does not name the atomic group | limit |
| [`-o`, `--colors` and `--replace`](#3-matched-text-and-replacement) | error, or part of a match coloured | limit |
| [`X*+` is not `(?>X*)`](#2-differences-from-pcre) | other matches than PCRE | by design |
| [Nested choices](#4-compile-time) | seconds to compile, in one case minutes | cost |
| [Some possessive repetitions within a group](#5-open-bugs-that-affect-atomic-groups) | **matches too much** | bug |

No wrong choice of lines is known for a group that is accepted, apart from the
possessive bug.

## 1. Groups that are refused

| Refused | Example | Way round |
|---|---|---|
| an unbounded repetition of what may match the empty string | `(?>(?:a*\|b)*)c` | write the body so that it is never empty: `(?>(?:a+\|b)*)c`. A bounded one is accepted: `(?>(?:a?){2,3})b` |
| a bounded repetition with choices in its body, of more than 10 copies | `(?>(?:a\|ab){11}c)` | `--max-repetition-expansion=N` |
| lookaheads and copies of a total size over 100 | several nested levels of choices and repetitions | `--max-atomic-group-size=N` (0: no limit); it may then compile slowly (§4) |
| a back-reference after a choice in the group | `(a)(?>(?:b\|bc)\1)` | a reference after the group is accepted: `(a)(?>b\|bc)\1` |
| a permutation phrase with terms of variable length | `(?>\A{a+\|b})` | terms of fixed length are accepted |

`-ShowREs` prints the size of the lookaheads and copies, as `size: N` after `ResolveAtomicGroups`.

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

Matching is linear, but the lookaheads for nested choices multiply. The size does not
predict the time well. With an empty object cache:

| Pattern | Time |
|---|---|
| `(?>(?:(?:a\|ab)(?:c\|cd)\|(?:b\|bc)(?:d\|de)){1,2}g)` | 1.0 s (size 56) |
| `(?>(?:(?:a\|ab)(?:c\|cd)\|(?:b\|bc)(?:d\|de)){2}(?:e\|ef)g)` | 4.2 s |
| `^b(?>(?>(?:a*[bé]éa\|é*é{2}){2,}){2,})ab` | 5.4 s |
| `^(?>(?:(?:(?:ba)+é?a\|.{2}?a*?){2}?){2,}?)b` | not finished after 3 min (size 67) |

The first three are single runs with up to two others at the same time. The last, found by fuzzing, was
stopped while LLVM was compiling its kernels, with 1.9 GB in use: the limit on size does not prevent this. In fuzzing, with more running, a few patterns took over 10 s.
In the one profiled, the time went to the pipeline compiler's search for
a buffer layout (`PermutationBasedEvolutionaryAlgorithm::runGA`), not to the rewriting.
The limit of 100 was chosen because time-outs became common above it.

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
4. Find why the search for a buffer layout is slow for small REs with many lookaheads, and limit
   the groups that take LLVM minutes to compile (§4).
