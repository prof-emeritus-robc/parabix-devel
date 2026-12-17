# Working plan: RFC ABNF grammars as named regular expressions

Status: plan, 2026-12-16 (branch `RFC-regex`). Stages 1 to 5 done: module
`re.abnf` (grammars, registry), the regex-syntax printer in `re.printer`,
`abnf_re`, `(?&ID:rule)` in the parser, the data of RFC 3986, 5234, 3629
(octets), 3987, 8259, 4647, 5322 and 9110, case folding by grammar, grammars
of octets in byte mode, imports of prose references (results under Stages).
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

- `rfcNNNN.abnf`: the ABNF of the RFC, extracted from the plain-text RFC by
  `scripts/ABNF/import_abnf.py` (its header comment says how), from the
  sections listed in `scripts/ABNF/sources.txt`. The script commits on a
  worktree of `abnf-upstream`, as `scripts/CLDR/import_cldr.sh` does for
  `cldr-upstream`. RFCs in the v3 XML format (RFC 8650 on) also have
  `<sourcecode type="abnf">`; the script reads only the text format so far.
- `rfcNNNN.manifest` (written on the development branches, not imported):
  what the RFC states in prose and the extract cannot carry, one directive
  per line (`#` comments):
  - `alphabet codepoints|octets` (default codepoints);
  - `import RFCmmmm rule ...`: rules used from another grammar, by the same
    names, or `local=rule`, by another name (`uri-host=host`, RFC 9110). A
    rule the grammar defines by a prose value alone (RFC 9110: `port =
    <port, see [URI], Section 3.2.3>`) and the manifest imports is the rule
    imported; a prose rule not imported is unavailable ("defined in
    prose"), and an imported rule defined in ABNF is an error. The RFC 5234
    Appendix B.1 core rules are imported implicitly by every grammar;
  - to come: dialect extensions (RFC 9110 §5.6.1 `#rule` lists, for RFCs
    without a collected grammar with the lists expanded).
- `UPSTREAM.md` (written by the script): for each file its RFC, sections,
  source, SHA-256 of the source text and date of retrieval.
- Installed as `<datadir>/parabix/abnf` (runtime component); found by
  `re::abnf::defaultGrammarDirectory()`: `$PARABIX_ABNF_DIR`, else the
  installed data (in a build tree, the link `<build>/share/parabix/abnf` to
  the source tree's), else the source tree.

## Code: module `re.abnf` (`lib/re/abnf`, `include/re/abnf`)

The header comment of `include/re/abnf/abnf_grammar.h` is the specification.
The REs are built with the raw constructors (`Seq::Create`, `Alt::Create`,
`Rep::Create`), as the regular expression parser builds its ASTs, so that a
rule keeps the structure of the grammar; simplification is left to the
regular expression passes (see Integration).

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
- **`GrammarRegistry`** (`include/re/abnf/abnf_registry.h`): keyed by grammar
  ID (`RFCnnnn`, any case; the key leaves room for other sources later, e.g.
  W3C EBNF productions or ECMA-404); loads a grammar, its manifest and the
  grammars it imports from on first use, under a mutex. Errors (parse errors,
  manifest errors, missing imports, import cycles, differing alphabets) are
  `GrammarError`s, remembered per ID. `GrammarRegistry::global()` serves the
  default directory; tests add grammars as text.

## Integration

The first plan kept grammar Names in the AST through the passes. The passes
do not allow it: `RE_Transformer` leaves a Name as a leaf by default
(`NameTransformationMode::None`; Names stand for properties and external
streams with CC definitions), so a grammar rule's definition would miss
`resolveRanges`, `toUTF8` and the others, and `RE_Simplifier::transformName`
sets a Name's definition in place, which would change the registry's Names,
shared by every regular expression of the process. So:

- **Parser** (`RE_Parser::parse_grammar_rule`, after `(?&` in
  `parse_group`): reads `ID:rule` and looks it up in
  `GrammarRegistry::global()`. An unknown grammar, an unknown rule, an
  unavailable rule (with its reason) or a grammar error is a
  `ParseFailure`. The result is the rule's Name (marked
  `Name::isGrammarRule`). `re.parse` depends on `re.abnf`.
- **Octets** (decision 6): `inlineGrammarRules` makes the `cc::Byte` CCs of
  a grammar of octets CCs of the input's code units (`cc::UTF8`), the only
  CCs of that alphabet before the mode passes. `determineREMode` records why
  byte mode is not chosen, if it is not, and reports a pattern with
  code-unit CCs then (`A pattern with rules of a grammar of octets is
  matched over bytes (byte mode), which this pattern does not allow: <the
  reason>`, e.g. `.`, a class of several UTF-8 lengths, `-UnicodeIndexing`).
  ASCII and other characters of fixed UTF-8 length mix with octets.
  `checkPreconditions` reports them for a source of code points (xlit).
- **Inlining**: `inlineGrammarRules` (`re.transforms`), the first pass of
  `resolveModesAndExternalSymbols`, replaces each grammar Name by its
  definition, the rules it uses in turn; each rule's definition is
  transformed once and shared by its uses, so the RE stays a DAG. After it,
  no pass sees a grammar Name. (`-ShowREs` shows the parser's RE with the
  definitions, as `Printer_RE` prints any defined Name.)
- **Case folding** is done by the inlining pass (not by `casing.cpp`, as
  first planned): it tracks the case-insensitive Groups as
  `ResolveCaseInsensitiveMode` does; within one, it folds an inlined
  definition by the grammar's folding (ASCII for ABNF: the other case of
  each letter of a CC, in the CC's own alphabet; a String with letters
  becomes a Seq of CCs), and wraps it in a `(?-i:` Group, so that the
  Unicode folding of `resolveCaseInsensitiveMode` leaves it as it is. The
  folded and unfolded forms of a rule are each computed once.
- **Index modes**: with the rules inlined, the modes see ordinary REs.
  `URI` and `IPv6address` give the same results in byte mode, UTF-8-indexed
  mode (`-UnicodeIndexing`) and Unicode-indexed mode (`-UnicodeIndexing
  -UnicodeBasisMode`).
- **A bug found**: `x{0}` in an alternation (`a|b{0}`) failed with "lower
  bound cannot exceed upper bound" (`makeAlt` and `ZeroBoundElimination`
  rewrote `x{0,n}` as `ε | x{1,n}` also for n = 0), in the installed icgrep
  too; RFC 3986's `path-empty = 0<pchar>` met it. Fixed; greptest cases on
  the data file `zero_repetition`.

## Printing

`printRegexSyntax` (`include/re/printer/re_syntax_printer.h`, module
`re.printer`) prints an RE in the parser's syntax, as built (raw Seqs and
Alts unsimplified, groups only where precedence needs them): a grammar Name
as `(?&ns:rule)`, or inlined. (`Printer_RE` prints the AST for debugging.)
The octets of a grammar of octets print as `\x{HH}`, like code points: the
syntax has no notation for a byte (open question).

## Tool and tests

- **`abnf_re`** (`tools/abnf`), modelled on `ldml_trules`: list a grammar's
  rules with their status (exact, Arden-solved, unavailable with reason,
  prose); print a rule's translation; `--self-test` runs case tables in the
  tool's source (ctest `abnf_re_test`).
- **greptest cases** (`QA/greptest.xml`) from the RFCs' own examples: URIs of
  RFC 3986 §1.1.2 (done), IPv6 forms (done, in all three index modes), RFC
  3629, 8259, 3987, 9110 and 5322 (done, stages 4 and 5). (RFC 4291 has no
  ABNF: its address forms are prose; RFC 5322 Appendix A's addresses use
  `CFWS`, unavailable.) The errors (unknown grammar or rule, unavailable rule)
  are checked by hand: greptest has no error cases.
- **Case folding**: `icgrep -i -x '(?&RFC3986:scheme)'` matches `HTTP` and not
  `Kttp` (KELVIN SIGN) or `ſftp` (LONG S) (done, greptest, all three
  index modes); a `%s` rule gains the other case under `-i` and not without
  it (done, `abnf_re` pattern tests); to come: an RFC 3629 rule under `-i`
  still compiles over bytes.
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
2. Registry, data directory, imports; `(?&…)` in the parser; inlining pass;
   greptest cases. **Done.** `abnf_re` takes a grammar ID as well as a file
   (`abnf_re RFC3986`), lists the directory's grammars (`--grammars`), and
   its self-test has 58 cases (12 of the registry: imports, unavailable
   imported rules, missing imports, import cycles, alphabets, manifest
   errors). icgrep: `(?&RFC3986:URI)` and `IPv6address` as in stage 1, also
   embedded (`host=(?:(?&RFC3986:IPv4address)|\[(?&RFC3986:IPv6address)\])`);
   grepcsv `--field-match --regex='(?&RFC3986:IPv4address)|…'` selects the
   valid fields. greptest: 359 cases, 0 failures. `abnf-upstream` is
   pushed and guarded as `cldr-upstream` is: the GitHub ruleset
   `ABNFUpstreamProtection` (id 29752305) and the pre-push hook
   `scripts/CLDR/pre-push`, now table-driven over both branches. The licence
   of the extracts is documented (Open questions).
3. Case folding by grammar (decision 5), in the inlining pass (Integration).
   **Done.** `abnf_re --self-test` has 68 cases, 10 of them patterns over a
   test grammar after `inlineGrammarRules` and `resolveCaseInsensitiveMode`
   (`%s` strings and one-case ranges gain the other ASCII case under `(?i`
   and only there; `(?-i:` within `(?i` turns it off; a `k` of the pattern
   outside the rule still gains U+212A). greptest: 365 cases, 0 failures;
   with `-i`, `(?&RFC3986:scheme)` matches `HTTP`, `http`, `Http` and not
   the KELVIN SIGN or LONG S forms, which `-i [a-z][a-z0-9+.-]*` matches.
4. Byte-alphabet grammars (RFC 3629) and code-point grammars (RFC 8259,
   RFC 3987). **Done.**
   - Data: imported (`sources.txt`), `rfc3629.manifest` (`alphabet
     octets`). The import script drops prose in column 0 (RFC 5234 §3.1:
     continuation lines begin with white space; RFC 3629's NOTE, RFC 3987's
     paragraphs), which leaves RFC 3986 and RFC 5234 unchanged, and handles
     the licences of RFC 2026 (RFC 3629: its Full Copyright Statement) and the
     Trust Legal Provisions 5.0 (RFC 8259: the legend of 6.d, the attribution
     of 4.d; its pre-5378 disclaimer is an open point of `LICENSE.md`).
   - Grammars: RFC 3629 7 rules, RFC 3987 39 (it restates the rules it uses
     from RFC 3986, so imports none), RFC 8259 30, of which 5 unavailable:
     `value → array → value` (and `object`, `member`, `JSON-text`).
   - icgrep, checked against GNU grep (`-P`; in the C locale for octets): RFC
     3629 `UTF8-octets` matches exactly the well-formed lines among overlong,
     surrogate, above-U+10FFFF and lone-continuation ones; RFC 8259 `number`,
     `string` and RFC 3987 `IRI` agree with GNU grep on valid and invalid
     cases, in the three index modes; octet rules mix with ASCII, `é` and
     `-i` in byte mode, and with `.` or `-UnicodeIndexing` are reported.
   - Tests: `abnf_re --self-test` 72 cases (4 over a grammar of octets,
     checking the code-unit alphabet); greptest 382 cases, 0 failures (well-
     formed data only: greptest data files are UTF-8 text).
5. More grammars: RFC 4291, RFC 5322 (to measure how much self-embedding
   leaves unavailable), RFC 9110 (imports, `#rule`). **Done**, but for RFC
   4291, which has no ABNF (its address text forms are prose; RFC 3986's
   `IPv6address` covers them).
   - RFC 5322 (§3.2.1–3.6.8, §4.1–4.5.8): 133 rules, 99 unavailable, all
     through the one cycle `ccontent → comment → ccontent` (nested comments)
     by way of `CFWS`: `addr-spec`, `mailbox`, `date-time`, `msg-id` and the
     header fields. Available: the lexical rules (`atext`, `dot-atom-text`,
     `quoted-pair`, `unstructured`, `FWS`, the `obs-` texts).
   - RFC 9110 (Appendix A, with the `#rule` lists expanded, so no dialect
     extension was needed): 142 rules, 8 unavailable: `comment → comment`
     (`Server`, `User-Agent`, `Via`), `mailbox` from RFC 5322 (`From`), and
     `language-tag`, a prose reference to RFC 5646 (`Content-Language`),
     which is not imported: published September 2009, under the Trust Legal
     Provisions 1.0 to 4.0, which the import script does not handle yet.
     Its manifest imports nine rules of RFC 3986 (`uri-host=host` renamed),
     `mailbox` of RFC 5322 and `language-range` of RFC 4647 (§2.1, 2 rules).
   - The import script: `sources.txt` lines beginning with white space
     continue the headings of the line before.
   - icgrep, checked against GNU grep (`-P`), in the three index modes:
     RFC 9110 `HTTP-date` (the three date forms; case-sensitive day names,
     folded by `-i`), `Host` (the imported, renamed `uri-host`),
     `Content-Type`; RFC 5322 `dot-atom-text`.
   - Tests: `abnf_re --self-test` 80 cases (8 new registry cases: prose
     references imported, renamed, unavailable through an import, the
     errors); greptest 390 cases, 0 failures.
6. Documentation: `doc/abnf-grammars.md`, `doc/parabix-regex.md` section with
   examples checked by `regex_doc_test`; this plan removed.

## Open questions

- **Depth-bounded self-embedding.** Whether to offer an explicit, opt-in
  approximation to depth N (an option such as `--grammar-nesting-depth=N`, or
  a form in the reference itself). Stage 5 measured the need: in RFC 5322,
  99 of 133 rules are unavailable through the single cycle of nested
  comments, and in RFC 9110 `Server`, `User-Agent` and `Via` through its own
  `comment`; JSON's `value` (RFC 8259) is the other kind. Not by default in
  any case.
- **The Trust Legal Provisions 1.0 to 4.0** (RFCs of November 2008 to March
  2015, e.g. RFC 5646 `Language-Tag`, used by RFC 9110): the import script's
  next licence regime.
- **Usefulness when searching.** Many rules match almost anything unanchored
  (`URI` matches any `word:`, because `path-empty` is allowed), and rules
  containing `CRLF` cannot match in line mode. The documentation will say that
  grammar rules describe whole tokens, for `-x`, grepcsv fields or explicit
  delimiters; whether a tool should warn is open.
- **The licence of the extracts** is documented in
  `third_party/ietf-abnf/LICENSE.md` (written by the import script, installed
  with the documents as `IETF-ABNF-LICENSE.md`): ABNF is a Code Component;
  an RFC stays under the policy of its publication, and each file carries
  the notice it requires (RFC 2026: the Full Copyright Statement; RFC 3667,
  RFC 3978/4748: the abbreviated notice of Section 5.6; Trust Legal
  Provisions 5.0: the Revised BSD legend of 6.d). Open: the reach of the
  RFC 3667/3978 grant (made to the ISOC / IETF Trust; the Trust's FAQ reads
  it as open to all); the pre-5378 disclaimer of later RFCs (RFC 8259); the
  Trust Legal Provisions 1.0 to 4.0 (November 2008 to March 2015), at which
  the script stops. The IETF IPMC could confirm the readings.
- **Bytes in the syntax.** The octets of a grammar of octets print as
  `\x{HH}`, the notation of code points, so `abnf_re --inline` output of a
  grammar of octets does not parse back to the same RE. A byte notation
  (or printing in byte mode) would fix it.
- **Ill-formed UTF-8 in greptest.** Its data files are UTF-8 text; a binary
  data file (or an escape for bytes) would let the RFC 3629 tests cover
  ill-formed input, now checked by hand.
- **Extraction from v3 XML RFCs** (`<sourcecode type="abnf">`), for RFCs whose
  text format the script reads badly.
- **A user-level ASCII-only case-insensitive flag** (in the manner of Perl's
  `/aa`), which decision 5's folding policy would make cheap.
