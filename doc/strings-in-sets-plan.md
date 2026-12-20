# Plan: strings in sets (UTS #18 RL2.2, RL2.7) unified with xlit's sets with strings

A working plan. When the work is done, what remains true moves to `doc/pxre.md`,
`doc/re-modes.md` and `doc/xlit.md`, and this file is removed.

## 1. Goal

One meaning, one representation and one set of kernels for sets that contain
strings, used by both icgrep (UTS #18 syntax: `[a-z\q{ch|ll}]`,
`\p{RGI_Emoji}`) and xlit (LDML/ICU UnicodeSet syntax: `[a-z{ch}{ll}]`,
`[:RGI_Emoji:]`). The two tools differ only in how a member is chosen when
several match at a position: icgrep matches any member (an alternation), and
xlit the longest member, possessively (as ICU does).

This would meet the class part of RL2.2 (`\X` and `\b{g}` are already met) and the
properties of strings of RL2.7. With RL2.1 met, C2 would then lack only the
other partial items of the conformance table, `doc/pxre.md` §6.7.

## 2. What UTS #18 (revision 25, 2025-01-16) and ICU 79 say

- **RL2.2** requires "a mechanism for matching against … Character Classes with
  Strings". `\q{…}` is sample syntax (§0.1.1: the syntax is not normative):
  `ITEM := '\q{' LITERAL* ('|' LITERAL*)* '}'`. The empty string is allowed
  (`[\q{ab}[ac-m]\q{}]` is `(ab|[ac-m]|)`).
- **Matching** (§2.2.1): a class with strings "should behave as the
  alternation" of its members, longest strings first for leftmost-first
  engines.
- **Operations** (§1.3): `&&`, `--` and union act on the strings too
  ("The boolean expressions can also involve properties of strings or
  Character Classes with strings"). `~~` (symmetric difference) is optional;
  Parabix does not provide it.
- **Complement:** `[^…]` is the **code point complement** (§0.1.1, Annex D):
  ℙ ∖ A, so the strings are dropped. Annex D's full complement `[!!…]` (and
  `\P` as full complement) is optional sample syntax; an implementation "may
  choose to throw exceptions when complement is applied to an expression that
  contains … strings".
- **RL2.7** lists 8 properties of strings, defined in UTS #51: Basic_Emoji,
  Emoji_Keycap_Sequence, RGI_Emoji_Modifier_Sequence, RGI_Emoji_Flag_Sequence,
  RGI_Emoji_Tag_Sequence, RGI_Emoji_ZWJ_Sequence, RGI_Emoji, and
  RGI_Emoji_Qualification (a property with values, new in revision 25). §2.8
  (optional): Named_Sequence and `\N{…}` of named sequences.
- **Case** (§1.5): "Each string literal is matched case-insensitively."
- **ICU 79 UnicodeSet** (checked with `~/icu-79.1`):
  - `[^a{ch}]` is `[^a]`;
  - `[[a{ch}]-[{ch}]]` has 1 member, and `[[a-z{ch}]&[ax{ch}]]` has 3;
  - `[{}a]` has the empty string;
  - `\p{RGI_Emoji}` has 3,972 members, 2,770 of them strings;
  - `\P{RGI_Emoji}`, `[:^RGI_Emoji:]` and `[^\p{RGI_Emoji}]` are all the code
    point complement of its single characters (1,112,910), with no strings;
  - `[\p{RGI_Emoji}&\p{Any}]` narrows to the 1,202 single characters.

  So ICU's semantics and UTS #18's are the same: every complement is the code point
  complement.

## 3. The shared semantics

A set value is a pair (C, T): C a set of code points, T a finite set of strings
of length 0 or ≥ 2 (a string of one character goes into C).

| Operation | Result |
|---|---|
| union | (C₁ ∪ C₂, T₁ ∪ T₂) |
| intersection `&&`, `&` | (C₁ ∩ C₂, T₁ ∩ T₂) |
| difference `--`, `-` | (C₁ ∖ C₂, T₁ ∖ T₂) |
| complement `[^…]`, `\P{…}`, `[:^…:]` | (ℙ ∖ C, ∅) |
| property of code points | (its code points, ∅) |
| property of strings | (its single characters, its strings) |

Matching:

- **Alternation** (icgrep): the class matches each member; T sorted longest
  first in the RE it becomes, though for icgrep (which finds every match)
  the order does not matter.
- **Longest** (xlit): at each position only the longest member matching there
  (`re::PossessiveChoice::Longest`, `re::unambiguousStringClass`,
  `kernel::StringSetKernel`), as now.

With the modes:

- **`-i`:** each string is matched case-insensitively (as a literal), and C as a
  class is now.
- **Grapheme mode `(?g)`:** each member is matched as whole clusters (`\b{g}` on
  both sides of each string, as for literals). The (S, multi) model of
  `GraphemeModeTransformer::classOperand` grows to (C, T, multi).
- **`--U2`:** each string gets the canonical-equivalence treatment of a literal
  (`ClusterMatchTransformer`).

## 4. Where things stand

- **icgrep:** `\q{` is parsed and refused ("Literal grapheme cluster expressions
  not yet supported", `lib/re/parse/parser.cpp`); `[a-c]|ch` is the documented
  workaround (`doc/pxre.md` §8.1). Classes become `Alt`/`Diff`/`Intersect` of CCs,
  ranges and properties, resolved later (`resolveModesAndExternalSymbols`).
- **xlit parser** (`lib/ldml/transform_rules_parser.cpp`): `{abc}` becomes a
  `Seq` of CCs within the set's `Alt`; `-` and `&` build `Diff`/`Intersect` REs
  (CCs only are folded); `[^…]` is `makeComplement`, whatever it holds.
- **Strings of a set** are worked out in three places:
  - two copies of `setStrings` (`lib/ldml/entity_plan.cpp`,
    `lib/ldml/shape_groups.cpp`);
  - `CharSetAnalysis::setOf`, whose strings are "approximated by their
    characters".

  `plainSets` (`shape_groups.cpp`) rebuilds the Alt of strings and the class.
- **The entity plan** refuses "a set with strings and properties".
- **Kernels:** `kernel::StringSetKernel` (longest member, one stream per length;
  xlit entity plan) and `StringClassKernel` with `StringClassRepNamer` (fill,
  starts and ends of the repetition of a class of literal strings; icgrep and
  xlit through the RE engine).
- **Data:** `scripts/UCD/UCD-18.0.0/emoji` has emoji-data.txt and
  emoji-variation-sequences.txt, but not emoji-sequences.txt or
  emoji-zwj-sequences.txt, which define the properties of strings.

## 5. Design

### 5.1 A set value shared by both parsers (`re::SetWithStrings`)

A value type in `lib/re/cc` (no new module dependencies): a `UCD::UnicodeSet`
and a sorted set of `std::u32string`, with the operations of §3. Around it:

- `evaluateSet(RE *, resolver)`: the value of a set expression, with a
  resolver for property leaves (code points, or code points and strings).
  icgrep's resolver is the property resolution of `lib/re/unicode`; xlit's is
  `CharSetAnalysis` (which then no longer approximates strings).
- `toRE(value)`: the canonical RE, `Alt[strings longest first…, CC]`, with the
  empty string as `Seq[]`.
- `asSetWithStrings(RE *)`: the inverse, recognizing the canonical form.

The value replaces both copies of `setStrings`, the string part of `plainSets`, and
the folding in the xlit parser (`setDifference`, `setIntersection`,
`setComplement`, which then drops strings as ICU does).

### 5.2 icgrep syntax

- `\q{lit|lit|…}` in a bracket expression, with escapes in the literals and
  the empty literal; `\q` outside a class stays an error.
- `[^…]` of a class with strings: the code point complement (strings dropped),
  as UTS #18 and ICU define it.
- **Evaluation:** a pass after property resolution and before grapheme mode
  evaluates each class expression that holds strings (or a property of
  strings) to its canonical form. Classes without strings are left as they
  are, so nothing changes for them.

### 5.3 Properties of strings

- Import emoji-sequences.txt and emoji-zwj-sequences.txt (emoji 18.0) into
  `scripts/UCD/UCD-18.0.0/emoji`. Extend the generator (`scripts/UCD`) to emit,
  for each property of strings, its single characters as a `UnicodeSet` and
  its strings as a sorted table.
- Resolve `\p{Basic_Emoji}` … `\p{RGI_Emoji}` (and `[:RGI_Emoji:]` in xlit) to
  set values. A property of strings outside a class is its class.
- **Later:** RGI_Emoji_Qualification (values), and the optional Named_Sequence
  (§2.8).

### 5.4 Compilation

- **Small sets:** the canonical Alt, compiled as now in all three indexing modes.
  Strings are Seqs of CCs, valid in byte mode, UTF-8 indexed mode and Unicode
  indexed mode.
- **Large sets:** `\p{RGI_Emoji}` has 2,770 strings of up to about 10 code
  points. Such a set becomes an external, computed once by one shared kernel:
  - `kernel::StringSetKernel` gains an **all-members** mode (per-length start
    streams, not exclusive) beside the longest mode;
  - a new `ExternalStreamKind` carries the per-length streams;
  - the RE compiler matches the set from a marker m as the union over lengths k
    of `IndexedAdvance(m ∧ S_k, k)`, which is how xlit's entity plan already
    consumes them.

  The threshold (number of strings, or an estimate of Pablo statements) is to
  be measured.
- **Repetitions** of a set with strings already go to `StringClassRepNamer`.
  Check that the canonical form is recognized, and whether `StringClassKernel`
  and `StringSetKernel` can share the term builder (`makeStringSetSpec`).
- **Multiplexing:** the strings' CCs join the partition like literal CCs; a large
  set's external is computed on the 21-bit basis or on a multiplexed code
  (`makeStringSetSpec`'s `code`).
- **Reversal and lookbehinds:** `re_reverse` reverses each string; check that
  the external has a reversed form (the backward mode of `StringSetKernel`).

### 5.5 xlit

- The parser builds set values (§5.1). The entity plan takes C and T exactly from
  them. "a set with strings and properties" goes away once properties are
  evaluated to code points.
- Properties of strings in UnicodeSets work as in ICU (since ICU 70). The
  results are checked against ICU 79 on sets taken from emoji-test.txt.
- Matching stays the longest member. Where it is now right, behaviour is
  unchanged; the survey (`tools/ldml/xlit_icu_survey.py`) confirms it.

## 6. Phases and tests

1. **Shared value; xlit on it (no change of behaviour).** `ldml_trules
   --self-test`, the corpus round trip (`bin/ldml_trules --xml --quiet …`), the
   xlit ctests, and the survey's comparison on the transforms with sets with
   strings. New ldml self-test cases for `-`, `&` and `^` of sets with strings.
2. **icgrep `\q{…}`** with the semantics of §3, including `-i`, `(?g)` and `--U2`.
   - **greptest:** a datafile and cases;
   - **brute force:** comparisons with the equivalent alternations;
   - **ICU:** each set operation, compared with ICU 79's members;
   - **docs:** examples in `doc/pxre.md` (§6.2, the class sections, the §6.7 table:
     RL2.2 met; §8.1: the workaround row goes).
3. **Properties of strings:** data, generator and resolver for both tools.
   - **sizes:** the member counts compared with ICU's (RGI_Emoji 3,972);
   - **matching:** emoji-test.txt as a corpus;
   - **docs:** RL2.7 status in `doc/pxre.md` §6.7.
4. **Large sets by the shared kernel:** the all-members mode and the
   external; tests in all three modes and under reversal. Speed comparisons
   only with permission, outputs compared.
5. **Docs:** fold this plan into `doc/pxre.md`, `doc/re-modes.md` and
   `doc/xlit.md` §5.5, and remove it.

**Progress (2026-12-19).** Phases 1 and 2 are done, except the comparison
with ICU 79. Phase 3 is done in icgrep:
- the data is generated by `scripts/UCD/string_properties.py` into
  `lib/ucd/data/EmojiSequences.cpp`, with the lookup in `string_properties.cpp`;
- the parser gives each property its class;
- in grapheme mode, the members matched as whole clusters share one pair of
  boundaries;
- an alternation of 32 or more strings goes through the minimizer at every
  optimization level, which factors common prefixes and suffixes.
  `\p{RGI_Emoji}` compiles in about 2 s, against more than 20 min unfactored.
  This may make phase 4 unnecessary for icgrep.

Phase 3 in xlit: a property of strings is a Name defined by its set with
strings, printed as `[:rgiemoji:]`. Rules whose text is the set match ICU 79
(the uconv with the fix of ICU-22413) on `emoji-test.txt`. Still open (see
`doc/xlit.md` §11): the compile time of a before context of all of RGI_Emoji
(11.5 s cold, matching ICU). After contexts of large sets
(one lookahead per length), differences and intersections with strings in
texts, and Basic_Emoji with RGI_Emoji_ZWJ_Sequence in one group now match ICU
79 too (`QA/xlit_set_strings_test.py`). Grapheme mode decides statically whether a string
is a single cluster (agreeing with `\X` on GraphemeBreakTest.txt), so
(?g)[^\p{RGI_Emoji}] compiles in seconds. Object cache: kernel names too long
for a file name are shortened with a hash.

## 7. Decisions (taken 2026-12-19)

1. **Complement of a set with strings:** the strings are dropped (UTS #18's
   code point complement, as ICU does), in both tools.
2. **Complement in grapheme mode:** it also leaves out the class's strings that
   are single clusters, so that `(?g)[^…]` is the complement among clusters:
   `(?g)[^a\q{x̣}]` does not match the cluster x̣.
3. **Full complement `[!!…]`:** not provided.
4. **`\q` outside a class:** an error.
5. **Emoji data version:** 18.0 only, the UCD in use.
