# Minimal regression cases

The smallest cases of the tests added since July 1, 2026.  A test that covers a
fixed bug is reduced to the smallest input found that fails without the fix; the
others are reduced to one or a few of their own cases that run in under a second.

    make minimal_test                              everything here (ctest runs it all in the core tier)
    python3 minimal_test.py ../../build            the cases of cases.json (204)
    python3 minimal_test.py ../../build -k 5327ad744    the cases of one fix (or test)
    python3 minimal_test.py ../../build --cold -v       with empty object caches, and times

In a build without the programs of `tests/` (`PARABIX_BUILD_TESTS=OFF`), ctest and
make give `--no-test-programs`, which leaves out their cases.

The cases do not replace the tests: they are for a first check, and for finding
what broke.  `cases.json` holds one run per line (arguments, files, expected
output).  The kernel cases are in `tests/minimal_kernels.cpp` and
`tests/minimal_unicode_set.cpp`; the kernel tests take `--test-filter=<regex>`
to run some of their cases.  `timeline.csv` lists every commit since July 1 that
added or changed a test.

## How the cases were checked

Each case under "Fixed bugs" passes on `92e2ecb9a` and fails without its fix:
on `92e2ecb9a` with the fix reverted (by its own patch, or by hand where that no
longer applies), or, where the code has changed too much, on the commit before
the fix.  Most were found by running the test's own cases on both builds and
removing lines, characters, options and rules while the results still differed;
a few were written from the commit message.  Checked on x86-64 with AVX-512 and
LLVM 18.

The last ones, of fixes after `92e2ecb9a`, were checked in the same way, each with
its own fix reverted: four on `afef4c18`, at the three block widths, and four, of
2026-12-28, on `89238922b`.

- **Block width.**  Some bugs show only at one width, so their cases give
  `-BlockSize`.  The cases of greptest.xml do not: those for `fab980482`
  pass without the fix with 512-bit blocks, and those for `656698708` with
  256-bit and 512-bit blocks.
- **A test that misses its bug.**  The case added for `b4c9f8815`
  (`\A{x|y<z|w}`) passes without the fix; `\A{ab<c}` fails without it.
- **Races.**  `e98bd3f22` failed in about half of its runs without the fix.  Since
  `f79106ca` nested pipelines do not run data-parallel, and the fault can no longer
  show: one run is kept, and nested_pipeline_outputs_test checks that they do not.
- **Two fixes of one fault.**  `455798ac7` gives a returned buffer the space of the
  final, empty block of input that ends at a block boundary, and `07d804ed5` expands a
  full buffer before that block is written.  Without the first alone nothing fails, as
  the second expands the buffer: it has no case.  Without both, test_reversed_stash
  aborts in every run.
- The runs compile with `-backend-optimization-level=none`, as the xlit tests do.
- **Time**, on two cores: 126 s for all cases with an empty object cache per
  test, 9 s with a warm one.  Warm, every test takes less than a second (at most
  0.25 s) except greptest.xml, whose 34 cases take 1.25 s together.  Cold, 17 of
  126 tests take longer than a second, nearly all of it compilation:

  xlit_shape_groups_test 15.4 s; normalization_test 14.2 s (3 cases); greptest.xml 7.8 s (34 cases); xlit_nested_transforms_test 6.5 s; xlit_nfd_ordering_test 6.2 s; nfc_test 6.0 s; xlit_unobserved_normalization_test 5.9 s; gb18030_test 5.0 s; xlit_walk_runs_test 2.8 s; nfd_test 2.4 s; focus_modes_test 2.4 s; replace_test 2.1 s (2 cases); grep_output_test 1.4 s (7 cases); xlit_converted_priority_test 1.3 s; xlit_run_contexts_test 1.2 s; xlit_filter_run_end_test 1.2 s; xlit_sequential_while_test 1.0 s (4 cases)

## Fixed bugs

In the order of the fixes.  `⏎` is a line feed and `x{9}` nine copies of x.

| Test | Added | Fix | Minimal case |
| --- | --- | --- | --- |
| greptest.xml | older; cases added since | `b4c9f8815` Fix for parsing interleavable permutations | `` icgrep '\A{ab<c}' t ``; text: `` abc⏎bca⏎ `` — a term of several items before < |
| greptest.xml | older; cases added since | `c1778e58f` Fixes for property expression operatore != | `` icgrep '\p{slc!=@lc@}' t ``; text: `` İ⏎A⏎ `` |
| unicode_set_test.cpp | 2026-09-27 `87e81e2cc` | `dd9ec57bb` Make UnicodeSet::operator== test set equality | `tests/minimal_unicode_set`, case dd9ec57bb |
| unicode_set_test.cpp | 2026-09-27 `87e81e2cc` | `f8858b009` Make UnicodeSet::operator< proper subset; add total order compare | `tests/minimal_unicode_set`, case f8858b009 |
| greptest.xml | older; cases added since | `0c58c6162` Resolve properties and boundaries in property value patterns | `` icgrep '\p{name=/LETTER A\b/}' t ``; text: `` a⏎b⏎ `` — boundary in a property value pattern: crash |
| greptest.xml | older; cases added since | `0c58c6162` Resolve properties and boundaries in property value patterns | `` icgrep '\p{any}' t ``; text: `` x⏎ `` — Property 'any' unlinked |
| greptest.xml | older; cases added since | `238180c66` Resolve \b{...} names as properties only | `` icgrep 'a\b{sc} ' t ``; text: `` a b⏎ `` |
| greptest.xml | older; cases added since | `cc6485088` Parse \x, \o and \0 escapes as codepoints | `` icgrep '\x{E9}' t ``; text: `` é⏎ `` |
| greptest.xml | older; cases added since | `5327ad744` Count CC sequence occurrences; require exactly one per repetition | `` icgrep '(?:bb){3}' t ``; text: `` bbbbb⏎ `` |
| greptest.xml | older; cases added since | `5327ad744` Count CC sequence occurrences; require exactly one per repetition | `` icgrep '(?:b{2}aaba{2}){3}' t ``; text: `` bbaabaabbaabaabbaabaa⏎ `` |
| greptest.xml | older; cases added since | `a8f316297` Only end-align an Alt that encodes a single UTF-8 character | `` icgrep 'b.a*(?:cc\|b)' t ``; text: `` bcc⏎ `` |
| greptest.xml | older; cases added since | `920ee1c51` Give single character lookaheads a grep offset of 1 | `` icgrep 'a(?!b)' t ``; text: `` a `` — an unterminated final line |
| provisional_lookahead.cpp | 2026-10-07 `507db0175` | `fae90c97a` Clear the first unwritten block when a terminated kernel's output is block-aligned | `` provisional_lookahead t '-la=1,5,7' ``; text: `` a{512} `` — output ending at a block boundary (seen with 512-bit blocks) |
| unwritten_wide_output.cpp | 2026-10-07 `f0cc90dbf` | `f0cc90dbf` Clear all unwritten packs of a terminated kernel's wide output streams | `` unwritten_wide_output t ``; text: `` a `` |
| normalization_test.py | 2026-10-21 `4f721235f` | `1d6cde618` Add SortRuns: parallel odd-even sort followed by SeqRunSort | `` nfd t ``; text: `` a\u0301{64}\u0323 `` |
| greptest.xml | older; cases added since | `3f40f6c2f` Resolve possessive repetitions of classes without assertions where possible | `` icgrep 'a(?=b*+c)' t ``; text: `` abbc⏎ `` |
| greptest.xml | older; cases added since | `74d169f66` Lookahead chains: one-character lookaheads within the chain | `` icgrep 'a(?=b*(?!b)c)' t ``; text: `` abbc⏎ `` |
| test_bit_movement.cpp | older; cases added since | `1adbb7f43` SpreadByMask: allow a repeating mask, ending the output with the data | `` test_bit_movement '--test-filter=^repeat_spread_partial$' `` |
| xch_test.py | 2026-10-19 `6165d1391` | `6165d1391` xch: canonicalize --prop names and reject unknown properties | `` xch --prop=No_Such_Property t ``; text: `` a `` — segmentation fault |
| hexlines_test.py | 2026-10-19 `bb9602a54` | `b1ad3a783` Fix UnitInsertionSpreadMaskKernel overflow when a pack fills at offset 0 | `` hexlines -thread-num=1 t ``; text: `` a{32}⏎bc `` |
| test_bit_movement.cpp | older; cases added since | `b1ad3a783` Fix UnitInsertionSpreadMaskKernel overflow when a pack fills at offset 0 | `tests/minimal_kernels`, case b1ad3a783 |
| focus_modes_test.py | 2026-10-20 `4f384ea92` | `4f384ea92` Phase 1 steps 4 and 5: shared -NoFocus and -focus-layers; focus mode tests | `` nfd -focus-layers=filter -focus-filter=run -reintegrate=run t ``; text: `` é{50} `` |
| utf8_errors_test.py | 2026-10-23 `ee482271b` | `ee482271b` UTF8_Decoder: ill-formed sequences give no bits to the characters after them | `` icgrep -UnicodeIndexing -UnicodeBasisMode d t ``; text: `` \xc3d⏎ `` |
| provisional_lookahead.cpp | 2026-10-07 `507db0175` | `860a90a67` Fix provisional strides between kernels sharing a buffer | `` provisional_lookahead t '-la=1,5' -DisableThreadLocalStreamSets ``; text: `` a{8200} `` |
| recursive_select_test.py | 2026-10-27 `f627c2ba4` | `f627c2ba4` Recursive search: fix file selection bugs in the nested grep engine | `` icgrep -R -l x d ``; text: `` x⏎ `` — a directory loop |
| recursive_select_test.py | 2026-10-27 `f627c2ba4` | `f627c2ba4` Recursive search: fix file selection bugs in the nested grep engine | `` icgrep -r -l x d ``; text: `` x⏎ `` — a FIFO: waited forever |
| recursive_select_test.py | 2026-10-27 `f627c2ba4` | `41d0b6de3` icgrep: show file names for files found by recursing into a directory | `` icgrep -r x d ``; text: `` x⏎ `` |
| recursive_select_test.py | 2026-10-27 `f627c2ba4` | `d8e65afba` icgrep: exit status 2 when an input file cannot be read | `` icgrep x t nosuch ``; text: `` x⏎ `` |
| xlit_walk_selection_test.py | 2026-10-31 `00bea45f0` | `00bea45f0` tconv: walk selection fixes; MultipleCaptureMultipleReplacement sets within the filter | `` xlit --capture-strings=0 --rules-file=r t ``; rules: `` :: [ab] ;⏎a ([bc]) → $1 ;⏎b → ;⏎ ``; text: `` ac `` |
| possessive_strings_test.py | 2026-10-31 `162e5659a` | `162e5659a` re: possessive repetitions of strings made unambiguous (ICU longest match) | `` icgrep '^(?:a\|ab)*+b' t ``; text: `` ab⏎ `` |
| greptest.xml | older; cases added since | `c398b9fca` re: a bounded repetition of a code unit ends at a repeated code unit | `` icgrep '^c{1,3}b$' t ``; text: `` cbb⏎ `` |
| xlit_run_moves_test.py | 2026-11-04 `53121b04a` | `53121b04a` tconv: run moves with marks (fa-fa_FONIPA's shadda); deletion runs in one round | `` xlit --rules-file=r t ``; rules: `` y\: → ;⏎([ab]) \: → \: \| $1 ;⏎ ``; text: `` a: `` |
| toolio_test.py | 2026-11-12 `e8bab95e1` | `c0ceec810` Managed buffers: a capacity in whole blocks covering every item | `` toolio_cat --mmap -thread-num=1 t ``; text: `` a{16384}bbbbbbbbb `` |
| xlit_converted_while_test.py | 2026-11-17 `bbf6441b9` | `bbf6441b9` tconv: converted before contexts of fixed items resolved by a While loop in the correction kernel (round-replacement §1C, first increment) | `` xlit --rules-file=r t ``; rules: `` x → a ;⏎[aQ] y { b → Q ;⏎ ``; text: `` xybybybybybybybybyb `` — a chain longer than the 8 rounds it was once resolved in |
| inout_thread_local.cpp | 2026-11-18 `b4b608598` | `143592928` pipeline: thread-local offsets of InOut replacements follow their owners' PHI nodes | `tests/minimal_kernels`, case 143592928 |
| unread_family_call.cpp | 2026-11-18 `cc4d14e12` | `cc4d14e12` pipeline: family arguments of a removed kernel are consumed, not stored | `tests/minimal_kernels`, case cc4d14e12 |
| greptest.xml | older; cases added since | `a5aec8a95` re: properties compiled when used, not eagerly; fixes lookahead chains with property classes | `` icgrep 'b(?=\W*d)' t ``; text: `` b, d⏎ `` — Scalar map ... does not contain |
| normalization_test.py | 2026-10-21 `4f721235f` | `5b5eec338` NFC: kernels built in C++ from the UCD analysis; composition fixes (masked NFC plan, steps 1-2) | `` nfc t ``; text: `` Ö\u031b\u0323⏎ `` |
| normalization_test.py | 2026-10-21 `4f721235f` | `a0fbb5024` tconv: NFC, NFKC and FCC by the masked NFC kernels; two composition fixes (masked NFC plan, step 6) | `` nfc --u21 -NoFocus t ``; text: `` Å\u0328⏎ `` |
| xlit_converted_strings_while_test.py | 2026-11-19 `3ec63ef8c` | `3ec63ef8c` tconv: converted string rules in the correction kernel's While loop (step 3(a)) | `` xlit --divcode-groups=0 --rules-file=r t ``; rules: `` a { bc → ;⏎ ``; text: `` abcbcbcbcbcbcbcbcbcbc `` — a chain longer than the 8 rounds it was once resolved in |
| xlit_converted_within_test.py | 2026-11-19 `dc76ec6a5` | `dc76ec6a5` tconv: no converted string rule within another's applied match | `` xlit --rules-file=r t ``; rules: `` b { bc → ;⏎aab → ;⏎ ``; text: `` baabc `` |
| xlit_partition_final_stride_test.py | 2026-11-19 `d2bd0845b` | `d2bd0845b` pipeline: a partition root's final invocation waits for its partition's external inputs (#44) | `` xlit --rules-file=r t ``; rules: `` :: [a-z] ;⏎abb → x ;⏎bb } [^x] → c ;⏎ ``; text: `` xaxaxax⏎xaxaxax⏎xaxaxax⏎xaxaxax⏎xaxaxax⏎xaxaxax⏎xaxaxax⏎xaxa… `` |
| xlit_sequential_while_test.py | 2026-11-19 `be5a5e2c3` | `be5a5e2c3` tconv: sequential string selection in the correction kernel's While loop (round replacement step 6) | `` xlit --rules-file=r t ``; rules: `` x → a ;⏎[a] { st → ;⏎prp → ;⏎ ``; text: `` xststststststststst `` — a chain of 9 in a sequentially selected group |
| xlit_filter_run_end_test.py | 2026-11-01 `58ec782da` | `fc6fdd100` ldml: order disambiguation at the end of a filtered run | `` xlit --rules-file=r t ``; rules: `` :: [a] ;⏎:: Lower ;⏎ab → X ;⏎a → Y ;⏎ ``; text: `` ab `` |
| xlit_filter_run_end_test.py | 2027-01-01 | optional, repeated and several complement items at the end of a run, of a transform's own filter and of an outer one | `` xlit --rules-file=r t ``; rules: `` :: [^k] ;⏎:: Null ;⏎a k? > X ;⏎ ``; text: `` ak `` |
| xlit_lines_regions_test.py | 2026-11-18 `043b08895` | `71526ea43` tconv: --lines, the end of a last line without a line feed is the end of a text | `` xlit --lines --rules-file=r t ``; rules: `` b } [$] → Z ;⏎ ``; text: `` ab `` — a last line without a line feed |
| greptest.xml | older; cases added since | `9e1ec7aa0` re: negative lookbehinds hold only at character starts within lookbehinds | `` icgrep '(?<=(?<!ə)[ʃk])j' t ``; text: `` əʃj⏎ `` |
| greptest.xml | older; cases added since | `5552edfb6` re: lookaheads within lookbehinds with classes of several UTF-8 lengths | `` icgrep '(?<=😀(?=[é😀][é😀]))' t ``; text: `` 😀éʃ⏎ `` |
| utf8_classes.cpp | 2026-11-23 `5bece0cc2` | `5bece0cc2` utf: classes on UTF-8 bytes lost at block boundaries (Hans-Hant 给 → 獷) | `` utf8_classes -BlockSize=128 -classes=c t ``; classes: `` 7ECB-7F35⏎7ED9⏎ ``; text: `` a{126}给 `` |
| xlit_sequential_while_test.py | 2026-11-19 `be5a5e2c3` | `a0a3efb3c` xlit: decide string rules with runs in the correction kernel's While loop | `` xlit --rules-file=r t ``; rules: `` x → a ;⏎[aQ] { bc+ → Q ;⏎cd → R ;⏎ ``; text: `` xbcbcbcbcbcbcbcbcbc `` |
| xlit_static_loop_test.py | 2026-11-24 `0be326d91` | `0be326d91` xlit: select the chunked groups' string matches in one While-loop kernel | `` xlit --utf8-mode=0 --staged-chunk-rules=0 --whole-group-rules=3 --rules-file=r t ``; rules: `` x → a ;⏎[a] { bc → ;⏎cb → ;⏎bc → S ;⏎mn → ;⏎ ``; text: `` xbcbcbcbcbcbcbcbcbcbc `` — a chain of 10 in a chunked group |
| xlit_breathing_marks_test.py | 2026-11-24 `3be4e61e4` | `cc2d50e1d` xlit: string rules with an engine-matched after context and a converted before context | `` xlit --rules-file=r t ``; rules: `` x → a ;⏎a { bc } d* e → Q ;⏎ ``; text: `` xbcde `` |
| xlit_sequential_while_test.py | 2026-11-19 `be5a5e2c3` | `f07149dc3` xlit: cover gains as progress of the correction kernel's While loops | `` xlit --rules-file=r t ``; rules: `` [9] { 78 → ;⏎'...' → … ;⏎ ``; text: `` .{516} `` — matches chained across a block boundary |
| xlit_sequential_while_test.py | 2026-11-19 `be5a5e2c3` | `0f39e3b00` DivCode: a single string rule overlapping itself is not eligible | `` xlit --rules-file=r t ``; rules: `` aaa → ;⏎ ``; text: `` aaaa `` |
| xlit_name_any_test.py | 2026-11-30 `3147c8079` | `725016a81` Name-Any: decode code point labels of any form, never look them up | `` xlit Name-Any t ``; text: `` \N{<private use area-E000>} `` |
| xlit_hex_any_utf8_test.py | 2026-12-01 `14d2c6a74` | `4a8b9a735` Hex-Any: bad input follows --utf8-errors in both modes, abort included | `` xlit --utf8-mode=0 Hex-Any/C t ``; text: `` \U00110000 `` |
| xlit_lines_regions_test.py | 2026-11-18 `043b08895` | `9e3ac869f` xlit --lines: an unterminated last line ends at the end of the text (#50) | `` xlit --lines --rules-file=r t ``; rules: `` a+ } [$] → X ;⏎ ``; text: `` aa `` |
| xlit_deferred_chains_test.py | 2026-11-19 `30b0e0e58` | `0e8413e0e` xlit: deferred rules applied in one pass, as ICU applies them | `` xlit --rules-file=r t ``; rules: `` ([bc]) { s → d $1 ;⏎ ``; text: `` bsssssssss `` |
| xlit_converted_priority_test.py | 2026-12-09 `bad867262` | `bad867262` xlit: before contexts on the converted text in groups with rules left to priority (#35) | `` xlit --rules-file=r t ``; rules: `` $consonant = [bcdfghjklmnpqrstvwxyz] ;⏎($consonant) \' → \| $… ``; text: `` e\u0300si `` — a deleted mark is seen through in a before context |
| csv_tools_test.py | 2026-12-10 `63543e13a` | `bebcec93a` csv2json: malformed quoted fields as strings of their data | `` csv2json t ``; text: `` a⏎"x"y⏎ `` |
| csv_tools_test.py | 2026-12-10 `63543e13a` | `9edc763f2` csv2json: a final record without a line end | `` csv2json t ``; text: `` a⏎2 `` |
| csv_tools_test.py | 2026-12-10 `63543e13a` | `fe704e778` csv2json: blank lines, and inputs with no data records | `` csv2json t ``; text: `` a⏎1⏎⏎2⏎ `` |
| xlit_input_errors_test.py | 2026-12-10 `d93330476` | `9fbee2cab` xlit: --input-errors=abort reports the error, exits 4, and keeps UTF-8 mode | `` xlit --input-errors=abort --rules-file=r t ``; rules: `` a → b ;⏎ ``; text: `` a\xff `` |
| input_errors_test.py | 2026-12-10 `17bea83a3` | `17bea83a3` The input-errors standard in nfd, nfc, nfkd, u8u16, csvcut and csv2json | `` u8u16 --input-errors=abort t ``; text: `` A\xff `` |
| unicode_set.cpp | 2026-12-13 `e2a95795a` | `e2a95795a` UnicodeSet fix for range insertion | `tests/minimal_unicode_set`, case e2a95795a |
| greptest.xml | older; cases added since | `0f7437b21` Fix for word boundary syntax \< and \> | `` icgrep -E '\<' t ``; text: `` -⏎ `` |
| greptest.xml | older; cases added since | `6d12ccf98` RE compiler fix for bounded repetitions | `` icgrep '.{1,3}' t ``; text: `` é⏎ `` |
| greptest.xml | older; cases added since | `ccc849531` Fixes for case folding | `` icgrep -i σ t ``; text: `` Σ⏎ `` |
| greptest.xml | older; cases added since | `e2a95795a` UnicodeSet fix for range insertion | `` icgrep -i '[а-я]' t ``; text: `` Р⏎ `` |
| greptest.xml | older; cases added since | `e2b72a935` Fix for . in grapheme mode | `` icgrep '(?g)^.$' t ``; text: `` e\u0301⏎ `` |
| greptest.xml | older; cases added since | `1ccd4f16f` Permutation expression support: avoid overlaps | `` icgrep '\A{ab\|ba}' t ``; text: `` abab⏎abba⏎ `` — abab is not a permutation: its ba lies across the two slots |
| xch_test.py | 2026-10-19 `6165d1391` | `9640de711` xch's UTF-8 path uses kernel::UTF8_CharMapPipeline, as xlit does | `` xch --src=a --tgt=𐍈 t ``; text: `` a `` |
| grep_output_test.py | 2026-12-02 `87ae1659e` | `96d2e7e99` ScanBatchKernel: report marks in strides with no line break (icgrep -o) | `` icgrep -o b t ``; text: `` a{4000}ba{4000}⏎ `` — a match in a scan stride with no line break |
| grep_output_test.py | 2026-12-02 `87ae1659e` | `fde49ee89` matchSpanPipeline: spans of overlapping fixed-length matches | `` icgrep -o 'z{3}' t ``; text: `` zzzz⏎ `` |
| grep_output_test.py | 2026-12-02 `87ae1659e` | `aee4d9a9d` matchSpanPipeline: spans of prefix-closed nullable extensions (B[^"]{0,200}) | `` icgrep -o 'B[^"]{0,200}' t ``; text: `` aBxx"y⏎ `` |
| grep_output_test.py | 2026-12-02 `87ae1659e` | `f9d652765` Lookahead chains: lookbehinds within fixed segments | `` icgrep -o 'x+a(?<=xa)b' t ``; text: `` yxxab⏎ `` |
| greptest.xml | older; cases added since | `1fb46bd33` ABNF grammars as named regular expressions: stage 2 | `` icgrep 'a\|b{0}' t ``; text: `` x⏎ `` |
| grep_output_test.py | 2026-12-02 `87ae1659e` | `3032b13a6` matchSpanPipeline: partial spans accepted by the mode passes too | `` icgrep --max-repetition-expansion=17 --colors=always 'é(é\|){3,17}' t ``; text: `` é⏎ `` |
| grep_output_test.py | 2026-12-02 `87ae1659e` | `7fe0a8d30` Unique-prefix spans: the region follows bound the IndexedShiftBack index | `` icgrep --colors=always '::([0-9a-f]{1,4}:){5}\|1' t ``; text: `` 1⏎bbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbbb… `` — a match, then 3 MB of lines with no prefix (::): it stalled |
| grep_output_test.py | 2026-12-02 `87ae1659e` | `a053aaf8f` Colouring: no byte mode where partial spans could split a character | `` icgrep --colors=always 'é(éa\|b){3,17}' t ``; text: `` ébéaéa⏎ `` |
| greptest.xml | older; cases added since | `656698708` Bounded repetitions: fix long indexed advances in Ifs; alternations by their first characters | `` icgrep -BlockSize=128 '(b[ac]?){8400}' t ``; text: `` b{8399}⏎b{8399}⏎ `` — only with 128-bit blocks |
| xlit_set_strings_test.py | 2026-12-19 `c870e2025` | `c870e2025` xlit: large sets with strings in contexts, set operations, ordering | `` xlit --rules-file=r t ``; rules: `` [[ab{ch}] & [b{ch}]] → x ;⏎ ``; text: `` chab `` |
| greptest.xml | older; cases added since | `9352a588f` Grapheme mode: literals, classes and properties match whole clusters | `` icgrep '(?g)\p{Mn}' t ``; text: `` e\u0301⏎ `` |
| greptest.xml | older; cases added since | `87aa6a518` --U2: canonical equivalence of clusters with precomposed characters | `` icgrep --U2 'ǘ' t ``; text: `` u\u0344⏎ `` |
| greptest.xml | older; cases added since | `236d6e5c7` Grapheme mode: && and -- of classes | `` icgrep '(?g)[a-z&&[^x]]' t ``; text: `` a⏎x⏎ `` |
| greptest.xml | older; cases added since | `ab2dcbadd` Lookaheads of one character followed by a boundary (grapheme mode) | `` icgrep '(?g)e(?=x)' t ``; text: `` ex⏎ `` |
| greptest.xml | older; cases added since | `617467bee` Reversal with boundaries; stars of bodies ending in assertions; one-character lookaheads | `` icgrep '^a(?:b(?=b))*bc$' t ``; text: `` abbc⏎ `` |
| xlit_shape_groups_test.py | 2026-11-13 `37fc1ead8` | `d33e3c681` RE engine: the end of an extended text at the characters, with Unicode indexing of UTF-8 | `` xlit Bopo-Latn t ``; text: `` ㄙ `` |
| nested_pipeline_outputs.cpp | 2026-12-20 `4b10d5511` | `10070f319` Nested pipelines: variable rates are not data-parallel; bindings in the signature | `` nested_pipeline_outputs -thread-num=4 t ``; text: `` a{11264} `` |
| nested_pipeline_outputs.cpp | 2026-12-20 `4b10d5511` | `4b10d5511` Nested pipelines: outer-owned outputs, nesting implies internal synchronization | `` nested_pipeline_outputs -fixed -thread-num=4 t ``; text: `` ab `` |
| nested_pipeline_outputs.cpp | 2026-12-20 `4b10d5511` | `56aaecc76` xlit --nested-transforms prototype; nested pipeline fixes (issue #31) | `` nested_pipeline_outputs -delete -runtime -deferred-input -thread-num=1 t ``; text: `` abc{3000} `` |
| nested_pipeline_outputs.cpp | 2026-12-20 `4b10d5511` | `d57825a33` -TraceDynamicBuffers: nested pipelines and unmanaged unknown-rate outputs | `` nested_pipeline_outputs -fixed -TraceDynamicBuffers t ``; text: `` a `` |
| xlit_nested_transforms_test.py | 2026-12-20 `0d570ec9c` | `0d570ec9c` Thread-local layout on a propagated termination; xlit --nested-transforms checked over the CLDR test data (issue #31) | `` xlit -VerifyIR --nested-transforms Devanagari-Bengali t ``; text: `` क⏎ `` |
| greptest.xml | older; cases added since | `92c8d28ce` Grapheme clusters: rule GB9c (Unicode 18.0) | `` icgrep '^\X$' t ``; text: `` ्त⏎ `` |
| greptest.xml | older; cases added since | `fab980482` Pablo BitBlock carries: an If's summary borrowed from a loop read at the selector | `` icgrep -x -CarryMode=BitBlock -BlockSize=128 '[a-z-]+/[a-z-]+(?: *; *[a-z]+="[ a-z]*")*' t ``; text: `` x{104}⏎multipart/form-data; boundary="a b"⏎ `` — a quoted string crossing offset 128 |
| multiplex_auto_test.py | 2026-10-23 `440a7da3a` | `6fbfdaca0` RE modes: lookaheads needing Unicode indexing in pipelines of their own | `` icgrep -o '^\p{L}' t ``; text: `` éa⏎ `` |
| xlit_hybrid_test.py | 2026-11-20 `1224847d8` | `26c6d9dda` xlit: kept mark a surrogate, not U+FDD1; surrogate escapes in rules | `` xlit --hybrid-groups --divcode-groups=0 --disable-engine-search-replace --apply-shape-groups=0 --rules-file=r t ``; rules: `` [^中ж] { ([中ж]) → \uFDD1 $1 ;⏎:: Null ;⏎\uFDD1 → '<' ;⏎ ``; text: `` a中 `` |
| masked_replace.cpp | 2026-12-22 `eb83c031b` | `6140513d6` xlit: single-rule groups by the engine's search and replace in UTF-8 mode | `` masked_replace -e a -r b -mask '[a-z]' -force-unicode-indexing -lines t ``; text: `` a `` |
| greptest.xml | older; cases added since | `ea6c50fd2` RE parser: number nested captures by their opening parentheses | `` icgrep '(([a-z])[0-9])\2' t ``; text: `` b1b⏎ `` |
| greptest.xml | older; cases added since | `1f9d30373` RE modes: ^ as a unique prefix of the starts and of lookaheads | `` icgrep '(?=^[ab]{3,70}c)a' t ``; text: `` babc⏎ `` |
| replace_test.py | 2026-10-22 `d4b003270` | `6db7ab768` Search and replace: order of the pieces of adjacent matches after a rotation | `` icgrep '--replace=<$2\|$1>' '([a-z]+)([0-9]);' t ``; text: `` a7;b8;⏎ `` |
| replace_test.py | 2026-10-22 `d4b003270` | `fe451602c` Search and replace: capture walks back without reversal | `` icgrep '--replace=<$1>' '([a-z0-9]*[a-z])\d+;' t ``; text: `` a{2000}1;⏎ `` — a walk back over more than the reversal limit |
| nested_pipeline_outputs.cpp | 2026-12-20 `4b10d5511` | `e98bd3f22` pipeline: item counts of a data-parallel nested pipeline before its lock is released | `` nested_pipeline_outputs -runtime -fixed -stages=1 -stage-kernels=2 -stage-extra=2 -segment-size=1 -thread-num=2 -BlockSize=128 t ``; text: `` a{100000} `` — a race, that cannot occur since `f79106ca` |
| nfd_test.py | older | `07d804ed5` Fix for final stride | `` nfd -asserts=streams -BlockSize=128 -thread-num=1 t ``; text: `` a{32768} `` — input that fills a buffer: a block written past its end |
| partition_lag.cpp | 2026-12-24 `7b618badf` | `7b618badf` pipeline: make a kernel that can fall behind its partition's root a root itself | `` partition_lag t -BlockSize=128 ``; text: `` \x83\x82\x81\x80\u0001{160} `` |
| greptest.xml | older; cases added since | `5df9f1be5` RE compiler: fix log2 bounded repetitions with marks at the next character | `` icgrep '(?:[ab]\B){4,7}x' t ``; text: `` ababx⏎ `` |
| test_bit_movement.cpp | older; cases added since | `a2700650c` IndexedShiftBack: discard a marker at the first index position | `tests/minimal_kernels`, case a2700650c |
| test_bit_movement.cpp | older; cases added since | `5a5a7b9ce` IndexedShiftBack: clear the output after the final index position | `tests/minimal_kernels`, case 5a5a7b9ce |
| reversed_lookahead_test.py | 2026-10-22 `d638d238f` | `81d2c817` RE reversal: the offset of matches that end at a named End anchor | `` icgrep --reversal=region --reversal-filter=none 'x(?=(?:a*b)*(?<=^xb)c)' t ``; text: `` xbc⏎ `` |
| — | | `2d0be577` MMapSourceKernel: release all of a file that ends within a code unit | `tests/minimal_kernels`, case 2d0be577 |
| — | | `33551422` Fix Pablo subtraction bug | `tests/minimal_kernels`, case 33551422 — no kernel of the library subtracts from 0 |
| normalization_test.py | older; cases added since | `4000eaf6` Pipeline: keep the LookBehind items of a consumer in its producer's partition | `tests/minimal_kernels`, case 4000eaf6 — a crash |
| greptest.xml | older; cases added since | `dd68afe9` RE modes: byte mode measures lookaheads in UTF-8 code units | `` icgrep 'x(?=(?:ab\|éx){2})' t ``; text: `` xabéxabx⏎xab⏎ `` |
| csv_tools_test.py | 2026-12-10 `63543e13a` | `b1cb07eaf` InsertionSpreadMask by words; fix for insertions of 64 or more | `` csv2json --field-name-max-length=99 t ``; text: `` a,n{61}⏎x{55},y⏎ `` |
| match_starts.cpp | 2026-10-21 `7844b91b8` | `0d5f1f7e4` UnixLines, UnicodeLB: name the kernels with a null handler apart | `` match_starts -e a t ``, `` icgrep -a a t `` with `-backend-optimization-level=standard`, `` match_starts -e a t `` (hangs), with one object cache; text: `` a⏎ `` |
| grep_output_test.py | 2026-12-02 `87ae1659e` | `74d005a8b` CreateZeroHiBitsFrom: BZHI needs BMI2, not BMI1 | `` icgrep -cpu-features=-bmi2 a t ``; text: `` a⏎ `` |
| csv_tools_test.py | 2026-12-10 `63543e13a` | `2ca009228` Pipeline: a buffer read by a Deferred input is not thread-local | `` cutcsv --columns=1 --standardize=0 t ``; text: `` b{4094}⏎ac⏎ `` |
| greptest.xml | older; cases added since | `mcjit_cpu` MCJIT: compile for the host CPU, as ORC does | `` icgrep -use-mcjit 'a\b{w}' t -object-cache-salt=mcjit_cpu ``; text: `` a⏎ `` — fails only on an AArch64 Mac (PMULL) |
| greptest.xml | older; cases added since | `byte_mode_offset` RE modes: the offset of match marks in byte mode, as the RE is compiled | `` icgrep '^b(?:é\|(?!é))$' t ``; text: `` b⏎bé⏎ `` |
| greptest.xml | older; cases added since | `possessive_nullable` Possessive repetitions of what may match the empty string | `` icgrep '(?:a?)*+b' t ``; text: `` b⏎ab⏎c⏎ `` |
| greptest.xml | older; cases added since | `possessive_longest` Possessive repetitions of items of variable length: each the longest | `` icgrep '^(?:a{1,2})?+ab' t ``; text: `` aab⏎aaab⏎ `` |
| greptest.xml | older; cases added since | `start_marker` `^` after other items of an RE: at a region start that the match has reached | `` icgrep '\b{g}^é\|a\b{g}^x' t ``; text: `` é⏎x⏎ `` |
| greptest.xml | older; cases added since | `region_boundaries` CR LF as one cluster, and boundaries at the edges of match regions (also for reversal) | `` icgrep '(?g)b.$' t ``; text: `` ab\r⏎ `` |
| greptest.xml | older; cases added since | `word_crlf` No word boundary between CR and LF | `` icgrep -z '\r\B{w}\n\b{w}a' t ``; text: `` \r⏎a\u0000 `` |
| greptest.xml | older; cases added since | `long_advance_in_loop` Pablo: an `Advance` or `IndexedAdvance` by 64 or more, run several times in a block by a `While` | `` icgrep -BlockSize=128 -c '^x(?:ba{64}c)*y$' t ``; text: `` x(ba{64}c){4}y⏎ ``; also by 130, and with `é` by 70 and 130 |
| greptest.xml | older; cases added since | `limit_modes` icgrep: the lines after the limit of `-m` are not written with `-maxlimit-termination-mode=report` and `terminate` | `` icgrep -maxlimit-termination-mode=report -m=1 a t ``; text: `` a1⏎a2⏎a3⏎ `` |
| xlit_lines_regions_test.py | older; cases added since | `context_run_at_start` xlit: a run of a complement in a before context that reaches the start of the text | `` xlit --rules-file=r t ``; rules: `` [^a]* c { b → B ; ``; text: `` ycb `` |
| replace_test.py | older; cases added since | `start_anchor_starts` the start of a match of `^` and more than one character is at the first code unit of its first character, in the UTF-8 indexed mode | `` icgrep --replace=<$0> ^.+b$ t ``; text: `` éb⏎ `` |
| replace_test.py | older; cases added since | `starts_of_nothing` a replacement of an RE that matches nothing, a crash in the UTF-8 indexed mode | `` icgrep --replace=X a*+a t ``; text: `` aa⏎ `` |
| atomic_groups_test.py | older; cases added since | `matches_nothing` icgrep: `--replace` and `-o` with an RE found to match nothing only as it is compiled | `` icgrep --replace=X -e 'a*+a' t ``; text: `` aab⏎ `` |
| greptest.xml | older; cases added since | `mode_flag_scope` a mode flag, as `(?i)`, applies to the rest of its group: the later alternatives included, and no more than that | `` icgrep 'a(?i)b\|c\|(?-i)d' t ``; text: `` aB⏎C⏎D⏎A⏎ `` |
| — | | `parser_threads` Pablo parser: one compile thread at a time | `tests/minimal_kernels`, case parser_threads — a race: 26 of 30 runs failed |
| — | | `lexer_end` Pablo lexer: a name at the end of a source with no line feed | `tests/minimal_kernels`, case lexer_end |
| — | | `call_constant` Pipeline: a constant that no kernel uses, given to a call | `tests/minimal_kernels`, case call_constant |
| — | | `inout_duplicates` Pipeline: a stream set replaced in place whose kernel is a duplicate, with the readers of both | `tests/minimal_kernels`, case inout_duplicates_read |
| — | | `inout_duplicates` Pipeline: such a duplicate is not combined, if its reader needs the replacement | `tests/minimal_kernels`, case inout_duplicates_cycle |
| — | | `inout_duplicates` Pipeline: both duplicates replaced in place, by different and by identical kernels | `tests/minimal_kernels`, case inout_duplicates_both |
| — | | `inout_duplicates` Pipeline: the duplicate is read by the kernel that replaces the other, or in a later phase | `tests/minimal_kernels`, case inout_duplicates_late |
| normalization_test.py | older; cases added since | `byte_replace_no_inout` ByteReplaceByMask: copy the blocks with nothing to replace where the output has its own buffer | `` nfd --reintegrate=byte-replace -DisableInOutAttributes t ``; text: `` a{600}é `` |
| hexlines_test.py | 2026-10-19 `bb9602a54` | `asserts_empty_overflow` Pipeline: the space reserved after a buffer is within the limit of `--asserts=streams` | `` hexlines --asserts=streams -BlockSize=128 -thread-num=1 t ``; text: `` a{16384} `` |
| xlit_insertion_fold_test.py | older; cases added since | `unicode_source_offset` RE modes: the offset of match marks where the source is of code points | `` xlit --lines --rules-file=f0 f1 ``; text: `` :: [[:Greek:]] ;⏎p { } σ → x ;⏎π → p ;⏎ `` and `` pσ⏎σ⏎ `` |
| greptest.xml | older; cases added since | `filtered_rep_split_char` RE engine: no filtered repetition by part of a character in the UTF-8 indexed mode | `` icgrep '.[ая]{1,64}' t ``; text: `` аа⏎а⏎ `` |
| greptest.xml | older; cases added since | `start_after_items` RE compiler: `^` after other items keeps the matches that lead to it | `` icgrep '(?:b^\|x?^a)' t ``; text: `` ab⏎ba⏎ ``; and `` '(?!é)^[aé]' `` in the UTF-8 indexed mode |
| greptest.xml | older; cases added since | `string_repetition_lines` Regex engine: repeated strings do not match across a line break | `` icgrep '(c)\1(?:.\|de)+b' t ``; text: `` ccab⏎cca⏎b⏎ ``; and `` --re-mode=unicode 'x(?:a.ba)+' `` |
| filter_spread_merge.cpp | older; cases added since | `spread_fields` IDISA: PEXT and PDEP of fields narrower than 32 bits | `` filter_spread_merge spread d m -n=8 -fw=16 -BlockSize=256 ``; text: `` aaaabbbbcccc ``; text: `` 100110101101 `` — invalid IR, with BMI2 |
| filter_spread_merge.cpp | older; cases added since | `inout_duplicates` Pipeline: the inputs of a kernel removed as a duplicate have no reader | `` filter_spread_merge items d m -n=1 --separated-merge-by-mask ``; text: `` aaaabbbbcccc ``; text: `` 100110101101 `` — an assertion |
| greptest.xml | older; cases added since | `zero_length_repetition` REs: a repetition of `^`, `$`, `\b` and the like is one of them, or empty, not a loop (a crash) | `` icgrep '(?:\b\|$^)+a' t `` and `` 'b(?:\b)*a' ``; text: `` ba⏎a⏎ `` |
| — | | `dynamic_multithreading` Pipeline: dynamic multithreading makes valid code, and a thread it adds runs the function of a worker | `` hexlines --dynamic-multithreading --dynamic-multithreading-period=0 --dynamic-multithreading-add-threshold=1e9 --dynamic-multithreading-remove-threshold=-1 -TraceDynamicMultithreading -thread-num=4 -segment-size=128 t ``; text: `` (ab⏎){8192} `` |
| — | | `dynamic_multithreading` Pipeline: no more threads than `--thread-num=1` | the same with `` -thread-num=1 ``; text: `` (ab⏎){200} `` |
| — | | `dynamic_multithreading` Pipeline: an error for dynamic multithreading with phase boundaries | `` nfd --dynamic-multithreading -focus-layers=filter t ``; text: `` é `` |
| xlit_kept_captures_test.py | older; cases added since | `long_region` xlit: a region of more than 64 positions moved after a capture | `` xlit -segment-size=512 --rules-file=r t ``; rules: `` '#' ([a-c]+) ([0-9]+) ';' > $2 $1 ;⏎'%' ([a-c]+) ([x-z]+) ([0-9]+) ';' > $3 '=' $1 $2 ;⏎ ``; text: matches next to one another, with regions of 64, 65, 66, 202 and 3001 characters, and of 2 |
| possessive_strings_test.py | older; cases added since | `possessive_required` Possessive repetitions: each required item but the last is the longest that leaves a match for the next | `` icgrep '^(?:a+b?){2,3}+b' t ``; text: `` aab⏎ab⏎aabb⏎aabab⏎aababb⏎abaabab⏎ `` |
| possessive_strings_test.py | older; cases added since | `possessive_required` The same, of items that may be empty | `` icgrep '^(?:a*+b?){2}+a' t ``; text: `` aaba⏎ababa⏎aabab⏎ `` |
| possessive_strings_test.py | older; cases added since | `possessive_required` The longest match of an item of which one part varies in length | `` icgrep '^(?:a+[ab]){1,2}+b' t ``; text: `` aab⏎aabb⏎abaab⏎abaabb⏎ `` |
| possessive_strings_test.py | older; cases added since | `possessive_required` An error where the longest match is not found | `` icgrep '^(?:a+b|a+[bc]+)?+b' t ``; text: `` ab⏎ `` |
| provisional_lookahead_test.py | older; cases added since | `provisional_other_partition` Pipeline: a kernel with a provisional lookahead stride that is not the root of its partition has the items accessible of a stream of another partition | `` icgrep -o -UnicodeBasisMode -BlockSize=128 '[^a-z]{2,3}$' t ``; text: `` ⏎{126}AA.⏎a⏎ `` |
| grep_output_test.py | older; cases added since | `spans_of_nothing` RE engine: the spans, and the starts, of an RE with no alternatives (a crash) | `` icgrep -o '[a&&b]' t ``; text: `` ab⏎ `` |
| csv_tools_test.py | older; cases added since | `grapheme_clusters_csv` grepcsv: a doubled quote and a mark after it are one cluster of the field, with `--grapheme-indexing=cluster` | `` grepcsv --columns=b -x --grapheme-indexing=cluster '--regex=(?g)a.b' t ``; text: `` a,b⏎1,"a""⟨U+0301⟩b"⏎ `` |
| csv_tools_test.py | older; cases added since | `csv_boundaries` grepcsv: with a boundary in the RE (as for `(?g)`), the fields are searched with one quote for each doubled one | `` grepcsv --columns=b -x '--regex=(?g)[^a]+' t ``; text: `` a,b⏎1,"ba"⏎2,"""⟨U+0301⟩"⏎ `` |
| csv_tools_test.py | older; cases added since | `csv_matches_within` grepcsv: no empty match outside the fields selected | `` grepcsv --columns=b '--regex=\b{script}' t ``; text: `` a,b⏎x,-⏎x,y-⏎ `` |
| nested_pipeline_outputs.cpp | 2026-12-20 `4b10d5511` | `trace_buffers_overflow` -TraceDynamicBuffers: the array of the history of a buffer has the size of its entries (a crash after some expansions) | `` icgrep -TraceDynamicBuffers -thread-num=1 -segment-size=1 -filtered-rep-threshold=3 -c '(?:cd\|ef){3}' t ``; text: `` cdefcda{1000000} `` |
| greptest.xml | older; cases added since | `strings_within_lines` RE engine: the strings of `(s1\|s2\|…)*` are within a line, where a class has the line break | `` icgrep '1(?:ab\|[\x00-\x7f])*' t ``; text: `` 1ab⏎z⏎ ``; and `` '1(?:a\na)*' ``; text: `` 1a⏎a⏎ `` |
| greptest.xml | older; cases added since | `end_anchor_in_star` RE engine: an RE that ends with a repetition of none or more of `c$` may end before the line end | `` icgrep 'ab(?:c$)*' t ``; text: `` abcc⏎abc⏎ab⏎ `` |
| grep_output_test.py | 2026-12-02 `87ae1659e`; cases added since | `scan_text_length` ScanBatchKernel: the length of the text where an unterminated last line ends with a scan stride | `` icgrep -scanmatch-blocks=1 '' t ``; text: `` a{511} `` — a NUL was added to the line |
| csv_tools_test.py | 2026-12-10 `63543e13a` | `grepcsv_unicode` grepcsv: matches found at characters taken to their bytes | `` grepcsv '--regex=(?=.*y)y' t ``; text: `` c⏎é⏎y⏎ `` |

## Other tests

Tests with no bug of their own, or whose bug could not be shown again (below).

| Test | Added | Cases | First case |
| --- | --- | --- | --- |
| abc_test.py | 2026-09-20 `4149b358c` | 1 | `` icgrep 'ab*c' `` |
| csv2json_test.py | 2026-09-20 `4149b358c` | 1 | `` csv2json t ``; text: `` a,b⏎1,x⏎ `` |
| gb18030_test.py | 2026-09-20 `4149b358c` | 1 | `` gb18030 t ``; text: `` a\xa8\xa6\xd6Д9\xfc6⏎ `` |
| nfc_test.py | 2026-09-20 `4149b358c` | 1 | `` nfc t ``; text: `` e\u0301각u\u0323\u0308⏎ `` |
| nfd_test.py | 2026-09-20 `4149b358c` | 1 | `` nfd t ``; text: `` é각ǖ\u0323⏎ `` |
| u32u8_test.py | 2026-09-20 `4149b358c` | 1 | `` u32u8 t ``; text: `` a\u0000\u0000\u0000\xe9\u0000\u0000\u0000\xac \u0000\u0000\u… `` |
| u8u16_test.py | 2026-09-20 `4149b358c` | 1 | `` u8u16 -thread-num=2 t ``; text: `` aé€😀⏎ `` |
| test_sorting.cpp | 2026-10-08 `3ec81e748` | 1 | `` test_sorting '--test-filter=^(sortruns0\|runsort)$' `` |
| test_hex_decode.cpp | 2026-10-14 `41df85c9e` | 1 | `` test_hex_decode  `` |
| test_emptystreamset.cpp | 2026-10-16 `33e9cb1e1` | 1 | `` test_emptystreamset  `` |
| objcache_test.py | 2026-10-18 `ddbb24768` | 1 | `` hexlines -thread-num=3 -segment-size=1 t ``; text: `` ab⏎c `` |
| test_run_replace.cpp | 2026-10-19 `1f3d73f87` | 1 | `` test_run_replace  `` |
| re_preconditions.cpp | 2026-10-21 `28e319c91` | 1 | `` re_preconditions  `` |
| match_starts.cpp | 2026-10-21 `7844b91b8` | 1 | `` match_starts -e abc -e 'a[bc]d' -e '(?<=x)ab' -e 'ab(?=c)' -e '(?=ab)' -e '^qu' -e 'ab$' -e 'é[ab.]' f0 ``; text: `` the quick brown fox jumps over the lazy dog⏎queue quu qu qxu… `` |
| re_replacement.cpp | 2026-10-22 `d74512321` | 1 | `` re_replacement  `` |
| capture_spans.cpp | 2026-10-22 `e9fd8c8a3` | 1 | `` capture_spans -e '([a-zéè]+)@([a-zéèω]+)\.' -c 1 -e '([^ @.\n]*)@([^ @.\n]*)\.' -c 2 f0 ``; text: `` foo@bar.com and x@y a@.b @c.⏎café@crème.fr ψ@ω. @@⏎#ab12; #9… `` |
| xlit_engine_test.py | 2026-10-22 `ec48eb3a6` | 2 | `` xlit --capture-strings=0 --disable-engine-search-replace --rules-file=f0 f1 ``; text: `` \# ([a-z]+) \- ([0-9]) \; → $1 \= $2 ;⏎ ``; text: `` abx cd abc. abcd #ab-1; #k-23; #-4; cdcd #ké-2;#é-5;⏎x#a-9;⏎ `` |
| region_reversal.cpp | 2026-10-22 `ab89a3f4d` | 1 | `` region_reversal f0 '-b= ,;' ``; text: `` the cat sat on the mat⏎café crème, brûlée; naïve⏎⏎ψ@ω. 日本語のテ… `` |
| reversed_lookahead_test.py | 2026-10-22 `d638d238f` | 1 | `` icgrep 'x(?=(?:a*b)*c)' t ``; text: `` xaabbc⏎xaa⏎ `` |
| multiplexed_alphabet.cpp | 2026-10-22 `ae8ab6d66` | 1 | `` multiplexed_alphabet  `` |
| multiplexed_engine.cpp | 2026-10-22 `49ee07a90` | 1 | `` multiplexed_engine f0 -e 'e:[a-c]+d' -e 'e:(?i)café' -e 'e:x(?=(?:ab\|c)+d)' -e 'e:foo(?![a-z]*bar)' ``; text: `` yab23foocd c ⏎byqa<b>23cd;本 CAFÉ a1ab1q<p>CAFÉxcdc⏎@ z1a <b>… `` |
| test_circular_buffer.cpp | 2026-10-23 `d75b494a1` | 1 | `` test_circular_buffer  `` |
| local_carries.cpp | 2026-10-24 `428f91159` | 2 | `` local_carries f0 '-adv=3,70,200' -object-cache-salt=local_carries_test -LocalCarries=false ``; text: `` \xc3n>Y\xf7Z?\xd4S\u001c\x92\xe4i]v\x9e\xd5Ӵ&Fx\u0003\xad\xa… `` |
| wcount_files_test.py | 2026-10-27 `c19888854` | 1 | `` wcount -r --exclude-per-directory=.gitignore ign `` |
| xlit_prefix_runs_test.py | 2026-10-29 `71749b4e9` | 2 | `` xlit --rules-file=f0 f1 ``; text: `` p \+ k → x \| p ; p \+ g → yz \| p ; p a → A ; \+ k → K ; \+ g… ``; text: `` k+k+ga g+gk +ka k++ka pa p+k a+g⏎k+g+{600}ka⏎ `` |
| xlit_chain_revisits_test.py | 2026-10-30 `ef4e202f9` | 1 | `` xlit --rules-file=f0 f1 ``; text: `` ⏎$e = [aeiouAEIOU] ;⏎$acc = [[\u0300-\u0345] - [\u0338]] ;⏎x… ``; text: `` a\u0304i\u0304i\u0301I ai j\u0304i v\u0304I va x\u0304i i\u0… `` |
| xlit_mark_run_edits_test.py | 2026-10-30 `1317f8cfa` | 1 | `` xlit --rules-file=f0 f1 ``; text: `` ⏎:: [a-z \u0300-\u0330] ;⏎$m = [\u0316-\u0330] ;⏎t \u0323 → … ``; text: `` t\u0330\u0308 t\u0323\u0308 t\u0308 s\u0323\u0330\u0304 s\u0… `` |
| xlit_fixed_captures_test.py | 2026-10-31 `11eb18fd0` | 1 | `` xlit --rules-file=f0 f1 ``; text: `` ⏎e { (\u0306) r → r $1 ;⏎(\u0304) ([{on} {ng} i n o u]) → $2… ``; text: `` e\u0306r \u0304on \u0304ong \u0304o \u0304n\u0304 a\u0304 \u… `` |
| xlit_kept_captures_test.py | 2026-10-31 `a9e44f8d8` | 1 | `` xlit --rules-file=f0 f1 ``; text: `` ⏎$L = [a b] ;⏎$V = [o u] ;⏎$F = [a b k] ;⏎$T = [1 2 3] ;⏎$L … ``; text: `` aobub aok bo9k ao9bo ouk aobo⏎aob{300}⏎ `` |
| xlit_possessive_lookahead_test.py | 2026-10-31 `0e561c416` | 1 | `` xlit --rules-file=f0 f1 ``; text: `` $cons = [{m\u0325}{d\u0361\u0292} b d m] ;⏎yw } $cons* [x \u… ``; text: `` ywm\u0325⏎ywm\u0325x⏎ywd\u0361x⏎ywd\u0361ʒ⏎ywd\u0361ʒx⏎qqu\u… `` |
| xlit_context_strings_test.py | 2026-11-01 `22d03949b` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` $e = [{ab} b] ;⏎a $e* { c → X ;⏎g [{gh} h] { i → Y ;⏎k [{kl}… ``; text: `` abc⏎aabc⏎abbc⏎ababc⏎ac⏎aababc⏎ghi⏎gghi⏎klm⏎kklm⏎pq⏎ppqq⏎ppq⏎… `` |
| xlit_text_anchors_test.py | 2026-11-01 `85277dbd7` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` a [^b] → X ;⏎^ k } g → Y ;⏎n $ → N ;⏎$B = [\u0020 $] ;⏎q $B … ``; text: `` a⏎ac⏎ab⏎kg⏎xkg⏎k⏎en⏎ene⏎xq⏎xq y⏎xqy⏎o- ⏎o- p⏎o.⏎o. ⏎4⏎4h⏎45⏎… `` |
| xlit_run_strings_test.py | 2026-11-01 `b45845a25` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` [{i\u032f} i ɪ]+ → i ;⏎[{u\u032f} u w]+ → u ;⏎ab → X ;⏎b\u032f → Y ;⏎ ``; text: `` i⏎ii\u032f⏎i\u032fi⏎ii\u032fɪ⏎\u032f⏎i\u032f\u032f⏎iɪa⏎ai\u0… `` |
| xlit_insertion_revisit_test.py | 2026-11-01 `920d7551f` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` $c = [bcdfg] ;⏎c → K ;⏎($c) ($c) → \| $1 a $2 ;⏎b → B ;⏎d → D ;⏎ ``; text: `` bc⏎cb⏎bcd⏎cc⏎ `` |
| xlit_prefix_run_contexts_test.py | 2026-11-01 `19d0a02a2` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` ^ { t } t → X ;⏎t \u0361 → \| t ;⏎t → T ;⏎ ``; text: `` tt⏎t\u0361t⏎tt\u0361⏎t\u0361\u0361t⏎xt\u0361t⏎tt\u0361a⏎t\u0… `` |
| xlit_prefix_run_exceptions_test.py | 2026-11-01 `07b1a4c13` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` t \u0361 s a → A ;⏎t \u0361 s i → I ;⏎t \u0361 s } [\u0020 $… ``; text: `` t\u0361sa⏎t\u0361\u0361sa⏎t\u0361\u0361\u0361si⏎t\u0361se⏎t\… `` |
| xlit_prefix_run_revisits_test.py | 2026-11-01 `9238f5c0c` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` \~ } t s u → ;⏎fu \~ → \| f ;⏎t → T ;⏎s → S ;⏎u → U ;⏎f → F ;⏎ ``; text: `` a~tsu⏎a~tsu~⏎fu~tsu⏎a~fu~⏎~tsu⏎a~tsfu~⏎fu~u~⏎ `` |
| xlit_repeated_captures_test.py | 2026-11-01 `5c1ed53ee` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` ([bcd]) ː → $1 $1 ;⏎([xy]) ([pq]) w → $2 $1 $2 ;⏎dd → D ;⏎ː → L ;⏎ ``; text: `` bː⏎cːa⏎dːː⏎ː⏎abː⏎xpw⏎yqw⏎xqwz⏎dd⏎bːcː⏎xpwyqw⏎ `` |
| xlit_blocking_marks_test.py | 2026-11-01 `f2cb92480` | 1 | `` xlit --lines --fused-priority=0 --rules-file=f0 f1 ``; text: `` $m = [\u0304] ;⏎i $m → \| i i ;⏎$m → ;⏎i\~e → \| ye ;⏎i → I ;⏎… ``; text: `` i\u0304⏎i\u0304\u0304⏎i\u0304\u0304a⏎yi\u0304⏎ki\u0304\u0304… `` |
| xlit_mark_run_lookahead_test.py | 2026-11-02 `2bc2e73a1` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` $notAbove = [^\p{ccc=0}\p{ccc=Above}] ;⏎$notHAccent0 = [^\u0… ``; text: `` h\u0316\u0304⏎hh\u0316\u0304⏎hhh\u0316\u0304⏎kh\u0316\u0304⏎… `` |
| xlit_insertion_fold_test.py | 2026-11-02 `8f13868d4` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` μ → m ;⏎π → p ;⏎a { υ (\u0301*) } → $1 f ;⏎ ``; text: `` .ͺμπ⏎ͺμπ⏎μπ⏎.μπ⏎αμπ⏎μ⏎ `` |
| xlit_lookahead_strings_test.py | 2026-11-02 `86cf1f797` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` $end = [$ ];⏎$cons = [ m {m\u0325} n t d {d\u0361ʒ} s ];⏎y }… ``; text: `` ym⏎ym ⏎ym\u0325⏎ym\u0325 ⏎ymx⏎ym\u0325x⏎ym\u0325\u0325⏎yd\u0… `` |
| xlit_capture_strings_test.py | 2026-11-02 `06ce8fcce` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` $vowel = [aeiouy];⏎$cons = [ m {m\u0325} n p b t d l r ];⏎si… ``; text: `` a⏎ban⏎sia⏎bam\u0325⏎⏎sim\u0325o⏎ `` |
| xlit_leading_runs_test.py | 2026-11-02 `3d94638d0` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` $zmedialra = [ျၾ-ႄ];⏎($zmedialra)+ → ြ ;⏎ြ* ႊ → ွ ှ;⏎ြ → ွ ;⏎ ``; text: `` ြႊ⏎ႊ⏎ြြႊ⏎ြ⏎ြြx⏎ျြႊ⏎ၾႊ⏎xြႊb⏎ `` |
| xlit_run_contexts_test.py | 2026-11-02 `5032fb2ca` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` ^ { a+ } [^bd] → ;⏎a+ $ → ;⏎a b+ } c → X ;⏎a → q ;⏎b → y ;⏎ ``; text: `` aab⏎aa⏎ba⏎baa⏎abbc⏎abc⏎abbd⏎aad⏎a⏎bb⏎⏎ `` |
| xlit_walk_runs_test.py | 2026-11-02 `b374fdbca` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` $umedial = [ျ-ှ];⏎($umedial*) ([ေ]+) ($umedial*) → $1 $3 $2;⏎ ``; text: `` ြေေှ⏎ှေေေွ⏎ျေွိဲ္ေှ⏎ြေှေှ⏎ေှ⏎ှေ⏎ေ⏎ြွေျှကေျ⏎ေေျြေွ⏎ `` |
| xlit_split_runs_test.py | 2026-11-02 `f4ca44892` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` ့+ → ့;⏎ ``; text: ``  ့⏎ ့့⏎  ့⏎ ိ⏎  ိ⏎ ​ ု⏎ေ့က⏎ေေ့့တ⏎ ေ့့့ခ⏎ေ့x⏎့့့⏎ေက⏎ေေက⏎ ေ့က ့⏎x  ျ⏎ `` |
| xlit_context_capture_strings_test.py | 2026-11-02 `3987326eb` | 1 | `` xlit --lines --rules-file=f0 f1 ``; text: `` $VOWEL = [ َ ِ  ُ  ٓ ا و ی];⏎$IPA_CONSONANT = [ m n p b t d … ``; text: `` t\u0361ʃّ⏎ʃّ⏎d\u0361ʒّa⏎ّ⏎aّ⏎mّّ⏎\|ّ⏎tّ⏎t\u0361ʃّّ⏎xd\u0361ʒّ… `` |
| xlit_front_letters_test.py | 2026-11-04 `3471879aa` | 1 | `` xlit --rules-file=r t ``; rules: `` $glower = [[:Greek:] & [:Ll:]] ;⏎$beforeLower = [:M:]* [[:La… ``; text: `` α\u0314ε\u0314 `` |
| xlit_converted_star_contexts_test.py | 2026-11-04 `65350b3ce` | 1 | `` xlit --rules-file=r t ``; rules: `` α → a ;⏎[aρ] [:M:]* { σ → S ;⏎σ → s ;⏎ ``; text: `` α\u0301\u0302σ βσ `` |
| xlit_capture_variants_test.py | 2026-11-05 `d97c03f75` | 1 | `` xlit --capture-strings=0 --lines --rules-file=f0 f1 ``; text: `` ([bdpt]) ʲː → $1 ːʲ ;⏎([bdpt]) ʷː → $1 ːʷ ;⏎([bdpt]) ˠː → $1 ːˠ ;⏎ ``; text: `` ap⏎ʲdˠːːˠːːbːʷ⏎ːːːʷʷpbd⏎ʷpd⏎ːˠpʷ⏎ːːpʷdbːː⏎pb⏎aadː⏎ːːbd⏎ʲʲːˠp… `` |
| tool_io_test.py | 2026-11-12 `a98d1168e` | 1 | `` icgrep -thread-num=1 -c apple f0 - f1 ``; text: `` apple⏎banana⏎ ``; text: `` apple pie⏎cherry⏎ `` |
| xlit_utf8_mode_test.py | 2026-11-13 `f9166a522` | 2 | `` xlit --utf8-mode=1 --input-errors=replace Thai-ThaiSemi f0 ``; text: `` \u0301ก\xc3 ค.9⏎Z𐍈9中ค  a\u0301 งก\xf0\x9f 中 .9€ก\u0301คก  中ง… `` |
| test_data_rearrangement.cpp | 2026-11-14 `d357e8021` | 1 | `` test_data_rearrangement '--test-filter=^rearrange_multi_unit_(delim\|last\|unterminated)$' `` |
| xlit_divcode_test.py | 2026-11-15 `19439eadf` | 2 | `` xlit -object-cache-salt=xlit_divcode_test --apply-shape-groups=0 --rules-file=f0 -enable-object-cache -trace-o… ``; text: `` ab > XYZ ; [bZ] { cd > KL ;⏎ ``; text: `` icdiB😀bihbdéΑB..yäj😀中gfiaΩc.kmyäA⏎-dΩazzgüyqäi文⏎中hhz中Βc文Βü.f… `` |
| xlit_fused_captures_test.py | 2026-11-20 `721cb699c` | 1 | `` xlit --rules-file=r t ``; rules: `` $V = [aeiou] ;⏎([hk] q w? $V q) → $1 4 ;⏎($V q) → $1 5 ;⏎ ``; text: `` kqiqw `` |
| xlit_region_separators_test.py | 2026-11-20 `26ee2c7bb` | 2 | `` xlit --lines --rules-file=f0 f1 ``; text: `` $c = [bcdfg] ;⏎($c) \' → \| $1 ;⏎$c → C ;⏎ ``; text: `` dgc⏎a⏎f⏎cadcc⏎gcdc⏎gcacd⏎acaagc⏎ca⏎fg⏎ac⏎fadca⏎dfcac⏎cadga⏎f… `` |
| xlit_utf8_masks_test.py | 2026-11-20 `611834086` | 1 | `` xlit --rules-file=f0 f1 ``; text: `` :: [abcü] ;⏎ab → X ;⏎bc } a → Y ;⏎ü → u ;⏎ ``; text: `` bc 中aqß axécqßü中é😀ß⏎⏎ßübxüxéx😀😀qxxaaßßxxbcß中⏎  ßxßübacüxxbéc… `` |
| xlit_static_apply_test.py | 2026-11-22 `1e490f85d` | 1 | `` xlit --lines -thread-num=4 -segment-size=1 --rules-file=f0 f1 ``; text: `` x → a ;⏎[aQ] { b → Q ;⏎bcd → V ;⏎cd → W ;⏎mn → MNO ;⏎k → kh … ``; text: `` xbbd⏎xbcdbd⏎mnxbd⏎kcdxbbbbbbbbbbbd⏎bcdcdpqq⏎xbmnbbd⏎qpqxbcd⏎xbd⏎ `` |
| xlit_split_components_test.py | 2026-11-23 `14de09b51` | 1 | `` xlit --lines --split-components=0 --rules-file=f0 f1 ``; text: `` a { b → c ;⏎a → x ;⏎x { y → z ;⏎d → e ;⏎e → f ;⏎m → n ;⏎pq →… ``; text: `` ab⏎xyab⏎de⏎ede⏎mnpq⏎qab⏎xy⏎axy⏎bde⏎ `` |
| xlit_class_layer_test.py | 2026-11-25 `5119cb5a3` | 1 | `` xlit --rules-file=f0 --utf8-mode=1 --divcode-groups=0 --class-layer-report --class-layer=1 f1 --entity-groups=0 ``; text: `` θτ →  ;⏎μσ → AHE ;⏎αψ → B ;⏎ις →  ;⏎ζν →  ;⏎ηχ →  ;⏎θ → g ;⏎… ``; text: `` нז😀νσჟωօძοთэκχנלςեψუם⏎ღжա32ძπჩძזνяμფйղלлრеშնქกхбცშขчאωტ ρღπ … `` |
| string_set.cpp | 2026-11-26 `721d43b7e` | 1 | `` string_set -set f0 f1 -backward -mux ``; text: `` 65 69 26A⏎65 31E⏎ ``; text: `` \u031ei\u0308beieɪneie\u031en中iɪɪɪ\u0361niiiee\u031eɪ\u031ee… `` |
| xlit_entity_test.py | 2026-11-26 `60bf2f505` | 2 | `` xlit --rules-file=f0 --lines --utf8-mode=1 --entity-groups=0 f1 ``; text: `` ⏎$S = [ $] ;⏎$S {a} → X ;⏎a } [$] → E ;⏎a } [ $] → F ;⏎a → z ;⏎q → ;⏎ ``; text: `` a⏎qa⏎aa⏎ a⏎a a⏎qqa⏎b a q⏎aq⏎qqaa⏎⏎a⏎ba⏎qa a⏎a⏎qa⏎aa⏎ a⏎a a⏎q… `` |
| test_cumulative_sum.cpp | 2026-11-29 `1555b00eb` | 1 | `` test_cumulative_sum  `` |
| test_name_writers.cpp | 2026-11-30 `f03e03325` | 1 | `` test_name_writers '--test-filter=^(hangul_u21\|cjk_u8_lookahead)$' `` |
| test_name_escapes.cpp | 2026-11-30 `4b3d514c7` | 1 | `` test_name_escapes  `` |
| test_name_any_fast.cpp | 2026-11-30 `8e9929365` | 1 | `` test_name_any_fast '--test-filter=^name_any_fast_short$' `` |
| test_name_any.cpp | 2026-11-30 `ea45c03a1` | 1 | `` test_name_any '--test-filter=^name_any_short$' `` |
| test_hex_any_utf8.cpp | 2026-12-01 `14d2c6a74` | 1 | `` test_hex_any_utf8 '--test-filter=^surrogates_(long\|short)_replace$' `` |
| xlit_roundtrip_test.py | 2026-12-02 `8467baf63` | 1 | `` xlit Any-Hex/Java f0 ``; text: `` The quick brown fox jumps over the lazy dog. 0123456789 !"#$… `` |
| xlit_thai_break_test.py | 2026-12-03 `f03e23874` | 1 | `` thai_break f0 ``; text: `` ภาษาไทยง่ายนิดเดียว⏎ก⏎กก⏎กกก⏎กกกก⏎กกกกก⏎กกกกกก⏎กฎหมาย⏎กฎหมาย… `` |
| xlit_unobserved_normalization_test.py | 2026-12-03 `d418e36e1` | 1 | `` xlit --lines --show-normalization-peephole --rules-file=f0 f1 ``; text: `` :: NFD ;⏎\u0574 → m ;⏎:: NFC ;⏎ ``; text: `` մְִ⏎մְִ⏎մé⏎e\u0301մ⏎a\u0301\u0323⏎aé⏎a\u0323\u0301b⏎ `` |
| xlit_nfd_ordering_test.py | 2026-12-03 `47659a807` | 1 | `` xlit --lines --show-normalization-peephole --utf8-mode=1 --rules-file=f0 f1 ``; text: `` :: [\u0E00-\u0E7F] ;⏎:: NFD ;⏎\u0E01 \u0E38 \u0E48 → X ;⏎:: NFC ;⏎ ``; text: `` กุ่⏎กุ่⏎ก่⏎ขุ่กุ่⏎e\u0301\u0323 กุ่⏎ `` |
| xlit_any_hex_utf8_test.py | 2026-12-03 `ece6b11fc` | 1 | `` xlit Any-Hex/Java f0 ``; text: `` \u0001\u0009⏎AcdϧϨ߿ࠀ࿿က✏✐퟿\ue000�￿𐀀𘚟𘚠😀󿿿􀀀󴈿󴉀􏿿⏎󾚚ݗǺ􃥳팀Y+ޟኸΫ񠨱轃$>⏎… `` |
| xlit_utf8_prefix_runs_test.py | 2026-12-07 `b1e59a239` | 1 | `` xlit --utf8-prefix-runs --rules-file=f0 f1 ``; text: `` a → A ; é → E ; ሀ → ha ; ለ → la ;⏎:: Null ;⏎([cᎠ]) \- → ΩΩ \| $1 ;⏎ ``; text: `` a~~ é~ ह~~~ 😀~ b~ ሀ፟፟ለ፟ ሁ፟a ሇ፟፟፟ b𝔸ß፟b c-- Ꭰ-d- -c⏎x~ ~a ሀ ፟… `` |
| xlit_utf8_deleted_runs_test.py | 2026-12-07 `34383bd0d` | 1 | `` xlit --rules-file=r t ``; rules: `` з щ ö → Ж ;⏎🐱 з щ → 𝔸 ;⏎k → K ; m → M ; з → Z ; щ → W ; o → … ``; text: `` kmo k'mo km'o km''o k'm'o зщö з'щö зщ'ö 🐱зщ 🐱'з'щ'ö 🐱з'щ щ'ö… `` |
| test_span_replace.cpp | 2026-12-10 `4fc868f1d` | 1 | `` test_span_replace '--test-filter=^span_(dense_drop\|short_replace\|odd_length)$' `` |
| regex_doc_examples.py | 2026-12-13 `065a8c2f1` | 1 | `` icgrep -c '(?i)\bpr\w+' t ``; text: `` Pro⏎x⏎ `` |
| test_host_cpus.cpp | 2026-12-14 `ff0d1180d` | 1 | `` test_host_cpus  `` |
| test_region_rearrangement.cpp | 2026-12-23 `2123e80d6` | 1 | `` test_region_rearrangement '--test-filter=^in_place_(reorder\|missing\|long)$' `` |
| state_scan.cpp | 2026-12-23 `1bb16d46c` | 1 | `` state_scan f0 ``; text: `` \xaa\xaa\xaa\u0000\xbe\xe4\u001bU\u0000\xaa\u001bU\xffU\xffD… `` |
| test_reversed_stash.cpp | 2026-12-24 `db31b948c` | 1 | `` test_reversed_stash --quick -BlockSize=128 `` |
| filter_spread_merge.cpp | 2026-12-24 `7393a9c2a` | 4 | `` filter_spread_merge filter d m -n=8 ``; text: `` the quick brown fox jumps over the lazy dog, twice around the park ``; text: `` 10010{13}1 `` |
| re_relax_lookaheads.cpp | 2026-12-24 `a841b7293` | 1 | `` re_relax_lookaheads  `` |
| index_test.cpp | older; cases added since | 1 | `` index_test '--test-filter=^long_runs_6' `` |

Not reduced:

- json_test.py (2026-09-20 `4149b358c`)
- json_perf_test.py (2026-09-20 `4149b358c`)
- option_registration_test.py (2026-11-11 `d907319c4`)
- xlit_ct.py (2026-11-20 `b54ce6d58`)
- lookaround_fuzz.py (2026-11-21 `55bbb7674`)
- thai_break_check.py (2026-12-03 `61e38fdc1`)
- thai_break_equations.py (2026-12-03 `7cab36383`)

The json tests need the research tool `json`, which is not built by default;
option_registration_test only runs every program's `--help`; the rest are
fuzzers and reference models that ctest does not run.

## Fixes without a confirmed minimal case

Tried: the tests' own cases gave the same results with and without the fix on
this machine, so none is claimed as a reproduction.

- `721cb699c` tconv: capture rules of fixed sequences of sets as fused string rules (--capture-strings)
- `c9d917b16` RE engine: spans and unique-prefix starts of externals in code units, with UTF-8 indexing (am_FONIPA-am)
- `e051f8cbd` Partitioning: do not transfer a kernel ahead of an independent consumer partition
- `c5fb4b075` RunFilter/RunMerge: mark run starts without lookahead; block-relative addressing
- `a74072582` Pipeline signatures: family names after the kernels are declared (nested warm runs)
- `351bcb1bb` Pipeline: a kernel with provisional strides is not state free
- `540ed577e` nfd: fix -SeparatedPipelineStages=2 output without -ByteMerging
- `99154d71f` utf: classes on UTF-8 bytes lost at block boundaries in nested partitions
- `3ec81e748` Sort runs with an odd-even merge network; NFC sorts in 21-bit space

Not tried: `7816c6791` and `b2c784de8` could not be reverted on their own, and
`0eda90a48` concerns an assertion of debug builds.

- `7816c6791` Restore internal scalars of kernels read from the object cache
- `b2c784de8` re, pablo: RE kernels of anchors alone given the text; Pablo kernels without inputs refused
- `0eda90a48` RunIndex: allow six index streams, and reject more in all builds

Features that also correct or extend behaviour; not tested separately.  Their
tests are in the second table.

- `254820950` csvcut: multibyte UTF-8 delimiters kept whole; headers split on the delimiter
- `66059c856` csv: spaces outside the quotes of quoted fields
- `1e82158a4` csv: CSV rules for headers and --columns; csv2json without column options; csvgrep --keep-header
- `e9fd8c8a3` Search and replace with references to captures (modes plan, milestone 7)
- `ec48eb3a6` tconv: single-rule groups by the engine's search and replace (milestone 8)
- `a351464a9` RE engine: references in any order, copies, $0; captures on UTF-8; region moves
- `26ee2c7bb` tconv: one run for --lines for every component (masked transforms steps 10 and 11)
- `b0966aa91` tconv: mixed UTF-8/Unicode modes (masked transforms step 13)
- `1ab647859` ldml, tconv: rules whose after contexts see beyond a filtered run
- `f54649389` tconv: repeated sets in converted before contexts resolved by the While loop (round-replacement §1C, second increment)
- `5353fe941` tconv: string selection depending on converted rules in the While loop (step 3(b))
- `5a372fd94` tconv: DeferredPlan's blocking closure by a While loop, not 8 unrolled steps
- `a78e5d173` Permutation terms: suffix-disjoint concatenations of character classes
- `5a06407b6` matchSpanPipeline: alternatives sharing a star spanned as one chain
- `a05d2739b` Colouring R{m,}: approximate spans past the region limit, never an error

Later fixes that need no case:

- `8b634ca8` xlit: no hybrid for captures at the end of a filtered run (issue #51):
  since `8484a8e6` the hybrid matches such patterns on its text decoded, and the
  bug no longer shows without the fix.  xlit_filter_run_end_test, in the core
  tier, runs the rules that did.
- `25442514` FilterByMask: do not skip half blocks in the table for i8 and i16:
  a change of speed only.

## A bug fixed after `92e2ecb9a`

No case here covers it, as the suite is based on `92e2ecb9a`, which has the bug.
Nested pipelines of fixed rates could write zeros in place of a part of the
output, with exit status 0.  It is fixed by `d79e1fcfe`: when a kernel ended, the
clearing of its unwritten output rounded the end of the range up from an offset
in the circular buffer, not from the item position, and so zeroed items not yet
read if the capacity was not a multiple of the alignment.  It is not a race, and
occurs at every block width; with one thread it depends only on the length of the
input.  On an input of 1103 bytes, this fails in every run without the fix:

    nested_pipeline_outputs -expand=7 -runtime -fixed -stages=1 -stage-kernels=1 \
        -stage-extra=1 -segment-size=1 -thread-num=1 -BlockSize=128 text
