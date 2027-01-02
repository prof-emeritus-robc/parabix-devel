# SpreadByMask and MergeByMask

How streams are spread and merged by a mask: the interface, the ways in which the kernels do it, how one is chosen, and what they were measured to take. The code is in `include/kernel/streamutils/spreadbymask.h` and `lib/kernel/streamutils/spreadbymask.cpp`. [FilterByMask](filter-by-mask.md) is the opposite operation. What is still to be done, and all tables of measurements, are in the [working plan](working/spread-by-mask.md).

Spreading puts the next item of a stream at each position where the mask has a 1. A merge also puts something at the 0s: a constant, a stream that is there already, or the next item of a second stream.

## 1. The interface

```cpp
// outputs[i] is inputs[i] spread, with 0s where the mask is 0
void SpreadByMask(PipelineBuilder & P, StreamSet * mask,
                  const std::vector<StreamSet *> & inputs,
                  const std::vector<StreamSet *> & outputs,
                  const SpreadByMaskOptions & options = {});

// the next item of a at each 1, and of b at each 0
void MergeByMask(PipelineBuilder & P, StreamSet * mask, StreamSet * a, StreamSet * b, StreamSet * merged);

// the general form: several outputs, each with its own choice for the 0s
void MergeByMask(PipelineBuilder & P, StreamSet * mask, const std::vector<MaskedItem> & items,
                 const SpreadByMaskOptions & options = {});
```

A `MaskedItem` is the source for the 1s (a stream set, or a selection of streams), the output, and one of these for the 0s:

| `Unmarked` | At the 0s |
| --- | --- |
| `Fill(value)` | A constant: 0 by default. For bit streams, bit *i* of the value is for stream *i* |
| `InPlace(base)` | The item of `base` at the same position. The output replaces `base` |
| `Compacted(items)` | The next item of `items` |

- **Give all streams under one mask in one call.** The bit streams that are spread (`Fill` and `InPlace`) then go through one kernel, which looks at the mask once. A set whose source depends on the output of another needs a later call. Each `Compacted` item has a merge kernel of its own.
- **`zeroExtend`** (bit streams only, and not with `Compacted`) is needed wherever the mask can have more 1s than the source has items. Without it the output ends with the source.
- **`InPlace` has limits:** the base can be replaced only once. No other kernel that reads it may depend on any output of the same call, or read it at a rate that is not fixed. Within one call this is taken care of: if the base is also the mask or a source, or the base of an item before, a copy is replaced.
- `ExpandFilter` is a spread with 1s at the 0s of the mask. `SpreadByMask` of one stream set, with a stream offset, is a wrapper for a single item.
- **The masks** for inserting text come from `InsertionSpreadMask` (a number of 0s before or after each position, given as a bixnum) and `UnitInsertionSpreadMask` (one 0 or none).
- `RunMerge` (`run_replace.h`) merges one stream of bytes by copying whole runs. It is kept for comparison: `MergeByMask` is quicker.

Sources have the rate `PopcountOf(mask)`.

## 2. Bit streams

`BitSpreadKernel` spreads, with `Fill` and `InPlace`, and `StreamMergeKernel` merges (`Compacted`). Both choose for each block of the mask, by the first test that holds:

| Mode | Chosen when | Work for each stream |
| --- | --- | --- |
| Empty | A spread, and the block is all 0s | Store the constant; nothing in place |
| Copy | The block is all 1s (or, in a merge, all 0s), and the source is aligned | Load and store |
| Realign | The same, not aligned | One shift of the block |
| Runs | A spread by vectors, with at most 2 runs of 1s in each 64-bit field, where the CPU and the number of streams make it worthwhile | Expansion, then 2 shifts |
| General | Otherwise | Deposit the bits, by words or by vectors |

**The general mode** has two forms, chosen when the kernel is generated:

- **By words:** each 64-bit word of the mask fetches its bits from the source, and one `PDEP` puts them in place.
- **By vectors:** the bits for each 64-bit field are first moved to that field (*expansion*), and then deposited in all fields together (`simd_pdep`).

### Defaults

Set by the builder of each instruction set (`preferSpreadByWords`, `preferSpreadByRuns`):

| | General mode | Runs |
| --- | --- | --- |
| AVX2 with BMI2 | words | no |
| AVX2 without BMI2, SSE2 | vectors | from 4 streams (spreads) |
| AVX-512 | vectors | no |
| NEON with `PMULL` | vectors | from 9 streams (spreads) |
| NEON without `PMULL` | vectors | from 2 streams (spreads) |

SVE has no settings of its own. A field width other than 64 is spread by two kernels, `StreamExpandKernel` and `FieldDepositKernel`, without these modes, and `FillUnmarkedPositions` follows for `Fill` and `InPlace`.

### Constants and replacement in place

- **The spread kernel merges the other bits itself:** 1s, or those of the base, where the mask is 0. The pipeline clears what is after the end.
- **By words,** the deposited words of all streams go to the stack first, and are then merged by vectors. Merging each word takes longer, unless there is only one stream.
- **With `-DisableInOutAttributes`** the output has a buffer of its own, and Empty blocks are copied from the base.

### The deposit without PDEP

`simd_pdep` of several streams first computes 6 *move masks* from the mask, each from the one before, mostly by prefix XORs. The deposit starts with the last one, so that all of the chain delays it. On ARM `PMULL` does a prefix XOR in one instruction rather than 12. It is used where the CPU has it: `Feature::AES`, which LLVM calls `aes`. Every Mac with an Apple CPU has it; `-cpu-features=-aes` turns it off.

## 3. Bytes and wider elements

| Kernel | Used for |
| --- | --- |
| `ElemSpreadKernel` | Spreading one stream |
| `ByteSpreadByMaskKernel` | Spreading several streams, or one of several |
| `ByteMergeKernel` | Merging one stream of bytes |
| `ElemMergeKernel` | Merging one stream of wider elements |

Several streams are merged by two spreads and an OR.

`ByteMergeKernel` takes 64 positions at a time. How it merges them depends on the CPU:

- **By expansion,** with VBMI2 (AVX-512): each source is loaded from its next byte on and expanded to its positions.
- **By lookup,** with a shuffle of 16 bytes by indices (SSSE3, AVX2, NEON): for each 8 positions the next 8 bytes of both sources are put in one vector, and the 8 bits of the mask select one of 256 shuffles of it. Neither BMI2 nor an expansion is needed.
- **Positions all from one source** are copied. This is tested for each 64 positions with the lookup, and for each 512 with the expansion, which takes less time than a mispredicted branch. Nothing is then read from a source without any bytes, which is slow with the expansion.

Runs are not copied as such: no mask was found for which that is quicker.

## 4. The mask of insertions

`InsertionSpreadMaskKernel` takes each 64-bit word of positions in the way that suits its numbers:

- **None to insert:** 64 1s.
- **Many insertions:** 8 positions at a time where there are 6 or more and none is of more than 7, and 4 at a time where there are 12 or more and none is of more than 15.
- **Otherwise:** the output is filled with 1s, and the 0s of each insertion are cleared. Without BMI2 this is the only way.

## 5. How the defaults were chosen

- **By time, not by percentages.** Forms were compared by the cycles that they take in all: 5% of a slow mask can be more than 15% of a fast one.
- **For the masks that the tools have.** Spreading from an index of characters to UTF-8, decompositions and templates take the general mode in nearly every block. Strings replaced by longer ones and the reintegration of transformed text mostly have whole blocks of 0s or 1s and long runs, and there the other modes save most.
- **On** a virtual machine on Sapphire Rapids (AVX-512, and AVX2 with AVX-512 turned off) and an Apple M1.

x86 figures are cycles for 512 positions; M1 figures are ticks of its 24 MHz timer, so that the two cannot be compared with each other.

**Spreads** of 8 streams, by two kernels as before and now:

| Mask | AVX2 | AVX-512 | AVX2 without BMI2 | M1 |
| --- | --- | --- | --- | --- |
| UTF-8, Greek | 231 → 144 | 104 → 118 | 391 → 420 | 3.24 → 3.27 |
| Longer strings, 1 in 400 | 231 → 129 | 103 → 82 | 309 → 223 | 2.14 → 1.55 |
| Reintegration, words 1 in 500 | 247 → 120 | 111 → 77 | 397 → 146 | 3.24 → 0.92 |
| Reintegration, lines 1 in 100 | 241 → 36 | 99 → 22 | 413 → 53 | 3.24 → 0.27 |

Two series of the same x86 kernels typically differ by 3%, but by up to 32%.

**Merges,** all masks of `QA/spread_by_mask_perf.py` added up, before and now (18 masks on AVX2, 22 on the others):

| Streams | AVX2 | AVX-512 | AVX2 without BMI2 | M1 |
| --- | --- | --- | --- | --- |
| 1 | 3,186 → 1,789 | 1,325 → 1,195 | 4,999 → 3,746 | 48.5 → 34.7 |
| 8 | 10,601 → 6,308 | 3,951 → 3,209 | 15,909 → 12,309 | 191.2 → 88.3 |
| 21 | 23,907 → 14,318 | 9,034 → 6,783 | 28,261 → 22,394 | 370.4 → 200.6 |

On the M1 a part of that is the kernel and a part `PMULL`: with 8 streams 191.2 → 152.1 → 88.3.

**`Fill` and `InPlace`,** by a spread and `FillUnmarkedPositions` after it, and now by the spread kernel alone:

| Mask | `Fill`, 8 streams, AVX-512 | `Fill`, 21, AVX2 | `InPlace`, 21, AVX-512 | `InPlace`, 21, AVX2 |
| --- | --- | --- | --- | --- |
| NFD, Korean | 160 → 127 | 628 → 557 | 368 → 290 | 600 → 591 |
| Longer strings, 1 in 40 | 152 → 134 | 604 → 559 | 386 → 276 | 598 → 600 |
| Longer strings, 1 in 4000 | 88 → 70 | 400 → 312 | 223 → 134 | 408 → 324 |
| Reintegration, words 1 in 500 | 127 → 99 | 383 → 298 | 303 → 198 | 391 → 314 |

With lines 1 in 100 and 21 streams in place, AVX-512 takes 41 cycles rather than 191. The tools use `Fill(1)` most, for spread masks (`ExpandFilter`, the normalizers), mostly of 1 stream, which takes 54 to 60 cycles rather than 61 to 65 in the general mode on AVX-512.

On ARM they were measured on an M1 and an M3 (an iMac, LLVM 21), against the separate kernels: expansion, deposit and `FillUnmarkedPositions`. Ticks for 512 positions, 22 masks added up:

| Streams | `Fill`, M1 | `InPlace`, M1 | `Fill`, M3 | `InPlace`, M3 |
| --- | --- | --- | --- | --- |
| 1 | 24.62 → 19.26 | 25.22 → 18.86 | 21.98 → 17.24 | 22.47 → 17.15 |
| 2 | 30.24 → 21.99 | 31.08 → 21.86 | 25.78 → 18.93 | 26.24 → 19.13 |
| 4 | 42.32 → 30.35 | 44.02 → 30.43 | 36.63 → 26.73 | 37.06 → 26.70 |
| 8 | 65.34 → 49.43 | 67.46 → 49.22 | 57.24 → 43.13 | 59.21 → 43.67 |
| 16 | 117.48 → 83.70 | 121.06 → 83.01 | 97.52 → 74.83 | 101.64 → 74.32 |
| 21 | 146.13 → 101.35 | 155.68 → 101.16 | 124.93 → 91.85 | 132.71 → 91.61 |

On the M1 one kernel is faster for each mask and number of streams. On the M3 there is one exception: `Fill` of 16 streams with a dense mask, 5.25 rather than 5.00. Sparse masks gain most: with 21 streams in place and words 1 in 500, 1.39 rather than 7.93 on the M1 and 1.23 rather than 6.61 on the M3.

**The limit for runs on ARM:** spreads, 22 masks added up, with `PMULL`. It is the same for the M1 and the M3.

| Streams | M1, without runs | M1, with runs | M3, without runs | M3, with runs |
| --- | --- | --- | --- | --- |
| 2 | 21.85 | 24.78 | 18.50 | 21.32 |
| 4 | 30.66 | 33.39 | 26.95 | 28.86 |
| 8 | 49.48 | 49.86 | 42.73 | 44.39 |
| 16 | 87.82 | 82.55 | 77.10 | 71.63 |
| 21 | 104.77 | 100.91 | 93.98 | 90.58 |

**Merging bytes,** cycles for 512 positions:

| Mask | AVX-512: `ElemMerge` | `RunMerge` | now | AVX2: `ElemMerge` | `RunMerge` | now |
| --- | --- | --- | --- | --- | --- | --- |
| UTF-8 index, ASCII | 109 | 217 | 54 | 1,001 | 266 | 62 |
| NFD, French | 108 | 1,189 | 92 | 763 | 1,145 | 258 |
| NFD, Korean | 106 | 7,812 | 80 | 808 | 7,957 | 225 |
| Longer strings, 1 in 40 | 117 | 977 | 76 | 759 | 923 | 238 |
| Reintegration, words 1 in 500 | 113 | 154 | 98 | 828 | 162 | 130 |
| Reintegration, lines 1 in 100 | 157 | 114 | 97 | 845 | 155 | 85 |

(The third column of AVX-512 is of a later run, in which `ElemMerge` took 109 to 146. The figures without BMI2 are about those of AVX2.)

On ARM, ticks for 512 positions:

| Mask | M1: `ElemMerge` | `RunMerge` | now | M3: `ElemMerge` | `RunMerge` | now |
| --- | --- | --- | --- | --- | --- | --- |
| UTF-8 index, ASCII | 6.18 | 0.67 | 0.34 | 5.55 | 0.61 | 0.31 |
| NFD, French | 6.20 | 10.24 | 1.12 | 5.74 | 9.50 | 0.89 |
| NFD, Korean | 6.22 | 46.85 | 1.11 | 5.70 | 39.57 | 0.86 |
| Longer strings, 1 in 40 | 6.22 | 8.33 | 1.16 | 5.72 | 7.64 | 0.93 |
| Reintegration, words 1 in 500 | 6.18 | 1.06 | 0.58 | 5.70 | 0.96 | 0.49 |
| Reintegration, lines 1 in 100 | 6.18 | 0.57 | 0.41 | 5.63 | 0.52 | 0.34 |

It is quicker for each of the 22 masks on both.

With this the normalizers put text back by merging bytes rather than basis bits (`--reintegrate=byte`). On x86-64, CPU time in ms of 14 cases, `nfd` and `nfkd` of four texts, `nfc` of their NFD forms and `xlit Any-NFC` of two (1 thread, the mean of the quicker half of 16 runs):

| | `bit` | `byte` | Largest gain | Largest loss |
| --- | --- | --- | --- | --- |
| AVX-512 | 3,668 | 3,554 | 37 (`nfc`, Vietnamese, 553 → 516) | 9 (`nfd`, Korean, 211 → 220) |
| AVX2 | 4,604 | 4,534 | 15 (`xlit`, Korean, 557 → 542) | 2 |
| AVX2 without BMI2 | 5,187 | 5,061 | 21 (`nfc`, Korean, 759 → 738) | 2 |

On an Apple Mac too `byte` is the quickest, by `QA/reintegrate_perf.py` (1 thread, CPU time in ms, `nfd` and `nfc` of texts in English, French, Vietnamese and Korean, 8 cases): 1,319 with `byte`, 1,361 with `bit`, 1,380 with `run` and 1,450 with runs copied by `RunMerge`. So it is the default there also.

**The filter of the work** (`--focus-filter`) was `RunFilter`, which like `RunMerge` takes a time for each run. Now it is `FilterByMask` of the basis bits (`bit`):

| CPU time in ms | `run` | `bit` | Largest gain | Largest loss |
| --- | --- | --- | --- | --- |
| The Mac, the 8 cases | 1,319 | 1,272 | 16 (`nfd`, Vietnamese, 118 → 102) | 0.2 |
| AVX-512, the 8 cases | 1,639 | 1,569 | 24 (`nfc`, Vietnamese, 505 → 481) | 1 |
| AVX2, the 8 cases | 2,199 | 2,131 | 28 (`nfc`, Vietnamese, 737 → 710) | 3 |
| AVX-512, 19 others | 3,565 | 3,473 | 37 (`xlit Any-NFC`, French, 290 → 253) | 9 (`nfc`, ASCII, 148 → 157) |
| AVX2, 19 others | 4,329 | 4,160 | 48 (`nfkd`, Vietnamese, 260 → 212) | 6 (`nfc` and `xlit Any-NFD`, ASCII) |

The others are of `nfd`, `nfc`, `nfkd`, `xlit Any-NFD` and `xlit Any-NFC`, with text in ASCII alone, which has no work, and mostly in ASCII among them.

With 2 threads on AVX-512, 10 cases of `nfd` and `nfc` took 1,551 ms elapsed with runs copied to filter and merge, 1,438 with the merge of bytes, and 1,402 with the filter of basis bits also.

**Whole tools** gain less, as spreads and merges are a small part of their time. On AVX2 with 1 thread, 21 cases of `icgrep`, `csv2json`, `nfd` and others took 4,638 ms rather than 4,668 with the merges by words, and 12 cases 2,527 rather than 2,657 with the new mask of insertions. `Fill` by the spread kernel itself took `nfd` on Korean text from 245 to 232 ms on AVX-512 and from 302 to 294 on AVX2; 7 other cases of `nfc`, `nfd`, `xlit` and `icgrep` on AVX-512 changed by no more than their noise. How the normalizers put text back (`--reintegrate=byte`) is in [normalization.md](normalization.md), and what it takes in the [plan](working/spread-by-mask.md#reintegration-bits-or-bytes).

### Tried and not kept

- **Choosing between packing and copying runs of bytes for each block,** as planned for `ByteMergeKernel`: packing by lookup is quick enough to make run copying unnecessary.
- **Depositing in the buffer of the expansion** (two kernels, the second `InOut`, which leaves whole blocks alone): slower than one kernel for nearly every mask, by 10 to 30 cycles of 30 to 280 on AVX-512 and 40 to 150 of 200 to 500 on AVX2. Without BMI2 the two differ less; with 16 streams a few masks came out up to 10% faster, and as many slower.
- **Combining all spreads by one mask** when a pipeline is made: 0.3% to 1.4% less time in `xlit`, nothing in the other tools, and no less to compile.
- **Copying whole runs of bits**, each by its own shift: slower in all with PDEP, also on the masks that it is for, and 5% faster at most without.
- **Words on AVX-512:** as fast as vectors with 1 stream, slower with more.
- **Working on the two sources of a merge side by side** on NEON: no difference in LLVM's model of the M1.
- **`-RecursiveSpreadMaskCalculation`**, several kernels for the mask of insertions: slower in every case. It is still there as an option.

## 6. Settings, tests and measurements

These options never change the output. They are for tests and measurements.

| Option | Values |
| --- | --- |
| `-spread-mode` | `auto`; `words`, `vector`: the form of the general mode; `separate`: two kernels |
| `-spread-block-modes` | `0`: spreads do not test for whole blocks |
| `-spread-max-runs` | `0`: never by runs; `2`: always; `-1`: as chosen |
| `-insertion-mask-dense-min`, `-insertion-mask-wide-min` | The least numbers of insertions in a word for 8 and 4 positions at a time |
| `-separated-merge-by-mask` | Merge by two spreads and an OR |

With `-spread-mode=vector` and `separate`, a merge is by the earlier kernel, without the copies of blocks.

- **Tests:** `tests/filter_spread_merge_test.py` compares spreads, merges and insertions with a reference in Python, over a 2-way cover of the settings ([filter-by-mask.md §5](filter-by-mask.md#5-settings-tests-and-measurements)). A new mode is a value in its lists. Run it after any change to these kernels, on ARM too if it concerns NEON. `tests/bin/test_bit_movement` and `test_zero_extended_popcount` cover sets of wide elements, offsets and `zeroExtend`.
- **Measurements:** `QA/spread_by_mask_perf.py` writes the tables, for spreads or with `--operation merge`, `bytemerge`, `fill` or `inplace`, and stops if two forms differ in their output.

## 7. Open

- SVE, and 128-bit blocks on x86, are not measured. Nor are CPUs with a slow `PDEP` (AMD before Zen 3), where words should be avoided.
- On NEON nothing between 8 and 16 streams is measured.
- On an M3 (not an M1) the general mode is slower than the two separate kernels for spreads of 16 and 21 streams with dense masks, by up to 0.33 ticks of 4.7 and 6, and for `Fill` of 16 by up to 0.24 of 5. Runs are not the cause: it is so without them too. All 22 masks together take less with one kernel (16 streams: 71.5 rather than 90.4).
- Without BMI2, the general mode is about 7% slower than the two kernels before, and up to 18% on one mask.
