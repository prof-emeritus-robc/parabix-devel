# Working plan: a unified SpreadByMask and MergeByMask

Status: 2026-12-26, in progress on the branch `spreadbymask-refactor`, which is based on `filter-by-mask-refactoring`. Stages 0 to 2 are done. The measurements come from a throwaway prototype, which is not on the branch. The companion plan is [filter-by-mask.md](filter-by-mask.md).

Decided: the integrated kernel chooses run copying or expansion and deposit itself, from the architecture and the mask; in-place (`InOut`) forms are a supported alternative; `FilterByMask` is left to a separate plan.

## Summary

- **Interface.** One call takes a mask and a list of (source, output) stream set pairs. The existing signature stays as a wrapper, so the ~140 current calls compile unchanged.
- **Spread is a merge.** `SpreadByMask`, `ExpandFilter`, `ByteReplaceByMask`, `MergeByMask` and `RunMerge` differ only in what goes at the 0 positions of the mask: a constant, a stream already in place, or a second compacted stream. One interface covers all five.
- **Fusion alone gains little.** Putting the deposit into the expansion kernel saves at most 13% on mixed masks with 8 streams, and *loses* up to 50% where it drops `FieldDepositKernel`'s all-ones test. The gains come from fusion plus modes chosen per block.
- **The transition count works, with a stream-count condition.** At 8 streams the mode it selects saves a further 13–23% on masks with sparse insertions on Sapphire Rapids and on AVX2 without BMI2, and nothing on AVX2 with BMI2. All the modes together save 20–38% against the current kernels at 1 insertion per ~600. With 1 stream the count usually costs more than it saves.
- **The kernel decides, not the caller.** The architecture sets the limits when the kernel is generated; each block's mask is compared with them at run time. The break-even for copying byte runs ranges from about 1–2 transitions per 512 positions (AVX-512 with VBMI2) to about 19 (SSE2).
- **In place is viable.** Depositing in the expansion's own buffer, with the same tests per block, needs one buffer fewer. With 8 or more streams it is far faster than the current kernels on long runs, and up to about 45% slower than fusion with Runs. On AVX2 with BMI2 and 16 streams, where fusion runs out of registers, it is as good or better on dense masks.
- **Two larger wins come from elsewhere:**
  - Spreading several sets in one call: an added stream costs about 8 cycles per block, a separate call 40–48.
  - Using the existing `ElemMergeKernel` in place of `RunMerge` for short runs on AVX-512 VBMI2: 91 against 538 cycles at a mean run of 32 bytes.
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
4. **`ByteReplaceByMask` is wrong with `-DisableInOutAttributes`.** It skips blocks with an empty mask without copying them, so they are never written. A test with one replacement in 1024 bytes fails with the option and passes without. Only that debugging option is affected; to be fixed in stage 5.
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
- **One kernel for the 0 positions.** For now `FillUnmarkedPositions` follows the spread, for a constant or in place, in any field width. It writes every block, so it needs no fallback for `-DisableInOutAttributes`. The integrated kernels of stages 3 and 5 take over its work.
- **Checks.** A wrong count or width of streams, or a selection beyond the streams of the input, is now an error for every call. `zeroExtend` is an error where it was ignored (bytes).
- **Open: a base that is also made by an identical kernel.** `mapInOutStreamSets` orders the readers of a base before the kernel that replaces it, but runs before `combineDuplicateKernels`. The readers of the other copy of a merged kernel are not ordered, and may see the replaced data. The first version of the test did this by selecting the mask twice. It affects every `InOut` kernel, and should be fixed in the pipeline before `InPlace` is used widely.
- **Repeating masks** keep `TruncateRepeatingMask`, applied once per call. It takes one source, so all sets must have the same length.

**Checked:** no kernel in the tree has two inputs at `PopcountOf` the same mask, which the vector form needs. A small test kernel with two such byte inputs, fed by different filter kernels, gave the exact output and length in 72 of 72 runs (3 sizes, 6 masks, 1 to 4 threads, `-segment-size=1`, 256- and 512-bit blocks).

## 3. Modes for bit streams

The integrated kernel expands and deposits. It handles each block by the first test that holds:

| Mode | Test on the block's mask | Work per stream |
|---|---|---|
| Empty | All zeros | Store the fill |
| Copy | All ones, source aligned | Load, store |
| Realign | All ones, source not aligned | One double shift |
| Runs | At most K runs of 1s in every 64-bit field (T ≤ 2K); K is set by the architecture, 2 in the prototype | Expansion, then K shifts and ANDs |
| General | Otherwise | Expansion, then `simd_pdep` |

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

### Measurements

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
| NEON | 0 | 2 | 2 | 2 | Not measured; assumed as SSE2 |
| SVE2 with BitPerm | 0 | 0 | 0 | 2 | Not measured; `BDEP` assumed as BMI2 |

The 3–7 column is interpolated. A limit of 3 or more may pay where pdep is a six-step cascade; stage 3 measures it.

- **Empty and Realign** are generated for every architecture, except at N = 1–2 with a fast vector pdep, where the tests cost more than they save on mixed masks. There, one test for the whole stride may recover them.
- **SVE needs new detection.** There is one ARM builder, with 128-bit vectors and no feature flag for SVE or BitPerm, so today NEON and SVE machines generate the same code. Add the flags to `idisa_target.cpp`, then the `BDEP` form of `simd_pdep`.
- **`-spread-mode=auto|separate|inplace|general|realign|runs`** (hidden) forces a mode, for tests and for tuning the limits. `separate` keeps the current two kernels for comparison.
- **Repeating masks** are known when the pipeline is built, so their mode can be fixed then.

### Common ground with FilterByMask

`FilterByMask` now chooses its modes in the same way, so stage 3 follows it where it can:

- **Limits.** `spreadLimits` follows `maxRunsForRunExtraction`, which the builders already have for each instruction set. The names and the conventions for the options should match.
- **Run copy for bits.** Its largest gain, 60–80% on masks with few runs, comes from rotating the block once for each whole run, with neither field movement nor extraction. The spread counterpart, one rotation and one AND for each run and stream, replaces both expansion and deposit. It is a candidate mode for stage 3, chosen by the exact number of transitions in a block or stride. It is not measured for spread. Realign is its case of one run that covers the block.
- **NEON.** That work is measured on an Apple M3, so the limits here can be too.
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

- **In place does not yet have Runs.** Adding it to the deposit should close much of the gap in the last block; the expansion is the same.
- **Where to use it:** many streams on 16-register targets, and very large groups, where one fused kernel would be too big. At N = 1 it costs more than the current kernels on Sapphire Rapids (up to 31%), so not there.
- **Empty blocks must be zeroed by the expansion.** Its output for an empty mask is not zero, so a deposit that skips such blocks gives wrong output. A first version did this and failed; the version measured passed all its runs (48, against a reference).

What `InOut` requires, from the pipeline compiler:

- The base and the output have the same fixed rate and shape, and a base can be replaced only once.
- Other readers of the base are scheduled before the kernel that replaces it. A reader that itself needs the output is therefore a cycle.
- With `-DisableInOutAttributes` the output is a separate buffer, so the kernel must then copy the blocks it would skip. `json_support.cpp` and `csv2json.cpp` show the pattern; `ByteReplaceByMask` lacks it (§1).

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

A very large group may exceed the registers or tie together sets with different lifetimes. Stage 3 measures up to 64 streams and sets a limit at which the call splits the group.

## 4. Modes for merges and byte streams

### Bit streams

`StreamMergeKernel` is the general mode with both polarities. It gains the same tests: all ones copies or realigns `a`, all zeros does so for `b`, and Runs applies to both sides (a field with at most 2 runs of 1s has at most 3 runs of 0s). This is unmeasured, but it has no fast path today, and focused transforms produce exactly the long runs that Realign serves.

### In-place merges

`InPlace(base)` makes the output `InOut` of the base:

- **Blocks with no marked items cost only the test.** Nothing is loaded or stored. This suits sparse edits, where the other forms copy the whole text.
- **`ByteReplaceByMask` is the existing case.** It is `InOut` already and skips empty blocks, for one byte stream. The new form adds bit streams, several sets, replacement in place of OR, and the missing fallback (§1).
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

- **No fixed choice is right.** `-reintegrate` defaults to `run`, and no value of it selects `ElemMergeKernel` (`bit` merges basis streams). For short runs with VBMI2 that is up to 30 times slower than packing. The nfd, nfc and xlit masks may have much longer runs than these, so the gain on real text is still to be measured.
- **`ElemMerge` can get cheaper.** It does the full work for all-ones and all-zeros packs. Copying those should bring long runs close to `RunMerge`, and may remove the need for run copying on VBMI2.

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
| 3 | Integrated bit-stream kernel for vectors of sets, with the modes of §3 chosen per block; `spreadLimits`; the in-place deposit; `-spread-mode` | Not slower than now by more than 5% at N = 1, 2, 4, 8, 16, 21 on any mask class; expansion and deposit interleaved on AVX2 |
| 4 | Group the calls listed in §3 | Same outputs; the affected tools measured before and after |
| 5 | Integrated byte merge, choosing pack or run copying per 512 positions; `InPlace` for bytes, with its copying fallback; `RunMerge` and `ByteReplaceByMask` become wrappers | Within 5% of the better of `ElemMerge` and `RunMerge` at every run length of §4; nfd, nfc and xlit corpora measured and recorded in `normalization.md` |
| 6 | The same for bit-stream merges | As stage 3 |
| 7 | NEON limits, measured on the M3 from stage 3 on; SVE feature detection, `BDEP` and limits | Measured on ARM hardware |
| 8 | Remove replaced kernels; regenerate `command-line-reference.md`; fold this plan into a summary | `separate` mode unused for one release |

Stage 5 depends only on stage 2, so it can go before stages 3 and 4. It may have the largest effect on the normalizers.

## 7. Tests

Extend `filter_spread_merge_test.py`:

- **Every `-spread-mode`** against the reference, including `inplace`, with and without `-DisableInOutAttributes`. `auto` alone would leave modes unexercised on the CI machines.
- **Masks at the limits:** exactly 1, 2 and 3 runs per field; runs ending at bit 63 and starting at bit 0; runs crossing fields and blocks; blocks alternating between modes, so that the pending source block is handed over between every pair of modes.
- **Vectors:** 1 to 4 sets of different sizes, offsets and `zeroExtend`, from producers with different rates.
- **`Unmarked`:** each kind is covered by the operation `items`, with short segments, 4 threads and no `InOut`.
- **Features:** add 128-bit blocks (SSE2 and SSSE3) and 256-bit blocks without BMI2. The script covers 256-bit blocks and no BMI2, but not together. These are where the modes matter most.
- **Segments:** `-segment-size=1` and several threads for spread and merge, not only filter.

Correctness on NEON comes from the arm64 and macOS CI jobs. Its limits stay provisional until stage 7: NEON has no pdep, so it should gain as SSE2 does, with the same two 64-bit fields per vector.

## 8. Risks

- **Mispredicted branches.** Masks where about half the blocks qualify are the worst case (1 insertion per ~120). At 8 streams Runs still broke even or better there, except on AVX2 with BMI2, where its limit is 0. If stage 3 misses its 5% limit, decide once per 4-block stride instead of per block.
- **Code size and compile time.** Up to five copies of the per-stream code. xlit pipelines have hundreds of kernels, so record the cold compile time of one large transform before and after stage 3. Fewer kernels from fusion and grouping should offset it.
- **Kernel names key the object cache.** A name must encode the set sizes, offsets, kinds of `Unmarked`, fill values, field width, the modes generated and the limits (or the builder's name must determine them).
- **Lost pruning.** An unread output removes its kernel today; within a group it is still computed.
