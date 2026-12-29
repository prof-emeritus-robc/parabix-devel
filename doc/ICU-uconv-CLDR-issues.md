# ICU, uconv and CLDR issues

Known cases where ICU's output for a transform is not what the transform's
rules specify (UTS #35 Part 2), where the output of ICU's `uconv` command
differs from what ICU itself produces through its API on the whole text, and
where CLDR's transform test data disagree with the transforms' rules. These
matter wherever ICU, `uconv` or the CLDR test data are the reference for
xlit's output. The last section lists flaws in the documentation itself:
what UTS #35 leaves unspecified that CLDR relies on, and where ICU's
documentation and UTS #35 use the same words differently.

In this document, the *global filter* of a set of rules is UTS #35's filter
rule (`:: [set] ;` before the other rules), as in ICU's Transform Rule
Tutorial; see "Flaws in documentation" for ICU's other use of the term.

## ICU

Observed with ICU4C 79.1 through `tools/ldml/ICU4CRun.cpp` and ICU4J 78.3
through `tools/ldml/ICU4JRun.java` (each a transform made from the rules of
`third_party/cldr` with `createFromRules`, the transforms its rules invoke
registered from their rules first, or ICU's own transform of a name), and with
`uconv v2.1`, ICU 77.1; where ICU4C 78.3 differs, the text says so. The ICU
source references are to the ICU4C and ICU4J sources fetched on 2026-11-22.
The comparison of 2026-12-14 ([xlit-ICU-comparison.md](xlit-ICU-comparison.md))
used ICU4C, ICU4J and uconv of ICU 79.1, and explains every difference it
found.

**ICU4C, ICU4J and xlit compared** (`tools/ldml/icu4j_compare.py`,
2026-11-22: all 453 transforms of the registry, each on up to 500 lines of
its CLDR test data and of natural text in its source script; the outputs are
written to `tools/ldml/xlit-coverage/icu4j/`, which is not committed). ICU4J and ICU4C agree on every
transform both have, except Latn-Ethi/SERA (the global filter of a single
rule set) and Thai-Latn (Thai word segmentation), below. On the 20 MB inputs
of `QA/xlit/TestData/corpora` (2026-12-12), they also differ on Hira-Latn and
Jpan-Latn: ICU4C uses a copy of a transliterator made from rules (below). xlit (`af15fa6d2`)
agrees with both on all the transforms it implements, except for these issues:

```
transform                                         lines differing   issue
Han-Latin/Names, Hani-Latn, Hant-Latn, Han-Spacedhan   297 each     the filter carried through a block of :: rules (*)
Jpan-Latn                                               86          the same (through Han-Spacedhan)
Spacedhan-Han                                          339          backward order of the :: transforms
Bopo-Latn                                              137          backward order of the :: transforms
Latn-Ethi/SERA                                           2          the global (inverse) filter of a single rule set: ICU4C only
Any-Title, nl-Title                                  11, 16         Any-Title not at word boundaries
```

(*) Each line differs where the input has a character that fullwidth-halfwidth
converts and that is outside Han-Spacedhan's NFKC set: fullwidth ASCII and
U+3000 on all but three lines, and on those, arrows and shapes that it makes
halfwidth (`→` U+2192 to `￫` U+FFEB, `○` U+25CB to `￮` U+FFEE, `←` U+2190 to
`￩` U+FFE9), which ICU leaves as they are.

Latn-Kana and Latn-Hira (8 lines each) and the ten Latin to Indic transforms
(3 to 15 lines) also differed when the comparison was first made; those were
xlit's (a variable of one character within a set, `16be23054`; before
contexts matched against the unconverted text in groups over
`--whole-group-rules`, `af15fa6d2`) and now agree. ICU4C has no Any-CaseFold
(`U_INVALID_ID`); ICU4J's agrees with xlit. xlit implements every transform
of the registry except a general Any-BreakInternal (ICU's dictionary-based word
breaking, for any script). Thai-Latn's Any-BreakInternal step, within its
filter of Thai characters, is implemented by xlit's own Thai word-break kernels
(below, and [xlit.md](xlit.md) §8), so Thai-Latn is implemented. Any-Name,
Name-Any, Thai-Latn and Latn-Grek are not in this comparison;
[xlit-ICU-comparison.md](xlit-ICU-comparison.md) compares them too: Any-Name
differs from ICU on two code point labels (below), and Thai-Latn gives ICU4C's
output.

- **ICU4C ignores a global filter when the rules make a single rule set.** A
  global filter (`:: [set] ;` before the rules) restricts the whole transform
  to the characters of the set: the rules apply to each run of those
  characters, and no rule's text can match a character outside them. ICU4C
  applies it only when the rules have at least one `::` transform besides the
  filter. When they make a single rule set (only the filter and conversion
  rules), the rules apply to every character of the text, as if there were no
  filter. In ICU4C's `Transliterator::createFromRules` (`translit.cpp`,
  line 1071), the case of a single rule set and no `::` block makes a
  `RuleBasedTransliterator` from the rule data alone: the parser's
  `compoundFilter`, the global filter, is not passed. ICU4J's
  `Transliterator.createFromRules` (`Transliterator.java`, line 1677) passes it
  (`new RuleBasedTransliterator(ID, parser.dataVector.get(0),
  parser.compoundFilter)`), and ICU4J follows the filter, as xlit does:

  ```
  rules                                      input   ICU4C   per the filter (xlit, ICU4J)
  :: [a-m] ; x > Y ;                         x       Y     x
  :: [a-m] ; a > Y ; x > Z ;                 ax      YZ    Yx
  :: [a-m] ; ax > Y ;                        ax      Y     ax
  :: [a-m] ; xa > Y ; a > A ;                xa      Y     xA
  :: [a-m] ; x > Y ; :: Null ;               x       x     x
  :: [a-m] ; :: Null ; x > Y ; :: Null ;     x       x     x
  ```

  With any other `::` transform (`:: Null ;` suffices) the filter applies.
  xlit follows the rules: it applies the filter in both cases. Its tests
  compare such rules with ICU through an added `:: Null ;` step
  (`QA/xlit_divcode_test.py`, case `filter`).

  **CLDR.** Three CLDR transforms have this form: `am_Ethi-am_Ethi/Geminate`
  and `sgw_Ethi-Ethi/Gurage_2013` (`:: [:Ethiopic:] ;`) and `mn-mn_Latn/MNS`
  (`::[[:Cyrl:]];`). None of their rules' texts has a character outside its
  filter, so ICU's output is the same with and without it: xlit and ICU
  agree on their CLDR test data and on random text mixing their characters
  with punctuation, Latin letters and combining marks (2026-11-17).

  **The inverse filter.** The same holds in the backward direction, for the
  inverse filter `:: ( [set] ) ;` at the end of rules that are otherwise a
  single rule set. `Latn-Ethi/SERA` (the backward direction of
  `und-Ethi-t-und-latn-m0-sera.xml`) has the inverse filter
  ``:: ([-!#',.:<>?`0-9A-Za-z]) ;``, without `;`, and the rule
  `፤ ↔ \; ;`. Read backward, `;` is outside the filter and stays as it is
  (xlit), but ICU converts every `;` to `፤` (`a;` gives `አ፤`, xlit `አ;`).
  ICU4J keeps `;` (`አ;`), as xlit does: on the comparison, Latn-Ethi/SERA
  differs from ICU4C on 2 lines and agrees with ICU4J.
  The same rules written forward show it is this issue: with the filter
  ``:: [\-!#',.:<>?`0-9A-Za-z] ;`` and the rules `\; → ፤ ; a → አ ;`, ICU
  gives `አ፤` on `a;`, and with `:: Null ;` added, `አ;`. Of the CLDR files
  with an inverse filter and no other `::` transform, the other two do not
  show it: `am-Ethi-t-am-brai.xml` (no backward rule has text outside
  `[:Braille:]`; Braille-Ethiopic/Amharic agrees with ICU on random Braille
  mixed with ASCII punctuation) and `und-Ethi-t-und-latn-m0-es3842.xml`
  (forward only).

- **In the backward direction, ICU puts a `::` transform before the rule set
  it follows.** UTS #35 inverts a compound transform by inverting each step
  and reversing their order: `p ↔ q ; :: X (Y) ; R` read backward is `R⁻¹`,
  then `Y`, then `p ← q`. ICU (`createFromRules(…, UTRANS_REVERSE)`, and so
  the CLDR backward transforms) builds the steps in another order: the
  elements of the compound are `Y`, `R⁻¹`, `p ← q`, so `Y` applies to the text
  before the rules that should feed it.

  ```
  rules (forward)                                              backward on   ICU    per UTS #35 (xlit)
  :: Latin-NumericPinyin(NumericPinyin-Latin) ; a1 ↔ X ;       X             a1     ā
  p ↔ q ; :: Latin-NumericPinyin(NumericPinyin-Latin) ;
          a1 ↔ X ;                                             qX            pa1    pā
  ```

  ICU's compound alternates blocks of `::` transforms and rule sets
  (`[ids₀, rules₀, ids₁, rules₁, …]`), and in the backward direction it
  prepends each block to its list as it reads them. So each block of `::`
  transforms comes out paired with, and placed before, the inverse of the rule
  set that followed it, not the one that preceded it. The order is right when
  the `::` transforms are symmetric around the rules (`:: NFD (NFC) ; rules ;
  :: NFC (NFD) ;`, as in most CLDR files) and wrong when the rules end with a
  rule set after a `::` transform. An inverse filter at the end (`:: ([set])
  ;`) is not a block of `::` transforms, so rules ending with a rule set and
  then an inverse filter are in the wrong order too. (Observed through
  `getElement` on the transliterators.) In ICU4C's rule parser
  (`rbt_pars.cpp`), each rule set and each block of `::` transforms is added
  at the end of its list in the forward direction and inserted at the front in
  the backward direction (ICU 79.1: `dataVector.insertElementAt(curData, 0,
  …)`, lines 1001 and 1114; `idBlockVector.insertElementAt(…, 0, …)`, lines
  1060 and 1105). The users of the parser (`Transliterator::createFromRules`,
  `TransliteratorRegistry`) then read the two lists in pairs from their
  starts, block *i* before rule set *i*, so the pairing is kept and only the
  order of the pairs is reversed. ICU4J's `TransliteratorParser` does the
  same, and ICU4J gives the same output as ICU4C on Bopo-Latn and
  Spacedhan-Han (137 and 339 lines of the comparison differ from xlit in
  both).

  **CLDR.** Among the CLDR files read in both directions, those that end with
  a rule set after a `::` transform are `Latin-Bopomofo.xml`,
  `byn-Ethi-t-byn-latn-m0-tekie-alibekit.xml`, `und-Ethi-t-und-latn.xml` and
  the `und-Ethi-t-und-latn-m0-*` (Aethiopica, ALALOC, Beta_Metsehaf,
  IES_JES_1964, Lambdin), `und-Ethi-t-und-cyrl-m0-gutgarts.xml` and
  `Han-Spacedhan.xml`. It shows in three:

  - `Bopo-Latn` (Bopomofo-Latin): the forward rules are a rule set (`[ln] { v
    → ü`), `:: Latin-NumericPinyin(NumericPinyin-Latin) ;`, and the rules
    between pinyin with numeric tones and Bopomofo. Backward, ICU applies
    NumericPinyin-Latin first, to the Bopomofo text, where it does nothing, so
    the result keeps numeric tones: `ㄅㄚˇ` gives `ba3` (xlit `bǎ`), `ㄓㄨㄥ`
    `zhong1` (xlit `zhōng`). The file itself notes it: "currently in reverse it
    only goes back to Latin with numeric tones (not sure why); ok but would
    rather have marks."
  - `byn_Latn-byn_Ethi/Tekie_Alibekit` (forward `:: NFD (NFC) ;` then the
    rules): backward, ICU applies NFC before the rules instead of after them.
    On decomposed input this changes the result: `s a U+0308 l` gives `ሰል`
    (composed to `ä` first, then `sä → ሰ`), and xlit `ሳ̈ል` (`sa → ሳ`, the
    mark left). On precomposed input both give `ሰል`. 65 of 99 short words of
    decomposed Latin differ. Here the file relies on ICU's order: read as UTS
    #35 says (xlit, and ICU with the fix below), its backward rules need
    composed input. Adding `:: (NFC) ;` at the end of the rules makes NFC the
    first backward step in either order: with it, ICU 79.1 and the patched
    ICU both give the NFD copies of the test data the outputs of their
    precomposed lines, the outputs of ICU 79.1 with the file as it is
    (2026-12-16). Proposed to CLDR as CLDR-19963.
  - `Spacedhan-Han` (forward `:: [set] nfkc ; :: fullwidth-halfwidth ;`, then
    rules inserting a space between Han and other letters, whose inverses
    delete it): backward, ICU (its built-in transliterator, elements
    `halfwidth-fullwidth;[set] NFKD` then `%Pass`) applies halfwidth-fullwidth
    first, which makes the space U+3000, and the inverse rules, which delete
    only U+0020, leave it: `乏 U+0020 乬` gives `乏 U+3000 乬`, xlit `乏乬`.

  The others agree with ICU on the same decomposed words: their rules give
  the same results whether NFC is applied before or after them.

  **ICU 79.1** (2026-12-16). Still present in ICU4C 79.1 and ICU4J 79.1,
  which give the same outputs. On minimal rules through `createFromRules(…,
  UTRANS_REVERSE)`:

  ```
  rules (forward)                                       backward on   ICU 79.1   per UTS #35
  :: Any-Upper(Any-Lower) ; x ↔ B ;                     BA            ba         xa
  :: Any-Upper(Any-Lower) ; x ↔ B ; :: ([AB]) ;         BA            ba         xa
  z ↔ y ; :: Any-Upper(Any-Lower) ; x ↔ B ;
          :: ([AByz]) ;                                 yBA           zba        zxa
  v ↔ w ; :: Any-Upper(Any-Lower) ; x ↔ B ;
          :: Any-Lower(Any-Upper) ; q ↔ A ;             wBA           vbq        vxq
  :: Any-Upper(Any-Lower) ; x ↔ B ; :: Null(Null) ;     BA            xa         xa
  z ↔ y ; :: Any-Upper(Any-Lower) ; x ↔ B ;
          :: Any-Null ;                                 yBA           zxa        zxa
  ```

  **A fix.** In the backward direction, when the rules end with a rule set
  (the two lists are then of the same length), put an empty block of `::`
  transforms at the front of `idBlockVector`, so that each block pairs with
  the rule set that preceded it in the rules, and drop the block that then
  follows the last rule set if it is empty, so that a single rule set still
  gives a single `RuleBasedTransliterator`. It is about 15 lines after the
  parsing loop of `TransliteratorParser::parseRules`, the same in ICU4C and
  ICU4J. Applied to ICU 79.1 (2026-12-16; proposed in ICU-23677):

  - ICU4C's `intltest translit` passes with it. That includes a new test of
    the cases above and of others (a symmetric `::` block, a single rule set
    with and without a global filter), and `TestToRulesMark`, which checks
    `toRules` of a backward compound. In ICU4J, the patched parser, loaded
    before the ICU4J 79.1 jar, gives the same results as the patched ICU4C
    (the corresponding JUnit test was written but not run).
  - Among ICU's own transforms, the steps (`getElement`) change in 22 IDs of
    12 transforms: Bopomofo-Latin, byn_Latn-byn_Ethi/Tekie_Alibekit,
    Latn-Ethi and its variants ALALOC, Aethiopica, Beta_Metsehaf,
    IES_JES_1964 and Lambdin, Cyrl-Ethi/Gutgarts, Geez-Ethiopic
    (Sarb-gz_Ethi), d0_Morse-am_Ethi and ASCII-Latin. They also change in
    Spacedhan-Han, which is internal and not listed by `getAvailableIDs`. On
    the inputs below, the patched ICU agrees with xlit on every line of these
    13 transforms. The output changes in the three above:
    - Bopomofo-Latin, on 32 of 33 lines: the Bopomofo that Latin-Bopomofo
      makes of the pinyin of `und-Latn-t-und-hans.txt`.
    - Spacedhan-Han, on 33 of 33: the Han-Spacedhan output of the same file's
      Han followed by its pinyin.
    - byn_Latn-byn_Ethi/Tekie_Alibekit, on the NFD copies of the 756 lines
      with decomposable characters among the 1091 of its test data, and on
      none of the precomposed lines.

    In the other ten, either a step that does nothing to their text moves
    (`Null`, or the inverses of `NFC()` and `NFD()` in ASCII-Latin), or, in
    the Latin and Cyrillic to Ethiopic transforms, NFC moves after rules that
    give the same results either way. No line of their CLDR test data (with
    NFD copies) changes.

  *Tickets* (2026-12-16): filed as ICU-23677 (with the fix described above;
  the patch is offered once the ticket is accepted), and the byn file's `::
  (NFC) ;` as CLDR-19963, so that it can land before or with the ICU fix.
  Before them, there was no ICU ticket. The Bopomofo-Latin symptom is
  CLDR-3857 ("Additional Latin-Bopomofo transform to-dos", Accepted, 2014,
  fix version future). It says the reverse goes to numeric tones, "currently
  not working and I have not yet figured out why", and gives no diagnosis.
  ICU-1048 (2001), which designed `::` blocks in rules, states the UTS #35
  inverse, but its only example is symmetric.

- **The filter of a `::` transform also applies to the `::` transforms that
  follow it directly.** ICU makes consecutive `::` transforms one element of
  the compound, with the filter of the first written before all of them:
  `Han-Spacedhan` (`:: [set] nfkc ; :: fullwidth-halfwidth ;`, then its rules)
  has the elements `[set] nfkc;fullwidth-halfwidth` and `%Pass`, so
  fullwidth-halfwidth applies only to the characters of the set. U+3000 is not
  in it: `乏 U+3000 乬` and `a U+3000 b` keep U+3000 in ICU, while xlit, which
  applies the filter to `nfkc` only, gives U+0020. (The same with `::[x] Null ;
  ::fullwidth-halfwidth ;`, which leaves `．` U+FF0E unchanged in ICU, while with
  `[x．]`, a filter that has it, it converts it.)

  **Which rules** (minimal rules through `createFromRules`, on `a。，b`):

  ```
  rules                                     ICU     per the rules (xlit)
  :: [a] Null ; :: Any-Upper ;              A。，b   A。，B
  :: [a] Null ; :: Null ; :: Any-Upper ;    A。，b   A。，B
  :: [a] Any-Upper ; :: Any-Upper ;         A。，b   A。，B
  x > y ; :: [a] Null ; :: Any-Upper ;      A。，b   A。，B
  :: Null ; :: [a] Null ; :: Any-Upper ;    A。，B   A。，B
  :: [b] ; :: [a] Null ; :: Any-Upper ;     a。，B   a。，B
  :: [a] Null ; b > Z ;                     a。，Z   a。，Z
  :: [。] nfkc ; :: fullwidth-halfwidth ;   a｡，b   a｡,b
  ```

  So the filter carries to the rest of a block of `::` transforms when the
  filtered transform is the first of its block (at the start of the rules or
  after a rule set), and not when it follows another `::` transform of the
  block; a global filter before it prevents it; and the rule sets after the
  block are not affected. `uconv -x '[a] Null; Any-Upper'` gives the same
  `A。，b`: in ICU's compound IDs a filter at the start, followed by `;`, is
  the filter of the whole compound (what ICU calls its global filter), so the
  block's ID, written with the first transform's filter in front, reads as
  filtered as a whole. In ICU4C's `TransliteratorIDParser::parseCompoundID`
  (`tridpars.cpp`, lines 373 to 387), a filter at the start of the ID is parsed
  as the compound's filter; when no `;` follows it (`[a] Null;Any-Upper`: the
  filter of the first element, not a filter of its own), the parser backs up
  to read it again as that element's filter, but keeps it as the compound's
  filter too: the assignment `globalFilter = filter` is not in an `else` of
  that test. ICU4J's
  `TransliteratorIDParser.parseCompoundID` (lines 355 to 366) has the same
  code, and ICU4J gives the same output as ICU4C on Han-Spacedhan and the
  transforms invoking it (297 lines of the comparison differ from xlit for
  each of Han-Latin/Names, Hani-Latn, Hant-Latn and Han-Spacedhan, 86 for
  Jpan-Latn, in both).

  **CLDR.** In both directions, `Han-Spacedhan.xml` is the only CLDR file with
  a block of `::` transforms that begins with a filtered transform. Its
  `fullwidth-halfwidth` then applies only to its NFKC set (CJK punctuation,
  the ideographs and Han), so the fullwidth forms of ASCII stay as they are
  in ICU, while xlit makes them ASCII, as the rules say:

  ```
  input                  ICU (createFromRules, and uconv -x Han-Spacedhan)   xlit
  a，i（u）e！１ U+3000 o：  a， i （u） e！１ U+3000 o：                       a, i (u) e!1 o:
  ```

  `Fullwidth-Halfwidth` alone converts them in ICU too (`uconv -x
  Fullwidth-Halfwidth`). Han-Spacedhan is invoked by Hani-Latn (Han-Latin),
  Hant-Latn, Han-Latin/Names and Jpan-Latn: on the first 2,000 lines of the
  Japanese Wikibooks text of the performance survey ([xlit.md](xlit.md) §10),
  Jpan-Latn's output differs from ICU's on 405, all at fullwidth punctuation,
  digits or U+3000 (`，（）！：１`). Hira-Latn and Kana-Latn, its other steps,
  agree with ICU on them. No CLDR test file has such characters.

- **Any-Title is not applied at word boundaries.** UTS #35 defines Any-Title
  as one of the "full case transformations, defined by [Unicode] Chapter 3",
  and Chapter 3 (Unicode 18.0, §3.13.2, R3) defines `toTitlecase(X)` by the
  word boundaries of UAX #29: "Find the word boundaries in X according to
  Unicode Standard Annex #29 … For each word boundary, find the first cased
  character F following the word boundary. If F exists, map F to
  Titlecase_Mapping(F); then map all characters C between F and the following
  word boundary to Lowercase_Mapping(C)." xlit does that. ICU (ICU4C and ICU4J, with the
  same output) decides differently around characters that are not letters: a
  letter after a case-ignorable character (an apostrophe, U+FEFF) is
  lowercased, as continuing a word, even where UAX #29 has a word boundary
  before it (an apostrophe after a space, U+FEFF at the start of the text);
  and a letter after a digit or `_` begins a new word, where UAX #29 has no
  boundary (both are word characters). Where both have the word continue, as
  in `a.b` and `c:d`, they agree (`A.b C:d`):

  ```
  input                          ICU                            xlit
  FROM THE 'LONDON TIMES'        From The 'london Times'        From The 'London Times'
  U+FEFF The Project             U+FEFF the Project             U+FEFF The Project
  A._Einstein:_Kommentare_und    A._Einstein:_Kommentare_Und    A._Einstein:_Kommentare_und
  word2word a4paper x_n          Word2Word A4Paper X_N          Word2word A4paper X_n
  ```

  On the comparison, Any-Title differs on 11 lines and nl-Title (Dutch
  titlecasing: Any-Title, then a fix-up of `Ij` to `IJ`) on 16; on every one
  of them the outputs differ only in the case of letters, and on those
  examined, as above. `nl-Title.xml` assumes ICU's notion of a word: its rule fixes up "Ij
  at the beginning of a 'word' (per Any-Title, not UAX #29)". Whether Any-Title
  is meant to follow UAX #29, as UTS #35's reference to Chapter 3 says, or
  ICU's behavior, is a question for CLDR (see also "Flaws in documentation").

- **ICU4J and ICU4C segment Thai text differently.** Thai-Latn invokes
  Any-BreakInternal, which inserts a space at the word boundaries of ICU's
  dictionary-based break iterator. ICU4J's iterator finds more boundaries
  than ICU4C's within some words, so on 4 lines of the comparison ICU4J's
  output has an extra space: `ฟราย` gives `f rāy` (ICU4C `frāy`),
  `ออฟฟิศ.อ็อก` gives `…ṣ̄.x̆ xk` (ICU4C `…ṣ̄.x̆xk`).

  The cause (2026-12-03, from ICU's sources, confirmed by the reference
  model `QA/thai_break_ref.py`, which reproduces each on 54,000 lines):
  - ICU4J's `ThaiBreakEngine` divides a run of 4 Thai characters
    (`rangeEnd - rangeStart < THAI_MIN_WORD_SPAN`), where ICU4C's needs 5
    (it moves 4 characters and requires to be still before the end). `ฟราย`
    and the `อ็อก` after the full stop are runs of 4.
  - ICU4J's `BreakTransliterator` gives its break iterator only the filtered
    run (`ReplaceableCharacterIterator(text, start, limit)`), so the start
    of each run is a boundary. A space then follows any letter before Thai:
    `abc·ภาษา`. ICU4C's sees the whole text, where a letter joins the Thai
    after it: `abcภาษา`.

  Also, uconv 77.1 omits the boundary after some CJK dictionary words
  (`かなภาษา`, `かなabc`), which ICU4C 78's break iterator and transliterator
  have (`かな·ภาษา`); whether ICU 77 or uconv's use of the transliterator
  is the cause has not been determined.

  xlit (2026-12-03) applies Any-BreakInternal within Thai-Latn's filter by
  its own kernels (kernel.unicode.thai, [xlit.md](xlit.md) §8), with
  ICU4C's results.

- **After an escape that completes a surrogate pair, ICU skips the next
  escape.** Hex-Any/Java, Hex-Any/C and Hex-Any decode `\uXXXX` to a UTF-16
  code unit, and a high surrogate decoded right before a low one makes one
  character with it. When the escape of the low surrogate is followed at once
  by another escape, ICU leaves that escape as text and goes on decoding from
  the one after it. ICU4C (ICU4CRun, and `uconv`) and ICU4J do the
  same. A supplementary character decoded from a single escape (`\U0001F600`,
  `\x{1F600}`, `U+1F600`, `&#x1F600;`, `&#128512;`) does not trigger it, nor
  does a character other than an escape after the pair. xlit decodes every
  escape, in both modes:

  ```
  input (Hex-Any/Java)                         ICU4C, ICU4J, uconv      xlit
  \uD83D\uDE00\u0062\u0063                     😀\u0062c                 😀bc
  a\uD83D\uDE00\u0020b                         a😀\u0020b                a😀 b
  \u0061\uD800\uDC00\u0062\u0063\u0064         a𐀀\u0062cd               a𐀀bcd
  \uD83D\uDE00x\u0062                          😀xb                      😀xb
  \U0001F600\u0062\u0063 (Hex-Any/C)           😀bc                      😀bc
  ```

  Two pairs in a row, `a\uD83D\uDE00\uD83D\uDE00\u0062`: ICU leaves the second
  `\uD83D` as text and decodes `\uDE00` alone, an isolated surrogate. Through
  ICU4CRun the output is `a😀\uD83D` U+FFFD `b`;
  `uconv` stops at the U+DE00 ("Illegal character found"), after `a😀\uD83D`;
  ICU4JRun's UTF-8 writer throws `MalformedInputException` there. xlit gives
  `a😀😀b`.

  Any-Hex/Java writes every character as an escape and a supplementary
  character as a pair of them, so in ICU, Hex-Any/Java (or Hex-Any) after
  Any-Hex/Java does not give back the text wherever a supplementary character
  is followed by another character. On 1,500 lines of the mixed-script corpus
  escaped by Any-Hex/Java, the two places where xlit's Hex-Any/Java and Hex-Any
  differ from ICU's are such escapes (`\u0020` after 😀 and after 𐍈). Observed
  2026-12-02 with ICU4C 78.3 (`uconv`) and 79.1 (ICU4CRun), and ICU4J 78.3
  (Hex-Any/Java by name); the cause has not been traced in ICU's sources.

- **ICU writes two of the code point labels of Any-Name differently from the
  Unicode Standard.** Any-Name writes a character without a name as the code
  point label of the Unicode Standard (§4.8.2): `<control-0085>`,
  `<noncharacter-FDD0>`, `<private-use-E000>`, `<reserved-0378>`. xlit does;
  ICU (ICU4C 78.3 and 79.1, ICU4J 78.3) writes the labels of private-use and
  unassigned code points as `<private use area-E000>` and `<unassigned-0378>`
  (the control and noncharacter labels agree):

  ```
  character   xlit                              ICU
  U+0085      \N{<control-0085>}               \N{<control-0085>}
  U+FDD0      \N{<noncharacter-FDD0>}          \N{<noncharacter-FDD0>}
  U+E000      \N{<private-use-E000>}           \N{<private use area-E000>}
  U+F0000     \N{<private-use-F0000>}          \N{<private use area-F0000>}
  U+0378      \N{<reserved-0378>}              \N{<unassigned-0378>}
  U+E0080     \N{<reserved-E0080>}             \N{<unassigned-E0080>}
  ```

  The names also follow the Unicode version of each: xlit's tables are
  Unicode 18.0, ICU 79.1's too, ICU 78.3's (and ICU4J 78.3's) 17.0, in which
  the 762 characters new in 18.0 are unassigned: U+0558 is
  `\N{MODIFIER LETTER ARMENIAN SMALL EH}` in xlit and ICU 79.1,
  `\N{<unassigned-0558>}` in ICU 78.3. On the 20 MB mixed-script corpus of
  the xlit/ICU survey (7,044 distinct characters, none new in 18.0), Any-Name
  differs from ICU 78.3 on 67 lines, all for the labels of 7 private-use
  characters (U+F02D, U+F04A, U+F076, U+F0D7, U+F0D8, U+F0EF, U+100084).
  Name-Any, the inverse, is not covered here.

- **A literal result places the cursor differently on its first application.**
  ICU's `StringReplacer` starts each rule as "complex" and builds the result
  piece by piece, recording the cursor before the literal text accumulated
  since the last reference to a capture. For a result with references (or
  function calls), the cursor goes after the last reference before `|`, or at
  the start of the result, and everything after it is revisited (`X → A | $1`
  revisits `A $1`), on every application. For a literal result, this happens
  only on the rule's first application in the life of the transliterator: with

  ```
  ca → PQR | X ;
  RX → Z ;
  ```

  `ca ca ca` gives `PQZ PQRX PQRX` (ICU 78.3, `createFromRules`): the first
  application revisits `PQRX`, so `RX → Z` applies, and the later ones revisit
  only `X`. xlit always places the cursor at `|` (`PQRX PQRX PQRX`). When
  comparing revisit rules with ICU, warm the transliterator up: apply it once
  and compare the second result.

- **An insertion rule that can match its own output inserts an arbitrary number
  of times.** With `[^.$] { } X → Y ;`, the text inserted before `X` lets the
  rule match again at the same position, and ICU 78.3 and 79.1 insert
  repeatedly, but not without bound and not a fixed number of times: `aX` gives
  32 `Y`, `aaX` 47, `aXbX` 64 (32 before each `X`), `X` none. UTS #35 does not
  say what such a rule means. xlit rejects it ("its text may let an insertion
  rule match again", `--plan`): a transform with such a rule is not
  implementable.

- **In ICU4C, a copy of a transliterator made from rules keeps stale segment
  positions.** A copy (`clone()`) of a `RuleBasedTransliterator` made by
  `createFromRules` resets the wrong segment matchers before each match, so a
  segment matched in a before context keeps the first position it ever
  matched, and `$n` copies whatever text is at that position now. With the
  rules of `Latin-Katakana.xml` in the backward direction (Katakana-Latin), on
  `ルヽタヽ`:

  ```
  createFromRules(…, UTRANS_REVERSE)           rurutata
  the same, clone()                            rurutaru
  ```

  The iteration-mark rules (see "Kana-Latn's iteration-mark rules copy the
  wrong letters", below) have their segment in the before context:
  `$1 ← ($consonant y* $vowel) {ヽ$voice? ;` recorded `ru` at the start of
  the text, and the second ヽ copies the text there again.

  *Cause* (ICU 79.1, `icu4c/source/i18n`). The copy constructor of
  `RuleBasedTransliterator` (`rbt.cpp`) copies the rule data only when the
  transliterator owns it, as one made by `createFromRules` does. ICU's own
  transliterators share their data and are not affected. The copied data
  (`rbt_data.cpp`) clones the variables, among them each segment's
  `StringMatcher`. But the copied rule (`TransliterationRule`'s copy
  constructor, `rbt_rule.cpp`) copies its `segments` array of pointers as it
  is, so the array still points at the original's matchers. `matchAndReplace`
  resets those matchers before each match ("Reset segment match data"), so
  the matchers the copy uses are never reset. A segment matched backward, in
  a before context, records its position only while it has none
  (`strmatch.cpp`: "only if a prior match does not exist -- we want the
  rightmost match"), so it keeps its first position for the life of the copy.
  A segment matched forward records each new match, but keeps a stale
  position when a match does not reach it.

  *Where copies are made.* `registerInstance` registers a prototype, and
  every use of the ID gets a copy: `createInstance`, and each `::` rule
  naming the ID. ICU4CRun registers the
  transforms that a transform's rules invoke in this way, made from the rules
  of the source tree, as ICU4JRun does. So Hira-Latn
  (`:: NFD ; :: Hiragana-Katakana ; :: Katakana-Latin ; :: NFC ;`) uses a copy
  of Katakana-Latin:

  ```
  input             ICU4C (ICU4CRun)           uconv, ICU4J, xlit
  るゝ、たゝ        ruru、taru                 ruru、tata
  るゝたゞ          rurutadu                   rurutada
  るゝ、はゞ        ruru、haru                 ruru、haha
  かゝ、たゞ        kaka、tada                 kaka、tada
  ```

  In the last row, the stale position happens to hold `a`. The failed attempt
  of `d $1 ← t (y* $vowel) {ヽ$voice ;` on `ru` recorded the `u` that the
  second row copies. Once Katakana-Latin is registered in this way, ICU's own
  `Hira-Latn` (`createInstance`) gives the same wrong outputs. Katakana-Latin
  used directly (Kana-Latn through ICU4CRun, a transliterator that is not
  a copy) is correct, and so are uconv, which uses ICU's own data, and ICU4J
  through `tools/ldml/ICU4JRun.java`, which registers the invoked transforms
  in the same way. In the xlit/uconv comparison of 2026-12-12 (20 MB inputs,
  `QA/xlit/TestData/corpora`), ICU4C differs from ICU4J on 18 lines of
  `nat-ja.txt` (the first is line 15665: `…生るゝならひ、たゞ水の泡にぞ似りける。`,
  `tadu` for `tada`), in Hira-Latn and in Jpan-Latn through it. ICU4J 78.3
  showed the same 18 lines.

  *Consequence.* With the invoked transforms registered (as ICU4CRun
  registers them), ICU4C is not a reference for a
  transform whose rules invoke, with `::`, a transform made from rules with a
  segment in a before context or a segment that a match can skip. A fix in
  ICU is for the copied rule to point at the copied matchers. A workaround in
  a runner would have to avoid copies of the registered transforms. A factory
  (`registerFactory`) that makes each transform from its rules on demand hung
  in a test, probably because it runs while ICU's registry is locked.
  *Not reported to ICU yet* (2026-12-12).

## uconv

Observed with `uconv v2.1`, ICU 78.3 and 79.1. The fix of ICU-22413
(`getChunkLimit` testing for U+2028 and U+2029 only) removes the first issue
below, not the second; [xlit-ICU-comparison.md](xlit-ICU-comparison.md)
compares xlit with a uconv of ICU 79.1 with that fix.

- **`uconv -x` transliterates the text in pieces, cut after many characters that
  are not line ends.** `uconv` does not apply the transliterator to the input as
  one text. It cuts the text into pieces at what it takes to be line ends, and
  transliterates each piece separately, so no rule can match, and no context can
  see, across a cut. The cut is made by the `uconv` tool, not by ICU's
  transliterators: its `getChunkLimit` (`icu4c/source/extra/uconv/uconv.cpp`)
  collects input up to an end of paragraph, the end included, and passes that
  chunk to `transliterate`. Its test for an end of paragraph is too loose.
  Besides CR, LF (a CR LF is one end) and U+0085 (but not VT or FF), it takes
  every UTF-16 code unit `c` with `(c & 0x2028) == 0x2028`, a test meant for
  U+2028 and U+2029. That holds for one BMP code point in eight: those of
  U+2000–3FFF, 6000–7FFF, A000–BFFF and E000–FFFF whose low byte is 28–2F,
  38–3F, 68–6F, 78–7F, A8–AF, B8–BF, E8–EF or F8–FF. Among them:

  - the ideographic tone marks and many common hiragana and katakana (と, な,
    エ, カ, ラ, ー, ヽ, …);
  - CJK ideographs of U+6000–7FFF (一 in eight of them);
  - the bidirectional formatting controls, some punctuation, and currency signs
    (€ U+20AC, ₨ U+20A8, …);
  - fullwidth letters and other forms of U+FF00–FFFF (Ｈ U+FF28, …).

  A supplementary character is never cut after (no surrogate has the bits). A
  rule anchored at the start of each piece shows the cuts: with
  `uconv -x ":: [\u0000-\U0010FFFF] ; ^ (.) → '<' \$1 ;"`, the text
  `x a U+302B U+0300 b` becomes `<x a U+302B <U+0300 b`.

  **Example: Any-NFC on `QA/Normalization/FCC`.** `uconv -x Any-NFC` and
  `xlit Any-NFC` differ on 2 of the 19,965 lines (18393 and 18394):

  ```
  input   0061 1D16D 05AE 302B 0300 0062     (and with 05AE and 302B swapped)
  uconv   0061 1D16D 05AE 302B 0300 0062     unchanged
  xlit   00E0 1D16D 05AE 302B 0062          a + U+0300 composed to à
  ```

  The combining classes of the marks are 226, 228, 228 and 230. No mark between
  `a` and U+0300 has class 0 or a class of 230 or more, so U+0300 is not blocked
  and composes with `a`: xlit is correct. ICU agrees when called directly:
  `Normalizer2::getNFCInstance()->normalize()`, and the Any-NFC transliterator
  applied to the whole text (also incrementally, then finished), give
  `00E0 1D16D 05AE 302B 0062`. Only `uconv` does not compose, because it cuts
  the text after U+302B and normalizes `a U+302B` and `U+0300 b` separately.

  **Consequences.**

  - Expected output made with `uconv` for text containing these characters may
    be wrong wherever a rule's match or context, or a normalization, spans them.
  - For text with kana, CJK ideographs, fullwidth forms or the other
    characters above, compare against ICU's API on the whole text (for example
    `Transliterator::createInstance` or `createFromRules`, then `transliterate`),
    not `uconv`.

- **`uconv -x` does not transliterate each line as a text of its own.** It
  transliterates the input a line at a time (as above), but each line's text
  includes its line feed. So the start of a line is the start of a text, but
  its end is not the end of a text. On the three lines `xa`, `b`, `ab` (no
  final line feed):

  ```
  rules                    uconv          each line as a text (xlit --lines, ICU per line)
  [$] { a > Y ;            xa  b  Yb      xa  b  Yb
  [a\u000A] { b > X ;      xa  b  aX      xa  b  aX
  b } [$] > X ;            xa  b  aX      xa  X  aX
  b } \u000A > Z ;         xa  Z  ab      xa  b  ab
  ```

  The first two rows agree (a line's start is a text's start: the `b` after
  the line feed is not changed); in the last two, `uconv` sees the line feed
  after the `b` of the second line, and the end of the text only on the last
  line.

  A rule that looks at the end of a text, or at a line feed after it, applies
  differently from the CLDR test data, which take each line as a text without
  its line feed (as `xlit --lines` does).

  **Example: my-my_FONIPA.** Under `uconv -x my-my_FONIPA`, 57 of the 1,228
  lines of `my-fonipa-t-my.txt` lose a word-final inherent vowel at the end of
  the line: `က` gives `k` (expected `ka̰`), `ကုလသမဂ္ဂ` gives `kṵ.lə.θə.mɛʔ.ɡ`
  (expected `kṵ.lə.θə.mɛʔ.ɡa̰`). The same happens with the checkout's rule text
  given to `-x`, and not on a last line without a line feed (`က` alone gives
  `ka̰`). ICU's API applied to each line without its line feed (ICU4CRun in
  lines mode, ICU 79.1) gives the expected output on all of them.

  **Consequence.** `uconv` cannot serve as the per-line reference for rules
  sensitive to the end of a text; ICU's API applied to each line (ICU4CRun or
  ICU4JRun in lines mode) can.

- **`uconv -x Any-NFD` does not always put marks in canonical order.** On runs
  of several combining marks, uconv 77.1 leaves some marks out of order: for
  `a U+302E U+059A U+0316` it gives `0061 302E 0316 059A` (NFD is
  `0061 0316 059A 302E`), and for `U+212B U+0323` `0041 030A 0323` (NFD is
  `0041 0323 030A`); 73 lines of `QA/Normalization/NF-source` differ, also with
  `-x Any-FCD`. ICU's normalization is correct through its API (`Normalizer2`,
  and the transliterators of `Transliterator::createInstance`, as ICU4CRun
  uses them), which give exactly `QA/Normalization/NFD`
  and `NFC`, as xlit and Python's `unicodedata` do. So the difference is in
  uconv: compare normalization with ICU through its API.

## CLDR

Observed with the CLDR checkout at `~/cldr` (`common/transforms` and
`common/testData/transforms`), 2026-11-21. Each test file has one case per
line: the input, a tab, and the expected output, the input taken as a text of
its own. Each item ends with the CLDR tickets and pull requests about it,
found in CLDR's Jira and unicode-org/cldr on 2026-12-13 ("none": no ticket
found).

- **Test files named by IDs their transforms do not declare.** Six test files
  are named by IDs that no transform file declares as an alias, so ICU
  (`uconv -x`: `U_INVALID_ID`) does not find their transforms by the file
  names (nor did xlit before 2026-11-21, see below):

  ```
  test file                                         transform (as declared)
  byn-Latn-t-byn-ethi-m0-tekie-alibekit             byn-Latn-t-byn-ethi-m0-tekieali, Ethiopic-Latin/Tekie_Alibekit
  d0-morse-t-am-Ethi                                am-Ethi-t-d0-morse, am_Ethi-d0_Morse
  und-Latn-t-und-ethi-m0-beta-metsehaf              und-Latn-t-und-ethi-m0-betamets, Ethiopic-Latin/Beta_Metsehaf
  und-Latn-t-und-ethi-m0-beta-metsehaf-geminate     und-Latn-t-und-ethi-m0-betamets-geminate, Ethiopic-Latin/BetaMetsehaf_Geminate
  und-Latn-t-und-ethi-m0-ies-jes-1964               und-Latn-t-und-ethi-m0-iesjes-1964, Ethiopic-Latin/IES_JES_1964
  und-Latn-t-und-ethi-m0-ies-jes-1964-geminate      und-Latn-t-und-ethi-m0-iesjes-1964-geminate, Ethiopic-Latin/IES_JES_1964_Geminate
  ```

  Applied by their declared names, all six give the expected output on every
  case, in `uconv`, ICU4C and xlit. (The upstream repository has
  the test files under the same names: checked for the byn and Morse files.)

  **The names as BCP 47 transform IDs.** A BCP 47 transform ID (RFC 6497, as
  UTS #35 Part 2 uses it) is the tag of the result, `-t-`, the tag of the
  source, then fields: `m0` the mechanism (a variant), `d0` and `s0` a
  destination or source that is not a language, in which case the main tag is
  the language of the text itself (`und-t-d0-publish` for Any-Publishing).
  Script codes are lowercase in the extension. CLDR registers the field values
  (`common/bcp47/transform.xml` for `m0`, `transform-destination.xml` for `d0`
  and `s0`; not in every checkout), some with aliases.

  - The four Ethiopic `m0` names spell a registered value by its registered
    alias, where the transform files declare the registered name: `tekieali`
    (alias `tekie-alibekit`), `betamets` (alias `beta-metsehaf`), `iesjes`
    (alias `ies-jes`). They are valid but not canonical. ICU does not map the
    aliases to the names. The subtags `geminate` and `1964` are not registered
    at all, in the test file names or in the transforms' declared IDs (nor in
    `am-Ethi-t-am-ethi-m0-geminate`).
  - `d0-morse-t-am-Ethi` is not well formed: a tag begins with a language
    subtag, and the `d0` field belongs after `-t-`; the halves seem swapped by
    analogy with "result-t-source". It also has `Ethi` in title case within
    the extension. `morse` is registered for `d0` and `s0`. The transform
    file's IDs are right: `am-Ethi-t-d0-morse` (Amharic text to Morse, forward)
    and `am-Ethi-t-s0-morse` (Amharic text from Morse, backward).

  ICU does not find `ka-Latn-t-ka-m0-bgn-2009` and `my-fonipa-t-my` either,
  although their transform files declare them as aliases and both are well
  formed (`bgn` is a registered `m0` value, `2009` is not; `fonipa` is a
  registered variant of the main tag): ICU apparently does not register every
  BCP 47 alias of a transform file (not checked in ICU's source).

  **xlit** (2026-11-21) finds a BCP 47 transform ID not found as it is with
  its field values canonical, the registered aliases replaced by their names
  (`ldml::TransformRegistry::lookup`), and reads a name with a `d0` or `s0`
  field before `-t-` as the tag with the field after it. So all eight test
  files are found by their names.

  *Tickets* (2026-12-13): none for the test file names.
  [CLDR-15351](https://unicode-org.atlassian.net/browse/CLDR-15351) (done,
  CLDR 42) renamed Ethiopic transform files;
  [CLDR-15191](https://unicode-org.atlassian.net/browse/CLDR-15191) (accepted,
  open, with
  [unicode-org/cldr#2271](https://github.com/unicode-org/cldr/pull/2271) open)
  concerns the Morse IDs `d0-morse` and `s0-morse`;
  [CLDR-15217](https://unicode-org.atlassian.net/browse/CLDR-15217) (accepted,
  open), item 3, asks for the variant values in file names to be checked
  against `common/bcp47/transform.xml`.

- **`ka-Latn-t-ka-m0-bgn-2009.txt` expects U+02BC where the rules write
  U+2019.** 215 of its 682 cases differ from the output of
  `Georgian-Latin-BGN.xml`, all by one character: the test data have the
  modifier letter apostrophe `ʼ` (U+02BC) for the ejective consonants, and the
  rules write the right single quotation mark `’` (U+2019; the file has no
  U+02BC). For example `ყოველ`: expected `qʼovel`, `uconv`, ICU4C and
  xlit all give `q’ovel`. The test data or the rules need changing.
  *Fixed locally* (2026-11-21, `6868d41bf`): the test file in
  `third_party/cldr` now expects U+2019, as the rules, ICU and xlit give
  (`git diff cldr-upstream -- third_party/cldr`).

  *Tickets* (2026-12-13): none before
  [CLDR-19960](https://unicode-org.atlassian.net/browse/CLDR-19960) (filed
  2026-12-13), with the corrected test data as
  [unicode-org/cldr#6322](https://github.com/unicode-org/cldr/pull/6322). The
  rules and the test data came in the same commit (`27ebd8bc4`,
  [CLDR-10196](https://unicode-org.atlassian.net/browse/CLDR-10196), 2017),
  already disagreeing. U+2019 is what the BGN/PCGN 2009 document writes in its
  text (`P’ant’nari`; its note 1 says only "an apostrophe"), what CLDR-10196
  lists (`t’`, `q’`), and what all 16 CLDR BGN transforms that write an
  apostrophe use (none uses U+02BC).

- **`my-fonipa-t-my.txt` has two expected outputs with a trailing space.**
  `နန်းယွန်းမြို့` expects `náɴ.jʊ́ɴ.mjo̰ ` and `မင်းဘူးမြို့` expects
  `mɪ́ɴ.bú.mjo̰ `; `my-my_FONIPA.xml` gives `náɴ.jʊ́ɴ.mjo̰` and `mɪ́ɴ.bú.mjo̰`
  (ICU4C and xlit agree; `uconv` too, apart from the issue above).
  The space is presumably an artifact of the test file.
  *Fixed locally* (2026-11-21, `2cc3c72b9`): the two expected results in
  `third_party/cldr` no longer end with a space.

  *Tickets* (2026-12-13): none.
  [CLDR-9175](https://unicode-org.atlassian.net/browse/CLDR-9175) (done)
  reported the same trailing space after `.mjo̰` in the IPA of Burmese town
  names, and was closed because "the space was already in my input data": the
  two test cases seem to keep that input's spaces.

- **Greek_Latin_UNGEGN's υ rules capture only the last combining mark**
  ([issue #5](https://github.com/prof-emeritus-robc/parabix-devel/issues/5)).
  Four rules put the repetition outside the segment:
  `$fmaker { υ ( $shiftForwardVowels )* } $softener → $1 v $under ;`, the
  same with `→ $1 f $under`, and their backward rules
  `υ $1 ← ( $shiftForwardVowels )* v $under ;` and `… f $under`. A segment
  within a repetition captures only its last repetition, so where `υ` after
  `a`, `e` or `i` has two or more combining marks (NFD polytonic text), the
  marks are all consumed but only the last is written. `uconv` (ICU 77.1,
  its built-in, upstream rules) shows the loss in both directions
  (2026-12-02):

  ```
  Greek-Latin/UNGEGN    input                upstream rules (uconv)   corrected rules (xlit, ICU4C)
                        a υ U+0314 U+0342 α  a U+0342 v̱ a             a U+0314 U+0342 v̱ a
                        a υ U+0314 U+0342 τ  a U+0342 f̱ t             a U+0314 U+0342 f̱ t
                        e υ U+0313 U+0301 U+0342 δ   e U+0342 v̱ d     e U+0313 U+0301 U+0342 v̱ d
  Latin-Greek/UNGEGN    a U+0314 U+0342 v̱ a  α ῦ α (U+1FE6)          α ὗ α (U+1F57)
  ```

  With one mark or none the two forms agree, and a diaeresis is not moved
  (`$shiftForwardVowels` excludes it). `ldml_trules` rejects the four rules
  ("references a segment within a repetition, which captures only its last
  repetition"); they are the only rules of `common/transforms` with this
  form. The fix moves the quantifier into the segment,
  `( $shiftForwardVowels* )`. *Fixed locally* (2026-11-21, `b2a20edcc`): the
  four rules in `third_party/cldr` so corrected; xlit and ICU4C (same
  rules) give the corrected outputs above. `ldml_trules` keeps
  rejecting the pattern rather than reproducing ICU's last-repetition
  capture.

  *Tickets* (2026-12-13): none before
  [CLDR-19959](https://unicode-org.atlassian.net/browse/CLDR-19959) (filed
  2026-12-13, status New), with the four corrected rules as
  [unicode-org/cldr#6320](https://github.com/unicode-org/cldr/pull/6320).

- **ug-Latin's separator rule matches the empty text, and its `$space`
  context is optional**
  ([issue #6](https://github.com/prof-emeritus-robc/parabix-devel/issues/6)).
  `[:Separator:]* → ' ' ;` has no context and matches the empty text, so it
  inserts a space at every position, again and again. ICU stops it only by
  its loop limit (16 times the length of the text) and then leaves the rest
  of the text unconverted: on a five-line text of 43 characters (line ends
  included), ICU4C (upstream rules) writes 771 spaces and converts nothing.
  `uconv -x ug-Latin` does not use these rules (it gives `ỷạ` for `ئا`; ICU's
  built-in data seem not to include this provisional transform), so it shows
  neither problem. In the backward direction, `$space = [:Separator:]*` is
  the before context of the hamza rules `ئا ← $space { [aA] ;` …, which so
  match before every vowel not taken by a longer rule: ICU gives `bala →
  بئالئا`, `bir alma → بئىر ئالمئا`. The rules after them for vowels after a
  vowel, and the plain vowel rules, never apply to these vowels.

  The intent is one space for a run of separators, and the hamza on a vowel
  at the start of a word. `$space = [:Separator:]+` loses the hamza at the
  start of the text (`alma bala → الما بالا`), and a separator or the text
  boundary, at the start of a line (LF is not a separator). A non-letter or
  the text boundary keeps it in all these places, and after punctuation
  (`(alma) → (ئالما)`). In a set, ICU accepts the text boundary `$` only as
  the last character (`[$[:Separator:]]` is `U_MALFORMED_SET`):

  ```
  -[:Separator:]* → ' ';
  -$space = [:Separator:]*;
  +[:Separator:]+ → ' ';
  +$space = [[^[:L:][:M:]]$];
  ```

  `ldml_trules` rejects the upstream rule ("matches the empty text without
  contexts, indefinitely"). *Fixed locally* (2026-11-21, `12cb62479`, with
  `+` for both; 2026-12-02, `7b9a255b6` and `d87a6e740`, `$space` as
  `[$[^[:L:][:M:]]]`, which ICU cannot build; `24d79ee77`, as above; with the
  fixes of the next item): xlit and ICU4C (same rules) give `alma bala →
  ئالما بالا`, `bir alma → بىر ئالما`, `bala → بالا`, and in the forward
  direction `بىر  ئالما` (two spaces) `→ bir alma` with one space.

  *Tickets* (2026-12-13):
  [CLDR-7816](https://unicode-org.atlassian.net/browse/CLDR-7816) (done, CLDR
  26) is this bug as ICU's tests met it in 2014 (`TestIncrementalProgress`:
  "No Progress, ug-Latin"); it was closed by disabling the test and moving
  ug-Latin.xml to `seed/transforms`.
  [CLDR-7061](https://unicode-org.atlassian.net/browse/CLDR-7061) ("Uyghur:
  Transliterator", accepted, open) is the task of bringing ug-Latin to a
  working state.
  [CLDR-19206](https://unicode-org.atlassian.net/browse/CLDR-19206) (done,
  CLDR 49) converted the file to the current format. The fixes of this item
  and the next are
  [unicode-org/cldr#6321](https://github.com/unicode-org/cldr/pull/6321)
  (2026-12-13, under
  [CLDR-7061](https://unicode-org.atlassian.net/browse/CLDR-7061), with the
  evidence in a comment on the ticket).

- **ug-Latin's rules are written in NFC but run on NFD text, and its hamza
  rules after a vowel never apply** (found with issue #6, 2026-12-02; ICU4C,
  upstream rules apart from the fixes of the item above). Both
  directions start with NFD: `:: NFD (NFC) ;` at the top in the forward
  direction, `::NFC (NFD) ;` at the end in the backward direction. But the
  rules write their text in NFC:

  - Forward, `ئ → ;` never matches, since NFD makes `ئ` (U+0626) `ي` U+0654:
    `ئالما → yٔalma`, not `alma`. It is the only forward rule so affected.
  - Backward, the 22 rules with `ö ü é Ö Ü É` (and the `$lsuVowels`
    context) never match: `ürümchi → ۇ̈رۇ̈مچى`, not `ئۈرۈمچى`, whether the
    input has `ü` precomposed or not.

  Separately, the backward hamza rules for a vowel after a vowel,
  `ئە ← $lsuVowels { [eE] ;` …, never apply: the text is rewritten in place,
  so a before context is matched against the converted text, where the
  preceding vowel is already Uyghur (ICU and UTS #35 alike):
  `saet → ساەت`, not `سائەت`.

  NFC, not NFD, suits these rules: a rule written with `ئ` or `ü` then
  matches the text in any canonically equivalent form, also with marks
  between the letter and its mark (`ي` U+064E U+0654 is `ئ` U+064E in NFC,
  but stays apart in NFD). No backward rule relies on decomposed marks (the
  only mark, `$disambig` U+0331, follows a comma). The fix:

  ```
  -:: NFD (NFC) ;
  -$lsuVowels = [aAeEoOuUöÖüÜéÉiI’'] ;
  +:: NFC (NFC) ;
  +$lsuVowels = [aAeEoOuUöÖüÜéÉiI’' اەوۇۆۈېى] ;
   …
  -::NFC (NFD) ;
  +::NFC (NFC) ;
  ```

  *Fixed locally* (2026-12-02, `d87a6e740`; for ICU, with `24d79ee77`): in
  both directions, on NFC and NFD input, xlit and ICU4C (same rules) give
  the expected
  output, in NFC (`ئالما → alma`, `ürümchi → ئۈرۈمچى`, `saet → سائەت`), and
  Uyghur text round-trips. Not fixed: the apostrophe inside a word (next
  item).

  *Tickets* (2026-12-13):
  [CLDR-7061](https://unicode-org.atlassian.net/browse/CLDR-7061) (see the
  item above); the mismatch of rules and normalization form in general is
  [CLDR-6691](https://unicode-org.atlassian.net/browse/CLDR-6691) (see "Rules
  written with precomposed letters after `:: NFD ;`" below). The fix is in
  [unicode-org/cldr#6321](https://github.com/unicode-org/cldr/pull/6321).

- **ug-Latin reads every apostrophe as a quotation mark, and drops the hamza
  after a consonant** (2026-12-02; xlit and ICU, local rules with the fixes
  of the two items above). The Latin-script Uyghur alphabet
  uses the apostrophe (`’` U+2019 or `'`) inside a word in two ways: for the
  hamza `ئ` after a consonant (`sen’et` is `سەنئەت`, `mes’ul` is `مەسئۇل`;
  between vowels and at the start of a word the hamza is not written), and
  to break a digraph (`an’ga` is `ئانگا`, not `ئاڭا`; also `s’h`, `n’gh`,
  `ng’h`). The rules handle neither:

  - Backward, `‹ ↔ ’ ;` makes every `’` the quotation mark `‹`, and an ASCII
    `'` is kept: `mu’ellim → مۇ‹ئەللىم`, `sen’et → سەن‹ئەت`, `an’ga →
    ئان‹گا`, `as'hab → ئاس'ھاب`. The hamza itself comes out right, since
    `’` and `'` are in `$lsuVowels`.
  - The eight backward digraph rules (`نگ ← n [’'] { g ;` …) never match:
    their before context is Latin, but the text is rewritten in place, so
    the `n` is already `ن` (as for the hamza rules after a vowel, above).
    They are not needed either: the apostrophe already keeps `n` and `g`
    apart; only the apostrophe itself must go.
  - Forward, `ئ → ;` drops the hamza after a consonant too: `سەنئەت →
    senet`, `مەسئۇل → mesul`, which read back as `سەنەت`, `مەسۇل`. (The
    digraph break is written: `ئانگا → an'ga`.)

  An apostrophe between a letter and a vowel, or between `n`, `s` or `ng`
  and a following `g` or `h`, is part of a word; elsewhere (`‘söz’`,
  `’alma`) it is a quotation mark. Before contexts on the converted text
  tell the cases apart. Three rules and a variable, before `‹ ↔ ’ ;`:

  ```
   › ↔ ‘ ;
  +# apostrophe inside a word: a hamza after a consonant, or a break in a digraph
  +$lsuLatinVowel = [aAeEoOuUöÖüÜéÉiI] ;
  +ئ ← [:L:] { [’'] } $lsuLatinVowel ;
  + ← [سنڭ] { [’'] } [gGhH] ;
  +[[:L:]-$lsuVowels] { ئ → '' ;
   ‹ ↔ ’ ;
   ئ → ;
  ```

  The apostrophe before a vowel becomes `ئ` itself, so the vowel after it
  gets no second hamza (`ئ` is not in `$lsuVowels`). Forward, the hamza after
  a consonant becomes `'`, the apostrophe the rules already write for the
  digraph break.

  *Fixed locally* (2026-12-02, `f9c6ba132`): with these rules, in both directions, on
  NFC and NFD input, xlit and ICU4C give the same, expected
  output on 31 cases, among them `mu’ellim`, `mu'ellim`, `muellim →
  مۇئەللىم`; `sen’et`, `sen'et → سەنئەت`; `MES’UL → مەسئۇل`; `an’ga`,
  `an'ga → ئانگا`; `as'hab → ئاسھاب`; `ming'hesse → مىڭھەسسە`; `‘söz’ →
  ›سۆز‹` and `’alma → ‹ئالما` (unchanged); and forward `سەنئەت → sen'et`,
  `جۈرئەت → jür'et`, `مۇئەللىم → muellim`. The Uyghur forms round-trip, and
  the cases of the two items above are unchanged (46 cases, 184 checks in
  all). One reading is
  lost: a closing quotation mark `’` between a letter and a vowel with no
  space between them is taken as a hamza. The eight digraph rules that never
  match are kept, as upstream has them.

  *Tickets* (2026-12-13): none for the apostrophe;
  [CLDR-7061](https://unicode-org.atlassian.net/browse/CLDR-7061) (see above).
  Left out of #6321; the comment on CLDR-7061 offers these rules as a
  follow-up, once a reader of Uyghur confirms the reading.

- **Rules written with precomposed letters after `:: NFD ;` never apply**
  (2026-12-03; found by `ldml_trules --unreachable-rules`, see
  `ldml::RemoveUnreachableRules`; ICU4C). After
  `:: NFD ;`, a letter with a canonical decomposition (NFD_QC=N) is no longer
  in the text, so a rule whose text or context needs it cannot match, unless
  an earlier rule writes it. 89 rules of 11 transforms are so affected (the
  upstream rules, with the local fixes of the items above):

  ```
  transform                rules  letters the rules need
  Greek-Latin/BGN             36  137 Greek letters with breathings, diaereses, ypogegrammeni (ἀ ἁ ᾳ ϊ ΐ …)
  Latin-Armenian              17  č ē ġ ō š ž ǰ ṙ (and capitals): čʻ → չ, ē → է, ž → ժ, …
  Macedonian-Latin/BGN         8  Ѓ ѓ Ќ ќ
  Uzbek-Latin/BGN              7  Ё ё Й й Ў ў
  Kazakh-Latin/BGN             5  Ё ё Й й
  Kirghiz-Latin/BGN            5  Ё ё Й й
  Turkmen-Latin/BGN            5  Ё ё Й й
  Azerbaijani-Latin/BGN        2  Й й
  Bulgarian-Latin/BGN          2  Й й
  Pashto-Latin/BGN             1  آ
  fa-fa_FONIPA                 1  آ
  ```

  The letters are decomposed instead and their parts converted by the other
  rules; a mark the rules do not convert stays as it is (outside a global
  filter, also when the filter has the letter, as in Bulgarian-Latin/BGN):

  ```
  Bulgarian-Latin/BGN     Никой → Nikoĭ        (й → y: Nikoy)
  Kazakh-Latin/BGN        ё → ë                (ё → yo)
  Macedonian-Latin/BGN    луѓе → luǵe          (ѓ } [ЕИеи] → g: luge)
  Uzbek-Latin/BGN         ўз → ū̆z              (ў → ŭ: ŭz)
  Greek-Latin/BGN         ἀγάπη → a̓gápi        ([ἀἁᾀᾁᾳ] → α, then a: agápi)
  Latin-Armenian          čʻ ē → ծ̌ʻ ե̄          (չ է)
  Pashto-Latin/BGN        آب → ٓb              (آ → $alef ā: the alef is lost, U+0653 stays)
  fa-fa_FONIPA            آزاد → ɒːzɒːd        (آ → ɒː; here the parts' rules give the same)
  ```

  The CLDR test data record ICU's results: every case of the test files
  with these letters (468 lines: bg, kk, ky, mk, tk, uz BGN, el BGN,
  fa-fonipa) expects what ICU gives, `Никой → Nikoĭ` included (in the
  examples the letters are shown composed; ICU's output has the mark as a
  combining character, `i` U+0306). Since no rule
  can match there, xlit leaves these rules out (`--remove-unreachable-rules`,
  default on; same output as with `=0` and as ICU on the test data and on
  each letter, composed and decomposed). The fix would be the rules in NFD
  (`и \u0306 → y`, …), or `:: NFC ;` before rules written in NFC, as for
  ug-Latin above. *Not fixed* locally: the rule files are kept as they are.

  Other unreachable characters are in transforms that a transform invokes
  after its `:: NFD ;` (the Indic `X-InterIndic` rules for `ো ৌ`, nukta
  letters, …): they cannot be left out of the invoked transform, which may
  also be applied by itself or after other steps.

  *Tickets* (2026-12-13):
  [CLDR-6691](https://unicode-org.atlassian.net/browse/CLDR-6691) ("Fix
  mismatch in transliterators vs NFD/NFC", accepted, open) is this issue in
  general, and proposes a test that rules match the normalization form they
  run on. [CLDR-10190](https://unicode-org.atlassian.net/browse/CLDR-10190)
  (done, CLDR 32) fixed one case, Belarusian-Latin/BGN.
  [CLDR-2172](https://unicode-org.atlassian.net/browse/CLDR-2172) (accepted,
  open) is the related problem of marks between a base letter and its accent.

- **Backslash-digit escapes replaced by hexadecimal escapes: a modernization
  of the rules, and a correction of three typos** (2026-12-02). Three rules write a backslash followed by a
  digit, the form of the legacy octal escapes:

  ```
  Gurmukhi-InterIndic.xml:65   ਸ\0a3c→\uE036; # FALLBACK
  Myanmar-Latin.xml:198        \u103C\u1000\103A > yet;
  my-t-my-s0-zawgyi.xml:31     $vowelmedial = [\u102B-\u1030\u1032\1u36\u1037\u103A-\u103F];
  ```

  Tools read these differently. ICU's transform rules read any backslash
  followed by an octal digit as an octal escape of up to three digits,
  counting the first: `\0a3c` is U+0000 followed by `a3c`, `\103A` is `C`
  followed by `A`, and `\1u36` is U+0001 followed by `u36` (and `\0101` is
  U+0008 followed by `1`). PCRE (`grep -P`) reads `\103` as octal (`C`) when
  there are fewer than 103 capture groups and as a back reference otherwise,
  and `[\103]` as `C`; `\1` is always a back reference. icgrep, by design,
  accepts octal only after `\0` (`\0` and up to three more octal digits, or
  `\o{...}`): `\103` is an error (a back reference to no group), `[\103]` the
  set of `1`, `0` and `3`, and `\0101` is `A`. A reading that depends on the
  tool, on the number of captures or on being within a set is a latent
  security problem: the same rule text can match different text in different
  implementations. The octal form is also legacy, and hexadecimal escapes are
  supported everywhere.

  xlit's rule parser (2026-12-02, `6443b79a9`) reads octal as icgrep does,
  only after `\0`, and an escaped digit otherwise stands for itself (`\103` is
  `103`). It so differs from ICU deliberately, for `\103` and for `\0` with
  four digits; the CLDR rules no longer contain either form.

  *Changed locally* (2026-12-02, `c729f841a`): first, the three escapes were
  replaced by hexadecimal escapes, meant to be the characters ICU reads:

  ```
  Gurmukhi-InterIndic.xml:65   ਸ\u0000\u0061\u0033\u0063→\uE036; # FALLBACK
  Myanmar-Latin.xml:198        \u103C\u1000\u0031\u0030\u0033\u0041 > yet;
  my-t-my-s0-zawgyi.xml:31     $vowelmedial = [\u102B-\u1030\u1032\u0031\u0075\u0033\u0036\u1037\u103A-\u103F];
  ```

  Only the first is ICU's reading. The other two encode the literal reading
  of xlit's parser, where ICU reads `ြကCA` and the set U+0001, `u`, `3`,
  `6`. The change was superseded the same day by the correction below.

  *Corrected locally* (2026-12-02, `5d0186324`): the escapes are typos for
  `\u0A3C` (the nukta), `\u103A` (the asat) and `\u1036` (the anusvara), and
  the rules now say what they were meant to:

  ```
  Gurmukhi-InterIndic.xml:65   ਸ\u0A3C→\uE036; # FALLBACK
  Myanmar-Latin.xml:198        \u103C\u1000\u103A > yet;
  my-t-my-s0-zawgyi.xml:31     $vowelmedial = [\u102B-\u1030\u1032\u1036\u1037\u103A-\u103F];
  ```

  - Gurmukhi: Gurmukhi-X runs `::NFD` before Gurmukhi-InterIndic, so the
    rule for the precomposed `ਸ਼` (U+0A36) never applies, and this fallback,
    for `ਸ` and the nukta, is the one meant to. As written it matched
    nothing, and `ਸ਼` became SA and NUKTA: sa with a nukta in Devanagari,
    Bengali, Gujarati, Kannada and Oriya (`ਅਨਿਸ਼ਾ → अनिस़ा`), plain sa in
    Malayalam, Telugu, Tamil, Arabic and Urdu (`അനിസാ`, `انيسا`), losing the
    letter. Now it is sha (`अनिशा`, `അനിശാ`, `انيشا`). This changes 148 of
    the 1,715 cases of each of the eight Indic test files
    (und-{Deva,Beng,Gujr,Knda,Orya,Mlym,Telu,Taml}-t-und-guru), and 132 of
    the 1,448 of und-Arab-t-und-guru and ur-t-und-guru; Gurmukhi to Latin
    gives `ś` either way. CLDR's test data expected the old output (they
    appear to have been generated with these rules), and the ten files are
    updated in the same commit to the new output, which xlit and ICU4C
    give alike: all the Gurmukhi and Myanmar test files pass with both.
  - Myanmar-Latin: as ICU read it, the rule matched `ြကCA` (`ြကCA → yet`);
    real `ြက်` fell to other rules: `ကြက်` (chicken) gave `kyaat`,
    now `kyet`, as `ကျက်` already did. No test case has `ြက်`.
  - Zawgyi: as ICU read it, the set held U+0001, `u`, `3` and `6` and not
    U+1036, so `\u1038 ($vowelmedial) → $1 \u1038;` ("move visarga after other
    signs") moved a visarga after them (`ကးu → ကuး`, `ကး3 → က3း`) and left it
    before an anusvara (`ကးံ` unchanged). Now `ကးu` is kept and `ကးံ → ကံး`.
    No test case changes (my-t-my-s0-zawgyi's 93 cases pass before and
    after, each case as a text of its own).

  *Tickets* (2026-12-13):
  [CLDR-17930](https://unicode-org.atlassian.net/browse/CLDR-17930) 
  (accepted for CLDR 46, now fix version 50, labels `punted48`,
  `punted49`) and its pull request
  [unicode-org/cldr#4051](https://github.com/unicode-org/cldr/pull/4051) (open
  since 2024-09-13, test data updated 2024-10-07) make the same change as
  `5d0186324`, byte for byte apart from hex case, and also correct `\0301` in
  comments of `el-Title.xml` and `el-Upper.xml`. Confirmed on the pull request
  on 2026-12-13 (ICU4C 79.1 and xlit on all ten Gurmukhi test files).

- **Greek-Latin's breathing rules (Latin→Greek) revisit captures of
  variable length; a restatement without them (a possible submission,
  2026-11-24).** The backward direction (Latn-Grek) writes the rough breathing
  with 24 rules of the form `| $1 $rough ← h ($evowel $macron? $ddot? …)` (and
  `H`, and titlecase forms `| A $1 $rough ← H a (…)`), and the smooth
  breathing with 3 of the form `| $1 $smooth ← $notLetter { ($evowel $macron?
  $evowel2 $macron?) } [^$smooth$rough]`. Each revisits its capture, a vowel
  cluster of one to five characters, so that the rest of the rules then convert
  it. What they do is a reordering: the rough breathing that `$rough ↔ h`
  writes in place of the `h` is moved after the cluster, and the smooth
  breathing is written after a cluster at the start of a word. Revisits of
  variable-length captures are hard for implementations other than ICU's
  (xlit's planner could not implement Latn-Grek because of exactly these 27
  rules), and they make the order of the rules subtle: an `h` taken by a
  digraph (`th`, `ph`, `rh`, `ch`) is never reached; `j`, `v`, `w` revisit to
  vowels that the smooth breathing and the iota subscript rules then match
  (`w̄i → ῡͅ`); a smooth breathing is written within a rough cluster with a
  diaeresis at the start of a word (`hë → ἐ̈̔`) but not after a letter
  (`ahë → ἀε̈̔`).

  The same results come from rules without revisits, in groups of their own
  before the conversions (Latin→Greek order, as `ldml_trules --backward`
  prints the backward rules; xlit's `tools/ldml/prototypes/Latn-Grek-breathing.txt`
  is the whole transform so restated):

  ```
  :: NFD ;
  ([$evowel jJvwVW] $macron $accentMinus*) i → | $1 $iotasub ;     # (and I)
  :: Null ;
  ph → ph ;  th → th ;  rh → rh ;  ch → ch ;  …                     # the digraphs taking an h
  h ($evowel $macron $ddot? $evowel2_i $macron?) → \uE000 $1 $rough ;
  h ($evowel $ddot? $evowel2 $macron?) → \uE000 $1 $rough ;
  h ($evowel $macron? $ddot?) → \uE000 $1 $rough ;
  …                                                                # H, and the titlecase forms → \uE001 A $1 $rough
  :: Null ;
  $nlm = [^[:l:][:m:]\uE000\uE001] ;
  $nlm [\uE000\uE001]? { ([Rr]) } [^$smooth$rough Hh\uE000\uE001] → $1 $smooth ;
  $nlm [\uE000\uE001]? [$evowel jJ] $macron? $evowel2 { $macron } [^$smooth$rough] → $macron $smooth ;
  $nlm [\uE000\uE001]? [$evowel jJ] $macron? { ($evowel2) } [^$macron$smooth$rough] → $1 $smooth ;
  $nlm [\uE000\uE001]? [$evowel jJ] { $macron } [^$evowel2$smooth$rough] → $macron $smooth ;
  $nlm [\uE000\uE001]? { ([$evowel jJ]) } [^$macron$evowel2$smooth$rough] → $1 $smooth ;
  …                                                                # v, w before a macron or a non-vowel
  :: Null ;
  \uE000 → ;  \uE001 → ;                                           # then the rest of the rules
  ```

  The markers U+E000 and U+E001 stand where the `h` was, so that the rules
  applied before it still see a letter there (`$beforeLetter` and the global
  filter include them); the smooth rules look through them. This restatement
  equals ICU4C's and ICU4J's Latn-Grek on 60,060 lines (random words, the first
  2,000 lines of Twain, and random text dense in `h`/`H`, vowels, macrons,
  diaereses, `j v w`, digraphs and punctuation). As a submission it would need
  writing as backward-only rules of Greek-Latin.xml, placed so that the
  forward direction keeps its groups, with markers that cannot occur in text
  (noncharacters), and checking against CLDR's test data, which has no
  Latin→Greek file. xlit's planner now derives this restatement from the
  family's form (`ldml::RewriteBreathingMarks`, [xlit-revisits.md](xlit-revisits.md)).

  *Tickets* (2026-12-13): none.

- **`Lao-Latin.xml` declares the UNGEGN variant but BGN aliases.** Its
  `<transform>` has `variant="UNGEGN"`, so its canonical ID is
  `Laoo-Latn/UNGEGN`, but its aliases are `Lao-Latin/BGN` and
  `und-Latn-t-und-laoo-m0-bgn`. Every other `*-Latin/BGN` alias in CLDR names
  a BGN transform (the `*-Latin-BGN.xml` files, variant `BGN`). Either the
  variant or the aliases are wrong; the other UNGEGN transforms (Khmer-Latin,
  Sinhala-Latin) have UNGEGN aliases (`Khmer-Latin/UNGEGN`,
  `und-Latn-t-und-khmr-m0-ungegn`). The file is `draft="provisional"`, so ICU
  does not include it (it is absent from ICU's `translit/root.txt`) and the
  inconsistency has no effect there. Found 2026-12-03 comparing ICU's
  transform index (ICU `b674817ec61e`) with the `<transform>` attributes of
  `third_party/cldr` (CLDR `267bae66`).

  *Tickets* (2026-12-13): none
  ([CLDR-6594](https://unicode-org.atlassian.net/browse/CLDR-6594), "Need
  Lao-Latin transform", accepted, is the request for the transform).

- **`Pinyin-NumericPinyin.xml` could be `visibility="internal"`.** Its rules
  (`̄ ↔ 1; ́ ↔ 2; ̌ ↔ 3; ̀ ↔ 4; ← 5;`) only exchange combining tone marks and
  digits in place, and are commented "Only intended for internal use":
  `Latin-NumericPinyin.xml` calls them (`&Pinyin-NumericPinyin(…)`) after
  placing the tone itself (and `Latin-Bopomofo.xml` uses them only through
  `Latin-NumericPinyin`). Used
  directly they leave NFC text unchanged and misplace tones
  (`zhong1guo2 ni3hao3` → `zhonḡguó nǐhaǒ`). Yet the file declares no
  visibility, so it is public, and ICU publishes it under two names each way
  (`Pinyin-NumericPinyin`, `Tone-Digit`; `NumericPinyin-Pinyin`,
  `Digit-Tone`). `visibility="internal"` would match its comment.
  uconv (ICU 77.1), ICU4J 78.3, ICU4C and xlit agree on these outputs
  (2026-12-03).

  *Tickets* (2026-12-13): none.

- **`NumericPinyin-Latin` reads ü only as `ü`, not as `u:` or `v`.** Numeric
  pinyin is usually typed in ASCII, with `u:` or `v` for ü (`lu:4`, `lv4` for
  `lǜ`), but the rules of `Latin-NumericPinyin.xml` (backward direction) know
  only `ü`: `lü4` → `lǜ`, while `lu:4` and `nu:3` are left unchanged and
  `lv4` → `lv̀`, `nv3` → `nv̌` (a tone on the `v`). Accepting `u:` and `v`
  as ü in the backward direction would make the transform useful for ASCII
  input. uconv (ICU 77.1), ICU4C and xlit agree (2026-12-03).

  *Tickets* (2026-12-13): none.
  [CLDR-7598](https://unicode-org.atlassian.net/browse/CLDR-7598) (done, CLDR
  26) handled `v` for ü in Latin-Bopomofo and added `v` to
  Latin-NumericPinyin's `$vowel`, but `lv4` still gives `lv̀`.

- **Kana-Latn's iteration-mark rules copy the wrong letters.** In
  `Latin-Katakana.xml` (backward direction), rules 313–329 write ヽ (U+30FD)
  and ヾ (U+30FD U+3099 after NFD) as a copy of the syllable before them, in
  the converted text:

  ```
  313  j $1 ← sh (y* $vowel) {ヽ$voice ;      (also ch → dj, ts → dz, k → g,
  319  h $1 ← b (y* $vowel) {ヽ$voice ;        s → z, t → d, b → h, w → v)
  321  sh $1 ← sh (y* $vowel) {ヽ$voice ;     (also j, ch, dj, ts, dz)
  327  $1 ← ($consonant y* $vowel) {ヽ$voice? ;
  328  $1 ← (.) {ヽ $voice? ; # otherwise repeat last character
  329  ← ヽ $voice? ; # delete if no characters found
  ```

  The rules are marked `# TODO: make more accurate`. Four flaws:

  1. *ヽ after a two-letter consonant copies one letter.* Rules 321–326 require
     `$voice`, so they never apply to ヽ, and 321, 323 and 325 never apply at
     all: 313–315 come first and have the same contexts. ヽ falls through to
     327, whose capture begins with one consonant letter: シヽ → `shihi`.
     Fix: `$voice?` in 321–326.
  2. *ヾ after dj copies j.* 322 (`j $1 ← j …`) comes before 324
     (`dj $1 ← dj …`) and also matches after `dj`: ヂヾ → `djiji`. Fix: 324
     before 322.
  3. *Rule 319 is reversed.* It voices b as h, and no rule voices h as b:
     バヾ → `baha`, ハヾ → `haha`. Fix: `b $1 ← h (y* $vowel) {ヽ$voice ;`.
  4. *ヤ, ユ, ヨ copy only the vowel.* The repetition is possessive, so `y*`
     takes the y that should be the capture's consonant, and 327 fails;
     328 then copies the vowel: ヤヽ → `yaa`. After ッ (`yya`) and ン
     (`n` before `yya`), `y*` takes both y's, and 327 copies from the letter
     before them: ンッヤヽ → `nyyanyya`. Fix: the capture
     `([$consonant-[y]] y? $vowel)` in 327, followed by
     `$1 ← (y $vowel) {ヽ$voice? ;` (see the next entry for `y?`).

  ```
  input      upstream rules        corrected rules (1–4)
  シヽ       shihi                 shishi
  チヽ       chihi                 chichi
  ツヽ       tsusu                 tsutsu
  ヅヽ       dzuzu                 dzudzu
  シュヽ     shuhu                 shushu
  ヂヾ       djiji                 djidji
  チヾヽ     chidjiji              chidjidji
  バヾ       baha                  baba
  ハヾ       haha                  haba
  ヒヾヾ     hihihi                hibibi
  ヤヽ       yaa                   yaya
  ッヤヽ     yyaa                  yyaya
  ンッヤヽ   nyyanyya              nyyaya
  ```

  uconv (ICU 77.1 and 79.1, built-in rules), ICU4C and xlit give the
  upstream outputs. Checked on 3,255 texts (2026-12-09): 105 texts of
  one or two kana or another character, each alone and followed by every
  sequence of one to four marks. With fixes 1–3, ICU4C and xlit agree on
  all of them, and 456 change. Fix 4 changes 180 more (after ヤ, ユ, ヨ, small
  ャ, ュ, ョ, ッヤ and ンヤ); with fixes 1–4, ICU4C and xlit agree on all of
  them too (2026-12-12). xlit does not accept `ヽ $voice?` in the dj and dz
  rules ("its text is not a fixed-length sequence of characters"), although
  it does in 321, 322, 323 and 325; written as two rules (`{ヽ$voice` then
  `{ヽ`), they mean the same, and so they are written for xlit.
  (`[$consonant-y]` is a malformed set to ICU: U_MALFORMED_SET, and
  U_MEMORY_ALLOCATION_ERROR within a segment; `[$consonant-[y]]` is the
  difference.) *Not fixed locally* (2026-12-09).

  *Tickets* (2026-12-13): none for Latin-Katakana.
  [CLDR-10809](https://unicode-org.atlassian.net/browse/CLDR-10809) (accepted,
  open) asks for the BGN transform (`ja-Latn-t-ja-hrkt-m0-bgn`) to handle
  iteration marks at all.

- **Kana-Latn's `y*` could be `y?`.** Converted kana put at most one y
  between a consonant and its vowel (キャ → `kya`). Otherwise y's come
  together only where the y is itself the consonant (ッヤ → `yya`), or in Latin
  text passed through the filter (`kyyya`). There `y*` only causes wrong copies
  (flaw 4 above). With `y?`, as in fix 4, a copied syllable is at most three
  letters: consonant, y, vowel. An implementation then has no runs to count,
  and the rules state what the iteration marks are for. `y?` alone does not
  fix flaw 4: it is possessive too, so ヤヽ stays `yaa` unless 327's
  consonant excludes y. Latin input changes: `kyyyaヽ` → `kyyyakyyya` with
  `y*`, `kyyyaya` with `y?` and fix 4.

  **xlit's limit on `y*`.** xlit counts the run of a repetition in a copied
  capture up to 16 characters (`DeferredMaxRun` in `tools/ldml/xlit.cpp`).
  The count bounds the positions reserved after each mark (see
  [xlit.md](xlit.md) §6). A rule whose capture has a longer run does not
  apply, nor does any rule after it, so the mark is left in the output. This is an implementation limit, not a planned
  difference. Only Latin input reaches it:

  ```
  input                     ICU (upstream rules)                       xlit
  k + 16 y + aヽ            k(y×16)a k(y×16)a                          the same
  k + 17 y + aヽ            k(y×17)a k(y×17)a                          k(y×17)aヽ
  ```

  *Tickets* (2026-12-13): none.

## Planned differences from ICU

Places where xlit differs from ICU on purpose, for consistency and safe
output, rather than because of a flaw in ICU. Status (2026-12-02): every form
of Hex-Any implements the section in both modes, `--input-errors=abort` included. In
UTF-8 mode (the default), `kernel::HexAnyUTF8Decode` decodes Hex-Any/Java and
/C, and `kernel::HexAnyUTF8Pipeline` the other forms, the bare Hex-Any, and
every form with `--input-errors=abort`; `HexAnyUTF8Surrogates` handles the
surrogates. In Unicode mode (`--utf8-mode=0`), `kernel::HexAnyPipeline` does
(`HexEscapesKept` and `CombineSurrogates` following the setting). Tests:
`tests/test_hex_any_utf8.cpp`, `QA/xlit_hex_any_utf8_test.py` (with
`--extended-testing`, every form, both settings, both modes).

### Bad input follows `--input-errors`

xlit applies `--input-errors` (`abort`, `drop`,
`replace`, the default; `codegen::UTF8Errors`) to its input
before anything else: in UTF-8 mode `kernel::WellFormedUTF8Scan` (with
`replace`, by default: `--repair-by-scan`) or `kernel::WellFormedUTF8`, and the
decoding of UTF-8 in Unicode mode (with `abort`, `WellFormedUTF8`
there too). The Hex-Any transforms treat two kinds of results of decoding an
escape as bad input too, and apply the same setting to them:

- an escape of a value beyond U+10FFFF (`\UXXXXXXXX` with the first four
  digits above 0010, `\x{...}`, `U+...`, `&#x...;`, `&#D...;`), and
- an isolated surrogate: an escape of a value in U+D800..U+DFFF that does
  not make a pair with the escape decoded just before or after it (a high
  surrogate followed immediately by a low one makes one character, as in
  ICU).

Hex-Any/Java decodes only `\uXXXX`, as ICU's does, so it has no escape of a
value beyond U+FFFF, let alone U+10FFFF: its only bad input is the isolated
surrogates (`\uD83D` alone; `\uD83D\uDE00` is one character). A `\UXXXXXXXX`
in its input is text, kept as it is. In UTF-8 mode xlit generates nothing of
the `\U` decoding for it (`HexAnyUTF8Decode` without its `U8End` input).
Hex-Any/C decodes both forms, and both kinds of bad input apply to it.

| `--input-errors` | bad escape or isolated surrogate               |
|------------------|------------------------------------------------|
| `replace`        | the whole escape becomes one U+FFFD            |
| `drop`           | the whole escape is deleted                    |
| `abort`          | the text before the escape is kept, nothing after (exit status 0, not reported; ill-formed UTF-8 is reported, with exit status 4) |

ICU instead deletes an escape beyond U+10FFFF always, and leaves an isolated
surrogate in its UTF-16 text, so that its output is whatever the converter
to UTF-8 does with it: with the default `uconv` an error ("Illegal character
found"), with a substitute callback U+FFFD (observed with `uconv -x
Hex-Any/C` of ICU 74.2 on `x\uD83Dy` and `x\uDE00y`; `--to-callback
escape-unicode` shows the surrogate, `{U+D83D}`, in the transliterator's
output; `\uD83D\U00110000\uDE00` left the first surrogate alone and the
`U00110000` escape deleted). xlit's output is
therefore always well-formed UTF-8, never differing from the setting the user
gave for ill-formed input, and an escape cannot slip a surrogate or an
invalid value past it.

The same applies in both modes: the Unicode-mode kernels (`HexEscapes`,
`HexEscapesKept`, `CombineSurrogates`) follow the setting too, and the two
modes agree. The default setting makes xlit's output for an escape beyond
U+10FFFF U+FFFD, where ICU deletes it. In
UTF-8 mode a surrogate encoded in the output is treated as an isolated or
paired one wherever it comes from, as the text has been made well-formed
before (none is in the input), so no distinction of its origin is needed.

### Transform names fall back as UTS #35 says, not as ICU 79.1 does

UTS #35 (Part 2, Inheritance) gives a laddered fallback for a transform ID
that is not found: each locale maximized by likely subtags and shortened
(`ru_RU`: `ru_Cyrl_RU`, `ru_Cyrl`, `ru_RU`, `ru`, then the script and the
language's other scripts), the variant outermost, the target in the middle,
the source innermost.  ICU 79.1 (`TransliteratorRegistry::find`,
`TransliteratorSpec`) drops a variant at once, shortens a locale only when a
transliterator resource bundle exists for it (in 79.1: `el`, `en`, and
accidental matches such as `am_ar`), and otherwise goes straight to one
script (`uscript_getCode`: `ja` is `Kana`, `zh` is `Han`).  xlit follows the
spec by default, and ICU with `--name-fallback=icu`.  Where they differ
(`uconv -x`, ICU 79.1, Dec 29, 2026; xlit `--explain-name`):

| ID | xlit (spec) | ICU 79.1 |
|---|---|---|
| `ru_RU-ru_Latn/BGN` | `ru-ru_Latn/BGN` | Cyrillic-Latin (variant dropped) |
| `el-Latn` | `Grek-Latn` | Greek-Latin/UNGEGN (`el.txt`) |
| `el-Latn/BGN` | `el-el_Latn/BGN` | Greek-Latin/UNGEGN |
| `ja-Latn` | `Jpan-Latn` | Katakana-Latin (ICU 79.1 has no Jpan-Latn) |
| `zh_TW-Latn` | `Hant-Latn` | Han-Latin |
| `az_AZ-Lower` | `az-Lower` | `U_INVALID_ID` |
| `es_MX-ja` | `es_419-ja` (parent locale) | Latin-Katakana |

`Russian-Latin` (an English language name, which the spec allows) is
unknown to both for now, and `und-Latn` is `Any-Latin` in ICU, a transform
xlit does not have yet.  `QA/xlit_name_fallback_test.py` has the cases.

### Name-Any reads names loosely, and code point labels of any form

xlit's Name-Any (`kernel::NameAnyPipeline`, `include/kernel/unicode/names/name_any.h`)
follows the principle of reading its input loosely and writing only
well-formed output: an escape `\N{...}` is replaced by the character it
names whenever a reading of the name denotes one, and is otherwise left
unchanged; the output is always well-formed UTF-8 (a surrogate, or a value
beyond U+10FFFF, names no character). ICU's Name-Any is a point of
comparison, not the specification. The design choices where xlit reads more
than ICU, with the cases of `QA/xlit_name_any_test.py`:

- **Loose matching (UAX #44, LM2).** Case, whitespace, `_` and medial hyphens
  are ignored: `\N{LATIN_SMALL_LETTER_A}`, `\N{LATINSMALLLETTERA}` and
  `\N{latin-small letter-sharp s}` are `a`, `a` and `ß`, and
  `\N{WHITE SMILING-FACE}` is U+263A. ICU 78.3 (ICU4C and ICU4J) ignores only
  case; ICU 79.1 also missing spaces and medial hyphens (all but the first
  example), but not `_`.
- **Name aliases.** All of a character's `Name_Alias` values are names: the
  corrections, control names and abbreviations (`\N{BYTE ORDER MARK}`,
  `\N{BOM}`, `\N{LINE FEED}`, `\N{end of line}`, `\N{HT}`, ...). No ICU
  reads them.
- **Algorithmic names, loosely.** An algorithmic prefix with 4 to 6
  hexadecimal digits is read as the code point, whatever the prefix's range
  (`\N{CJK UNIFIED IDEOGRAPH-0041}` is `A`), with leading zeros allowed
  (`\N{CJK UNIFIED IDEOGRAPH-04E00}`), and any prefix in algorithmic form is
  read the same way (`\N{FOO-0041}` is `A`), after the names themselves (so
  `\N{WHITE SMILING-FACE}` is not U+FACE). No ICU reads a value outside the
  prefix's range or another prefix; ICU4J 78.3 and ICU4C 79.1 read the leading
  zeros, ICU4C 78.3 does not.
- **Code point labels of any form, decoded, never looked up.** A name
  enclosed in `<` and `>` (whitespace and `_` ignored) is a code point label:
  `<`, anything, `-`, 4 to 6 hexadecimal digits, `>` is the code point of the
  digits, whatever kind the label claims, and any other `<...>` names no
  character. This reads the Unicode Standard's labels (§4.8.2: `<control-0009>`,
  `<noncharacter-FDD0>`, `<private-use-E000>`, `<reserved-0378>`), ICU's
  (`<private use area-E000>`, `<unassigned-0378>`), and those written for
  another Unicode version (ICU 78's `<unassigned-0558>` is U+0558, assigned
  in Unicode 18.0). ICU reads only its own two forms, and ICU 79.1 its
  `<unassigned-X>` only where X is unassigned in Unicode 18.0. Labels are
  decoded by the fast path (`HexNamePattern`), or, written with whitespace
  within them, by `NameAnyLookup` before any lookup of names.
- **Whitespace, a line break too, within a name**, except with `--lines`,
  where an escape does not span lines.

Escapes longer than `kernel::NameLookupLimit` (256 bytes) are left unchanged.

**Round trips.** Any-Name writes the Unicode Standard's labels, but Name-Any
must invert the Any-Name of any implementation: `QA/xlit_roundtrip_test.py`
escapes a sample text (private use on the BMP and planes 15 and 16,
noncharacters, controls, unassigned code points, characters new in Unicode
18.0, supplementary characters, ...) with the Any-Name of xlit, uconv and
ICU4J, and checks that xlit's Name-Any gives the text back exactly; likewise
each Any-Hex form with Hex-Any. ICU itself does not: its Name-Any leaves
xlit's `<private-use-...>` and `<reserved-...>` unchanged, and ICU 78.3 cannot
read the names of the characters new in Unicode 18.0.

## Flaws in documentation

Read on 2026-11-22: UTS #35 Part 2, section Transforms (revision 79, CLDR 49,
2026-10-21: https://www.unicode.org/reports/tr35/tr35-79/tr35-general.html);
the ICU User Guide pages Transforms/General, the Transform Rule Tutorial and
Case Mappings (https://unicode-org.github.io/icu/userguide/transforms/);
and the Unicode Standard 18.0, Chapter 3. Quotations are verbatim. The
counts of CLDR files are of `third_party/cldr/common/transforms`.

### UTS #35 (LDML)

- **Filtered transform rules are not specified.** "Transform Rules" defines
  a transform rule as "two colons followed by a transform name, which is of the
  form source-target", with an optional inverse in parentheses (`:: lower () ;`,
  `:: (lower) ;`, `:: lower ;`). A filter before the name, `:: [set] X ;` (or
  `:: ([set] Y) ;` for the inverse), appears nowhere in the syntax or the
  text, yet CLDR uses it: nine rules in eight files (`Han-Spacedhan`,
  `Katakana-Latin-BGN`, `Latin-Jamo`, `Latin-Katakana` (twice), `it-am`,
  `it-ja`, `ja_Latn-ko`, `ja_Latn-ru`). Its meaning is left to ICU (UTS #35 is
  silent on all of these):
  - whether the transform applies to each run of the set's characters by
    itself;
  - whether a match, or a context, may see or span characters outside the set;
  - whether the filter also applies to the `::` rules that follow. ICU's
    carrying it through a block of `::` rules (above) is exactly what xlit and
    ICU disagree on for Han-Spacedhan and the five transforms invoking it.

- **The filter rule's effect is stated in one sentence.** "Filter Rules": "A
  filter rule consists of two colons followed by a UnicodeSet. This filter is
  global in that only the characters matching the filter will be affected by
  any transform rules or conversion rules." The inverse filter rule "is also
  global for the inverse transform". Nothing says:
  - how the text is divided (the word "run" does not occur);
  - whether a conversion rule's text may match across, or its contexts see,
    characters outside the filter;
  - what `$` in a UnicodeSet ("matches the start or end of the source text"),
    and the negation of a set, which "will normally also match before or after
    the end of a string", match at the edge of a run;
  - how the filter rule combines with the filters of transform rules.

  Implementations may differ on all of these without contradicting the text.
  ICU4C's dropping the filter of a single rule set (above) is a plain
  contradiction of it.

- **Function calls are shown, not specified.** The only mention is a row of
  the table "Transform Syntax Characters": "`&` | Invoke a function in the
  replacement_text | `([a-b]) > &hex($1);`". The text does not say which
  transforms may be called, what the argument is (a capture, a string with
  references), how the call relates to the cursor and to filters, or what
  `hex` is: it is not among the transforms the spec defines. CLDR uses calls
  in six files: `&Any-Lower(` and `&Any-Upper(` (`tr-Title`, `lt-Title`),
  `&Any-Title(` and `&Any-Lower(` (`el-Title`), `&lower(` (the SERA and
  ALALOC Ethiopic files), and `&Pinyin-NumericPinyin(`,
  `&NumericPinyin-Pinyin(` (`Latin-NumericPinyin`).

- **Built-in transforms that CLDR uses are not defined.** "Transform Rules"
  defines only "Any-NFC, Any-NFD, Any-NFKD, Any-NFKC - the normalization forms
  defined by [UAX15]", "Any-Lower, Any-Upper, Any-Title - full case
  transformations, defined by [Unicode] Chapter 3", "Any-Null" and
  "Any-Remove". `Thai-Latin.xml` invokes `Any-BreakInternal`, which neither
  UTS #35 nor ICU's user guide defines. Its result depends on the word
  segmentation of the implementation, and ICU4J's and ICU4C's differ (above).

  For Thai, ICU4C's result is defined only by its code. [xlit.md](xlit.md)
  §8 ("ICU4C's algorithm") states it as xlit reproduces it: BreakTransliterator, the rules of
  `word.txt` at the edges of Thai runs, ThaiBreakEngine and the word list
  `thaidict.txt`, which is ICU's and not part of CLDR. Some of its details
  are not what the names in the code suggest:
  - **Only between letters or marks.** A space is inserted only at a
    boundary with a letter or mark (gc L or M) on both sides.
  - **Short runs.** A run of 4 Thai characters is never divided (5 are
    needed; ICU4J's port divides 4).
  - **The "prefix of 3" test is a 2-character test.** "Shares at least 3
    characters of prefix with a dictionary word"
    (`THAI_PREFIX_COMBINE_THRESHOLD`) holds when the first 2 characters
    begin a longer word and a third character exists: the dictionary
    matcher's prefix count includes the character that fails to match.
  - **Shortest, not longest.** Among the candidate words at a position:
    1. the longest, if it reaches the end of the range;
    2. else the longest followed by a word that is itself followed by a word
       or reaches the end;
    3. failing that, the **shortest** followed by a word;
    4. failing that, the longest.
  - **ฯ and ๆ.** ฯ after a word is attached to it unless it follows ฯ or ๆ,
    and ๆ unless it follows ๆ. After an attached ฯ, a ๆ is read even past
    the end of the range, but that character is never ๆ: a ๆ would belong
    to the range.
  Any-Hex appears only as an example ID ("Any-Hex/xml"); Any-Name, Any-FCD,
  Any-FCC and Any-CaseFold are not mentioned (ICU has the first three; ICU4J
  has Any-CaseFold and ICU4C does not).

- **Any-Title's words.** UTS #35 refers Any-Title to Chapter 3, whose
  `toTitlecase` uses the word boundaries of UAX #29 (quoted above), and adds
  nothing; Chapter 3 allows tailoring ("The default case conversion operations
  may be tailored for specific requirements") without saying anything about
  word boundaries. ICU's Any-Title decides words differently (above), and a
  CLDR file (`nl-Title.xml`) is written for ICU's behavior ("per Any-Title,
  not UAX #29"). Either the spec should say that Any-Title's words are ICU's,
  or nl-Title should be written for UAX #29.

- **Variables in UnicodeSets.** "Variables are only replaced within other
  variable definition rules and within conversion rules", and "The contents
  of a variable definition is any sequence of Unicode sets and characters or
  characters." The spec does not say what a variable holding one character
  is within a UnicodeSet: a character, which may then end a range (`[$a-$b]`),
  as ICU reads it, or a set. `Latin-InterIndic.xml` and `Thai-ThaiLogical.xml`
  have such ranges; xlit read them as sets (an error) until `16be23054`, which
  made the ten Latin-to-Indic transforms differ from ICU.

- **Minor.** "Any-Remove - maps each character to the empty string; this,
  removes each character." (for "thus").

### ICU documentation

- **"Global filter" means two things, neither of them UTS #35's.**
  - In "Compound IDs" (Transforms/General), the global filter is a filter at
    the start of a compound ID: "This is called a **global filter** to
    distinguish it from filters on the individual transforms within the
    compound", for `[:Latin:]; NFKD; Lower; Latin-Katakana;`. The grammar,
    "`Compound_ID := ( filter ';' )? ( Single_ID ';' )+ ( '(' filter ');' )?`",
    marks it by the `;` that follows it.
  - The Transform Rule Tutorial uses the term for the filter rule `:: [set] ;`:
    "A global filter can also be used with the transform rules", and "The
    global filter will cause any other characters to be unaffected."
  - UTS #35 never uses the term. It says the filter rule "is global in that
    only the characters matching the filter will be affected", a statement
    about its scope over the rules, not a name.

  The two ICU uses differ where it matters:
  - A compound ID's global filter covers all the elements of the compound.
    A rule file's global filter covers its rules.
  - A filter on the first element of a compound ID covers that element only,
    by the grammar. But ICU builds a block of `::` rules into such an ID, and
    its parser keeps the first element's filter as the global filter even
    without the `;` the grammar requires (`tridpars.cpp`, above). So a filter
    on the first `::` rule of a block reads as a global filter of the block.
    That is the carried filter, which ICU's documentation does not describe.
  - In ICU4C, a rule file's global filter is lost when the rules make a single
    rule set (`translit.cpp`, above), which the tutorial's "The global filter
    will cause any other characters to be unaffected" does not allow for.

  A reader comparing ICU with UTS #35 has to keep the three apart. This
  document uses the term for the filter rule only.

- **Filters on single transforms.** "Filtered IDs": "The filter is a valid
  UnicodeSet pattern prefixed to the basic ID", and "Only characters within the
  set will be modified by the transform", for `[aeiou] Upper`. Nothing says
  that, in rules, the filter of the first `::` rule of a block also applies to
  the rules after it, which is what ICU does.

- **How filtering works is not described.** No page says that a filtered
  transform applies to runs of the set's characters, or whether rules see the
  characters outside the filter as context. The only related text, in the
  tutorial's "Æther", is about context limits: "Characters that are outside
  the context limits – contextStart to contextEnd – are also treated as
  æther."

- **Inverses: the documentation follows UTS #35, the implementation does
  not.** "Compound IDs": "The inverse of such a transform is formed by
  reversing the list and inverting each element." The tutorial: "The inverse
  uses the transform rules in reverse order, so the (NFD) goes at the bottom
  and (NFC) at the top." For rules that end with a rule set after a `::` rule,
  ICU's backward transform does not do this (above, Bopo-Latn,
  byn_Latn-byn_Ethi/Tekie_Alibekit, Spacedhan-Han). The documented examples
  are symmetric, so they do not show the difference.

- **Any-Title.** The table of transliterators says "Any-Lower, Any-Upper,
  Any-Title | Converts to the specified case. See Case Mappings for more
  information." The Case Mappings page says what title case is ("used to
  capitalize the first character of a word") but not what a word is for
  Any-Title. ICU's actual treatment of apostrophes, U+FEFF, digits and `_`
  (above) is not documented.

- **Built-ins not listed.** The table of ICU transliterators lists Any-Null,
  Any-Remove, the case and normalization forms (with Any-FCD and Any-FCC),
  Any-Name and the Any-Hex forms. It does not list Any-BreakInternal, which
  CLDR's Thai-Latin uses, or Any-CaseFold, which ICU4J has and ICU4C does not.

- **Minor.** The inverse of the compound-ID example is spelled
  "Katkana-Latin; Upper; NFKC; ([:Latin:]);".
