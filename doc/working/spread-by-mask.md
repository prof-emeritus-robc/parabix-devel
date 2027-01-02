# Working plan: a unified SpreadByMask and MergeByMask

Status: 2027-01-01. Merged into master: stages 0 to 2, and stage 3 but for (g), which is on the branch. (Master has all of the branch `spreadbymask-refactor` since `f7a7d6b16`.) **How the code works now is in [spread-by-mask.md](../spread-by-mask.md)**; this plan keeps the measurements, the reasons and [the stages still to do](#6-stages). Measurements not said to be of the integrated kernels come from a throwaway prototype.

Decided: the integrated kernel chooses run copying or expansion and deposit itself, from the architecture and the mask; in-place (`InOut`) forms are a supported alternative; `FilterByMask` is left to a separate plan.

## Summary

- **Interface.** One call takes a mask and a list of (source, output) stream set pairs. The existing signature stays as a wrapper, so the ~140 current calls compile unchanged.
- **Spread is a merge.** `SpreadByMask`, `ExpandFilter`, `ByteReplaceByMask`, `MergeByMask` and `RunMerge` differ only in what goes at the 0 positions of the mask: a constant, a stream already in place, or a second compacted stream. One interface covers all five.
- **The masks of the tools are of two kinds** ([below](#the-masks-that-the-tools-have)). UTF-8 indexing and decompositions take the general path in every block, and no mode chosen by the mask helps them. Rare longer strings and reintegration are mostly empty blocks, blocks of all 1s and long runs, and there the modes save up to about 85%.
- **The general path matters most, and takes about half the time by words on AVX2.** With 8 streams, about 240 cycles per 512 positions became about 140.
- **Fusion alone gains nothing on the general path**, and tends to cost time on AVX2 with 16 streams, where it runs out of registers.
- **Empty and Realign give most of the gain of the modes.** The Runs mode, chosen by the transition count, adds a clear gain without BMI2, about 10% on AVX-512 for some masks, and nothing on AVX2 with BMI2, where it costs time with 1 stream.
- **The kernel decides, not the caller.** The architecture sets the limits when the kernel is generated; each block's mask is compared with them at run time. The break-even for copying byte runs ranges from about 1–2 transitions per 512 positions (AVX-512 with VBMI2) to about 19 (SSE2).
- **In place is viable.** Depositing in the expansion's own buffer needs one buffer fewer, and gains nearly as much as fusion on the masks that gain. On the others it costs up to about 10% with 8 streams, and more with 1.
- **Two larger wins come from elsewhere:**
  - Spreading several sets in one call: an added stream costs about 8 cycles per block, a separate call 40–48. (In the tools this turned out to be [too little to matter](#several-stream-sets-at-once).)
  - Merging bytes on AVX-512 with VBMI2: `ElemMergeKernel` takes 96–128 cycles on every mask, `RunMerge` 64 to over 7,000. `RunMerge` is better only where changes are as rare as 1 line in 100 or 1 string in 4,000.
- **Two bugs with sets of byte (or wider) streams are fixed** in stage 0: `SpreadByMask` ignored a nonzero `streamOffset`, and gave wrong output for a set of several streams.

## 1. What the code does now

(Line numbers are those of `pdep_kernel.cpp` at `2d0be5777`, now `spreadbymask.cpp`.)

`SpreadByMask` (`:63`) selects by field width:

| Data | Kernels | Tests per block |
|---|---|---|
| Bit streams | `StreamExpandKernel`, then `FieldDepositKernel` | Expand: all ones *and* source aligned; all zeros only with `NullCheck`. Deposit: all ones |
| One wide stream, or equal set sizes and offset 0 | `ElemSpreadKernel` (or `ElemSpreadShortStrides`) | Skips empty packs |
| Other wide streams | `ByteSpreadByMaskKernel` | All zeros (single stream only) |

`MergeByMask` (`:269`) selects `StreamMergeKernel` (already fused), `ElemMergeKernel` (one wide stream) or two spreads and an OR. Neither merge kernel has any fast path. `RunMerge` (`run_replace.cpp`) is a separate entry point for one byte stream.

Points that shape the plan:

- **No caller chooses a mode.** `NullCheck` is never passed, and only a test sets the field width.
- **Fusion has a precedent.** `FilterByMaskFused` with `checkEachBlock` is the default for bit-stream filtering, and also needed the per-block test.
- **The deposit cost depends on the target.** `simd_pdep` ranges from about 5 cycles per stream (VBMI and GFNI) to a six-step cascade (no BMI2). `preferScalarPdep` already encodes part of this.
- **A TODO at `:225`** asks for a fill parameter, so that `ExpandFilter` needs one kernel.

### Defects and dead code found

1. **Wide `streamOffset` ignored** (fixed in stage 0). `ByteSpreadByMaskKernel` read `baseStreamIndex` only for an assertion; the loads used stream `i`, not `offset + i`. Its name, the object cache key, also left out the number of source streams, on which the code depends.
2. **Several wide streams gave wrong output** (fixed in stage 0 for spread and merge). `ElemSpreadKernel` was chosen whenever the set sizes matched, but spreads a single stream. `MergeByMask` of several wide streams spreads both sources this way, so it was wrong too. `test_bytefilterandspread` missed this because it calls `ByteSpreadByMaskKernel` directly. `FilterByMask` had the same fault, fixed on the filter branch. All of these were latent, as the tree creates no such sets.
3. **Swapped arguments.** `InsertionSpreadMask` (`:1399`, `:1406`) passes `false, 0` where the parameters are `streamOffset, zeroExtend`. Harmless, as both are zero.
4. **`ByteReplaceByMask` is wrong with `-DisableInOutAttributes`.** It skips blocks with an empty mask without copying them, so they are never written. A test with one replacement in 1024 bytes fails with the option and passes without. Only that debugging option is affected. Fixed 2027-01-01: the blocks are then copied.
5. **Dead code** (removed in stage 1). `PDEPkernel` and `PDEPFieldDepositKernel` were declared and never defined. `ByteCombine`, `SwizzledMultiplePDEPkernel` (with its two files), `-PreferFieldLoads` and `-PreferFieldStores` had no users.

## 2. Interface

As implemented in `spreadbymask.h`, after the interface of `FilterByMask`:

```cpp
//  outputs[i] is inputs[i], spread
void SpreadByMask(PipelineBuilder & P, StreamSet * mask,
                  const std::vector<StreamSet *> & inputs,
                  const std::vector<StreamSet *> & outputs,
                  const SpreadByMaskOptions & options = SpreadByMaskOptions());

//  What goes at the positions where the mask is 0
Unmarked::Fill(uint64_t value = 0)   // bit i for bit stream i; the element for wider streams
Unmarked::InPlace(StreamSet * base)  // the item of base at the same position; the output replaces base (InOut)
Unmarked::Compacted(StreamSet * s)   // the next item of s

//  marked is a StreamSet * or a SelectOperation
MaskedItem(marked, StreamSet * output, Unmarked unmarked = Unmarked::Fill(0), bool zeroExtend = false)

//  The general form
void MergeByMask(PipelineBuilder & P, StreamSet * mask, const std::vector<MaskedItem> & items,
                 const SpreadByMaskOptions & options = SpreadByMaskOptions());
```

There is no hint about the mask: the kernels examine it.

| Existing call | Becomes |
|---|---|
| `SpreadByMask(P, m, in, out, offset, zeroExtend)` | `{Select(in, ...), out, Fill(0), zeroExtend}` (a wrapper) |
| `ExpandFilter(P, m, f, out)` | `{f, out, Fill(1)}` (a wrapper) |
| Spread, then xlit's `FillInsertedPositions` | `{U21, out, Fill(0xD800)}` (changed; that kernel is removed) |
| `MergeByMask(P, m, a, b, out)` | `{a, out, Compacted(b)}` (a wrapper) |
| `ByteReplaceByMask(m, toFill, filler, out)` | `{filler, out, InPlace(toFill)}` (stage 5) |
| `RunMerge(P, m, a, b, out)` | `{a, out, Compacted(b)}` (stage 5) |

Rules:

- **Grouping.** Each item still has its own kernels. Stage 3 puts the bit streams of a call in one kernel.
- **Lengths.** Every `marked` set must hold popcount(mask) items, or be `zeroExtend`. The output otherwise ends with the shortest, as now.
- **Cycles.** A source computed from an output of the same call is a cycle in the pipeline. It must go in a later call; the wrapper cannot detect it early, so document it.
- **Fill past the end.** Nothing is set after the end of the mask. `ExpandFilter` did set bits there before, which a kernel reading past its input could see.
- **`InPlace` replaces, not ORs.** `ByteReplaceByMask` ORs, and relies on zeros at the marked positions. Replacement is also what a `PassThru` `StreamMask` means (`charclasses.cpp`, `assignMasked`).
- **One kernel for the 0 positions.** For now `FillUnmarkedPositions` follows the spread, for a constant or in place, in any field width. It writes every block, so it needs no fallback for `-DisableInOutAttributes`. Since stage 3 (g) the integrated kernel does this for bit streams with 64-bit fields, and is to do it for bytes in stage 5.
- **Checks.** A wrong count or width of streams, or a selection beyond the streams of the input, is now an error for every call. `zeroExtend` is an error where it was ignored (bytes).
- **A base that is also made by an identical kernel** (fixed 2027-01-01). `mapInOutStreamSets`, which orders the readers of a base before the kernel that replaces it, ran before `combineDuplicateKernels`, so the readers of the other copy of a merged kernel were not ordered, and could see the replaced data. It now runs after it, and two kernels are not merged if no order would then be possible (`canCombineInPlace`).
- **Repeating masks** keep `TruncateRepeatingMask`, applied once per call. It takes one source, so all sets must have the same length.

**Checked:** no kernel in the tree has two inputs at `PopcountOf` the same mask, which the vector form needs. A small test kernel with two such byte inputs, fed by different filter kernels, gave the exact output and length in 72 of 72 runs (3 sizes, 6 masks, 1 to 4 threads, `-segment-size=1`, 256- and 512-bit blocks).

## 3. Modes for bit streams

### The masks that the tools have

As in the [work on `FilterByMask`](../filter-by-mask.md), the masks to decide by are those of the tools:

- **UTF-8 index:** results by character are spread to one position of each UTF-8 sequence. Many transitions, except in ASCII text.
- **Decomposition:** a 0 for each mark or jamo inserted.
- **Strings replaced by longer ones:** a few 0s here and there in long runs of 1s.
- **Reintegration:** the transformed regions are spread by the placement mask, short runs of 1s or whole lines, and the unmodified text by its inverse.

Synthetic masks of these kinds, in 512-bit blocks:

| Mask | Runs per 512 | Empty | All 1s | At most 2 runs a word | General |
|---|---:|---:|---:|---:|---:|
| UTF-8 index, French | 17 | 0% | 0% | 0% | 100% |
| UTF-8 index, Greek | 235 | 0% | 0% | 0% | 100% |
| UTF-8 index, Chinese | 161 | 0% | 0% | 0% | 100% |
| NFD, French | 20 | 0% | 0% | 0% | 100% |
| NFD, Korean | 181 | 0% | 0% | 0% | 100% |
| Longer strings, 1 in 40 | 12 | 0% | 0% | 2% | 98% |
| Longer strings, 1 in 400 | 1.3 | 0% | 29% | 65% | 7% |
| Longer strings, 1 in 4,000 | 0.1 | 0% | 87% | 13% | 0% |
| Reintegration, words 1 in 50 | 9 | 0% | 0% | 42% | 58% |
| Reintegration, words 1 in 500 | 1.0 | 36% | 0% | 64% | 0% |
| Reintegration, lines 1 in 10 | 0.7 | 42% | 0% | 58% | 0% |
| Reintegration, lines 1 in 100 | 0.1 | 91% | 0% | 9% | 0% |

The inverse masks, for the unmodified text, have the same number of runs, with "empty" and "all 1s" exchanged. For words 1 in 50 the inverse has more blocks in the general path, 91%.

Cycles per 512 positions with the prototype, 8 streams. Each figure is the median of three runs, each of them a median of 5. The runs differ from each other by 7% typically and by up to 38%, so small differences mean nothing. "Fused" has Empty and Realign, "runs" also the Runs mode:

| Mask | AVX-512: now | in place | fused | runs | AVX2: now | in place | fused | runs |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| UTF-8 index, ASCII | 57 | 50 | 43 | 41 | 70 | 48 | 38 | 45 |
| UTF-8 index, French | 127 | 136 | 139 | 131 | 295 | 291 | 293 | 308 |
| UTF-8 index, Greek | 129 | 143 | 136 | 135 | 290 | 295 | 282 | 297 |
| UTF-8 index, Chinese | 126 | 134 | 127 | 127 | 297 | 286 | 283 | 305 |
| NFD, French | 129 | 140 | 131 | 129 | 287 | 292 | 287 | 302 |
| NFD, Vietnamese | 126 | 137 | 133 | 134 | 303 | 292 | 286 | 300 |
| NFD, Korean | 129 | 139 | 127 | 134 | 290 | 286 | 289 | 297 |
| Longer strings, 1 in 40 | 129 | 133 | 137 | 131 | 299 | 285 | 298 | 298 |
| Longer strings, 1 in 400 | 125 | 136 | 118 | 107 | 286 | 256 | 230 | 235 |
| Longer strings, 1 in 4,000 | 101 | 86 | 68 | 67 | 242 | 152 | 138 | 138 |
| Reintegration, words 1 in 50 | 125 | 130 | 124 | 123 | 286 | 289 | 284 | 314 |
| Reintegration, words 1 in 500 | 126 | 113 | 101 | 91 | 293 | 181 | 159 | 159 |
| Reintegration, lines 1 in 10 | 124 | 106 | 94 | 87 | 292 | 174 | 151 | 155 |
| Reintegration, lines 1 in 100 | 127 | 53 | 37 | 35 | 300 | 60 | 45 | 47 |
| Reintegration, words 1 in 50 (unmodified) | 127 | 132 | 127 | 131 | 296 | 287 | 292 | 316 |
| Reintegration, words 1 in 500 (unmodified) | 127 | 130 | 115 | 100 | 281 | 252 | 227 | 229 |
| Reintegration, lines 1 in 10 (unmodified) | 130 | 131 | 113 | 100 | 276 | 239 | 217 | 228 |
| Reintegration, lines 1 in 100 (unmodified) | 105 | 81 | 64 | 65 | 243 | 148 | 135 | 131 |

- **UTF-8 (other than ASCII) and decomposition masks gain nothing** beyond the noise from any mode, with 1, 8 or 16 streams on AVX-512 and AVX2, or with 8 on AVX2 without BMI2. NEON and SVE are not measured.
- **Without BMI2** Runs does more: with 8 streams, reintegration of 1 word in 500 goes from 488 to 223 with Empty and Realign, and to 157 with Runs.
- **With 1 stream** Realign and Empty still gain on the rare changes (AVX2: 108 to 58 for strings 1 in 4,000). Runs costs time on AVX2: 104 to 174 for reintegration of 1 word in 50.
- **Copying whole runs of bits** does [no better](#copying-whole-runs), also at 1 run per 512 positions or fewer, as in the last rows.

The figures for random masks further on were the first ones. Where they lead to another choice, these decide.

### Insertions of short strings

Two more uses of the masks insert short strings, both by `InsertionSpreadMask` and, for the text, a merge or spread of 8 bit streams:

- **Colours of `icgrep`:** 11 bytes before each match and 3 after it. Only the lines with a match are coloured, so insertions are never rare, however rare the matches are.
- **Templates of `csv2json`:** a field name before each field and the end of each record, merged from a repeating stream set (`MergeByMask`). The colours of `icgrep` do the same by default (`--ColourizeByTemplate`). An earlier mask of `csv2json` inserts single characters, for quotes and escapes.

The masks, computed from the output of the tools (text: the documentation of this repository; tables: synthetic):

| Mask | Inserted | Insertions per 512 | Mean length | Text between | General blocks | Words of all 1s |
|---|---:|---:|---:|---:|---:|---:|
| Colour, `the` | 21% | 15 | 7 | 27 | 100% | 15% |
| Colour, `kernel` | 14% | 10 | 7 | 45 | 97% | 30% |
| Colour, `[a-z]+` | 66% | 48 | 7 | 4 | 100% | 0% |
| Template, 8 short fields | 54% | 34 | 8 | 7 | 100% | 0% |
| Template, 10 numbers | 58% | 61 | 5 | 4 | 100% | 0% |
| Template, 3 fields, one of long text | 12% | 8 | 7 | 54 | 100% | 56% |

**Nearly every block takes the general path.** Copying whole runs, or blocks of all 1s, does nothing for these masks.

Where the time goes, in millions of cycles in all kernels for 13 to 16 MB of tables and 24 MB of text (1 thread, medians of 5; Sapphire Rapids):

| Case | AVX-512: all | mask | merge | spread | AVX2: all | mask | merge | spread |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `csv2json`, 8 short fields | 141 | 58 | 17 | 12 | 217 | 58 | 48 | 15 |
| `csv2json`, 10 numbers | 127 | 50 | 17 | 8 | 189 | 48 | 43 | 9 |
| `csv2json`, 3 fields, one long | 64 | 10 | 6 | 9 | 106 | 10 | 15 | 11 |
| Colour, `the` | 149 | 12 | 0 | 25 | 164 | 11 | 0 | 23 |
| Colour, `the`, by template | 118 | 12 | 8 | 3 | 148 | 12 | 18 | 4 |
| Colour, `[a-z]+` | 562 | 86 | 0 | 58 | 542 | 78 | 0 | 53 |
| Colour, `[a-z]+`, by template | 491 | 84 | 39 | 5 | 525 | 78 | 89 | 6 |

- **`InsertionSpreadMaskKernel` was the largest cost** in `csv2json` with short fields: about 40% of all cycles on AVX-512 and a quarter on AVX2. It handled one insertion at a time, with a branch for each. It now [takes a word at a time](#the-mask-of-insertions). `-RecursiveSpreadMaskCalculation` was slower in every case even before.
- **`StreamMergeKernel` was next on AVX2,** with 14% to 23% of `csv2json`. It had none of the modes of `BitSpreadKernel`, and now [merges by words](#bit-streams). Merging by words, two deposits for each word, took 193 cycles per 512 positions in a C test, where the kernel takes 512 to 528. On AVX-512 the kernel takes 186 to 190, so that words gain nothing there.
- **Templates are faster for the colours,** by 3% to 21% of the cycles of the kernels, with the same output. The times of whole runs of `icgrep` agree for `the` and `[a-z]+` (5% to 15%), and are the same within noise for `kernel`.
- **Templates are now the default for the colours.** Whole runs of `icgrep --colors=always` on the 24 MB of text, before and after, in ms (medians of 13, all threads; the faster `InsertionSpreadMask` is in both):

  | Matches | AVX2 | AVX-512 |
  |---|---:|---:|
  | `kernel` | 130 → 129 | 138 → 137 |
  | `the` | 188 → 172 | 196 → 175 |
  | `the`, `-C1` | 247 → 210 | 241 → 219 |
  | `[a-z]+` | 513 → 456 | 509 → 427 |

- **Spreads by one mask are now one call** in the tools: the text and the syntax marks in `csv2json`, three sets in `csv_parser.cpp`, the two sets of context lines in `icgrep`, and the text and the marks for colours without a template. The gain is small: 1 to 4 ms for the colours without a template, and 0.4 ms at most in the tables with BMI2 (about 2 without). One kernel rather than two or three saves the loop over the mask, but each stream takes the same time.

### The mask of insertions

`InsertionSpreadMaskKernel` makes the mask from the counts of insertions. It takes each 64-bit word of positions in the way that suits it:

- **No insertions:** 64 1s, or a whole block of them.
- **Many insertions of at most 7** (6 or more in the word): each position becomes a byte, `1 << count`, by vector operations, and PEXT packs 8 positions at a time. For counts of at most 15, the same with 16-bit fields and 4 positions at a time (12 or more in the word). The time does not depend on the number of insertions.
- **Otherwise:** the output is filled with 1s, and the 0s of each insertion are cleared. PEXT and PDEP put the counts of 4 or 8 insertions in one word, and a product gives their sums. Without BMI2, only this way is used, with the counts read one by one.

Cycles per 512 positions of the input, on AVX2 (fastest of 9 to 13 runs; the first column is the kernel before):

| Counts | Before | Now |
|---|---:|---:|
| Colour, 1 match in 60 | 438 | 359 |
| Colour, every word | 1956 | 904 |
| Template, 8 short fields | 1296 | 994 |
| Template, 10 numbers | 1704 | 551 |
| Template, 3 fields, one long | 325 | 256 |
| Quotes, short fields | 1795 | 475 |
| Korean to NFD | 4012 | 615 |
| None | 97 | about 100 |

In the tools (1 thread, medians of 11, 13 to 16 MB of tables, 24 MB of text; ms):

| Case | AVX2: kernel before | now | whole run before | now | AVX-512: kernel before | now | whole run before | now |
|---|---:|---:|---:|---:|---:|---:|---:|---:|
| `csv2json`, 8 short fields | 28 | 16 | 184 | 162 | 28 | 15 | 140 | 128 |
| `csv2json`, 10 numbers | 25 | 6 | 171 | 148 | 24 | 6 | 141 | 124 |
| Colour, `[a-z]+` | 41 | 21 | 495 | 481 | 42 | 21 | 517 | 496 |
| Colour, `[a-z]+`, by template | 40 | 21 | 469 | 449 | 42 | 21 | 459 | 443 |
| `nfd`, Korean | 40 | 9 | 299 | 255 | 40 | 8 | 234 | 201 |
| All 12 cases | 204 | 95 | 2657 | 2527 | 209 | 93 | 2455 | 2360 |

The 12 cases include `csv2json` with one long field, `icgrep` for `the` and `kernel`, and `nfd` for French and for text mostly in ASCII, in which the kernel takes up to 13 ms before and 6 ms now.

The limits are not critical: from 4 to 10 insertions for the first, and 8 to 16 for the second, the totals are the same within noise.

The earlier kernel was wrong for 64 or more insertions before a position. `csv2json` lost or misplaced field names of about 60 characters or more, for some lengths of the fields. `filter_spread_merge_test` now has an operation `insert`, with counts of up to 255.

### The general path by words

Joining by words (`-filter-by-mask=join=words`) made the general path of `FilterByMask` faster on AVX2 by handling each extracted word by itself. For spreading there is a simpler form: each word of the mask fetches its source bits directly, with no expansion in vectors at all.

```
for each 64-bit word k of the mask:
    for each stream:  out = pdep(funnel_shift(src[pos / 64], src[pos / 64 + 1], pos % 64), k)
    pos += popcount(k)
```

Cycles per 512 positions, for UTF-8 French, Greek and Chinese:

| Streams | By words, 256-bit layout | AVX2 now | AVX-512 now |
|---:|---:|---:|---:|
| 1 | 19 | 95–100 | 47–48 |
| 8 | 129–134 | 290–297 | 126–129 |
| 16 | 355–375 | 442–494 | 209–227 |

The first column is a C loop outside the pipeline, checked against a reference, and the best of 300 passes over data in the cache; the others are medians in the pipeline. So it is a target and not a result. It suggests words for every number of streams on AVX2, and for a few streams on AVX-512. It needs BMI2, or `BDEP` on SVE. It has no branches, so its time does not depend on the mask. Reading the word after the last one needs the source's `EmptyReadOverflow`, which the kernels already have.

The integrated kernel expands and deposits. It handles each block by the first test that holds:

| Mode | Test on the block's mask | Work per stream |
|---|---|---|
| Empty | All zeros | Store the fill |
| Copy | All ones, source aligned | Load, store |
| Realign | All ones, source not aligned | One double shift |
| Runs | At most K runs of 1s in every 64-bit field (T ≤ 2K); K is set by the architecture, 2 in the prototype | Expansion, then K shifts and ANDs |
| General | Otherwise | Expansion, then `simd_pdep` |

### The integrated kernel (`BitSpreadKernel`)

It spreads the bit streams of all the sets given together, with one test of each block of the mask:

- **All 0s, or all 1s:** 0s are stored, or the source is copied or realigned.
- **Otherwise, by words** (above) on AVX2 with BMI2. The streams are the outer loop, so that each source word is loaded once. The two shifts must not become a double shift: LLVM made `SHRD` of them, which was slower.
- **Otherwise, by vectors** on AVX-512, without BMI2 and on other architectures: expansion and deposit in one loop. With 4 or more streams the Runs deposit is used where there is no PDEP (K = 2).

Cycles per 512 positions, before (`-spread-mode=separate`) and now, on a virtual machine with 2 CPUs (Sapphire Rapids). Medians of 5. Two series of the same kernels differ by 3% typically, and by up to 32%:

| Mask | AVX2, 1 stream: before | now | 8 streams: before | now | 16 streams: before | now | AVX-512, 8 streams: before | now | No BMI2, 8 streams: before | now |
|---|---:|---:|---:|---:|---:|---:|---:|---:|---:|---:|
| UTF-8 index, ASCII | 33 | 20 | 61 | 33 | 146 | 66 | 58 | 35 | 60 | 28 |
| UTF-8 index, French | 89 | 43 | 254 | 130 | 372 | 215 | 111 | 102 | 404 | 430 |
| UTF-8 index, Greek | 94 | 40 | 231 | 144 | 365 | 213 | 104 | 118 | 391 | 420 |
| UTF-8 index, Chinese | 85 | 40 | 238 | 188 | 369 | 355 | 105 | 103 | 402 | 422 |
| NFD, French | 86 | 36 | 238 | 161 | 368 | 216 | 108 | 97 | 402 | 434 |
| NFD, Vietnamese | 95 | 40 | 238 | 132 | 370 | 217 | 104 | 91 | 449 | 444 |
| NFD, Korean | 91 | 61 | 240 | 135 | 387 | 227 | 108 | 96 | 389 | 459 |
| Longer strings, 1 in 40 | 97 | 43 | 234 | 130 | 402 | 244 | 101 | 94 | 396 | 407 |
| Longer strings, 1 in 400 | 110 | 59 | 231 | 129 | 347 | 218 | 103 | 82 | 309 | 223 |
| Longer strings, 1 in 4,000 | 91 | 40 | 199 | 101 | 314 | 174 | 92 | 53 | 214 | 119 |
| Reintegration, words 1 in 50 | 91 | 42 | 240 | 131 | 394 | 233 | 113 | 100 | 411 | 336 |
| Reintegration, words 1 in 500 | 87 | 53 | 247 | 120 | 367 | 122 | 111 | 77 | 397 | 146 |
| Reintegration, lines 1 in 10 | 91 | 41 | 240 | 112 | 369 | 111 | 107 | 76 | 403 | 131 |
| Reintegration, lines 1 in 100 | 86 | 21 | 241 | 36 | 374 | 53 | 99 | 22 | 413 | 53 |
| Reintegration, words 1 in 50 (unmodified) | 92 | 50 | 251 | 151 | 369 | 225 | 100 | 95 | 416 | 391 |
| Reintegration, words 1 in 500 (unmodified) | 103 | 54 | 229 | 160 | 360 | 213 | 102 | 81 | 307 | 183 |
| Reintegration, lines 1 in 10 (unmodified) | 104 | 52 | 219 | 128 | 337 | 204 | 97 | 79 | 287 | 179 |
| Reintegration, lines 1 in 100 (unmodified) | 87 | 38 | 197 | 109 | 314 | 168 | 91 | 45 | 218 | 128 |

- **AVX2 without BMI2 loses about 7% on the general path**, and up to 18% (NFD, Korean), where the tests of each block and for runs do not pay. On the masks that they are for, they save up to 87%.
- **On AVX-512 the general path is as before.** Words took as long as vectors with 1 stream, and longer with 8 and 16. Runs neither gained nor lost overall, so they are off.
- **Not measured:** CPUs on which PDEP is slow (AMD before Zen 3), where words should be avoided. The deposit used before had the same weakness.

A source with `zeroExtend` has a kernel of its own, and is declared `ZeroExtended()`: `test_zero_extended_popcount` covers it. Such a source is needed wherever the mask can have more 1 bits than the source has items. Without it, the pipeline ends the kernel early.

The options `-spread-mode`, `-spread-block-modes` and `-spread-max-runs` are for tests and measurements. `QA/spread_by_mask_perf.py` writes the table.

### NEON

Measured on an Apple M1 (18 masks, medians of 5 runs, one thread), first without `PMULL` ([below](#the-move-masks-on-neon) with it, which is how the tools run there now), in ticks of its 24 MHz timer for 512 positions. All masks added up:

| Streams | Two kernels | Vectors | and block modes | and runs |
|---|---:|---:|---:|---:|
| 1 | 18.26 | 20.58 | 14.29 | 16.44 |
| 2 | 39.61 | 50.93 | 31.28 | 28.84 |
| 4 | 54.34 | 66.01 | 40.51 | 36.30 |
| 8 | 78.92 | 114.69 | 69.16 | 58.96 |
| 16 | 131.43 | 165.81 | 99.89 | 85.06 |
| 21 | 151.83 | 184.40 | 111.19 | 96.58 |

- **Without `PMULL` runs pay from 2 streams,** not from 4 as was assumed: `preferSpreadByRuns` of `IDISA_ARM_Builder`. With 2 streams they save up to 0.86 ticks on a mask (reintegration, 1 word in 50) and cost at most 0.11 (UTF-8 index, Greek). With 1 stream they cost up to 0.61, and save at most 0.03. For 3 streams the limit is taken from 2 and 4.
- **The block modes** cost at most 0.12 ticks, and save up to 9.7.
- **With 8 streams two kernels are quicker on the masks without runs:** 5.59 ticks and not 6.54 for the UTF-8 index of Greek, and the same for Chinese, Vietnamese and Korean. That is not so with 4 streams, nor with 16 or 21. The [move masks](#the-move-masks-on-neon) are the likely cause.

`MergeByMask` on the same M1 (22 masks), by vectors as before and with the copies of blocks, which are the default:

| Streams | Vectors | and block copies | Most lost on a mask | Most saved |
|---|---:|---:|---:|---:|
| 1 | 48.53 | 34.69 | 0.06 | 1.98 |
| 2 | 114.42 | 82.14 | 0.52 | 4.89 |
| 4 | 153.30 | 105.65 | 0.38 | 6.61 |
| 8 | 190.73 | 152.06 | 1.94 | 8.23 |
| 16 | 301.75 | 254.96 | 4.02 | 12.77 |
| 21 | 370.31 | 270.52 | 1.81 | 15.67 |

- **The copies pay for every number of streams,** so the default stays.
- **On masks without whole blocks the new kernel is slower** with 8 and 16 streams: 10.51 ticks and not 8.63 for the UTF-8 index of Greek with 8. The tests of the blocks are too little work for that. With 8 streams it is 0.95 ticks for each source, as in the spreads above, so the cause may be the same. With 128-bit blocks on x86-64 neither is seen.

#### The move masks on NEON

The generated code of the new merge kernel has fewer instructions for a block than the old one (824, not 935), and no spills. By LLVM's model of the M1 it is limited by dependencies: 502 cycles for a block of 128 positions, where its instructions alone would take 243. The deposit begins with the last of the 6 move masks of `simd_pext_move_masks`, and they are a chain, for the most part of 6 prefix XORs, each of 6 shifts and 6 XORs. The old kernel hides more of the chain behind other work.

`PMULL` does a prefix XOR in one multiplication. It was used from LLVM 23 on only, and the figures above are with LLVM 22. It is now used with every version, for 64-bit fields, where the CPU has it (`Feature::AES`). By the model, in cycles for a block with something, but not everything, marked:

| Streams | Merge | with `PMULL` | Spread | with `PMULL` |
|---|---:|---:|---:|---:|
| 2 | 314 | 123 | 120 | 35 |
| 8 | 487 | 285 | 181 | 84 |
| 16 | 612 | 429 | 215 | 125 |

Measured on the M1 with it (22 masks, added up, in ticks for 512 positions):

| Streams | Spread: vectors | and block modes | and runs | Merge: vectors | and block copies |
|---|---:|---:|---:|---:|---:|
| 1 | 25.29 | 18.98 | 21.94 | 48.6 | 34.7 |
| 2 | 29.84 | 21.85 | 24.78 | 54.5 | 40.5 |
| 4 | 42.72 | 30.66 | 33.39 | 81.3 | 57.5 |
| 8 | 70.31 | 49.48 | 49.86 | 125.9 | 88.3 |
| 16 | 127.24 | 87.82 | 82.55 | 233.1 | 164.0 |
| 21 | 152.11 | 104.77 | 100.91 | 322.6 | 200.6 |

- **Merges take 26 to 50% less time** from 2 streams on: with 8 streams 88.3 ticks and not 152.1, and 10.51 → 5.90 for the UTF-8 index of Greek. (One stream is deposited without move masks, and is as before.)
- **The new merge kernel is hardly slower than the old on masks without whole blocks:** by at most 0.27 ticks with 8 streams (it was 1.94), 0.65 with 16 (4.02). With 21 it is quicker on every mask.
- **Spreads with 8 streams are no longer slower than two kernels** (3.27 ticks and 3.24, for Greek).
- **Runs now pay only for many streams.** With 2 and 4 they lose 2.9 and 2.7 ticks in all. With 8 it is about even (0.4 lost), and the masks that lose are the slow ones; with 16 they save 5.3. So the limit is 9 streams with `PMULL`, and 2 without. Nothing between 8 and 16 is measured.

To work on the two sources of a merge side by side made no difference in the model (484 cycles with 8 streams, not 487).

### Copying whole runs

Tried, and not kept: in a block with at most two runs of 1s (one insertion, or one region put back), each run was the source realigned by its own shift, and an AND. Cycles per 512 positions, summed over the 22 masks of `QA/spread_by_mask_perf.py`, without and with it:

| | 1 stream | 8 streams | 21 streams |
|---|---:|---:|---:|
| AVX-512 | 725 → 936 | 1,663 → 1,914 | 3,459 → 3,601 |
| AVX2 | 802 → 1,022 | 2,341 → 2,575 | 4,980 → 5,496 |
| AVX2 without BMI2 | 1,997 → 1,988 | 6,215 → 5,901 | 10,224 → 10,044 |

It was slower on the masks that it is for, too: 76 → 111 for reintegration of 1 word in 500 on AVX2 with 8 streams, 54 → 89 on AVX-512. To realign a block costs about half as much as the general path on AVX-512 and nearly as much on AVX2, and there are two of them, the search for the runs, and a branch that is hard to predict. Without BMI2 it gains 5% with 8 streams, hardly more than the noise. NEON is not measured.

There is little to gain in the tools either: with rare longer replacements (`icgrep --replace`, `xlit`), the spreads take 1 to 3 ms of 40 to 100.

### The transition count

For a 64-bit mask word `m`, let `T = popcount(m ^ (m << 1))`.

- **As a run count it is exact.** `ceil(T/2)` is the number of runs of 1s in the word, because the shift brings in a 0 and so counts a run that starts at bit 0. The word is the unit that pdep works on, so nothing is approximate for this use.
- **As a transition count it is off by at most 1 per word**, where a run crosses the word boundary. The error is systematic for dense masks: each all-ones word counts 1.

| Mask | Estimated T per word | True | 512-bit blocks with T ≤ 4 in every field |
|---|---:|---:|---:|
| 1 insertion per ~600 | 1.21 | 0.22 | 96% |
| 1 insertion per ~120 | 2.03 | 1.06 | 46% |
| 1 insertion per ~40 | 4.05 | 3.12 | 1% |
| 1 insertion per ~10 | 12.36 | 11.63 | 0% |
| Runs, mean 100 | 1.13 | 0.64 | 98% |
| Single 1s, 1 per ~100 | 1.25 | 1.26 | 82% |

Hence two uses with different rules:

- **Bit streams:** the *maximum* over the fields, with no correction. A single insertion inside a field gives T = 3, so a limit of 2 would miss the commonest case; use 4.
- **Byte run copying (§4):** the *sum* over the block, with the carry between words (`mvmd_dslli`). The thresholds there are as low as 1 or 2 per block, and an error of up to 8 would swamp them.

### The Runs deposit

Within a field, pdep of a mask with one run is a shift and an AND. With two runs:

```
low   = m & -m
rest  = m & (m + low)            // the second run (0 if none)
run1  = m ^ rest
s1    = ctz(m)
s2    = ctz(rest) - popcount(run1)
out   = ((x << s1) & run1) | ((x << s2) & rest)
```

Only the last line is per stream. The test can come from the same steps: peel once more, and if nothing is left in any field there were at most 2 runs. That replaces the popcount on targets without `VPOPCNTDQ`, and should be compared with the popcount form in stage 3.

### First measurements, on random masks

Cycles per 512 mask positions, 8 streams, the spread kernels only:

- **Now**: the two current kernels
- **Fused**: deposit moved into the expansion kernel, nothing else
- **+Realign**: also Empty and Realign
- **+Runs**: also Runs

The SSE2 rows are from a later session, without the Fused column.

| Target, mask | Now | Fused | +Realign | +Runs |
|---|---:|---:|---:|---:|
| **Sapphire Rapids** | | | | |
| all ones | 41 | 24 | 28 | 31 |
| insert 1 per ~600 | 97 | 97 | 90 | **78** |
| insert 1 per ~120 | 101 | 90 | 99 | 102 |
| insert 1 per ~10 | 101 | 88 | 99 | 103 |
| runs, mean 1000 | 98 | 95 | 70 | **63** |
| single 1s, 1 per ~5000 | 101 | 93 | 29 | **28** |
| **AVX2, BMI2** | | | | |
| all ones | 56 | 39 | 29 | 37 |
| insert 1 per ~600 | 232 | 242 | **180** | 180 |
| insert 1 per ~120 | 250 | 240 | 234 | 252 |
| insert 1 per ~10 | 247 | 239 | 247 | 254 |
| runs, mean 1000 | 238 | 235 | **121** | 124 |
| **AVX2, no BMI2** | | | | |
| insert 1 per ~600 | 284 | *419* | 230 | **177** |
| insert 1 per ~120 | 395 | 411 | 380 | **301** |
| insert 1 per ~10 | 416 | 416 | 406 | 421 |
| runs, mean 1000 | 344 | *411* | 152 | **120** |
| **SSE2** | | | | |
| insert 1 per ~600 | 426 | | 314 | **270** |
| insert 1 per ~120 | 632 | | 587 | **479** |
| insert 1 per ~10 | 750 | | 756 | 768 |
| runs, mean 1000 | 572 | | 192 | **161** |

With other numbers of streams:

- **1 stream:** the Runs test costs more than it saves on mixed masks. On AVX2 with BMI2, 1 insertion per ~120 goes from 95 to 148 cycles; on Sapphire Rapids from 41 to 52. Fusion alone gives 84 and 35. On Sapphire Rapids even the Empty and Realign tests cost about 8 cycles, more than fusion saves.
- **16 streams:** the pattern of 8 streams, with one exception. On AVX2 with BMI2, fusion loses 6–8% on mixed masks (392 to 416 at 1 insertion per ~10). The prototype expands all streams before depositing any, so 16 live vectors exceed the 16 registers. Emitting expansion and deposit stream by stream should fix it, but that is untested.

**Conditions.** Single-threaded; 48 M positions; random data and synthetic masks; minimum of 5–7 runs of `-EnableCycleCounter`; differences under about 5% are noise. The host is a virtual Sapphire Rapids. "AVX2" and "SSE2" are the same CPU with `--BlockSize=256` or `128` and features turned off, so they show the instruction choice, not an older core. SSSE3 was within about 10% of SSE2. ARM was not measured. The same case varied by up to about 15% between sessions, so compare within a table only. All 432 prototype spread outputs checked matched a reference (9 masks, 3 stream counts, 4 configurations, 4 variants).

### Selection

(As designed. What was built is simpler: the builder's `preferSpreadByWords` and `preferSpreadByRuns`, with a limit of 2 runs. There is no limit for bytes yet, as that is stage 5.)

Two steps, with no part for the caller:

1. **Architecture, when the kernel is generated.** The builder gives the limits for the field width and the number of streams N (over all items). A mode that can never pay is not generated.
2. **Mask, at run time.** The kernel compares each block with those limits. If §8's branch cost shows, it compares once per 4-block stride.

```cpp
//  idisa_builder.h, beside preferScalarPdep; overridden for each instruction set.
struct BitMovementLimits {
    unsigned maxRunsPerField;       // deposit by runs up to this many in every field (0: never)
    unsigned maxTransitionsPer512;  // copy runs of bytes up to this many per 512 positions (0: never)
};
virtual BitMovementLimits spreadLimits(unsigned fw, unsigned streamCount) const;
```

First values, for the maximum number of runs per field:

| Architecture | N = 1–2 | 3–7 | 8–15 | ≥ 16 | Basis |
|---|---:|---:|---:|---:|---|
| AVX-512 with VBMI and GFNI | 0 | 0 | 2 | 2 | Measured at 1, 8, 16 |
| AVX2 with BMI2 | 0 | 0 | 0 | 2 | Measured at 1, 8, 16 |
| AVX2 without BMI2 | 0 | 2 | 2 | 2 | Measured at 1, 8, 16 |
| SSE2, SSSE3 | 0 | 2 | 2 | 2 | Measured at 1, 8 |
| AVX-512 without VBMI or GFNI | 0 | 0 | 2 | 2 | Not measured |
| NEON | 2 from 9 streams on; without `PMULL` from 2 | 2 | 2 | 2 | [Measured](#neon) at 1, 2, 4, 8, 16, 21 |
| SVE2 with BitPerm | 0 | 0 | 0 | 2 | Not measured; `BDEP` assumed as BMI2 |

The 3–7 column is interpolated. A limit of 3 or more may pay where pdep is a six-step cascade; stage 3 measures it.

- **Empty and Realign** are generated for every architecture, except at N = 1–2 with a fast vector pdep, where the tests cost more than they save on mixed masks. There, one test for the whole stride may recover them.
- **SVE needs new detection.** There is one ARM builder, with 128-bit vectors and no feature flag for SVE or BitPerm, so today NEON and SVE machines generate the same code. Add the flags to `idisa_target.cpp`, then the `BDEP` form of `simd_pdep`.
- **`-spread-mode=auto|separate|words|vector`** (hidden) forces a mode, for tests and for tuning the limits. `separate` keeps the current two kernels for comparison.
- **Repeating masks** are known when the pipeline is built, so their mode can be fixed then.

### Common ground with FilterByMask

`FilterByMask` now chooses its modes in the same way, so stage 3 follows it where it can:

- **Limits.** `spreadLimits` follows `maxRunsForRunExtraction`, which the builders already have for each instruction set. The names and the conventions for the options should match.
- **Run copy for bits.** Its largest gain, 60–80% on masks with few runs, comes from rotating the block once for each whole run, with neither field movement nor extraction. The spread counterpart, one rotation and one AND for each run and stream, replaces both expansion and deposit. It is a candidate mode for stage 3, chosen by the exact number of transitions in a block or stride. For spread it was measured and [does not pay](#copying-whole-runs). Realign is its case of one run that covers the block.
- **NEON.** That work is measured on an Apple M3; the limits here on an [M1](#neon).
- **No mode is dropped or made the default** until all modes are in place and all platforms are measured. The limits above are therefore starting points.

### In-place alternative

`FieldDepositKernel` can declare its output `InOut` of the expanded set, and deposit in the expansion's buffer. The expansion handles Empty, Copy and Realign blocks completely; the deposit then touches only mixed blocks.

Cycles per 512 mask positions, one session:

| Architecture, mask | Now | In place | Fused, +Realign | Fused, +Runs |
|---|---:|---:|---:|---:|
| **Sapphire Rapids, 8 streams** | | | | |
| insert 1 per ~600 | 87 | 95 | 79 | **72** |
| insert 1 per ~10 | 95 | 98 | 97 | **94** |
| runs, mean 1000 | 90 | 77 | 63 | **58** |
| **AVX2 with BMI2, 8 streams** | | | | |
| insert 1 per ~600 | 201 | 167 | **152** | 153 |
| insert 1 per ~10 | 216 | 213 | **210** | 219 |
| runs, mean 1000 | 205 | 118 | 104 | **103** |
| **AVX2 with BMI2, 16 streams** | | | | |
| insert 1 per ~600 | 292 | 248 | 241 | **227** |
| insert 1 per ~10 | **335** | 347 | 362 | 374 |
| runs, mean 1000 | 313 | 170 | 160 | **153** |
| **AVX2 without BMI2, 8 streams** | | | | |
| insert 1 per ~600 | 248 | 218 | 198 | **157** |
| insert 1 per ~10 | 367 | 360 | **353** | 369 |
| runs, mean 1000 | 298 | 150 | 133 | **104** |

- **Tried with the integrated kernel (2027-01-01) and dropped.** The expansion was the `BitSpreadKernel`, with its Empty, Copy and Realign blocks, and the deposit had Runs. Over the 22 masks with 4, 8, 16 and 21 streams one kernel was faster in nearly all cases:

| Cycles per 512 positions: one kernel, in place | AVX-512 | AVX2 | AVX2 without BMI2 |
|---|---:|---:|---:|
| UTF-8, Greek, 8 streams | 145, 165 | 206, 318 | 554, 563 |
| longer strings, 1 in 400, 8 streams | 122, 145 | 208, 301 | 262, 333 |
| reintegration, lines 1 in 100, 8 streams | 30, 41 | 37, 54 | 39, 53 |
| longer strings, 1 in 40, 21 streams | 270, 295 | 513, 642 | 932, 967 |
| reintegration, words 1 in 500, 21 streams | 198, 220 | 275, 337 | 317, 385 |

- **What is in place now** is `InPlace(base)`, and with it `Fill`: the spread kernel does the work of `FillUnmarkedPositions` ([spread-by-mask.md](../spread-by-mask.md#constants-and-replacement-in-place)).
- **Empty blocks must be zeroed by the expansion.** Its output for an empty mask is not zero, so a deposit that skips such blocks gives wrong output. A first version did this and failed; the version measured passed all its runs (48, against a reference).

What `InOut` requires, from the pipeline compiler:

- The base and the output have the same fixed rate and shape, and a base can be replaced only once.
- Other readers of the base are scheduled before the kernel that replaces it. A reader that itself needs the output is therefore a cycle.
- With `-DisableInOutAttributes` the output is a separate buffer, so the kernel must then copy the blocks it would skip. `json_support.cpp` and `csv2json.cpp` show the pattern, which `ByteReplaceByMask` now follows too (§1).

### Several stream sets at once

| Streams spread by one mask | 1 | 2 | 4 | 8 | 16 |
|---|---:|---:|---:|---:|---:|
| Sapphire Rapids, cycles per block (current kernels) | 48 | 57 | 72 | 101 | 165 |
| AVX2 with BMI2 | 100 | 115 | 141 | 228 | 341 |

The mask's own work dominates small sets. Calls that can be grouped now:

- `pretokenizer.cpp:1456–1485`: a 21-stream set and five single streams. The five singles cost about 200–240 cycles per block separately, and an estimated 40 as part of the group.
- `xlit.cpp:17413–17437`: the text, one stream per swap, three per move, and the changes. Also `:15349/15357`, and the `spread` lambdas near `:20573`, `:22493` and `:24699`.
- `nfc.cpp:250/257`, `csv2json.cpp:606/612`, `utf8_wellformed.cpp:154/156`, `u32u16.cpp:88/89`.

`utf8gen.cpp` and `gb18030.cpp` spread one source by four *different* masks. That is a different fusion and is out of scope.

**Measured, and not worth it** (January 2027). The table above is of the kernels before `BitSpreadKernel`, and did not say how much of a run spreads take. In `xlit` many of them share a mask: 3,466 of the 9,122 calls for 289 CLDR transforms could go into another one, mostly 1 to 3 streams of masks with a text of 8 or 21. But spreads are only 2% to 6% of the cycles. A prototype combined, when a pipeline was made, all spreads by one mask of which none depends on another. This is more than can be done at the calls, as `PositionMapper` asks for the masks long after the text was spread. The output was the same; 1 thread, inputs of 6 MB (the tests of CLDR, repeated) for `xlit` and 11 to 24 MB for most of the others:

| | Cases | Spreads, M cycles | Whole runs, ms |
|---|---:|---:|---:|
| `xlit`, AVX-512 | 10 | 264 → 211 | 4,114 → 4,098 |
| `xlit`, AVX2 | 8 | 232 → 193 | 3,327 → 3,317 |
| `xlit`, AVX2 without BMI2 | 4 | 216 → 160 | 1,454 → 1,433 |
| `nfd`, `nfc`, `icgrep`, `csv2json`, AVX-512 | 7 | 52 → 48 | 630 → 632 |

- **The most is 1.4% of the time,** without BMI2, where the mask's own work costs most; 0.3% to 0.4% with it. No single case changed by more than 9 ms. NEON was not measured.
- **Compiling does not gain.** There are fewer kernels in a pipeline, but each combination of sets is a kernel of its own: from an empty cache, the three transforms timed compiled 4 to 7 more kernels each, and took 81 s rather than 80 in all.

So the calls stay as they are. New code should still give the sets that it has at hand together.

A very large group may exceed the registers or tie together sets with different lifetimes. Stage 3 measures up to 64 streams and sets a limit at which the call splits the group.

## 4. Modes for merges and byte streams

Merging bytes with the masks of §3, cycles per 512 positions, medians of 5:

| Mask | AVX-512: `ElemMerge` | `RunMerge` | AVX2: `ElemMerge` | `RunMerge` |
|---|---:|---:|---:|---:|
| NFD, French | 122 | 1177 | 701 | 1116 |
| NFD, Vietnamese | 128 | 6121 | 713 | 6421 |
| NFD, Korean | 127 | 7287 | 684 | 7498 |
| Longer strings, 1 in 40 | 113 | 835 | 721 | 1069 |
| Longer strings, 1 in 400 | 103 | 149 | 672 | 182 |
| Longer strings, 1 in 4,000 | 96 | 83 | 708 | 76 |
| Reintegration, words 1 in 50 | 116 | 683 | 724 | 687 |
| Reintegration, words 1 in 500 | 104 | 137 | 650 | 124 |
| Reintegration, lines 1 in 10 | 103 | 102 | 634 | 110 |
| Reintegration, lines 1 in 100 | 116 | 64 | 634 | 65 |

`RunMerge` depends on the number of runs, `ElemMerge` hardly at all. On AVX2 they cross at about 10 runs per 512 positions, on AVX-512 at fewer than 1.

### Bit streams

`StreamMergeKernel` merges by words where `BitSpreadKernel` spreads by words: on AVX2 with BMI2. Each word of the mask has two deposits, one from each source. Elsewhere it expands and deposits both sources by vectors. Either way, a block taken wholly from one source is copied or realigned.

**How it was chosen.** By the cycles taken in all, not by ratios, so that a gain in a quick case does not hide a loss in a slow one. Cycles per 512 positions on AVX2, summed over the 18 masks of `QA/spread_by_mask_perf.py`:

| Streams | Vectors (before) | Words | Words, with the block copies (chosen) |
|---:|---:|---:|---:|
| 1 | 3,186 | 2,273 | 1,789 |
| 8 | 10,601 | 8,404 | 6,308 |
| 21 | 23,907 | 17,044 | 14,318 |

Depositing one source for all streams and then the other, so as to need fewer registers, took no less with 1 and 8 streams, and about 1,000 cycles more in all with 21.

**In the tools** (AVX2, 1 thread, milliseconds, medians):

| Case | Merges: before | now | Whole run: before | now |
|---|---:|---:|---:|---:|
| `icgrep -colors=always '[a-z]+'`, by template | 57.0 | 30.9 | 522 | 507 |
| `csv2json`, 8 short fields | 23.6 | 20.1 | 198 | 196 |
| `csv2json`, 10 numbers | 21.1 | 13.0 | 166 | 158 |
| `nfd --reintegrate=bit`, Korean | 20.1 | 3.9 | 348 | 344 |
| `icgrep -colors=always the`, by template | 9.4 | 5.8 | 181 | 175 |
| All 21 cases measured | 174.4 | 91.0 | 4,668 | 4,638 |

The whole runs differ by several milliseconds from one series to the next, also where nothing is merged.

**The block copies with vectors.** Cycles per 512 positions, summed over 22 masks, before and with them:

| | 1 stream | 8 streams | 21 streams |
|---|---:|---:|---:|
| AVX-512 | 1,325 → 1,195 | 3,951 → 3,209 | 9,034 → 6,783 |
| AVX2 without BMI2 | 4,999 → 3,746 | 15,909 → 12,309 | 28,261 → 22,394 |

Without BMI2 the masks with many runs take about 5% longer (40 cycles with 8 streams), and those with long runs 300 to 600 cycles less. Over 14 runs of `nfd`, `nfc`, `csv2json` and `icgrep` on AVX-512, the merges take 54 ms rather than 60; most of it is `nfd --reintegrate=bit` of Korean, 1.4 ms rather than 6.3.

### Reintegration: bits or bytes

**Since stage 5 the default of `--reintegrate` on x86-64 is `byte`** ([measurements](../spread-by-mask.md#5-how-the-defaults-were-chosen)); what follows is from before that. **The default was `bit` on x86-64 and `run` on ARM** (`DefaultReintegrationMode`), for `nfd`, `nfkd`, `nfc` and the normalization forms of `xlit`. `run`, copying runs of bytes, was chosen on an Apple M1. On this x86-64 machine (Sapphire Rapids, 2 CPUs) merging the basis bits is quicker. Whole runs in ms, summed over 10 inputs of 11 to 16 MB (`nfd` of text mostly in ASCII, German, French, Vietnamese and Korean, and `nfc` of the first and of the NFD forms of the others; medians of 5, before the block copies above):

| | `run` | `run`, `--unmodified-filter=byte` | `bit` | `byte-replace` | `byte-spread` |
|---|---:|---:|---:|---:|---:|
| AVX2, 1 thread | 2,448 | 2,339 | 2,277 | 2,373 | 2,282 |
| AVX2, 2 threads | 1,856 | 1,768 | 1,802 | 1,794 | 1,823 |
| AVX-512, 1 thread | 2,082 | 1,871 | 1,868 | 1,993 | 2,025 |
| AVX-512, 2 threads | 1,603 | 1,539 | 1,472 | 1,532 | 1,544 |

`RunFilter` and `RunMerge` copy each run with `memcpy`, so their time grows with the number of runs: for French, with a run about every 24 characters, `nfd` takes 125 ms with `run` and 100 with `bit` (AVX-512, 1 thread). For text mostly in ASCII all are the same within noise.

With the block copies, before the default was changed: whole runs in ms (medians of 6) of `nfd` and `nfkd` of the five texts, `nfc` of their NFD forms, and `xlit Any-NFC` and `Any-NFD` of three of them, 21 cases in all:

| | `run` | `bit` | Largest gain | Largest loss |
|---|---:|---:|---|---|
| AVX2, 1 thread | 4,356 | 4,059 | 61 (`xlit Any-NFC`, Korean, 409 → 348) | 26 (`nfkd`, Korean, 223 → 249) |
| AVX2, 2 threads | 3,237 | 3,053 | 54 (`nfc`, Vietnamese, 381 → 327) | 6 (`nfkd`, Korean, 188 → 194) |
| AVX-512, 1 thread | 3,522 | 3,251 | 40 (`nfkd`, Vietnamese, 194 → 154) | 13 (`nfkd`, Korean, 183 → 196) |
| AVX-512, 2 threads | 2,814 | 2,644 | 24 (`nfc`, French, 211 → 187) | 8 (`nfc`, Korean, 291 → 299) |

On an Apple M1 (MacBook Pro) the two are equal within a few ms, on battery or AC power, so `run` stays the default on ARM. Whole runs of `nfd` in ms, default threads, medians (number of runs; range), without the slow first run of a series:

| | `run` | `bit` |
|---|---:|---:|
| Korean (`nat-ko.txt`), battery | 158.5 (4; 157–161) | 161 (3; 160–164) |
| Korean, AC | 163 (4; 159–166) | 162.5 (2; 160–165) |
| French (`nat-fr.txt`), battery | 97.5 (6; 73–119) | 98 (3; 97–103) |
| French, AC | 93 (2; 91–95) | 97.5 (2; 97–98) |

User time is 0.38 to 0.40 s for Korean and about 0.14 s for French with either.

With [`PMULL`](#the-move-masks-on-neon) and the limits set for it, on the same M1:

| | `run` | `bit` |
|---|---:|---:|
| Korean | 109 (5; 109–130) | 110 (5; 110–126) |
| French | 74 (6; 60–89) | 66 (6; 56–73) |

French again, 14 runs of each in turn: `bit` 55 (55–57), `run` 57 (56–57), and `run` without `PMULL` (`-cpu-features=-aes`) 58 (57–61). So:

- **`bit` is quicker by 2 ms with French,** in 13 of the 14 rounds. With Korean, not measured in turn, `run` was quicker by 1. That is too little either way to change the default: `run` stays on ARM.
- **`PMULL` saves about 1 ms with French,** most of which is copied in whole blocks. The rest of the difference from the first table is not its work: the earlier build was of another branch, and the state of the machine may have differed. With Korean its part is not measured.

### In-place merges

`InPlace(base)` makes the output `InOut` of the base:

- **Blocks with no marked items cost only the test.** Nothing is loaded or stored. This suits sparse edits, where the other forms copy the whole text.
- **`ByteReplaceByMask` is the existing case.** It is `InOut` already and skips empty blocks, for one byte stream. The new form adds bit streams, several sets and replacement in place of OR.
- **As a two-kernel merge:** spread one source, then merge the other `InPlace` over it. This gives a merge with one output buffer and no OR step, to compare with the fused merge in stages 5 and 6.

### Byte streams: pack or run copying

Cycles per 512 bytes, equal mean lengths of marked and unmarked runs:

| Mean run | SPR `ElemMerge` | SPR `RunMerge` | SPR without VBMI2 `ElemMerge` | `RunMerge` | AVX2 `ElemMerge` | `RunMerge` |
|---:|---:|---:|---:|---:|---:|---:|
| 8 | **97** | 1705 | **478** | 1691 | **548** | 1713 |
| 32 | **91** | 538 | **467** | 560 | **567** | 575 |
| 64 | **85** | 307 | 464 | **311** | 563 | **327** |
| 256 | **82** | 103 | 461 | **106** | 522 | **113** |
| 1024 | 80 | **65** | 449 | **65** | 522 | **68** |

`RunMerge` costs about 45 cycles per 512 bytes plus 25–33 per run; `ElemMerge` is flat. On SSE2, `ElemMerge` costs 584 at a mean run of 16, 575 at 32 and 576 at 64, against 844, 492 and 287 for `RunMerge`.

The first limits follow from the break-even points, in transitions per 512 positions:

| AVX-512 with VBMI2 | AVX-512 without | AVX2 | SSE2, SSSE3 | NEON, SVE |
|---:|---:|---:|---:|---|
| 1 | 14 | 17 | 19 | Not measured; start from SSE2 |

- **No fixed choice is right.** `-reintegrate=run` always copies runs, and no value of it selects `ElemMergeKernel` (`bit` merges basis streams). For short runs with VBMI2 that is up to 30 times slower than packing. The nfd, nfc and xlit masks may have much longer runs than these, so the gain on real text is still to be measured.
- **`ElemMerge` can get cheaper.** It does the full work for all-ones and all-zeros packs. Copying those should bring long runs close to `RunMerge`, and may remove the need for run copying on VBMI2.

**This was the plan; what was done in stage 5 is simpler** ([bytes](../spread-by-mask.md#3-bytes-and-wider-elements)).

The integrated byte kernel sums T over 512 positions (one block, or a stride of 2 or 4 smaller ones). At or below the architecture's limit it copies runs; above, it expands packs. Two changes from `RunCopyKernel`:

- **Inline vector copies** for short runs in place of a `memcpy` call per run.
- **No `RunStarts` kernel.** Its `Advance` carry makes it serialized. Boundaries can be found inside the kernel, starting each invocation with a new run: a run split there costs one extra copy and changes nothing.

`RunMerge` and `MergeByMask` are then the same call, and `-reintegrate=run` needs no separate kernel. Several wide streams, which now take two spreads and an OR, are handled directly.

## 5. Renaming

Done in stage 1: `pdep_kernel.{h,cpp}` are now `spreadbymask.{h,cpp}`, with no forwarding header. The spread mask builders (`UnitInsertionSpreadMask`, `InsertionSpreadMask`) stay in the file. `run_replace.{h,cpp}` keeps `RunFilter`, `RunReplace` and `FillRunGaps`.

## 6. Stages

Each stage is one reviewable change that leaves all tests passing.

| # | Change | Done when |
|---|---|---|
| 0 | **Done.** Fix the two wide-stream bugs of §1 for spread and merge | 7 new cases in `test_bit_movement` fail before and pass after; the 6 related test programs pass |
| 1 | **Done.** Rename; then, separately, remove the dead code of §1 | All targets build, research tools included; the generated IR is the same with and without the dead code |
| 2 | **Done.** Interface of §2 over the existing kernels, one kernel call per item; `ExpandFilter` and xlit's filling use it | The spread and merge kernels of existing calls have the same IR; new cases in `test_bit_movement`, and the operation `items` in `filter_spread_merge_test` |
| 3 | Integrated bit-stream kernel for vectors of sets. **Done:** (a) the general path by words where BMI2 makes it faster; (b) Empty and Realign per block; Runs where there is no PDEP; `-spread-mode`. (c) merges by words, in `StreamMergeKernel`; (d) `InsertionSpreadMask` by words; (e) one call for the spreads by one mask in the CSV tools and `icgrep`, and templates for the colours by default. (f) block copies for merges by vectors; copying whole runs of bits was tried and dropped. (g) `Fill` and `InPlace` by the spread kernel itself; the deposit in the buffer of the expansion was tried and dropped. **Done** | `QA/spread_by_mask_perf.py`, with the masks of §3 and merges: no mask of the tools slower than now by more than its noise at N = 1, 2, 4, 8, 16, 21, on AVX-512, AVX2 with and without BMI2, and NEON. Not met without BMI2 on the general path. The cycles of `csv2json` and `icgrep -colors=always` |
| 4 | **Dropped.** Group the calls listed in §3: [measured](#several-stream-sets-at-once), and not worth it. Those in the CSV tools and `icgrep` were done in (e) of stage 3 | |
| 5 | **Done** but for ARM: `ByteMergeKernel`, by expansion or by lookup ([how](../spread-by-mask.md#3-bytes-and-wider-elements)), which needs no choice between packing and run copying; `--reintegrate=byte`, the default on x86-64. On an M1 and an M3 it is quicker than both old kernels for every mask, and `--reintegrate=run` merges with it. **To do:** the default on ARM, `run` or `byte`. **Not done:** `InPlace` for bytes, which nothing uses: only `--reintegrate=byte-replace` replaces bytes, and is slower than `byte` | No slower than the better of `ElemMerge` and `RunMerge` for the masks of `QA/spread_by_mask_perf.py --operation bytemerge`; `nfd`, `nfkd`, `nfc` and `xlit Any-NFC` measured |
| 6 | The same for bit-stream merges (its kernel moved to (c) of stage 3; what is left is the choice by mask) | As stage 3 |
| 7 | **Done:** NEON limits, [measured](#neon) on an M1, and the same on an [M3](../spread-by-mask.md#5-how-the-defaults-were-chosen), and `PMULL` for the move masks. **To do:** SVE feature detection, `BDEP` and limits | Measured on ARM hardware |
| 8 | Remove replaced kernels; regenerate `command-line-reference.md`; fold this plan into a summary | `separate` mode unused for one release |

Stage 5 depends only on stage 2, so it can go at any time. It was expected to have the largest effect on the normalizers. That is now doubtful: `bit` is the default on x86-64, and as quick as `run` on the M1. What is left is one form less to choose. (`ByteReplaceByMask` is repaired: §1.)

## 7. Tests

`filter_spread_merge_test.py` is a 2-way cover: every pair of values of two factors is in one of its runs, each a pipeline with a filter, a spread, a merge (or items, or a shift back), a filter of elements and an insertion. A new mode is a value of a factor (`spread_modes`, `then_modes`, `insertion_modes`), and a new operation a stage of that pipeline with its factors. `MergeByMask` takes the spread mode of its run. Seven runs are added for 256-bit blocks without BMI2, two values of one factor.

What it is to have:

- **Every `-spread-mode`** against the reference, and `InPlace` with and without `-DisableInOutAttributes`. `auto` alone would leave modes unexercised on the CI machines.
- **Masks at the limits:** exactly 1, 2 and 3 runs per field; runs ending at bit 63 and starting at bit 0; runs crossing fields and blocks; blocks alternating between modes, so that the pending source block is handed over between every pair of modes.
- **Vectors:** 1 to 4 sets of different sizes, offsets and `zeroExtend`, from producers with different rates.
- **`Unmarked`:** each kind is covered by the operation `items`, with short segments, 4 threads and no `InOut`.
- **Features:** 256-bit blocks without BMI2 (done), and 128-bit blocks (SSE2 and SSSE3), which only the CI machines with NEON have now.
- **Segments:** `-segment-size=1` and several threads for spread and merge, not only filter.

Correctness on NEON comes from the arm64 and macOS CI jobs. Its limits for spreads are measured; NEON has no pdep, so it should gain as SSE2 does, with the same two 64-bit fields per vector.

## 8. Risks

- **Changing kinds of text.** The synthetic masks are uniform. Real text mixes ASCII with other scripts, so masks taken from the tools on the corpora should confirm the choices.
- **Totals, not ratios.** Choices are made by the time taken in all: 5% of a slow case can be worth more than 15% of a quick one.
- **Mispredicted branches.** Masks where about half the blocks qualify are the worst case (1 insertion per ~120). At 8 streams Runs still broke even or better there, except on AVX2 with BMI2, where its limit is 0. If stage 3 misses its 5% limit, decide once per 4-block stride instead of per block.
- **Code size and compile time.** Up to five copies of the per-stream code. xlit pipelines have hundreds of kernels, so record the cold compile time of one large transform before and after stage 3. Fewer kernels from fusion and grouping should offset it.
- **Kernel names key the object cache.** A name must encode the set sizes, offsets, kinds of `Unmarked`, fill values, field width, the modes generated and the limits (or the builder's name must determine them).
- **Lost pruning.** An unread output removes its kernel today; within a group it is still computed.
