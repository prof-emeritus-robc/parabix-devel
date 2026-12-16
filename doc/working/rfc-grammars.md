# Working plan: RFC ABNF grammars as named regular expressions

Status: plan, 2026-12-16 (branch `RFC-regex`). Stage 1 done: module
`re.abnf`, the regex-syntax printer in `re.printer`, and `abnf_re` (results
under Stages).
When the work is done, fold the design, the decisions and the open work into a
summary document (`doc/abnf-grammars.md`, plus a section of
`doc/parabix-regex.md` for the syntax) and remove this plan (see CLAUDE.md,
Documentation).

## Goal

Collect the ABNF grammars of RFCs and make each rule (nonterminal) a named
regular expression that icgrep, grepcsv and the other regex tools can use, alone
or embedded in a larger pattern:

```
icgrep -x '(?&RFC3986:URI)'
icgrep 'host=(?&RFC3986:host)\b'
```

Each rule becomes a `re::Name` with namespace `RFCnnnn` and the rule name as
its local name. A rule that uses other rules refers to their Names, so the AST
keeps the sharing of the grammar (a DAG, not an inlined tree) and `-ShowREs`
prints readable references.

ABNF defines a set of strings (no ordered choice, no backtracking), and so do
Parabix regular expressions, so a rule's translation means exactly what the
rule means, and the O(mn) guarantee holds for it. RFC numbers are immutable,
so `RFCnnnn` is a stable namespace; changes come only from errata (local
fixes, below) and from later RFCs, which have their own numbers.

## Decisions

1. **Syntax `(?&RFCnnnn:rule)`.** PCRE group names cannot contain `:`, so this
   cannot collide with a PCRE subroutine call. A bare `(?&name)` stays reserved
   for PCRE named-group calls, should they be supported later. The same syntax
   serves top-level and embedded uses; grepcsv gets it through the shared
   parser.
2. **Rule names are case-insensitive** (RFC 5234 §2.1): `(?&RFC3986:uri)`
   finds `URI`. Names are stored lower-cased; diagnostics print the RFC's
   spelling.
3. **Recursion.**
   - Acyclic references: the referenced rule's Name, with its definition.
   - A strongly connected component of the reference graph whose rules are all
     right-linear (every reference into the component is the last item of
     its alternative), or all left-linear: solved by Arden's lemma (state
     elimination) into an iterative RE. This covers single-rule leftmost or
     rightmost recursion and mutual linear recursion.
   - **Any other cycle** (self-embedding recursion, e.g. RFC 5322 `comment`
     through `ccontent`, JSON `value`, and cycles mixing left and right
     recursion): **the rule is unavailable**, with a stated reason naming
     the cycle ("recursion alternation → concatenation → repetition →
     element → group → alternation is neither left- nor right-linear").
     Every rule that depends on an unavailable rule is unavailable too, and
     its reason names the rule it depends on and the root cause ("depends on
     RFC5234:rule, unavailable through RFC5234:alternation: recursion …").
     Use of an unavailable rule is a parse-time error carrying the reason.
     A depth-bounded approximation is not offered by default; it is an open
     question (below).
4. **Case-insensitive strings are expanded, not wrapped in `(?i:`.** ABNF
   `"…"` strings are ASCII case-insensitive (RFC 5234 §2.3), and `%i"…"`
   too; `%s"…"` is case-sensitive (RFC 7405). `"http"` becomes
   `[hH][tT][tT][pP]`, never `(?i:http)`: Parabix's `(?i:` uses Unicode
   simple case folding, which adds U+212A KELVIN SIGN to `k` and U+017F to
   `s`.
5. **`(?i:` respects the grammar's own case folding.** Each grammar declares
   a folding relation; ABNF grammars fold ASCII only (A–Z/a–z), whatever
   their alphabet. When case-insensitive mode reaches a grammar Name, it
   folds the Name's definition by the grammar's relation, not by Unicode
   folding. Inside an ABNF grammar `(?i:` therefore loosens only what the
   grammar fixed (`%s` strings, one-case ranges such as `%x41-5A`); outside
   the grammar Name the pattern keeps Unicode folding. Top-level `-i` needs
   nothing more: the parser wraps the pattern in a case-insensitive Group.
6. **Alphabet per grammar.** ABNF terminals are integers. Most RFCs mean
   ASCII (octet = code point), but RFC 3629 (`UTF8-2 = %xC2-DF UTF8-tail`)
   is over bytes, while RFC 3987 and RFC 8259 use code points up to
   `%x10FFFF`. Each grammar declares `octets` or `codepoints`; terminals
   become CCs of that alphabet (`cc::Byte` or `cc::Unicode`). Mixing a byte
   grammar's rules with Unicode content in one pattern is an error until a
   need for it is shown.
7. **Data kept like the CLDR data.** Pristine extracts on an upstream-only
   branch (`abnf-upstream`, imports only); local fixes, chiefly verified
   errata, as their own commits with subject prefix `abnf-local:` citing the
   erratum ID. Obsoleted RFCs (2822 by 5322) stay under their own numbers.
8. **Lazy loading.** A grammar is read and analyzed only when a pattern names
   its namespace (and then its imports), so the start-up of tools not using
   grammars is unchanged.

## Data: `third_party/ietf-abnf/`

- `rfcNNNN.abnf`: the ABNF of the RFC, extracted. RFCs in the v3 XML format
  (RFC 8650 on) have `<sourcecode type="abnf">`; older text RFCs need page
  headers and footers removed (an existing extractor such as Bill Fenner's
  `aex`, or a script in `scripts/ABNF/`).
- `rfcNNNN.manifest` (format to be chosen): what the RFC states in prose and
  the extract cannot carry:
  - imports: `rule = RFCmmmm:rule` (RFC 9110 takes `URI-reference`,
    `absolute-URI`, … from RFC 3986); the RFC 5234 Appendix B core rules are
    imported implicitly by every grammar;
  - alphabet (`octets`/`codepoints`) and case folding (`ascii`);
  - dialect extensions (RFC 9110 §5.6.1 `#rule` lists);
  - definitions replacing `<prose-val>` rules; a prose rule without one is
    unavailable ("defined in prose").
- `UPSTREAM.md`: the source and date of each extract.
- Installed as `<datadir>/parabix/abnf`; found as
  `ldml::defaultTransformDirectory()` finds the CLDR data:
  `$PARABIX_ABNF_DIR`, else the installed data, else the source tree.

## Code: module `re.abnf` (`lib/re/abnf`, `include/re/abnf`)

The header comment of `include/re/abnf/abnf_grammar.h` is the specification.
The REs are built with the raw constructors (`Seq::Create`, `Alt::Create`,
`Rep::Create`), as the regular expression parser builds its ASTs, so that a
rule keeps the structure of the grammar; simplification is left to the
regular expression passes, which may need adjusting for these ASTs (stage 2).

- **Parser** (`GrammarParser`, RFC 5234 + RFC 7405), building `re::RE` directly:
  concatenation → `Seq`; `/` → `Alt`; `n*m`, `*`, `[ ]` → `Rep`;
  `%x41-5A`, `%x61.62` → CCs / `String` of the grammar's alphabet; `"…"` →
  sequence of two-case ASCII CCs; `%s"…"` → `String`; rule reference →
  `Name("RFCnnnn", rule)` marked as a grammar reference; prose-val →
  unresolved. `=/` alternatives are merged before analysis. Errors are
  collected and reported together, as `ldml::TransformRuleParseErrors` does.
- **Analysis** (`Grammar::analyze`): the reference graph; strongly connected components
  (Tarjan); classification of each component as acyclic, right-linear,
  left-linear or self-embedding; Arden elimination for the linear ones;
  definitions set on the Names; unavailable rules with their reasons,
  propagated to the rules depending on them.
- **`GrammarRegistry`**: keyed by grammar ID (`RFCnnnn`; the key leaves room
  for other sources later, e.g. W3C EBNF productions or ECMA-404); loads a
  grammar and its imports on first lookup; `lookup(ns, rule)` returns the
  Name or the reason it is unavailable.

## Integration

- **Parser** (`lib/re/parse/parser.cpp`, `RE_Parser::parse_group`):
  `accept('&')`, read `ns:rule` up to `)`, create the Name with
  `createName(ns, rule)` and mark it a grammar reference. `re::Name` uses its
  namespace field also for property names (`makeName(prop, value)`), so
  the mark must be explicit: a flag beside `NameFlags::External`.
- **Resolution**: a pass `resolveGrammarNames` first in
  `resolveModesAndExternalSymbols` (`lib/re/unicode/regex_passes.cpp`),
  before `validateNamesDefined`; it attaches each grammar Name's definition
  from the registry, or fails with the rule's reason.
- **Case folding** (`lib/re/unicode/casing.cpp`,
  `ResolveCaseInsensitiveMode`):
  - replace `bool inCaseInsensitiveMode` by a folding policy (`None`,
    `Unicode`, `ASCII`); `transformGroup` sets `Unicode` or `None` as now;
  - `transformName` on a grammar Name, under a policy other than `None`,
    transforms the definition under the grammar's folding, then restores the
    policy;
  - `transformCC` builds the folded CC in the CC's own alphabet (today
    `makeCC(caseInsensitize(*cc))` rebuilds it as a Unicode set, which would
    turn a byte grammar's CCs into code-point CCs); Unicode folding of a byte
    CC is an error;
  - the folded copy is named by its folding (`ns:rule/i` for a grammar's own
    folding; a distinct suffix for any other), so that an externalized
    stream's kernel name, the object cache key, encodes it;
  - one folded copy per Name, so shared core rules (`ALPHA`, `DIGIT`) keep
    the AST a DAG.
- **Other passes that rebuild namespaced Names**, to be checked in all three
  index modes (byte, UTF-8 indexed, Unicode indexed), as CLAUDE.md asks for
  every new pass: `CodeUnitMultiplexer::transformName`
  (`lib/kernel/re/regexp_engine.cpp`), the externalization of Names as
  `ExternalStream`s, and `toUTF8` over byte-alphabet definitions.

## Printing

`printRegexSyntax` (`include/re/printer/re_syntax_printer.h`, module
`re.printer`) prints an RE in the parser's syntax, as built (raw Seqs and
Alts unsimplified, groups only where precedence needs them): a grammar Name
as `(?&ns:rule)`, or inlined. (`Printer_RE` prints the AST for debugging.)

## Tool and tests

- **`abnf_re`** (`tools/abnf`), modelled on `ldml_trules`: list a grammar's
  rules with their status (exact, Arden-solved, unavailable with reason,
  prose); print a rule's translation; `--self-test` runs case tables in the
  tool's source (ctest `abnf_re_test`).
- **greptest cases** (`QA/greptest.xml`) from the RFCs' own examples: URIs of
  RFC 3986 §1.1.2, IPv6 forms of RFC 4291 §2.2, addresses of RFC 5322
  Appendix A (where available); unavailable rules give the stated error.
- **Case folding**: `icgrep -i -x '(?&RFC3986:scheme)'` matches `HTTP` and not
  `Kttp`; a `%s` rule gains the other case under `-i` and not without
  it; an RFC 3629 rule under `-i` still compiles over bytes.
- **Independent check**: strings generated from the ABNF by a separate tool
  (e.g. `abnfgen`) must each match `icgrep -x` on their rule; mutated strings
  checked against a second ABNF implementation.

## Stages

1. ABNF parser and analysis, `abnf_re` listing rules and translations; RFC 5234
   core rules and RFC 3986. **Done.** `abnf_re --self-test` (ctest
   `abnf_re_test`) has 46 cases. RFC 3986 Appendix A: all 36 rules
   translated; with `--inline`, `URI` matches the URIs of §1.1.2 and none of
   eight invalid ones, `IPv6address` exactly the valid forms, as GNU grep -P
   does with the same patterns. RFC 5234 §4 (the ABNF of ABNF): 12 of 21
   rules, the other 9 unavailable through the cycle `alternation → … → group
   → alternation`. Open for stage 2: the core rules are built once per
   alphabet, as two sets of Names with the same full names.
2. Registry, data directory, imports; `(?&…)` in the parser;
   `resolveGrammarNames`; greptest cases.
3. Case folding by grammar (decision 5).
4. Byte-alphabet grammars (RFC 3629) and code-point grammars (RFC 8259,
   RFC 3987).
5. More grammars: RFC 4291, RFC 5322 (to measure how much self-embedding
   leaves unavailable), RFC 9110 (imports, `#rule`).
6. Documentation: `doc/abnf-grammars.md`, `doc/parabix-regex.md` section with
   examples checked by `regex_doc_test`; this plan removed.

## Open questions

- **Depth-bounded self-embedding.** Whether to offer an explicit, opt-in
  approximation to depth N (an option such as `--grammar-nesting-depth=N`, or
  a form in the reference itself), given how much of RFC 5322 depends on
  `CFWS`. Not by default in any case.
- **Usefulness when searching.** Many rules match almost anything unanchored
  (`URI` matches any `word:`, because `path-empty` is allowed), and rules
  containing `CRLF` cannot match in line mode. The documentation will say that
  grammar rules describe whole tokens, for `-x`, grepcsv fields or explicit
  delimiters; whether a tool should warn is open.
- **Manifest format** and the extraction script for text-format RFCs.
- **A user-level ASCII-only case-insensitive flag** (in the manner of Perl's
  `/aa`), which decision 5's folding policy would make cheap.
