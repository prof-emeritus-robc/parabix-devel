# Revisit rules in xlit

A **revisit rule** is a conversion rule whose result places the cursor before
part of its output (`X → A | B ;`). ICU then continues matching at `B`, so the
rules of the group may apply again to `B`, and through `B` to the text that
follows. xlit applies all conversions of a group at once, in parallel, so it
implements no revisit at run time: every revisit rule is replaced, at compile
time, by rules or kernels without a cursor that give ICU's result. This document
says how, by the kind of rule the revisit triggers.

## Status

`xlit --revisit-report NAME` records, for each revisit rule of a transform's own
rules (in its direction, after function calls are expanded), its outcome, the
rules applying to its text to revisit, and the rules replacing it (one JSON object
per line). Over every CLDR transform (2026-12-04; Hani-Latn, Hant-Latn and
Jpan-Latn, whose own files have no revisit rules, left out):

| outcome | rules | transforms |
|---|--:|--:|
| composed (classes A–E, and the cases below) | 542 | 37 |
| prefix run (P) | 219 | 13 |
| suffix (S) | 125 | 13 |
| prefix run trigger (P) | 33 | 1 |
| mark run edit (M) | 6 | 2 |
| mark run edit with a lookahead (M) | 4 | 1 |
| chain revisit (I) | 2 | 1 |
| **not composed** | **0** | |

Latin-Greek's rough and smooth breathing rules (26) are restated without revisits
before this analysis (`ldml::RewriteBreathingMarks`, `--breathing-marks`), and
Greek-Latin's front-letter revisits by `ldml::FrontLetterRevisits`, so they do not
appear here. Every transform with revisit rules is implementable.

## Classes

The class of a revisit rule is what its revisit triggers: how many rules, and of
what kind. In October 2026, 932 rules in 46 transforms were classified this way;
the counts below are from then, when 95 of them (classes R, L, V, N) were not yet
implemented.

| class | what the revisit triggers | rules (Oct. 2026) | mechanism |
|---|---|--:|---|
| **S** suffix | nothing: the text to revisit is the end of the text matched | 125 | suffix rewrite |
| **A** inert | no rule of the group | 50 | composition (one path) |
| **B** determined | a fixed sequence of unconditional rules, decided by the known text | 118 | composition |
| **C** context-conditional | several rules, chosen by contexts on the known text | 3 | composition |
| **D** lookahead-conditional | several rules, chosen by 1–2 characters after the revisited text | 160 | composition |
| **E** chained | rules that revisit in turn, ending within a few applications | 42 | composition |
| **P** prefix runs | the rule itself on `P S^n`, leaving `A^n P` | 239 | `PrefixRuns` kernel |
| **V′** | the group's rules, once a variable-length rule is set apart | 86 | insertion passes |
| **K′** | the group's rules, with contexts with repetitions or optional items | 3 | possessive item-by-item conjunction |
| **I** chain revisits | the rule itself, on its capture extended through a run of marks | 2 | `ChainRevisits` kernel |
| **M** mark run edits | the group's rules, on the run of marks between a letter and a deleted mark | 8 | `MarkRunEdits` kernel |
| R runs | the rule (or its family) again, on its output and the next input, without bound | 33 | prefix runs of several characters, blocking marks, split steps |
| L long chains | different rules consuming further input in turn | 3 | insertion passes; composition ending where the text returns |
| V variable-length trigger | a rule with a repetition, or an insertion rule | 18 | breathing-mark rewrite, chain revisits, folded insertions |
| N not enumerable | a referenced capture not one character, or of more than 64 | 41 | breathing-mark rewrite, mark run edits with a lookahead |

The structural facts behind the design: where composition works, the trigger is
shallow (at most 5 rule applications on a path, at most 2 characters of lookahead
beyond the text to revisit, at most 45 composed rules for one revisit rule, mostly
from enumerating a captured character); and most of what composition could not do
were **runs**, the mirror image of the suffix revisits, where the text to revisit
is a *prefix* of the rule's own text, so the rule applies again to its own output
plus the next input, as often as the input repeats.

## The mechanisms

### Suffix rewrite (S)

`Composer::suffixRevisit`. If the text to revisit is the end of the rule's text,

```
before { P S } after → A | S ;   ⇒   before { P } S after → A ;
```

leaves the same text with the cursor in the same place, so the revisit is an
after context. Runs need nothing special: `kk → x | k` on `kkkk` gives `xxk`, as
`k } k → x` applies at each `k` but the last. Conditions: S is single characters
(or captures) equal to the last items of the text; a result with references ends
with one and refers only to captures of P. Examples: it-am `cc → | c` ⇒
`c } c → ;`; es_FONIPA-ja `bb → ッ | b` ⇒ `b } b → ッ` (gemination).

### Composition (A–E, and K′)

`ComposeRevisits` (`lib/ldml/transform_rules_revisit.cpp`), early in the analysis
(after function calls are expanded, before capture simplification, finite
expansion and order disambiguation), replaces each other revisit rule by ordinary
rules, at its position in its group, by a symbolic run of the transliterator over
the text to revisit:

1. **Enumeration.** Each capture the result refers to must be a single character
   of a set of at most 64; the rule is composed for each character, so the result
   is a fixed string: a completed part, and the text to revisit, pending.
2. **Exploration.** At the start of the pending text the rules of the group are
   tried in order. A rule applies if its text matches the pending characters;
   text beyond them matches characters *beyond*, kept as sets (at most 4). Its
   before context is matched against the output so far and conjoined with the
   revisit rule's own; its after context against the rest of the pending text,
   then the characters beyond. Applying a rule appends its completed result and
   puts its own text to revisit back in front (chains, up to 8 applications). A
   rule implied by the known text alone ends the alternatives (ICU would take
   it); otherwise it is one alternative, and later rules, and finally passing the
   first pending character through, are the others.
3. **Emission.** Each complete path gives one rule: the revisit rule's text and
   the characters beyond, the conjoined contexts, and the output as a fixed
   result. Paths are emitted most specific first, the pass-through path last; a
   rule whose condition repeats an earlier one is dropped.

The classes differ in which steps do the work:

- **A, inert:** one path passing everything through: `X → A | B` ⇒ `X → AB`
  (gz_Ethi-Sarb's numerals, already in the target script). Several look like
  authoring slips, and are candidates to report to CLDR as simplifications.
- **B, determined:** one path per enumerated value; the rules applied fold into
  the result (Hebr-Latn `ױ → | וי` ⇒ `ױ → wy`).
- **C, context-conditional:** the triggered rules' contexts carried into the
  composed rules, the unconditional rule last.
- **D, lookahead-conditional:** the characters beyond appended to the composed
  rule's text, one rule per continuation (Latin-InterIndic `q → $uka | $virama`
  ⇒ 43 rules, `qā → $uka $aa`, …, `q → $uka $virama`: the virama cancelled by a
  following vowel).
- **E, chained:** each triggered rule's own revisit followed, the chain folded
  (ja_Latn-ko `fu → | hu` ⇒ `fu~a → 화`, …, `fu → 후`).
- **K′:** a context item may be optional, matched possessively against the known
  text; two contexts with repetitions or optional items are combined item by item,
  each possessively (`conjoinPossessive`), else as regular expressions (one as a
  lookaround at the start of the other).

ICU's cursor: for a result with references to captures, ICU places the cursor
after the last reference before `|`, or at the start of the result, so
`X → A | $1` revisits `A $1`; composition follows this.

A composition that fails is retried ending its paths where the text to revisit
returns to the text of the composed rule, as the suffix rewrite does (`ss → | ~s`
on `sss…` gives `s } s → ~`). It is abandoned (and the transform not
implementable) when a rule that may apply is not a fixed-length sequence of sets,
the characters beyond exceed 4, the applications exceed 8, more than 1024 rules
result, a captured set has more than 64 characters, contexts other than sequences
of sets would have to be combined, or a cursor is placed beyond a result. No CLDR
rule is abandoned now.

### Prefix runs (P)

A prefix run is `(P) S → A | $1` or `p S → A | p`: a character of a set P, then a
text S of one or more characters, no contexts, revisiting its P. On `P S^n x` ICU
applies it n times and leaves `A^n P`, then converts P with the rest of the
group. Rules with the same P form a **family** whose texts may follow each other in
a run (`te~ → | t`, `to~ → | t` turn `te~o~e~x` into `tx`). The Ethiopic gemination
rules `([ሀ-ሇ]) $ጥበቅ → $ሀ | $1` are the main case (`ሀ፟፟፟ል` → `hhhhal`).

Where no other rule of the group can match within the runs, see them in its
contexts, or match the replacements (`prefixRunConflict`), the prefix runs are
split into a group of their own, before the rest, and applied by the `PrefixRuns`
kernel: the run `MatchStar(Advance(P ∧ Lookahead(S)), S) ∧ S`, P's bits carried by
`MatchStar` to the last S, and A written at P and at the other S of the run
(replacements of other than one character by insertion and multiplexed selectors,
`PrefixRunFill`). In UTF-8 mode (`--utf8-prefix-runs`, default on), the same runs are
found on the bytes, and
rotated, then converted: `P S^n` becomes `S^n P` (a shift of the bytes of S by P's
length k, P's bytes carried to the end), then each S becomes its A by selectors
([xlit.md](xlit.md) §3). The rules that produce P (Khmer's `ក → k | â`, *triggers*) are
applied first, in a group of their own, except where a covering rule consumes their
character. Refinements:

- **Exceptions.** A rule before the prefix run that applies at its `P S X`
  (pl_FONIPA-ja's `t͡ʂa → ツァ` before `t͡ → | t`) makes the run keep its last S where
  the exception follows: `P S* { S } (?!X C) → ;`.
- **Runs that only delete** (A empty) may leave P visible to after contexts.
- **Blocking marks** (it-am, it-ja). A run deleted before the group makes matches
  that ICU would not find match (ICU's cursor never sees a deleted apostrophe
  within a match). The prefix-run step gives the positions after deleted runs, D,
  and the rules after them carry blocking marks (`ldml::DeletedRunBlockMark`,
  U+FDD4) in their sets, so a marked set matches only where D does not hold; the
  marks are where ICU would still have found the match. In UTF-8 mode, D is computed in
  the same way, one position per character, and given to the hybrid that applies
  the group ([xlit.md](xlit.md) §3).
- **P of several characters** (ja_Latn-ru `tsu~ → | ts`): P is the last character
  preceded by the others (`PrefixRun::prefix`), in a group after the other prefix
  runs, its class given only where the others precede it (`PrecededBy`).
- **One step split with a marker** (`Composer::prefixRunStep`): where applying a
  prefix-run step before the group would not be exact (`i $lengthMarker → | i i`
  with `yi → и` consuming the `i`), the rule is split with a noncharacter marker
  that keeps ICU's cursor: `i } $lengthMarker → M` in place, `M { $lengthMarker
  → | i` first in the group, `M → и` in a group after it.
- **Run rules.** Where the split is not allowed but A is empty and the other rules
  match P only as single characters, the prefix run becomes a run rule
  (xh-xh_FONIPA's `rh → | r`).

### Insertion passes (V′, L)

A rule inserting a fixed string between its captures and revisiting all,
`(T1) (T2) → | $1 M $2`, is the insertion rule `T1 { } T2 → M` in a group of its
own before its group (`insertionRevisit`), where the rest of the group cannot see
the difference: am_Ethi-d0_Morse's word separator
`([:Lo:]) ([:Zs:]+) ([:Lo:]) → | $1⁄⁂⁄$2$3`, and my-my_Latn's
`($consonants) ($consonants) → | $1 a $2` (rule 412 of about 560). The revisit rules
it blocked then compose as ordinary ones.

A revisit feeding an insertion that is folded into a group with string rules
(Grek-Latn/UNGEGN's `ϲ → | σ` before `[Pp] { } [Σσ…] → '`) composes with the folded
insertion's after context extended.

### Chain revisits (I)

`(E M1 … Mk A*) X → | $1 Y` with Y in A (Latin-Greek's iota subscript rules: the
`i` after a long vowel and its accents becomes U+0345, an accent, so the capture
extends to the next `i`). `chainRevisit` replaces, in a group of its own before the
rest, each X that follows `E M1 … Mk [A X]*`, computed by a `MatchStar` in the
`ChainRevisits` kernel. Before contexts cannot express it: ICU matches them
backward, and `$accentMinus*` would take the macron.

### Mark run edits (M)

`P ($R*) T → C | $1` (Latin-Arabic's `t ($notAbove+) ̈ → ة | $1`, Latin-ThaiLogical's
tone rules) replaces a letter followed by marks and a final mark, deletes the final
mark, and revisits the marks between. `markRunEdit` applies such edits, by family
(the same R and T), in a group of their own before the rest: the engine gives the
starts of `[P1] R* T`, and the `MarkRunEdits` kernel picks the first edit whose P
matches, unless a rule kept before it matches, writes C over P and deletes T after
the run. Where ICU does not reach P from the start (Latin-ThaiLogical's `h`, which
`k̄h → ข` may consume, and runs of `h` by parity), the edit stays in its group as
`P } R* T → C M` with a noncharacter M (`RunEditMark`), so the group's own selection
decides where ICU reaches P, and a group after it deletes M with T.

### Rewrites before the analysis

- **Breathing marks** (`ldml::RewriteBreathingMarks`): Latin-Greek's rough and
  smooth breathing families (`t v? (C) → | V? $1 m`, then `B { (C) } A → | $1 n`)
  restated without revisits, in groups of their own.
- **Front-letter revisits** (`ldml::FrontLetterRevisits`): Greek-Latin's rough
  breathing rules write H or h before a run of vowels and revisit the run, so all
  the letters precede it (`αωωἑἁν → hhaōōean`); placeholders tracked by the mask
  stack carry the letters to the front of the run.
- **Run moves** (`ldml::MarkRunMoves`): fa-fa_FONIPA's `([َ ِ ُ])ّ → ّ | $1`, which
  writes a run of shaddas and converts the vowel with what follows.

## Testing

`QA/xlit_prefix_runs_test.py`, `xlit_prefix_run_contexts_test.py`,
`xlit_prefix_run_exceptions_test.py`, `xlit_prefix_run_revisits_test.py`,
`xlit_blocking_marks_test.py`, `xlit_chain_revisits_test.py`,
`xlit_mark_run_edits_test.py`, `xlit_mark_run_lookahead_test.py`,
`xlit_insertion_revisit_test.py`, `xlit_front_letters_test.py`,
`xlit_breathing_marks_test.py`, `xlit_run_moves_test.py`: rules files against ICU
(`createFromRules`; warm the transliterator up, since ICU places the cursor of a
literal result differently on its first application), in both modes, with
`--lines` and multithreaded. About 250 random rule sets with revisits were checked
against ICU when composition was written.
