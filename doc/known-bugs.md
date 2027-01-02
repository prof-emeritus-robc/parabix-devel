# Known bugs

Open bugs of Parabix and its tools, each with how to reproduce it and how it
was last confirmed. Behaviour of ICU, uconv and CLDR goes in
[ICU-uconv-CLDR-issues.md](ICU-uconv-CLDR-issues.md); limitations by design
go in the open-work sections of the design documents.

An entry is removed when its bug is fixed; the fixing commit says so.
`build23` in the confirmations is a build with LLVM 23.

## Pipeline

- **A stream set replaced in place can be read after that by a kernel that reads
  it at a varying rate.** The readers of the base of an `InOut` output are
  scheduled before the kernel that replaces it, but one that reads at, say,
  `PopcountOf` a mask can have items left for its next segment, or for its next
  call in the same one, and these are replaced by then. Nothing is reported.
  Reproduction (bit streams): with the mask `(1.){3000}` and a stream set `B`
  of `(11.){2000}` made by a `StreamSelect`, `SpreadByMask(P, mask, B, S)` and
  `MergeByMask(P, mask, {{X, R, Unmarked::InPlace(B)}})`: `S` is wrong, and right
  with `-DisableInOutAttributes`. `MergeByMask` replaces a copy if its own items
  read the base; no such use is known in the tools. *Probable fix:* an error, or
  a buffer of its own for the output, where a reader has no fixed rate. *Last
  confirmed:* 2027-01-01, LLVM 18 (a temporary test).

## Pablo

- **An `If` in a `While` can lose a carry, with the default compressed
  carries.** If the `If` is entered in two iterations of one block, the second
  time overwrites the summary of its carries written the first time
  (`CarryManager::writeCarryOutSummary`, `lib/pablo/compiler/carry_manager.cpp`),
  while the carries themselves are ORed. If only the first had a carry-out, the
  `If` may be skipped in the next block, and the carry is lost. The summary of a
  `While` nested in a `While` is written in the same way (not tested).
  Reproduction: a Pablo kernel with the loop of [pablo.md](pablo.md) §1.2, where
  a part of `pending` is advanced by 8 in an `If` on that part: of 20,000 random
  positions 54 are wrong, and none with `-CarryMode=BitBlock`, where the summary
  of a single carry is the carry itself. Advances by 64 or more are not affected.
  *Probable fix:* treat an explicit summary in a loop as the carries are: clear
  it when it is read, and OR into it. *Last confirmed:* 2027-01-01, build23 (a
  temporary probe kernel).

- **`-CarryMode=BitBlock`: an `If` whose only carries are those of a
  non-carry-collapsing `While` tests the loop's bookkeeping as its summary.**
  `CarryManager::analyse` (`lib/pablo/compiler/carry_manager.cpp`) gives such
  an `If` a summary borrowed from its first nested scope. The state of a loop
  with `setRegular(false)` is `{capacity, last incoming carry iteration,
  carry state pointer}` (`NestedCapacity`, `LastIncomingCarryLoopIteration`,
  `NestedCarryState`), so `readCarryInSummary` loads a whole BitBlock from
  `NestedCapacity`: the two counts with 128-bit blocks, and also the pointer
  and 8 bytes beyond the struct with 256-bit blocks. The capacity is nonzero
  once the loop has allocated its carry states, so the `If` is entered in
  every later block. No carry is lost, as the pending-carry count is among
  the bits read, but the `If` is never skipped and the load overreads. The
  default compressed carry manager gives an `If` holding a `While` an explicit
  summary and is not affected; no kernel has such an `If` now (the only
  non-regular loop, `kernel/util/nesting.cpp`, is at the top level).
  Reproduction: a Pablo kernel with `pb.createIf(c, ib)`, where `ib` holds only
  `ib.createWhile(pending, wb)` with `setRegular(false)` and an `Advance` in
  `wb`, compiled with `-CarryMode=BitBlock -ShowUnoptimizedIR`: the If's test
  loads `<2 x i64>` through `getelementptr { i64, i64, ptr }, …, i32 0, i32 0`
  (the output is that of the default mode). *Probable fix:* in `analyse`, do
  not borrow from a non-carry-collapsing nested scope: give the `If` an
  explicit summary (as for two or more carries), into which the loop's
  carry-out accumulator is combined on leaving it, or else test
  `LastIncomingCarryLoopIteration != 0` for the borrowed summary. (The fix of
  summaries borrowed from regular loops, read at the loop selector, applies
  only where the borrowed element is a carry pack.) *Last confirmed:*
  2026-12-20, build23 (a temporary probe kernel).

## icgrep

- **`\b{script}` takes an ill-formed byte as a character of no script.** Ill-formed input is U+FFFD,
  whose script is Common, as that of the line feed is. `printf 'b\xef\xbf\xbd\nbb\xff\n' | icgrep '.\b{script}$'`
  matches line 2 but not line 1. In the UTF-8 indexed mode, the classes of the property have no
  bit at the code units of an ill-formed subpart. (Not with `--grapheme-indexing=index` or `=cluster` and `(?g)`.)
  *Probable fix:* give them the classes of U+FFFD in `UnicodePropertyLogic`, as
  `CodeAtMarks` does for multiplexed codes. *Last confirmed:* 2027-01-01, a build with LLVM 18.

- **The span of a match of one character after `^` has the line end before it, after an empty line.** With one
  position for each character (byte mode, Unicode and grapheme cluster indexing),
  `RE_PipelineBuilder::uniquePrefixSpans` shifts the end, which is at its own prefix, back past it. Lines are cut
  from the text before the spans are shown, so icgrep's output is right. Reproduction:
  `printf '\n\nb' > t; match_starts -spans -characters -e '^a*[be]' t` marks the second line feed too.
  *Probable fix:* keep an end that is at its own prefix in place, as with an index. *Last confirmed:*
  2027-01-01, a build with LLVM 18.

- **A possessive repetition of two or more required strings can fail to match.** Of
  alternatives that are strings (or sets of characters), each repetition takes the
  longest, also where the next one required then cannot match: `^(?:aa|[ab]){2}+`
  does not select `aa`, which two single characters match. ICU does the same,
  so xlit needs it, but the longest repetition of `doc/pxre.md` §3.5 exists
  (`unambiguousStrings`, `lib/re/transforms/resolve_possessive.cpp`). Other items are
  resolved as documented. *Last confirmed:* 2027-01-01, LLVM 18, ARM64.

## xlit

- **Before contexts beside a rule with a repeated segment.** ICU matches a before
  context against the converted text. Where the group also has a rule whose segment is
  matched by the regular expression engine, a rule of more than one character may see
  the text as given instead. Reproduction: `([bc]+) [bk] > $1 3 ; [^a] { a [^b] [^c] > Z ;`:
  `aaaaa` gives `Zaa` (ICU `ZZ`); without the first rule it is right.
  *Last confirmed:* 2027-01-01, a build of `xlit-fixes` with LLVM 18.
