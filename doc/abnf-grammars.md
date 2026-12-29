# RFC grammars as named regular expressions

The ABNF grammars of RFCs are collected in `third_party/ietf-abnf`, and each
rule (nonterminal) that a regular expression can express is available to
icgrep, grepcsv and the other tools of the regular expression engine, alone or
embedded in a larger pattern:

```
icgrep -x '(?&RFC3986:URI)'
icgrep 'host=(?&RFC3986:host);'
grepcsv --field-match --regex='(?&RFC3986:IPv4address)' ...
```

The syntax, with checked examples, is in [pxre.md §7.5](pxre.md).
This document describes the data (§1), the translation of a grammar (§2), the
use of its rules in regular expressions (§3), the tool `abnf_re` and the tests
(§4), what the grammars give (§5), and the open work (§6).

ABNF defines a set of strings, with no ordered choice and no backtracking, and
so do Parabix regular expressions: a rule's translation means exactly what the
rule means, and the O(m·n) guarantee of the engine holds for it. RFC numbers
are immutable, so `RFCnnnn` is a stable namespace; changes come only from
errata (local fixes, §1.2) and from later RFCs, which have their own numbers.

## 1. The data: `third_party/ietf-abnf`

### 1.1 Files

| File | Written by | Content |
|---|---|---|
| `rfcNNNN.abnf` | `scripts/ABNF/import_abnf.py` | the ABNF of RFC NNNN, extracted from its plain-text form or its v3 XML, with the notice its licence requires |
| `UPSTREAM.md` | the import script | for each file: its RFC, sections, source, SHA-256 of the source, date of retrieval; the branches and their guards |
| `LICENSE.md` | the import script | the licence of the extracts (§1.3) |
| `rfcNNNN.manifest` | the development branches | what the RFC states in prose and the extract cannot carry (§1.4) |

The grammars:

| ID | RFC | Sections | Alphabet | Rules | Unavailable |
|---|---|---|---|---|---|
| `RFC3629` | UTF-8 | 4 | octets | 7 | 0 |
| `RFC3986` | URI | Appendix A | code points | 36 | 0 |
| `RFC3987` | IRI | 2.2 | code points | 39 | 0 |
| `RFC4647` | language ranges | 2.1 | code points | 2 | 0 |
| `RFC5234` | ABNF | 4, B.1 (the core rules) | code points | 37 | 9 |
| `RFC5322` | Internet Message Format | 3.2.1 to 3.6.8, 4.1 to 4.5.8 | code points | 133 | 99 |
| `RFC8259` | JSON | 2 to 7 | code points | 30 | 5 |
| `RFC9110` | HTTP semantics | Appendix A | code points | 142 | 8 |

These are the grammars taken from the plain text. The 102 RFCs imported from
their v3 XML (RFC 8657 to RFC 10080; §1.2) are listed, with their rules, the
rules left unavailable and whether each grammar loads, in
`scripts/ABNF/xml-scan.tsv`: of 103 with ABNF (RFC 9110 among them, kept from
its text), 97 load, with 1778 rules, 828 unavailable, mostly through rules of
other RFCs used without a manifest importing them (`OWS`, `token`); 6 do not,
their blocks marked ABNF holding other notations (RFC 8802, 9073, 9078,
9163, 9649, 9676).

The data is installed as `<datadir>/parabix/abnf` (runtime component), with
`LICENSE.md` among the documents as `IETF-ABNF-LICENSE.md`. The grammar
directory, `re::abnf::defaultGrammarDirectory()`, is `$PARABIX_ABNF_DIR` if
set, else the installed data (in a build tree, the link
`<build>/share/parabix/abnf` to the source tree's), else the source tree's.

### 1.2 Branches and imports

The data is kept as the CLDR data is (`third_party/cldr/UPSTREAM.md`, Branches):

- The branch `abnf-upstream` holds only pristine imports, made by
  `scripts/ABNF/import_abnf.py <worktree on abnf-upstream> [rfc ...]` from
  the RFCs and sections of `scripts/ABNF/sources.txt` (a line beginning with
  white space continues the line before). Development branches merge it.
- Local fixes (verified errata, chiefly) are commits of their own on the
  development branches, subject prefix `abnf-local:`, one erratum each;
  `git diff abnf-upstream -- third_party/ietf-abnf` shows them all. There are
  none yet. Obsoleted RFCs (2822 by 5322) would stay under their own numbers.
- The GitHub ruleset `ABNFUpstreamProtection` (id 29752305) and the pre-push
  hook `scripts/CLDR/pre-push` (table-driven, guarding `cldr-upstream` too)
  keep everything but imports off `abnf-upstream`. The ruleset is disabled
  for the push of an import only (`UPSTREAM.md`, Updating).

Extraction from the plain text (the script's header comment): a section runs from its heading to
the next heading in column 0, without page headers, footers and form feeds.
The ABNF begins at the first line that begins a rule; lines indented less are
prose; the rest is dedented. A rule continues on lines that begin with white
space (RFC 5234 §3.1), so a dedented line in column 0 that neither begins a
rule nor is a comment begins prose (RFC 3629's closing note, the paragraphs
between groups of rules of RFC 3987), removed up to the next rule.

Extraction from the v3 XML (RFC 7991; the RFC Editor publishes the prepared
XML of every RFC it published in that format, from RFC 8650, as
`rfcNNNN.xml`), for an RFC whose line of `sources.txt` says `xml`
(`scripts/ABNF/abnf_xml.py`, whose header comment says how): the XML marks
its code, so no headings are needed. The ABNF is the text of its
`<sourcecode type="abnf">` blocks (and `<artwork type="abnf">`), entities and
CDATA resolved by the XML parser, each block dedented, after a comment naming
its section (`; RFC 8941, section 3.1.`); `xml "3."` takes only section 3 and
its subsections. RFCs repeat rules (where they are discussed, and in a
collected appendix), and the parser rejects a rule defined twice with `=`:
when one section defines every rule (RFC 9110's Appendix A), only it is
taken; otherwise a rule defined again is left out, as a comment saying so,
with its other definition kept as comments when it differs.

`scripts/ABNF/scan_xml_abnf.py` finds the RFCs to import: those of the RFC
Editor's index with v3 XML, fetched once each (with a pause, and kept in a
cache directory that the import can read, `$ABNF_CACHE`), each checked for
ABNF, for its terms and (with `--abnf-re`) for loading with `abnf_re`. It
records each RFC's outcome in `scripts/ABNF/xml-scan.tsv` (ABNF, no ABNF,
not v3, refused, error; the rules, the repeats left out, and whether the
grammar loads) and adds the RFCs with ABNF to `sources.txt` as `NNNN xml`.

### 1.3 Licence

`LICENSE.md` records the basis on which the extracts are distributed, with
its sources (it is not legal advice). In short:

- ABNF definitions are Code Components (IETF Trust, Code Components list 3.0).
- An RFC stays under the copyright policy in force when it was published
  (Trust Legal Provisions 5.0, §2.c), and each file begins with the notice
  that policy requires:

  | Published | Policy | Notice | RFCs |
  |---|---|---|---|
  | October 1996 to January 2004 | RFC 2026 §10.4(C) | the RFC's Full Copyright Statement (derivative works that assist in the implementation) | 3629 |
  | February 2004 to October 2008 | RFC 3667, RFC 3978 (RFC 4748) §3.3(a)(E) | the abbreviated notice of §5.6 | 3986, 3987, 4647, 5234, 5322 |
  | from 25 March 2015 | Trust Legal Provisions 5.0 §4 | the Revised BSD legend of §6.d and the attribution of §4.d | 8259, 9110 |

- The script stops at an RFC it does not handle: before RFC 2026, under the
  Trust Legal Provisions 1.0 to 4.0 (November 2008 to March 2015), or with a
  derivative-works limitation on its first page.

The open points of `LICENSE.md`: the RFC 3667/3978 grant is made to the ISOC
and the IETF Trust, and its reach to everyone rests on the Trust's FAQ; RFCs
8259 and 9110 carry the disclaimer of material older than November 2008; the
IETF IPMC could confirm both readings.

### 1.4 Manifests

One directive per line, `#` comments
(`include/re/abnf/abnf_registry.h`):

- `alphabet codepoints|octets`: the terminal values (default code points).
  `rfc3629.manifest` declares octets.
- `import RFCmmmm rule ...`: rules used from another grammar, by the same
  names, or `local=rule` by another name. A rule that the grammar defines by
  a prose value alone and the manifest imports is the rule imported: RFC 9110
  defines `port = <port, see [URI], Section 3.2.3>` and
  `uri-host = <host, see [URI], Section 3.2.2>`, and `rfc9110.manifest`
  imports `port` and `uri-host=host` from RFC 3986. A prose rule not
  imported is unavailable ("defined in prose"); an imported rule that the
  grammar defines in ABNF is an error. Every grammar has the core rules of
  RFC 5234 Appendix B.1 without importing them.

The imports and the alphabet must agree: a grammar imports only from
grammars of its alphabet, and import cycles are errors.

## 2. Translation (module `re.abnf`)

The header comment of `include/re/abnf/abnf_grammar.h` is the specification.

### 2.1 Parsing

`GrammarParser` (`lib/re/abnf/abnf_parser.cpp`) reads RFC 5234 ABNF with the
`%s`/`%i` strings of RFC 7405, loosely: a rule begins at a line whose first
word is a rule name followed by `=` or `=/`; comments are removed outside
quoted strings and prose values. It builds `re::RE` with the raw constructors
(`Seq::Create`, `Alt::Create`, `Rep::Create`), as the regular expression
parser does, so a rule keeps the structure of the grammar until the passes
simplify it:

- concatenation, `/`, `n*m`, `*`, `[ ]`: `Seq`, `Alt`, `Rep`;
- `%x41-5A`, `%d65`, `%b1000001`: a CC of the grammar's alphabet; `%x61.62`: a
  `String` (code points) or a `Seq` of byte CCs (octets);
- `"abc"` and `%i"abc"`: ASCII case-insensitive (RFC 5234 §2.3), a `Seq` of
  two-case CCs (`[Aa][Bb][Cc]`), never `(?i:abc)`, whose Unicode folding would
  add U+212A KELVIN SIGN to `k` and U+017F LONG S to `s`; `%s"abc"`: a
  `String`;
- a rule name: the rule's `Name` (namespace the grammar ID, marked
  `Name::isGrammarRule`), looked up among the grammar's rules, its imports,
  then the core rules (rule names are case-insensitive, RFC 5234 §2.1);
- a prose value `<…>`: a Name in the namespace `abnf-prose`;
- `=/` adds alternatives to a rule.

Errors are collected and thrown together (`ParseErrors`), each with its line.

### 2.2 Recursion

`Grammar::analyze` (`lib/re/abnf/abnf_analysis.cpp`) finds the strongly
connected components of the reference graph (Tarjan) and classifies each:

- **acyclic**: the rule's definition refers to the Names of the rules it uses;
- **right-linear** (every reference into the component is the last item of
  its alternative) or **left-linear** (the first): solved by Arden's lemma
  (X = A X | B gives A* B; X = X A | B gives B A*), with Gaussian
  elimination for mutual recursion. A left-linear list
  `list = item / list "," item` becomes `item(?:,item)*`;
- **any other cycle** (self-embedding, or mixing left and right recursion):
  the rules are **unavailable**, with the reason naming the cycle:
  "recursion ccontent → comment → ccontent is neither left- nor
  right-linear". A rule that depends on an unavailable rule is unavailable
  too, and its reason names the rule it depends on and the root cause:
  "depends on RFC5322:CFWS, unavailable through RFC5322:ccontent: recursion
  …". A rule using an undefined rule or a prose value is unavailable
  ("uses the undefined rule x", "defined in prose: <…>").

Repetitions with upper bound 0 (`0<pchar>`, RFC 3986 `path-empty`) are not
references. Unavailable rules are not approximated (§6).

### 2.3 The registry

`GrammarRegistry` (`include/re/abnf/abnf_registry.h`) holds the grammars of a
directory by ID (`RFCnnnn`, any case), loaded with their manifests and the
grammars they import from when first asked for, under a mutex, so tools that
use no grammar start as before. Errors (parse errors, manifest errors,
missing imports, import cycles, differing alphabets) are `GrammarError`s,
remembered per ID. `GrammarRegistry::global()` serves the grammar directory;
tests add grammars as text (`addGrammar`).

## 3. Rules in regular expressions

### 3.1 Parsing and inlining

`RE_Parser::parse_grammar_rule` reads `(?&ID:rule)` (after `(?&` in
`parse_group`) and returns the rule's Name. A bare `(?&name)`, PCRE's named-group
call, is an error (recursion is not part of PXRE, pxre.md §8.1). An unknown grammar or rule, an unavailable rule
(with its reason) and a grammar error are parse errors.

Grammar Names do not stay in the AST: the passes treat a Name as a leaf (a
property or an external stream), so a rule's definition would miss
`resolveRanges`, `toUTF8` and the others, and `RE_Simplifier` sets a Name's
definition in place, which would change the registry's Names, shared by every
regular expression of the process. `inlineGrammarRules`
(`include/re/transforms/inline_grammar_rules.h`), the first pass of
`resolveModesAndExternalSymbols`, replaces each grammar Name by its
definition, the rules it uses in turn; a definition is transformed once and
shared by its uses, so the RE stays a DAG. No later pass sees a grammar Name.

### 3.2 Case-insensitive mode

Case-insensitive mode respects the grammar's own folding: ASCII for ABNF.
Within a case-insensitive Group (`(?i:`, or `-i`, which the parser makes a
Group around the pattern), `inlineGrammarRules` folds an inlined definition
by ASCII case (the other case of each letter of a CC, in the CC's alphabet; a
`String` with letters becomes a `Seq` of CCs) and wraps it in a `(?-i:`
Group, so that `resolveCaseInsensitiveMode` does not add the Unicode case
partners. So `-i` loosens only what the grammar fixed (`%s` strings, one-case
ranges such as `%x41-5A`, the day names of RFC 9110), and the rest of the
pattern keeps Unicode folding: `(?i)s=(?&RFC3986:scheme)` matches `ſ=sftp`
(U+017F LONG S for the pattern's `s`) and not `s=ſftp` (for the rule's). Folded and unfolded forms are
each computed once.

### 3.3 Grammars of octets

The terminals of a grammar of octets (RFC 3629) are `cc::Byte` CCs, which
`inlineGrammarRules` makes CCs of the input's code units (`cc::UTF8`). They
are the only code-unit CCs before the mode passes, and are matched in byte
mode only (re-modes.md): `determineREMode` records why byte mode is not
chosen, when it is not, and reports a pattern with code-unit CCs then:

```
A pattern with rules of a grammar of octets is matched over bytes (byte mode),
which this pattern does not allow: it has a class of characters of several
UTF-8 lengths, a property, a name or `.`
```

ASCII and other characters of fixed UTF-8 length mix with octets
(`é(?&RFC3629:UTF8-1)`), and so does `-i`. `checkPreconditions` reports
code-unit CCs for a source of code points (xlit). A rule of octets matches
bytes as they are, ill-formed UTF-8 included: `(?&RFC3629:UTF8-octets)` with
`-x` selects exactly the well-formed lines.

### 3.4 Index modes

With the rules inlined, the modes see ordinary regular expressions: the
rules of the code-point grammars give the same results in byte mode,
UTF-8-indexed mode (`-UnicodeIndexing`) and Unicode-indexed mode
(`-UnicodeIndexing -UnicodeBasisMode`), as greptest checks.

### 3.5 Whole tokens

A grammar rule describes a whole token. Unanchored, many rules match almost
any line (`URI` matches any `word:`, as `path-empty` is allowed), and rules
containing `CRLF` cannot match in line mode. Rules are meant for `-x`, grepcsv
fields, or explicit delimiters (`host=(?&RFC3986:host);`).

## 4. `abnf_re` and the tests

`abnf_re` (`tools/abnf/abnf_re.cpp`, in the development install set; its
header comment describes it) prints the rules of a grammar file or of a
grammar ID of the directory: each rule's regular expression in icgrep's
syntax, with the rules it uses as `(?&ID:rule)` (`--inline`: their
definitions in their place), a rule solved from linear recursion marked so,
or the reason it is unavailable. `--rule=NAME` prints one rule; named as in a
pattern, `--rule=RFC3986:host` also names its grammar, which may then be left
out (if given, it must be the same). `--grammars` lists the directory,
`--core` the core rules (`RFC5234`).

The printer is `printRegexSyntax` (`include/re/printer/re_syntax_printer.h`,
module `re.printer`): an RE in the parser's syntax, as built, with groups
only where precedence needs them, and a grammar Name as `(?&ns:rule)` or
inlined (`SyntaxPrinterOptions::inlineGrammarRules`). (`Printer_RE` prints
the AST for debugging.)

Tests:

- `abnf_re --self-test` (ctest `abnf_re_test`): the translation of grammars
  (strings, values, repetitions, linear and mutual recursion, unavailable
  rules and their reasons, errors), the registry (imports, prose references
  imported and renamed, cycles, alphabets, manifest errors), and patterns
  over test grammars after `inlineGrammarRules` and
  `resolveCaseInsensitiveMode` (ASCII folding, the code-unit alphabet of
  octets).
- greptest (`QA/greptest.xml`, the cases after "Grammar rules"): RFC 3986
  URIs and IPv6 forms, embedded rules, case folding against U+212A and
  U+017F, RFC 3629, 8259, 3987, 9110 and 5322, in the three index modes where
  they apply. Its data files are UTF-8 text, so ill-formed input for RFC 3629
  was checked by hand, against GNU grep in the C locale.
- The examples of pxre.md §7.5 (ctest `regex_doc_test`), errors
  included.
- `scripts/ABNF/test_abnf_xml.py` (ctest `abnf_xml_extract_test`): the
  extraction from v3 XML (sections, entities and CDATA, `<artwork>`,
  collected appendices, repeated rules, terms, the index of the scan), and a
  grammar so extracted parsed by `abnf_re`.

The results were checked against GNU grep's PCRE mode with the patterns
`abnf_re --inline` prints.

## 5. What the grammars give

Self-embedding is what leaves rules unavailable, and one construct
dominates: nested comments.

- RFC 5322: 99 of 133 rules are unavailable, all through the one cycle
  `ccontent → comment → ccontent`, by way of `CFWS`: `addr-spec`, `mailbox`,
  `date-time`, `msg-id` and the header fields. The lexical rules remain
  (`atext`, `dot-atom-text`, `quoted-pair`, `unstructured`, `FWS`, the `obs-`
  texts).
- RFC 9110: 8 of 142: its own `comment → comment` (`Server`, `User-Agent`,
  `Via`), `mailbox` imported from RFC 5322 (`From`), and `language-tag`, a
  prose reference to RFC 5646, not imported (`Content-Language`; §6).
- RFC 8259: `value → array → value` (with `object`, `member`, `JSON-text`);
  `number` and `string` are available.
- RFC 5234: 9 of 37, the cycle `alternation → … → group → alternation` of
  the ABNF of ABNF itself.
- RFC 3986, RFC 3987, RFC 3629 and RFC 4647 translate entirely.

## 6. Open work

- **Depth-bounded self-embedding.** An explicit, opt-in approximation to
  depth N (an option such as `--grammar-nesting-depth=N`, or a form in the
  reference itself) would make RFC 5322's addresses and dates available;
  never by default.
- **The Trust Legal Provisions 1.0 to 4.0** (RFCs of November 2008 to March
  2015): the import script's next licence regime, needed for RFC 5646
  (`Language-Tag`, which RFC 9110 refers to).
- **The `#rule` lists** of RFC 9110 §5.6.1, as a manifest dialect extension,
  for RFCs without a collected grammar with the lists expanded.
- **Bytes in the syntax.** The octets of a grammar of octets print as
  `\x{HH}`, the notation of code points, so `abnf_re --inline` output for
  such a grammar does not parse back to the same RE. A byte notation (or
  printing in byte mode) would fix it.
- **Ill-formed UTF-8 in greptest**: a binary data file (or an escape for
  bytes) would let the RFC 3629 cases cover it.
- **Manifests for the v3 XML grammars.** Most of them use rules of other
  RFCs (`OWS`, `token`, `URI` of RFC 9110 or RFC 3986) without defining them,
  so the rules using those are unavailable until a manifest imports them.
- **An independent check**: strings generated from the ABNF by a separate
  tool (e.g. `abnfgen`) matched with `icgrep -x`, and mutations of them
  checked against a second ABNF implementation.
- **A warning for unanchored use** (§3.5), and **a user-level ASCII-only
  case-insensitive flag** (Perl's `/aa`), which the folding of §3.2 would make
  cheap.
- **Other grammar sources**: the registry's IDs leave room for W3C EBNF
  productions or ECMA-404, should they be wanted.
