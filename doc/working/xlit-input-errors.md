# xlit: ill-formed UTF-8 input on every path (working plan)

Goal: whatever path xlit takes to apply a transform, its input is checked for
ill-formed UTF-8 and handled as `--input-errors` says (`replace`: U+FFFD for
each maximal ill-formed subpart; `drop`: removed; `abort`: the text before the
first error), the output is well-formed UTF-8, and the user can learn whether
the input had errors (and where), or only check it.

## 1. The paths (survey of 2026-12-11)

`run` (tools/ldml/xlit.cpp) applies a transform by one of these paths.  The
classification of the 453 transforms of `--list-transforms` is from `--plan`
with the default options.

| path | taken by | input handling today |
|---|---|---|
| A. whole ICU (`icuRunner`, `icuLinesRunner`) | Any-BreakInternal (ICU built-in); any transform with `--use-ICU` naming it; a transform xlit does not implement (none at present) | the raw text to `UnicodeString::fromUTF8` |
| B. staged (`stagedTransformRunner`, `filteredRunner`) | a transform with a step applied by ICU: `--use-ICU=<step>`, `--native-thai-break=0` for Thai's transforms | xlit stages as in E; the runners copy the text outside the filter's runs as it is |
| C. direct (`generatePipeline` → `directPipeline`) | Any-NFD, Any-NFKD, Any-NFC, Any-NFKC, Any-Upper, Any-CaseFold, without `--lines` (6) | `unicodeModeInput`: raw bytes except with `abort` |
| D. UTF-8 rule pipeline (`generateUTF8Pipeline`, `utf8TransformText`, the UTF-8 branch of `run`) | all others by default: 21 built-ins, 415 UTF-8 and 37 mixed-mode transforms; `--lines` with line-feed regions | `wellFormedBasis` (WellFormedUTF8Scan / WellFormedUTF8) first |
| E. Unicode rule pipeline (`generateRulePipeline`, `generateRulePipelineFromAnalysis`) | `--utf8-mode=0`, `--mixed-modes=0` for a mixed transform, bounded `--lines` regions or other separators, **every transform with `abort`** | `unicodeModeInput` then `UTF8_index`/`UTF8_Decoder` (U+FFFD or dropped) |
| F. reports (`--plan`, kernel counts, `--divcode-*`) | | no transformed output |

## 2. Findings

Representatives of each path, `replace`/`drop`/`abort` on a text with seven
kinds of maximal ill-formed subpart (FF; a lone lead D0 in a word; a truncated
E2 82 before U+0301; ED A0 80; C0 AF; lone 80 BF at a line end; F4 90 80 80 in a
word; a truncated F0 9F 98 at the end), compared with xlit's output (same
options) on the text corrected by Python (`decode('utf-8', 'replace' |
'ignore')`, the prefix before the first error).  The survey script becomes the
QA test of §4.7.

Correct (78 runs): all of D (Any-Null, Any-Lower, Any-Title, Any-FCD,
Any-Hex/Java, Hex-Any, Any-Name, Cyrillic-Latin, Greek-Latin, Thai-Latin,
ConjoiningJamo-Latin, `--lines`), all of E, Any-Upper and Any-CaseFold (C),
`replace` by ICU (A).  Wrong:

1. **C, Any-NFD/NFKD/NFC/NFKC, `replace` and `drop`: corrupt output.**  The
   normalization pipelines (NFD_Bytes, NFC_Bytes, ...) assume well-formed input;
   given the raw bytes they move text across lines, write NUL bytes and split
   characters (ill-formed output).  `abort` is right (unicodeModeInput repairs).
2. **D, Name-Any with `drop`: fatal error** "Name-Any: the escapes are not found
   on the bytes".  The RE engine reads `codegen::UTF8Errors`: with `drop` it gives
   every RE full Unicode indexing (`determineREMode`), which NameEscapeCandidates
   refuses on UTF-8 code units, although the basis it is given is already
   well-formed.
3. **A, `drop` and `abort` ignored**: ICU's `fromUTF8` always substitutes U+FFFD.
4. **B, all three modes: ill-formed bytes in the output.**  Thai-Latin's global
   filter `[[:Thai:] ...]`: `filteredRunner` copies the text outside the runs,
   ill-formed bytes included, and no stage repairs it.
5. **`abort` is silent**: the output stops at the first error with exit status 0
   and no message, on every path, so it cannot be told from a complete output.
6. **`abort` forces Unicode mode** for every transform (`TransformAnalyzer::mode`,
   `modeOf`: "ill-formed UTF-8 aborting"), although WellFormedUTF8 implements
   `abort` on the basis bits (truncated stream set), i.e. in UTF-8 mode.
7. **The RE engine treats repaired text as possibly ill-formed** (finding 2 in
   general): with `drop`, Unicode indexing for every RE of a UTF-8-mode transform;
   with `replace`, U+FFFD classes rule out byte mode, multiplexed CCs get
   `UTF8_ErrorMarks`/`CodeAtMarks`, and `VariableLengthCCNamer` names U+FFFD CCs.
   Cost not yet measured (§4.3).
8. Nothing reports whether the input had errors, and there is no way to check a
   text without transforming it.

## 3. Design

- **One repair, at the entry, on every path.**  The input is made well-formed
  once, before any transform: in pipelines by `wellFormedBasis` (D already);
  in the C++ runners (A, B) by a C++ repair of the text read
  (`repairUTF8(text, mode)` over `kernel::UTF8_ErrorOffset`, which already gives
  the maximal-subpart boundaries).  Everything after the entry may assume
  well-formed UTF-8.
- **The RE engine is told.**  `RE_ModeOptions::wellFormedInput` (default false):
  with it, `determineREMode` and the U+FFFD handling ignore `codegen::UTF8Errors`.
  xlit sets it on all its RE uses (10 in xlit.cpp, NameEscapeCandidates and the
  other library entry points it calls); icgrep, which reads raw input, does not.
  (Alternative: a process-wide "input already repaired" setting, as UTF8Errors is
  process-wide; fewer call sites, but hides the assumption.  Prefer the option.)
- **Reporting.**  The repair counts the maximal ill-formed subparts and records the
  offset of the first: pipeline output scalars from the repair kernels (count of
  subpart starts; first offset by UTF8_ErrorOffset's rule), C++ counts in A/B.
  - `abort`: a message on stderr ("ill-formed UTF-8 at byte N: output stops
    there") and a nonzero exit status (proposed 3, distinct from 1 usage/IO and 2
    not implemented), on every path.
  - `replace`/`drop`: silent by default; `--report-input-errors` prints
    "N ill-formed UTF-8 subparts replaced|dropped (first at byte X)".
  - `--check-input`: no transform; exit 0 if well-formed, 3 otherwise with the
    report (a small pipeline: S2P, UTF8_ErrorMarks, the count; or the C++ scan
    for small inputs).  (Name open: `--input-errors=check` is an alternative.)
- **`abort` in UTF-8 mode.**  Remove the Unicode-mode restriction; the truncated
  basis of WellFormedUTF8's abort mode feeds the UTF-8 pipeline.

## 4. Steps

1. **C: repair before directPipeline.**  `generatePipeline` takes the basis from
   `wellFormedBasis` (and the bytes by P2S where a pipeline needs them, or the
   scan's byte form `WellFormedUTF8Bytes`), for all three modes.  Fixes finding 1.
   Check the normalization pipelines' cost on clean text (the repair's fast paths
   copy) against the current direct path.
2. **A and B: repair the text in C++ at the runner entry.**  `repairUTF8` in
   lib/kernel/unicode/utf8_wellformed.cpp (next to UTF8_ErrorOffset; replace,
   drop, abort = the prefix); a wrapper runner applied by `run` to `icuRunner`,
   `icuLinesRunner` and the staged runner (they read the whole text already).
   Fixes 3 and 4.  The xlit stages of B then get well-formed text; their own repair
   is a copy (fast path) and could be skipped by a "repaired" flag later.
3. **RE engine option `wellFormedInput`.**  Add it, use it in determineREMode and
   at the four `replacedUTF8Errors()` sites; set it in xlit and in the library
   entry points xlit uses (NameEscapeCandidates first).  Fixes 2.  Measure: a few
   transforms with REs in the engine (Name-Any, Hex-Any, transforms with
   regex-engine contexts) with `drop` before and after (cycles of the RE kernels;
   outputs identical); `replace` on text with U+FFFD rules.
4. **`abort`: message and exit status.**  The first-error offset from the repair
   (pipelines: an output scalar of a kernel over UTF8_ErrorMarks' first mark, or
   UntilNkernel's accepted length; C++: UTF8_ErrorOffset); `finishOutput` returns
   the status.  Fixes 5.
5. **`abort` in UTF-8 mode.**  Remove the restriction in `mode`/`modeOf`; check D
   with a truncated basis (TruncatedStreamSet through the UTF-8 rule pipeline,
   `--lines`, mixed modes).  Fixes 6.
6. **`--report-input-errors` and `--check-input`.**  Counts from the repair
   kernels (UTF8_RepairMarks/UTF8_ErrorSpans: popcount of subpart starts) as
   pipeline output scalars.  Fixes 8.
7. **Tests.**  `QA/xlit_input_errors_test.py` (ctest `xlit_input_errors_test`):
   the survey's input and Python references, one representative per path × 3
   modes, output well-formed and equal to the reference, `abort` status and
   message; default cases within the xlit test limits (≤ 5 s cold, ≤ 1 s warm:
   e.g. Any-NFD, Cyrillic-Latin, Name-Any, ICU Cyrillic-Latin, staged Thai-Latin);
   the rest (all built-ins, `--utf8-mode=0`, `--lines`, the mixed transforms that
   start in Unicode mode) under `--extended-testing`.  Kernel test for
   `repairUTF8` against Python on random inputs.
8. **Docs.**  doc/xlit.md §1: the guarantee (every path), reporting, exit status,
   `--check-input`; doc/known-bugs.md: findings 1-4 until their steps land (or
   fixed directly, then not listed).  Fold this plan into doc/xlit.md when done.

Order: 1, 2 and 3 fix wrong output and a crash (independent; 1 and 3 are small);
4 and 5 change behaviour (exit status) and should be agreed; 6 is new interface.

## 5. Done (2026-12-11)

Steps 1-3, with two changes to the design:

- `unicodeModeInput` repairs in every mode (`wellFormedBasis`), not only for
  `abort`: the direct pipelines (step 1) and the Unicode rule pipelines (E) take
  their input from it.  E was right through the decoder, but the engine reads the
  bytes there too (`bytesContext`), and step 3 needs every input of an RE repaired.
- The RE engine flag is `RE_ModeOptions::wellFormedInput` with the process-wide
  default `RE_WellFormedInputByDefault`, which xlit sets in `run`: about 30 call
  sites in xlit and library entry points (NameEscapeCandidates) prepare REs, and
  the engine makes options of its own (reversed starts).  It governs the four
  decisions that depend on `codegen::UTF8Errors` (full Unicode indexing for `drop`,
  byte mode with U+FFFD classes, the error marks of multiplexed and of U+FFFD
  classes); `ModeTransformation` still names U+FFFD classes (harmless).
- `kernel::RepairUTF8` (utf8_wellformed.cpp, over the factored `sequenceAt` of
  UTF8_ErrorOffset) and xlit's `repairedInput` runner wrap the whole-ICU and
  staged runners, in `run` and for `--rules-file`.

Checked: the survey, 26 cases x 3 modes, all well-formed and equal to the
references; RepairUTF8 (through `--use-ICU=.* Any-Null`) equal to Python on 120
random inputs x 3 modes.

Steps 4 and 5: `finishOutput` re-scans the input with `--input-errors=abort`
(`UTF8_FileError`, as the nfd/nfc tools do; the input opened seekable, the
standard input spooled) and reports "ill-formed UTF-8 at byte N: the input after
it is not processed (--input-errors=abort)", exit status 4 (3 was taken by
gUTF8MaskViolation).  `TransformAnalyzer::mode`/`modeOf` no longer put every
transform in Unicode mode for `abort`.  Checked: the survey (all 78 runs, abort
at the right offset with status 4); standard input, `--mmap`, well-formed input
(status 0), errors at byte 0 and at the end; 20 MB nat-ru/el/vi/th with the first
error at 50% and 95%, Cyrillic-Latin, Greek-Latin, Any-NFD, Thai-Latin, 1 and 4
threads, `-segment-size=4`: the output equals the transform of the prefix.
QA/xlit_thai_break_test.py forced Unicode mode by `--input-errors=abort`; it now
uses `--utf8-mode=0`.

Steps 6 and 7: `--report-input-errors` (standard error, every mode: "K maximal
ill-formed UTF-8 subparts, the first at byte X (N bytes), replaced by U+FFFD" /
"dropped", or "well-formed UTF-8 (N bytes)") and `--check-input [<file>]`
(standard output, no transform, status 0 or 4), both by `kernel::UTF8_Errors` /
`UTF8_FileErrors` (a C++ scan, ASCII eight bytes at a time) in `finishOutput` and
`checkInput`.  QA/xlit_input_errors_test.py (ctest `xlit_input_errors_test`):
UTF-8 rules, direct, Unicode mode and ICU paths x 3 modes against Python's
correction, abort from the standard input, both options; 3.8 s cold, 0.85 s
warm; `--extended-testing` adds the other 13 cases of the survey (42 s).  Against
the installed xlit of 2026-12-09 it reports 15 failures (the bugs of steps 1-5
and the missing options).

Not measured: the cost of the repair now added to
Unicode mode (on clean text the repair kernels were about 1% of the cycles of
Cyrillic-Latin's pipeline in the drop-repair measurements of 2026-12-10, commit
4c663f1d4), and the gain of `drop` without full
Unicode indexing.
