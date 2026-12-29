# FilterByMask

How streams are filtered by a mask: the interface, the ways in which the kernels do it, how one is chosen, and what they were measured to take. The code is in `include/kernel/streamutils/filterbymask.h` and `lib/kernel/streamutils/filterbymask.cpp`.

Filtering keeps the items of a stream at the positions where the mask has a 1, and moves them together. The mask is one bit stream; the inputs are bit streams, or streams of bytes and wider elements.

## 1. The interface

```cpp
// outputs[i] receives the selected positions of inputs[i]
void FilterByMask(PipelineBuilder & P, StreamSet * mask,
                  const std::vector<StreamSet *> & inputs,
                  const std::vector<StreamSet *> & outputs,
                  const FilterByMaskOptions & options = {});
```

- **Give all streams under one mask in one call.** All bit streams go through one kernel, which analyses the mask once. A stream added to a kernel costs much less than a kernel of its own. Two calls cannot be merged where an input of the second depends on an output of the first.
- **Inputs and outputs are paired**, and the stream counts of each pair must match. Pairs may have different field widths.
- `FilterSelectionsByMask` takes a selection of streams for each output, also from several stream sets.
- `FilterByMask` with one input, one output and a stream offset is a wrapper for a single pair.
- `FilterFieldCompressedByMask` is for inputs whose bits are already compressed within fields (`gb18030`, `u32u16`, `utf8gen`).

Every output has the rate `PopcountOf(mask)`, and the pipeline shares one popcount kernel between them.

## 2. Bit streams

`StreamCompressKernel` has a stride of one block. It takes the strides of a call in **windows** of 2048 or 4096 positions, and chooses for each window from its mask:

| Mode | Chosen when | Work |
| --- | --- | --- |
| Skip | The window is all 0s | None |
| Copy | All 1s, and the output is aligned with the input | Load and store |
| Shift-copy | All 1s, not aligned | One shift of each block and stream |
| Run copy | Few runs of 1s | One shift for each run and stream; long stretches of 1s by shift-copy |
| General | Otherwise | Extract the bits of each 64-bit field, then join the fields. Blocks of all 0s are skipped |

**Counting runs.** With `t = popcount(m ^ (m << 1))`, a mask word or block `m` has `(t + 1) / 2` runs of 1s. A run is counted in each block that it crosses. This selects better than density: it is small for sparse masks, for nearly full ones and for long runs. After a window with too many runs, the next 3 are not counted, so that masks that run copy does not suit pay little for the choice.

**Joining the fields.** Either a block at a time, by moves of fields in vectors, or a **word** at a time, each appended to the output by scalar shifts. The output positions and shifts are computed once for all streams.

### Defaults

Set in `bitFilterModes`, when the kernel is generated:

| | 1 to 7 streams | 8 streams and more |
| --- | --- | --- |
| Window | 2048 | 4096 |
| Shift-copy | yes | yes |
| Run copy | no | up to 4 runs in 512 positions on x86, 8 on NEON |
| Shift-copy within windows of few runs | no | stretches of 512 positions and more |
| Join | words with blocks of up to 256 bits, vectors with 512 | the same |

- Field widths other than 64 take the general mode only: they were not measured.
- Inputs already compressed within fields never take run copy, as their bits are not at the positions of the mask.

### Parallel segments

A segment normally leaves its last, partly filled output block in the state of the kernel, so segments run one after another. With `parallel=1` each segment writes only its own bits, the words shared by two segments by atomic operations, and segments run in parallel. On an Apple M3 with 4 threads this took 25% off the wall time with 21 streams on random masks, but at 1 thread it costs up to 11% of the time of the kernel. It is not a default.

## 3. Bytes and wider elements

| Kernel | Used for |
| --- | --- |
| `ElemTableFilterKernel` | One stream of i8 or i16, on NEON and on x86 with 256-bit blocks, or with 512-bit blocks where the CPU has no VBMI2 |
| `ElemFilterKernel` | One stream otherwise |
| `ByteFilterByMaskKernel` | Several streams |

- **The table** takes 8 elements at a time: a byte of the mask selects a shuffle (`pshufb`, `tbl`). The output positions for 64 positions of the mask are computed together by a multiplication, so no group waits for the one before.
- **`ElemFilterKernel`** compresses a pack at a time, with one instruction on AVX-512 (`vpcompress`; for i8 and i16 this needs VBMI2, which came with Ice Lake).
- Both copy blocks of all 1s without compression and skip parts with no 1s.
- For one stream only, as they store packs at any item position. For several streams that would cross into the block of the next stream.

## 4. How the defaults were chosen

- **By time, not by percentages.** Modes were compared by the cycles that they add or save per 512 positions: 5% of a slow mask can be more than 15% of a fast one.
- **For the masks that the tools have:**
  - *UTF-8 to an index of characters*: many transitions. The general mode.
  - *Errors*: very long runs of 1s. Shift-copy.
  - *Lines*: sparse, in runs as long as the lines. Run copy.
  - *Strings replaced by shorter ones*: isolated 0s in long runs of 1s. Run copy and shift-copy where they are rare, otherwise the general mode.
- **On three instruction sets:** AVX2 (Intel Core i7-7700), NEON (Apple M3) and AVX-512 (Intel Xeon W-2102, without VBMI2, and a virtual machine on Sapphire Rapids, with it). The figures below for AVX-512 are from the W-2102 unless noted.

x86 figures are cycles per 512 positions; M3 figures are ticks of its 24 MHz timer, so the two cannot be compared with each other.

**The modes for 8 streams and more**, against the general mode with the join by vectors (on AVX2 the modes with the join by words, as chosen there; elsewhere with the join by vectors):

| | Most added | Saved on lines, 1 in 10 kept |
| --- | --- | --- |
| M3, 21 streams | 0.07 | 1.58 |
| M3, 8 streams | 0.07 | 0.52 |
| AVX2, 21 streams | 0 | 248 |
| AVX2, 8 streams | 0 | 70 |
| AVX-512, 21 streams | 0 | 228 |
| AVX-512, 8 streams | 3 | 89 |

**The limit of 8 streams:** the mean over 20 masks on AVX2, against the general mode:

| Streams | Setting for few | Setting for many |
| --- | --- | --- |
| 1 | -41 | -15 |
| 4 | -67 | -45 |
| 8 | -94 | -102 |
| 12 | -122 | -153 |
| 21 | -198 | -284 |

On AVX-512 it could be 4: there the setting for many saves 13 cycles on average, against 7 for that for few, mostly on lines, but adds up to 26 on short runs. On the M3 the setting for many saves 0.13 ticks more than that for few at 8 streams, and 0.40 at 21.

**The join**, on a UTF-8 mask (Greek):

| Streams | AVX2, vectors | AVX2, words | AVX-512, vectors | AVX-512, words | M3, vectors | M3, words |
| --- | --- | --- | --- | --- | --- | --- |
| 1 | 134 | 79 | 108 | 102 | 1.12 | 0.70 |
| 4 | 263 | 189 | 198 | 226 | 2.29 | 1.36 |
| 8 | 460 | 330 | 299 | 373 | 3.65 | 2.56 |
| 21 | 1,118 | 855 | 652 | 888 | 9.63 | 6.69 |

On AVX-512 with 1 stream words are faster here, but slower where 1 position in 100 is kept: 186 cycles instead of 108.

**The table for elements**, against `ElemFilterKernel`:

| | AVX2, before | AVX2, table | M3, before | M3, table |
| --- | --- | --- | --- | --- |
| i8, UTF-8 | 1,321 | 178 | 1.43 | 0.50 |
| i8, lines | 195 | 105 | 0.63 | 0.35 |
| i16, UTF-8 | 1,414 | 197 | 1.50 | 0.65 |

On AVX2 it was faster on every mask of the tools, by 642 cycles on average for i8 and 786 for i16; on the M3 it adds at most 0.02 ticks on any mask.

With 512-bit blocks and no VBMI2, `ElemFilterKernel` takes 400 cycles for i8 and 612 for i16 on UTF-8 on the W-2102, and the table 252 and 267. The table adds time only on lines (175 instead of 118 for i8). Skipping the halves of a block with no 1s, not only whole blocks, took that to 161, but added about 36 cycles for i8 on UTF-8, so it was not kept. With VBMI2 the table is about 50 cycles slower than `vpcompress`, and is not used.

**Whole tools** (`csv2json`, `nfc`, `nfd`, `u8u16`) took the same time as before, within noise, and up to about 5% more to compile.

### Tried and removed

- **Extracting run by run** within each field: little gain beside run copy, and slower than the join by words.
- **Testing each block of every window for shift-copy**: about 20% more on random masks with 21 streams on the M3. Stretches within windows of few runs give the same gain without that cost.
- **Two kernels**, one compressing within fields and one joining them.
- **Partial blocks kept in the output, with segments one by one**: no gain by itself.
- **Unrolled loops** over the blocks of a window: at most 1–2% with 8 streams and more.

The plan and all tables of results are in the history of the repository: `git show 059239946:doc/working/filter-by-mask.md`, and `filter-by-mask-results-*.md` beside it.

## 5. Settings, tests and measurements

`-filter-by-mask=setting=value,...` replaces parts of the choice, for tests and measurements. It never changes the output. Settings not given stay as chosen.

| Setting | Values |
| --- | --- |
| `shift-copy` | `0`, `1` |
| `run-copy` | The limit of runs in 512 positions; 0 for never |
| `recheck` | Windows whose runs are not counted after one with too many |
| `shift-parts` | The shortest stretch copied by a shift in windows of few runs, a power of 2; 0 for never |
| `window` | Positions, a power of 2 up to 4096 |
| `join` | `vector`, `words` |
| `parallel` | `0`, `1` |
| `elements` | `table`, `compress` (`ElemFilterKernel`), `packs` (`ByteFilterByMaskKernel`) |

- **Tests:** `tests/filter_spread_merge_test.py` compares filters, spreads, merges and insertions with a reference in Python. Its 133 runs are a 2-way cover, and a few more: every pair of settings of two different factors (filter mode, spread mode, mode of whole elements, CPU features and block size, mask, number of streams, segments and threads, and more) is in one of them. A new setting is a line in the lists of the script, which fails if a pair is not covered. Run it after any change to these kernels.
- **Measurements:** `QA/filter_by_mask_perf.py` writes the same tables on every platform. `--masks tools` takes masks like those of the tools, and `--widths 8,16,32,64` times elements.

## 6. Open

- AMD was not measured, nor AVX-512 with VBMI2 other than on a virtual machine.
- With 1 stream on AVX2, the join by words takes 19 cycles more than that by vectors where 1 position in 100 is kept (140 instead of 121).
- On UTF-8 masks most of the time is now in the extraction within fields, on NEON above all, which has no `pext`.
- On the M3, 4 threads are often slower than 2 with 1 or 8 streams. The cause is not known.
- Calls that share a mask and are still separate: the masks that `PositionMapper` moves with the text, which are asked for only later; bytes with bit streams (the colors of `icgrep`, `cutcsv`), which take different kernels in any case; and the chunks of character classes of `xlit`, kept apart so that one kernel is compiled for all of them.
