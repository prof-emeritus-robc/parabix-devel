# Plan: one FilterByMask interface with modes chosen from the mask

Status: 2026-12-26, in progress on the branch `filter-by-mask-refactoring`, from `2d0be577`. `deletion.h` and `deletion.cpp` are now `filterbymask.h` and `filterbymask.cpp`. The defaults for bit streams are [set](#defaults). Modes that did not pay on any platform are [removed](#removed). When the work is done, fold the conclusions into a summary document and remove this plan.

## Summary

- **Interface.** `FilterByMask` takes one mask, a list of inputs and a list of outputs. All bit streams under that mask go through one kernel. The present signature stays as a wrapper, so existing calls need no change.
- **The transition count works as a selector.** Within a 64-bit word it gives the number of runs of 1s exactly. With 8 streams, extracting run by run saved 16–26% on AVX-512 and about 20–37% without BMI2 on masks with few runs. With 1 stream it is often slower, so the choice must also depend on the number of streams.
- **The present copy path is soon lost.** After the first deletion the output is misaligned, and today’s copy path never applies again until it happens to realign. Copying all-ones strides with a shift saved 41–45% at 1 deletion in 10,000.
- **Extraction is the smaller part of the cost.** Leaving it out entirely saves only about 30% on AVX-512 with 8 streams. The rest is moving fields across the block, so larger gains need modes that avoid both steps.
- **About 1,000 of the 1,898 lines of `deletion.cpp` were unused** and have been removed.
- **Stateless filtering** of bit streams is possible: pending bits stay in the output, and segments then run in parallel. The word shared by two segments is what needs care.
- **Copying whole runs** avoids both steps, and is the largest gain measured: about 60–80% on filtered lines and sparse masks with 8 or more streams, and less with 1.
- **Two defects** in the byte path were confirmed by test and are fixed.

## What was there

| Code | Used by | Proposal |
| --- | --- | --- |
| `StreamCompressKernel`, fused | `FilterByMask` of bit streams (default) | Becomes the one bit-stream kernel |
| `StreamCompressKernel`, not fused | `gb18030`, `u32u16`, `utf8gen` directly, on fields already compressed | Keep, as an option of the same kernel |
| `FieldCompressKernel` | `u8u16` directly | Keep: compressing within fields is an operation of its own |
| `ElemFilterKernel` | Bytes and wider, one stream (default) | Keep, for one stream: a pack written at any position would cross into the next stream's block |
| `ByteFilterByMaskKernel` | Bytes and wider, with an offset or unequal counts | Keep, for several streams |
| `RunFilterKernel` (`run_replace.cpp`) | Focused transforms, bytes only | Reach it through `FilterByMask` as a mode |
| `FilterByMaskKernel` | Nothing | Remove |
| `DeletionKernel`, `DeleteByPEXTkernel`, `SwizzledDeleteByPEXTkernel`, `SwizzledBitstreamCompressByCount` | Nothing | Remove |
| The `#if 0` two-iterator `StreamCompressKernel` | Nothing | Remove; its idea returns as the run-copy mode |

The fused kernel already chooses at run time: copy a stride (aligned, all 1s), skip a stride (all 0s), or run the general path, in which each block is extracted only if its mask deletes something. The new modes extend this.

### Defects fixed

1. **Several byte streams are filtered wrongly.** With equal input and output counts, `FilterByMask` picks `ElemFilterKernel`, which processes only stream 0. Tests with 2 and 3 streams of i8, i16 and i32 fail at 256- and 512-bit blocks; i64 also fails at 512. All pass with `--ElemFilter=0`. I did not check whether any caller has such a set.
2. **i64 elements at 256-bit blocks abort** in `ElemFilterKernel`: `hsimd_signmask: Unsupported field width: 4`.
3. **`FilterByMaskKernel` appears to write past its streams** when their number is not a multiple of the fields per block: its store loops do not stop at the stream count. This is from reading only. It is harmless while unused, and a reason not to revive the kernel as it stands.

The existing test missed the first two because it calls `ByteFilterByMaskKernel` directly rather than `FilterByMask`.

## The interface

```cpp
struct FilterByMaskOptions {
    unsigned fieldWidth = 64;
    bool inputsFieldCompressed = false;   // gb18030, u32u16, utf8gen
};

// outputs[i] receives the selected positions of inputs[i]
void FilterByMask(PipelineBuilder & P, StreamSet * mask,
                  const std::vector<StreamSet *> & inputs,
                  const std::vector<StreamSet *> & outputs,
                  const FilterByMaskOptions & options = {});

// the general form: one selection for each output
void FilterSelectionsByMask(PipelineBuilder & P, StreamSet * mask,
                            const SelectOperationList & inputs,
                            const std::vector<StreamSet *> & outputs,
                            const FilterByMaskOptions & options = {});

// the present signature, now a wrapper
void FilterByMask(PipelineBuilder & P, StreamSet * mask,
                  StreamSet * inputs, StreamSet * outputs,
                  unsigned streamOffset = 0, unsigned extractionFieldWidth = 64);
```

The general form has its own name because `{A, B}` would otherwise be ambiguous: a vector of selections can also be constructed from two pointers, as iterators.

- **Inputs and outputs pair up**, with the stream counts of each pair checked. Concatenating all inputs and splitting them over the outputs would also work, but would let a wrong count pass unnoticed.
- **`SelectOperationList` replaces `streamOffset`** and also covers gathering one output from several sets. The wrapper turns an offset into `Select(inputs, Range(offset, offset + n))`.
- **The mask stays a one-element `StreamSet`.** The output rate is `PopcountOf(mask)`, which needs a real stream. A mask given as a selection would first be materialized by `StreamSelect`.
- **Field widths may differ between pairs.** The function groups them: all bit streams in one kernel, and one kernel for each wider element width.
- **Rates.** Every output is `PopcountOf(mask)`; the pipeline shares one popcount kernel between them.
- **Kernel names** encode the element count of every set, the selections, the options and the thresholds, and also which selections share a stream set, which `genSignature` does not tell for a list of selections.
- **Unread outputs are allowed.** This needed a fix in the pipeline, which gave an unread output of variable rate a thread-local buffer and crashed.

### What merging calls saves

A text scan found 193 call sites in `lib`, `tools` and `research`. Of these, 83 fall into 37 groups of nearby calls with the same mask, typically a 21-bit basis and then a one-bit mask. Merging every group would remove up to 46 kernels; some calls are conditional or mix bytes with bits, so the real number is lower.

The random-mask timings suggest a cost per 512 positions of about 39 + 15N cycles for N streams on AVX-512, and 102 + 49N without BMI2. By that estimate, adding a one-bit stream to an existing filter costs about 15 cycles instead of 54, or 49 instead of 151. This is a two-point fit, not a measurement of merged kernels.

**Limit:** two calls cannot be merged if an input of the second depends on an output of the first, or if they are in different pipeline phases. So merging is done at the call sites, not automatically.

## Counting transitions

For a 64-bit mask word `m`:

```
t    = popcount(m ^ (m << 1))
runs = (t + 1) / 2
```

The shift brings in a 0, so every run of 1s contributes its start, and its end unless it reaches bit 63. The number of runs within the word is therefore exact. Only the sum over words is approximate: a run that crosses a word boundary is counted once in each word.

This is a better selector than the density of the mask. It is small for sparse masks, for nearly full ones and for long runs, while density recognizes only the first two.

Two uses need two aggregates:

- **The maximum over the fields of a block** decides whether run-by-run extraction pays, since a SIMD step handles one run in every field at once.
- **The sum over a stride** decides whether copying whole runs pays, since that costs one step per run.

Without a vector popcount, `(m & (m + (m & -m))) == 0` tests for at most one run in four operations. It is worth comparing on AVX2 and NEON.

## The modes

| Mode | Chosen when | Work | Status |
| --- | --- | --- | --- |
| Skip | Window or block all 0s | None | Exists |
| Copy | Window all 1s, output aligned | Load and store | Exists |
| **Shift-copy** | Window all 1s, or stretches of 1s in a window with few runs; output not aligned | One rotation of the block for each stream | `-filter-shift-copy` |
| Unchanged block | Block all 1s in a mixed window | Field movement only | Exists |
| **Run extraction** | Every field has at most R runs | AND, shift, OR per run and stream, then field movement | Removed |
| PEXT or move masks | Otherwise | As now, chosen by the IDISA builder | Exists |
| **Run copy** | Few runs in the whole window | One rotation of the block for each run and stream, with neither extraction nor field movement | `-filter-run-copy` |

The features of the CPU and the number of streams fix the candidate modes and R when the kernel is generated. The mask then chooses among them at run time.

### Windows

The stride of the kernel is now one block, the default. The kernel was rebuilt on `MultiStrideKernel`, which takes the strides of a call in **windows**: a mode is chosen for the whole mask of a window (`-filter-window`, 2048 positions by default), and a shorter window is taken where a call does not have enough strides.

Until then the stride was 4 blocks and a mode was chosen for each: 512 positions on NEON, 1024 on AVX2 and 2048 on AVX-512. “A stride” in the results below that date from then has this meaning, and a limit of 8 runs a stride was 8, 4 and 2 runs in 512 positions. `-filter-run-copy` now gives the limit in 512 positions, for any block or window size.

**Old against new kernel**, timed together, cycles per 512 positions, 8 streams, windows of 2048:

| Mask | AVX-512, old | AVX-512, new | AVX2, old | AVX2, new |
| --- | --- | --- | --- | --- |
| Random, half 1s | 145 | 142 | 303 | 299 |
| Runs, mean 4096 | 99 | 72 | 147 | 136 |
| 1 in 1,000 deleted | 132 | 131 | 239 | 251 |
| 1 in 1,000 kept | 130 | 80 | 196 | 91 |
| Lines, 1 in 10 kept | 138 | 98 | 246 | 142 |

These are without shift-copy or run copy. The gains come from skipping each empty block in a mixed window. With 1 stream on AVX2, random masks take about 4–8% more.

- **Size of the window.** Without run copy it makes no clear difference. With it, 512 is the worst nearly everywhere: on AVX-512, where that is one block, the few-runs path starts anew for each. 2048 and 4096 are about equal; 4096 is a little better on lines and sparse masks, and worse on AVX2 at 1 in 10,000 deleted, where more windows hold a deletion.
- **Waiting for a full stride.** In `nfc` on AVX-512, 29 of 783 segments gave the old kernel nothing to do, and 15 of 784 the new one. The wall times of `csv2json`, `nfc` and `nfd` did not change, at 1 or 2 threads.
- **Number of strides in a call.** At the default segment size a call has 32 blocks on AVX-512 (16,384 positions). It tells nothing about the mask, so it does not choose a mode. It does bound the window and scale the limit of runs. Leaving out the analysis for very short calls would save little: with one block a call, the filter took 360 cycles without the modes and 374 with them on random masks.

**On NEON** (M3) the change is mixed. Old kernel against new, timed on different days, run copy with shift-copy, the new one with a recheck of 3:

| Mask | 1 stream | 8 streams | 21 streams |
| --- | --- | --- | --- |
| Random, half 1s | 1.15 → 1.16 | 3.86 → 3.77 | 9.99 → 10.07 |
| Lines, 1 in 10 kept | 0.43 → 0.44 | 0.67 → 0.69 | 1.32 → 1.30 |
| Runs, mean 4096 | 0.21 → 0.35 | 0.59 → 0.81 | 1.44 → 1.74 |
| 1 in 1,000 deleted | 0.56 → 0.83 | 1.64 → 1.94 | 3.68 → 4.50 |
| 1 in 1,000 deleted, windows of 512 | 0.56 → 0.68 | 1.64 → 1.74 | 3.68 → 3.87 |

- **Nearly full masks and very long runs** take 10–67% longer. With 8 and 21 streams most of this is the size of the window: with 2048 positions fewer windows are all 1s, so fewer are copied by a shift. But windows of 512 cost 8–23% on lines. What is wanted is to choose a mode by 2048 positions, and still copy the parts that are all 1s by a shift, only in windows with few runs, so that random masks do not pay for the test.
- **With 1 stream** a general cost remains: about 12% on random masks without the optional modes. A block is only 128 bits, so the loop over blocks weighs more. Unrolling it gained nothing on x86 but was not tried on NEON.
- **Without the optional modes**, sparse masks and lines gain 22–64% here too.

### Shift-copy of parts

`-filter-shift-parts=N` acts on the first of these points. In a window with few runs, stretches of blocks of all 1s of at least N positions are copied by a shift, and only what lies between them run by run. The loop that counts runs also notes whether such a stretch is possible, so that other windows need no test of each block, and windows with many runs none at all.

Cycles per 512 positions on x86, all with a recheck of 3. The 128-bit blocks are SSE code on the same machine: a stand-in for the block size of NEON, not for its speed.

| Mask | Blocks, streams | Windows of 2048 | Windows of 512 | 2048 with parts of 512 |
| --- | --- | --- | --- | --- |
| 1 in 1,000 deleted | 128 bits, 8 | 292 | 235 | 234 |
| 1 in 1,000 deleted | 128 bits, 21 | 454 | 409 | 401 |
| Lines, 1 in 10 kept | 128 bits, 8 | 117 | 125 | 124 |
| 1 in 100 kept | 128 bits, 21 | 506 | 687 | 523 |
| 1 in 1,000 deleted | AVX2, 8 | 180 | 163 | 163 |
| 1 in 1,000 deleted | AVX-512, 8 | 98 | 105 | 102 |

It joins most of the gains of both sizes on 128-bit blocks, helps a little on AVX2 with 8 streams, and does nothing on AVX-512.

**On NEON** (M3), with a recheck of 3, timer ticks per 512 positions:

| Mask, streams | Current | 2048 | 512 | 2048 with parts | 4096 with parts |
| --- | --- | --- | --- | --- | --- |
| 1 in 1,000 deleted, 8 | 2.30 | 1.94 | 1.75 | 1.72 | 1.70 |
| 1 in 1,000 deleted, 21 | 6.43 | 4.30 | 3.74 | 3.57 | 3.53 |
| 1 in 100 kept, 21 | 7.06 | 4.77 | 5.33 | 4.76 | 4.68 |
| Lines, 1 in 10 kept, 8 | 1.20 | 0.66 | 0.79 | 0.70 | 0.68 |
| Random, half 1s, 8 | 3.74 | 3.77 | 3.76 | 3.76 | 3.77 |

- **Windows of 4096 with parts** are the best single choice: with 8 and 21 streams at most about 2% over the current mode on any mask. Against 2048 without parts they save 12–18% at 1 in 1,000 deleted, and cost up to 5% with 8 streams on runs with a mean of 128. On x86 they were about as good as 2048 on every CPU, or a little better.
- **Against the old kernel**, timed on another day, 21 streams are now level, except for 8% more on runs with a mean of 4096. With 8 streams four masks still take 8–31% more, and with 1 stream nearly full masks and very long runs take 29–71% more.
- **Unrolling** the loops over blocks by 4 was tried and removed. Taking only the small loops so saved 1–2% with 8 and 21 streams on the M3 and up to 6% with 1, and made nothing clearly faster on x86. Taking the main loop too cost 1–7% on the M3 with 21 streams, and about 50% on random masks with 128-bit blocks on x86.

### Counting runs only where it may pay

The cost of run copy on masks that it does not suit is the counting of runs. `-filter-run-recheck=N` leaves out the count for N windows after one with too many runs. Cycles per 512 positions, with 1 and with 8 streams:

| Mask, AVX2 | Shift-copy only | Run copy too | Recheck 3 | Recheck 7 |
| --- | --- | --- | --- | --- |
| Random, 1 stream | 99 | 118 | 105 | 104 |
| 1 in 100 deleted, 1 stream | 103 | 122 | 110 | 107 |
| Random, 8 streams | 305 | 318 | 309 | 303 |
| 1 in 100 deleted, 8 streams | 306 | 323 | 310 | 307 |
| Runs, mean 128, 8 streams | 282 | 210 | 216 | 220 |
| Lines, 8 streams | 149 | 86 | 88 | 85 |

On NEON, with a recheck of 3, run copy and shift-copy together cost at most 2% on any mask with 8 or 21 streams. With 1 stream they cost 3–4% on random masks, and 6–10% at 1 in 1,000 deleted or kept.

So most of the cost goes, and nearly all of the gain stays. The most that can be lost is the gain of run copy in N windows after each with many runs.

**A parameter for the user** would mainly serve the same end, so it is not proposed for now. If one is needed, it should describe the runs of the mask rather than its density or distribution: *scattered* (generate no analysis for runs), *long runs* (generate it even with 1 stream), or *unknown*, the default. It would choose the code that is generated, never the correctness of the output. Its remaining uses would be smaller code and the choice with 1 to 3 streams.

### The masks that the tools have

- **UTF-8 to an index of characters:** many transitions, as one position of each character is kept. ASCII text is all 1s.
- **Errors:** almost always very long runs of 1s.
- **Lines:** relatively sparse, in runs as long as the lines.
- **Strings replaced by shorter ones:** isolated 0s in long runs of 1s.

`--masks tools` times synthetic masks of these kinds. Cycles per 512 positions with 21 streams, where "full" is the proposal for 8 streams and more; repeated runs of the same mode differ by up to about 25:

| Mask | AVX-512, current | AVX-512, full | AVX2, current | AVX2, full |
| --- | --- | --- | --- | --- |
| UTF-8, French | 357 | 378 | 762 | 784 |
| UTF-8, Greek | 356 | 363 | 760 | 710 |
| UTF-8, Chinese | 330 | 376 | 754 | 703 |
| Strings, 1 in 40 deleted | 345 | 339 | 720 | 715 |
| Strings, 1 in 400 deleted | 321 | 258 | 629 | 361 |
| Errors, 3 in all | 169 | 117 | 255 | 155 |
| Lines, 1 in 10 kept | 228 | 109 | 338 | 132 |
| Lines, 1 in 100 kept | 58 | 36 | 62 | 45 |

- **The UTF-8 rows are noise.** Timed twice more with 25 repeats, the full setting added 1 and 8 cycles on average to the three UTF-8 masks on AVX-512, and -6 and +9 on AVX2; two runs of the current mode differed as much.
- **Errors, lines and strings with rare changes** gain from the full setting; for errors shift-copy by window alone gives all of it.
- **UTF-8 masks and strings with frequent changes** take the most time, and no mode here makes them faster: they take the general path. Run extraction does not help them either. The most time is now to be saved in the general path itself, above all in the joining of fields.
- **With 1 stream** only errors gain clearly, by shift-copy: 27 to 17 cycles on AVX-512 and 46 to 22 on AVX2. Run copy costs up to 33 cycles at 1 in 400 deleted.
- **A hint from the caller**, who usually knows which kind of mask it has, would change little: with 8 streams and more the choice at run time costs about nothing, and with 1 stream shift-copy by window suits every kind.

### The general path: joining by words

The general path extracts the selected bits of each 64-bit field, and then joins the fields. The join in vectors takes a round of field moves for each halving of the block, for every stream, and with PEXT the extracted words must first be put back into a vector. `-filter-join=words` instead appends each extracted word to the output with scalar shifts. The output position and the shifts are computed once for all streams, and words of the mask with no 1s are skipped.

Cycles per 512 positions on UTF-8 masks (Greek), with the vector join and with words:

| Streams | AVX2, vector | AVX2, words | AVX-512, vector | AVX-512, words |
| --- | --- | --- | --- | --- |
| 1 | 108 | 55 | 68 | 52 |
| 4 | 234 | 121 | 98 | 111 |
| 8 | 346 | 216 | 150 | 168 |
| 21 | 857 | 576 | 343 | 366 |

- **On AVX2** it saves time with every number of streams, over all masks 32 to 104 cycles on average against the defaults with the vector join, and it adds at most a few cycles on masks where other modes do the work. It is now the default for blocks of up to 256 bits.
- **Without BMI2, and with 128-bit blocks**, it was mostly faster too, by up to about 35%, although the bits are then extracted in vectors.
- **On AVX-512** the vector join has only 8 fields a block for its 3 rounds, and stays the default. With 1 stream words are faster on UTF-8, but 1 in 100 kept goes from 57 to 135 cycles, probably by mispredicted skips of empty words.
- **On NEON** (M3) it is the default too. It takes 27–41% less time on every UTF-8 mask and on strings with 1 in 40 deleted, and adds at most 0.01 ticks on any of the masks of the tools:

  | Streams | Greek, vector | Greek, words | Mean of the masks, against the vector join |
  | --- | --- | --- | --- |
  | 1 | 1.12 | 0.70 | -0.26 |
  | 2 | 1.50 | 0.91 | -0.35 |
  | 4 | 2.29 | 1.36 | -0.52 |
  | 8 | 3.65 | 2.56 | -0.56 |
  | 21 | 9.63 | 6.69 | -1.48 |

  With 1 stream this more than makes up for what the stride of one block added (0.12).
- Not with parallel segments, where the place to store a block depends on the block.
- An output word is written only if it gets a bit: the block after the output may not be free.

### Elements of 8 to 64 bits

`QA/filter_by_mask_perf.py --widths 8,16,32,64` times one stream of elements of each width. The main use is i8. Times are for 512 positions; UTF-8 is Greek, and lines are with 1 in 10 kept.

- **`-filter-elem-table`** takes 8 elements at a time. A byte of the mask selects a shuffle (`pshufb`, `tbl`) from a table, and the output positions for a 64-bit word of the mask are computed at once, by a multiplication, so that no group waits for the one before. For 8 and 16-bit elements. On AVX2, i8 goes from about 1,040 to 115 cycles on UTF-8 and from 144 to 89 on lines, and i16 from 1,270 to 150 and from 131 to 79. It adds at most 13 cycles on any mask. It is the default with 256-bit blocks. With 512-bit blocks one instruction compresses a pack, and the table is slower by about 40 cycles. On NEON it gives correct output (under emulation), but is not timed yet.
- **`-filter-elem-copy`** (default) copies the elements of a block of all 1s without compression. On the M3 it adds at most 0.04 ticks for i8 and saves 1.0 on nearly full masks (1.29 to 0.31 for errors). On AVX-512 it makes no difference.
- **`-filter-elem-small-packs`** (default) lets `ElemFilterKernel` take elements of which a pack has fewer than 8: i64 on AVX2, i32 and i64 on NEON. Until now they went to `ByteFilterByMaskKernel`, which does not skip the parts of the mask with no 1s. On the M3, with the copy of blocks, lines go from 2.32 to 0.68 ticks for i32 and from 4.41 to 0.85 for i64. For i32 it adds up to 0.2 on masks with short runs; for i64 it adds nothing.

On the M3 the kernel without any test of the mask (`--ElemFilter=0`) is still faster for i8 on UTF-8, 1.08 against 1.33 ticks, and slower on sparse masks. The table should settle this.

Several streams of elements still take `ByteFilterByMaskKernel`.

### Results so far

`QA/filter_by_mask_perf.py` times every mode over 13 masks and writes the same tables on every platform. The first tables are in [filter-by-mask-results-sapphire-rapids-vm.md](filter-by-mask-results-sapphire-rapids-vm.md): AVX-512, AVX2, and AVX2 without BMI2, on a virtual machine. NEON is in [filter-by-mask-results-apple-m3.md](filter-by-mask-results-apple-m3.md), on an Apple M3, with wall times at 1, 2 and 4 threads; see [NEON](#neon) below.

Cycles per 512 positions with 21 streams, current mode against run copy with a limit of 8 runs a stride:

| Mask | AVX-512 | AVX2 | AVX2 without BMI2 |
| --- | --- | --- | --- |
| Lines, 1 in 10 kept | 351 → 103 | 588 → 110 | 679 → 128 |
| 1 in 1,000 kept | 319 → 74 | 438 → 84 | 540 → 80 |
| Runs, mean 512 | 347 → 138 | 618 → 188 | 685 → 187 |
| 1 in 1,000 deleted | 315 → 193 | 634 → 283 | 569 → 274 |
| 1 in 100 deleted | 356 → 384 | 716 → 690 | 853 → 842 |
| Random, half 1s | 360 → 373 | 698 → 689 | 848 → 870 |

- **Run copy** gives by far the largest gains, and most of what run extraction and shift-copy give on their own. It uses exact transitions within a block: counting them in each 64-bit word would count one long run once per word.
- **Shift-copy** remains the best mode when almost nothing is deleted (1 in 10,000), above all with 1 stream.
- **Run extraction** helps on runs with a mean of 32 to 128, where a stride has too many runs to copy. It costs time with 1 stream on AVX2.
- **State in the output** costs nothing measurable. **Parallel segments** cost up to about 20% at 1 thread on AVX-512, and less on AVX2; what they gain at several threads is measured only on [NEON](#neon), as this machine has 2 CPUs.
- **Bytes:** `RunFilterKernel` is faster on AVX2 for runs with a mean of 32 or more, and slower on AVX-512 for nearly every mask. It takes up to 80 times the cycles on random masks, so it needs a selection by the mask.

### NEON

Apple M3, LLVM 23, one thread. The figures are ticks of a 24 MHz timer per 512 positions, so only their ratios can be compared with the tables above.

| Streams | Mask | Current | Shift stride | Shift block | Runs 2 | Copy 8 | All |
| --- | --- | --- | --- | --- | --- | --- | --- |
| 21 | Lines, 1 in 10 kept | 5.88 | 5.94 | 6.95 | 4.05 | 1.34 | 1.32 |
| 21 | Runs, mean 128 | 9.03 | 9.05 | 10.06 | 6.97 | 4.07 | 4.06 |
| 21 | 1 in 10,000 deleted | 6.15 | 2.69 | 2.65 | 6.21 | 4.09 | 2.57 |
| 21 | Random, half 1s | 9.74 | 9.81 | 11.71 | 9.92 | 10.24 | 10.44 |
| 8 | Lines, 1 in 10 kept | 2.31 | 2.31 | 2.32 | 1.55 | 0.72 | 0.74 |
| 8 | Random, half 1s | 3.72 | 3.73 | 3.71 | 3.85 | 3.85 | 3.95 |
| 1 | Lines, 1 in 10 kept | 0.75 | 0.76 | 0.77 | 0.60 | 0.47 | 0.47 |
| 1 | 1 in 1,000 deleted | 0.72 | 0.60 | 0.56 | 0.71 | 0.96 | 0.63 |
| 1 | Random, half 1s | 1.02 | 1.02 | 1.05 | 1.12 | 1.14 | 1.26 |

- **Run copy** is the largest gain here too: about 70–80% on filtered lines and at 1 in 1,000 kept, with 8 or 21 streams. On random masks it costs 3–5%. With 1 stream it costs 12% on random masks and about a third when few positions are deleted.
- **Shift-copy by stride** more than halves the time at 1 in 10,000 deleted, or nearly so with 8 streams, and costs about 1% at worst. **By block** it costs about 20% on random masks with 21 streams, but not with 8.
- **Run extraction** saves up to about 20% on runs with a mean of 32 and at 1 in 100 deleted, with 21 streams and R = 3, where run copy gains little. With 1 stream it costs up to about 40% on runs with a mean of 32. (This is without run copy; with it, see [Defaults](#defaults).)
- **All modes together** are the best or nearly so on most masks with 21 streams, at 7% extra on random masks; with 1 stream they cost up to about 50%.
- **Bytes:** `--ElemFilter=0` is about 20% faster than the current kernel on random masks and up to about 40% faster on short runs, and slower on sparse masks, filtered lines and runs with a mean of 4096. `RunFilterKernel` is faster than the current kernel on runs with a mean of 128 or more, and takes 26 times as long on random masks.
- **Parallel segments** gain at 4 threads with many streams: with 21 streams, 25% of the wall time of a whole run on random masks and 43% at 1 in 100 kept; with 8 streams at most 17%, and with 1 stream nothing clear. At 1 thread they cost up to 11% of the kernel’s own time and 6% of the wall time, and up to 8% at 2 threads on nearly full masks. State in the output alone gains nothing consistent.
- **Four threads are often slower than two** with 1 or 8 streams, mostly on masks that keep much of the data, whatever the state. The cause is not known.

### Defaults

Set since 2026-12-26, in `bitFilterModes`, by the number of bit streams in the kernel. An option given on the command line overrides its part.

- **8 streams and more:** shift-copy by window, windows of 4096 positions, run copy (up to 8 runs in 512 positions on NEON, 4 on x86), a recheck of 3 and shift-copied parts of 512.
- **1 to 7 streams:** shift-copy by window, with windows of 2048 positions. On the M3 it adds at most 0.02 ticks with 1, 2 and 4 streams. With 2 and 4 streams on AVX2 the setting for 8 streams would add time: see below.

With the join by words, run copy competes with a faster general path, so the limit of 8 streams was timed again on AVX2 (benchmark modes `few` and `many`, cycles per 512 positions):

| Streams | Mean of 10 masks, few | Mean, many | Lines, few → many | Strings, 1 in 400 deleted, few → many |
| --- | --- | --- | --- | --- |
| 2 | 75 | 91 | 69 → 67 | 85 → 140 |
| 4 | 104 | 116 | 84 → 89 | 120 → 165 |
| 8 | 164 | 165 | 117 → 96 | 203 → 221 |
| 12 | 226 | 213 | 144 → 113 | 294 → 287 |
| 21 | 385 | 314 | 226 → 131 | 530 → 368 |

So on AVX2 the two are even at 8, and `many` is better from about 12. On the M3, `many` against `few`, in ticks per 512 positions:

| Streams | Mean of 20 masks | Mean of the masks of the tools | Most added | Most saved |
| --- | --- | --- | --- | --- |
| 1 | +0.03 | +0.06 | 0.28 | 0.10 |
| 4 | -0.03 | +0.01 | 0.06 | 0.25 |
| 8 | -0.13 | -0.06 | 0.04 | 0.66 |
| 12 | -0.16 | -0.09 | 0.13 | 0.89 |
| 21 | -0.40 | -0.26 | 0.46 | 2.54 |

So 8 is right on the M3 and even on AVX2, and it is the limit everywhere. The one mask on which `many` adds more than 0.1 ticks from 8 streams on is 1 in 100 kept (0.46 of 4.31 with 21 streams): isolated 1s, just within the limit of runs. None of the kinds of masks above is like it. The join by words adds at most 0.01 on any mask on the M3 without run copy.
- **Not** for field widths other than 64, which have not been measured. Run copy is never used for inputs already compressed within fields, as their bits are not at the positions of the mask.

`csv2json`, `nfc`, `nfd` and `u8u16` give the same output as before in the same time, within noise. Without cached objects they compile in mostly up to 5% more time.

By the time that they add and save, in ticks per 512 positions on the M3 and cycles on x86, against the current mode:

| Full setting, streams | Most added | Saved on lines | Most saved |
| --- | --- | --- | --- |
| NEON, 21 | 0.07 | 1.58 | 3.63 |
| NEON, 8 | 0.07 | 0.52 | 1.18 |
| NEON, 1 | 0.07 | 0.13 | 0.33 |
| AVX2, 21 | 43 (noise is about as large) | 194 | 352 |
| AVX2, 8 | 15 | 65 | 148 |
| AVX2, 1 | 39 | 1 | 57 |
| AVX-512, 21 | 9 | 112 | 135 |
| AVX-512, 8 | 9 | 47 | 58 |
| AVX-512, 1 | 48 | 13 | 20 |

So the full setting is clear from 8 streams, and wrong for 1 stream on x86. For 1 stream on NEON, shift-copy by window alone adds at most 0.02 and saves up to 0.34.

The same view of the stride of one block with 1 stream on NEON, without the optional modes: random masks take 0.12 more, and lines 0.15 less. In percent that was 12% against 22%; in time it is nearly even.

What follows was proposed for the kernel as it was before, with strides of 4 blocks.

| Streams | Shift-copy | Run copy (up to 8 runs a stride) | Run extraction (up to 2 runs a field) |
| --- | --- | --- | --- |
| 1 to 3 | by stride | off | off |
| 4 to 7 | by stride | NEON and AVX-512 | off |
| 8 and more | by stride | on | AVX2 without BMI2; NEON with many streams (it pays with 21, not with 8) |

On NEON, shift-copy by stride with run copy against the current mode:

| Streams | Lines, 1 in 10 kept | 1 in 1,000 kept | Random, half 1s | Worst mask |
| --- | --- | --- | --- | --- |
| 1 | −38% | −49% | +14% | +27% |
| 2 | −49% | −57% | +8% | +17% |
| 4 | −60% | −66% | +5% | +9% |
| 8 | −70% | −74% | +5% | +6% |
| 21 | −78% | −82% | +4% | +4% |

The worst masks are runs with a mean of 32 and 1 in 100 deleted with few streams, and random ones with many.

- **Shift-copy by stride** alone never costs more than about 2% on NEON in the timings of the candidates, nor clearly more than noise on AVX2. On AVX-512 it costs about 10% with 21 streams, but not when run copy is on too.
- **Shift-copy by block** is left out: about 20% extra on random masks with 21 streams on the M3, for a gain mainly at 1 in 1,000 deleted.
- **Run copy** from 8 streams up saves about 60–80% on filtered lines and at 1 in 1,000 kept. On its worst masks it costs 4–8%.
- **With 2 to 6 streams** the two together save 30–70% on filtered lines, and cost up to 8% on AVX-512 and 7–19% on AVX2 on random masks.
- **With 1 stream** run copy costs 7–20% on random masks.
- **Run extraction** adds nothing clear on AVX-512 or on AVX2 with BMI2 once run copy is on. On NEON it then saves 12% on runs with a mean of 32 and 5% at 1 in 100 deleted with 21 streams, and costs up to 2% on random masks; with 4 streams it costs up to 9% more and gains nothing, so the present limit in `maxRunsForRunExtraction`, 2 from 4 streams up, is too low a number of streams. On AVX2 without BMI2 it saves about 15–25% on some masks with 21 streams.
- **Parallel segments** gain only with many streams at 4 threads, so the state would depend on the number of streams and threads. It stays in the kernel by default for now.

### First measurements, of the prototypes

Median kernel cycles per 512 mask positions, 8 streams, 15 interleaved runs, 8 MB of data, one thread, Sapphire Rapids virtual machine, LLVM 18. The current kernel was timed twice as a check on noise; the two medians differed by up to about 5% on AVX-512 and 15% without BMI2. *No extraction* is a ceiling: it gives wrong output.

**AVX-512**

| Mask | Current | R = 1 | R = 2 | Shift-copy | No extraction |
| --- | --- | --- | --- | --- | --- |
| Random, half 1s | 161 / 163 | 162 | 169 | 162 | 113 |
| Runs, mean 32 | 164 / 160 | 164 | 158 | 166 | 113 |
| Runs, mean 128 | 161 / 164 | 147 | 136 | 167 | 114 |
| Runs, mean 512 | 158 / 159 | 130 | 140 | 162 | 111 |
| Runs, mean 4096 | 108 / 106 | 96 | 103 | 90 | 92 |
| 1 in 100 deleted | 167 / 169 | 169 | 165 | 170 | 118 |
| 1 in 1,000 deleted | 141 / 140 | 142 | 137 | 138 | 118 |
| 1 in 10,000 deleted | 127 / 123 | 119 | 127 | **75** | 116 |
| 1 in 100 kept | 172 / 164 | 169 | 150 | 180 | 120 |
| Lines, 1 in 10 kept | 157 / 152 | **116** | 130 | 155 | 112 |

**AVX2 without BMI2** (feature flags off on the same machine)

| Mask | Current | R = 1 | R = 2 | Shift-copy | No extraction |
| --- | --- | --- | --- | --- | --- |
| Random, half 1s | 491 / 480 | 493 | 522 | 446 | 266 |
| Runs, mean 32 | 465 / 511 | 456 | 521 | 510 | 291 |
| Runs, mean 128 | 426 / 467 | 343 | 345 | 410 | 296 |
| Runs, mean 512 | 376 / 378 | 292 | 289 | 361 | 226 |
| Runs, mean 4096 | 206 / 236 | 181 | 186 | 158 | 164 |
| 1 in 100 deleted | 491 / 427 | 444 | 406 | 438 | 232 |
| 1 in 1,000 deleted | 285 / 281 | 279 | 274 | 249 | 228 |
| 1 in 10,000 deleted | 244 / 225 | 243 | 234 | **133** | 232 |
| 1 in 100 kept | 407 / 404 | 359 | 321 | 416 | 211 |
| Lines, 1 in 10 kept | 363 / 338 | **230** | 250 | 345 | 177 |

What followed from them (superseded where the results above differ):

- **Shift-copy** is the simplest and clearest gain for nearly full masks. At 1 deletion in 1,000 it barely helps, because few 2048-bit strides are all 1s. Testing each block instead should extend it to such masks.
- **Run extraction** suits filtered lines and other long runs. Neither R wins everywhere, so the second step should run only when some field has a second run.
- **R = 4 has shown no gain yet.** An earlier, noisier sweep gave little gain on AVX-512 and losses with AVX2 and BMI2.
- **With 1 stream**, R = 1 still helped on lines (52 to 39 on AVX-512, 141 to 110 without BMI2), but cost up to about 20% on several other masks without BMI2.
- **With AVX2 and BMI2**, gains in that first sweep were small and mixed. This needs measuring again on a quiet machine.
- **Run copy** is the only mode that could go below the no-extraction column on lines and long runs.

Not measured: AMD and complete tools. PEXT does not exist on the Apple M3, so it needs its own thresholds.

## Stateless filtering

Today the bit-stream kernel keeps the last, partly filled block of each output stream in its state (`pendingOutputBlock_i`), so its segments run one after another. The aim is to leave those bits in the output buffer and to run segments in parallel.

**What the pipeline gives already.** For a kernel with the `Statefree` attribute, segments start in order, under a lock held only until their item counts are known. The counts of a `PopcountOf` output come from the partial sums of the mask, so each segment knows where its output starts before it runs. The bodies then run in parallel, and a second lock orders the completions. `RunFilterKernel` works this way for bytes.

**Why bits are harder.** A segment's output can end inside a word, and the next segment's begins there. Three things in the present kernel are unsafe in parallel:

- it writes the unfinished block again and again, with 0s after the pending bits, over bits another segment may have written;
- it would read the partial block while the previous segment may still be writing it;
- nothing clears the old contents of a reused buffer beyond the produced position, so a plain OR is not enough.

### Stage 1: state in the output, still serial

At the start of a segment, load the output block at the produced position, clear the bits from that position on, and use it as the pending data. The masking is what the `TODO` in `StreamCompressKernel` calls for. `ByteFilterByMaskKernel` already reloads its pending data in this way.

`-filter-state=output`. A prototype gave correct output in 84 runs at 4 threads and 54 at 1. Marking the same kernel `Statefree`, with nothing else changed, gave wrong output in 13 of 30 runs at 4 threads: the races above are real, and the test must run with several threads. This stage removes one block of state per stream but does not make segments parallel.

### Stage 2: parallel segments

`-filter-state=parallel`. Each segment starts with empty pending data and writes only bits that it owns:

- **Words wholly within its output** are written plainly.
- **The first and last word**, which may be shared, are merged atomically: an AND that clears the segment's own bits, then an OR that sets them. As each bit has one owner, the order of the segments does not matter, and stale bits need no clearing beforehand.
- **The first and last block** are therefore built in local memory and stored word by word at the end. Only blocks that are filled are stored during the segment, so the last block need not be known in advance.

The alternative is to merge the first block after the completion lock is taken, with ordinary loads and stores. It avoids atomics but needs a new hook in the pipeline, so it is the fallback.

**Cost.** At most four atomic operations per stream and segment, plus the selection of where each block is stored. Short segments and many streams are the worst case.

**What to measure:** cycles at 1 thread against the present kernel; wall time and the share of time waiting for locks at 2, 4 and 8 threads; and the scaling ceiling from `QA/stage_report.py`. For bytes, `-unmodified-filter=run` raised the ceiling of `nfc` on German from 4× to 10× at equal wall time, so a higher ceiling alone does not show a gain.

**What to test:** segments that produce less than a word, so that several share one; `-segment-size=1`; buffers that wrap or expand; and outputs that end exactly on a word or block.

## Removed

After the measurements on AVX-512, AVX2 and NEON, on 2026-12-26. The results of these modes stay in the results files.

- **Run extraction** (`-filter-max-runs`): it added little beside run copy, and the join by words made the general path faster than it.
- **Shift-copy by block** (`-filter-shift-copy=block`): about 20% more on random masks with 21 streams on NEON; shift-copied parts do the same work only where it can pay.
- **Two kernels** (`-filter-by-mask-fused=none`) and the extraction of every block (`=stride`).
- **State in the output, serial** (`-filter-state=output`): a step to the parallel state, which stays.
- **Unrolled loops over a window** (`-filter-unroll`).

## Steps

Each step is a separate commit, pushed with the tests passing. A mode is not dropped or made a default on the results of one platform.

Done: steps 1 to 8, and of step 9 the stride of one block, the benchmark script and the measurements on NEON.

1. **Test and fix.** `test_bytefilterandspread` calls `FilterByMask`, with 1–3 streams of each width. The byte dispatch is corrected. `filter_spread_merge` takes up to 21 streams.
2. **Remove the unused kernels** and the `#if 0` block.
3. **Add the vector interface**, with the previous signature as a wrapper.
4. **Merge call groups** under one mask. 23 of the 37 groups are merged. Not yet: those of `regexp_engine.cpp`, some of `xlit.cpp` whose marks are computed or not in different branches, and the research tools.
5. **Add shift-copy**, by stride and by block.
6. **Add run extraction**, selected by the transition count, with separate limits for AVX-512, AVX2 and NEON.
7. **Add run copy** for bit streams. For bytes, `-filter-bytes-by-runs` selects `RunFilterKernel`.
8. **Add stateless filtering**: `-filter-state=output` and `=parallel`.
9. **Finish**, when every platform is measured:
   - run the benchmark on a quiet AVX-512 machine and on an AVX2 machine, with `--threads` up to the number of performance cores (done on an Apple M3, which has 4);
   - time the table for 8 and 16-bit elements on the M3: `--widths 8,16 --modes 'current,by packs,copy blocks,table'`;
   - find why 4 threads are often slower than 2 on the M3;
   - extraction is now the larger part of the general path: see whether it can be made faster, on NEON above all;
   - replace the options by one;
   - fold the conclusions into a summary document and remove this plan and the results.

### Criteria for the final choice

- Output equals the reference for every mask, stream count, block size and CPU feature set in the test, including `-segment-size=1`.
- **Time, not percentages.** Modes are compared by the cycles or ticks that they add or save per 512 positions. 5% of a slow mask is often more time than 15% of a fast one. A mode is worth having if what it saves on the masks that it is meant for is several times what it adds on the slowest ones, on a quiet machine.
- Acceptable code size and compile time: each mode adds a copy of the per-stream code, and `xlit` compiles hundreds of kernels.

## Risks

- **Unpredictable branches.** A mask that alternates between modes from block to block may mispredict. If so, decide by stride.
- **Serial execution.** Until stateless filtering is in place, segments of the bit-stream kernel run in order, and a larger merged kernel could become the bottleneck at several threads. Check at 4 threads in step 4.
- **Buffers.** Merged outputs share one kernel, so they are allocated and released together.

## Decisions

- Inputs and outputs are paired.
- The unused kernels are deleted.
- Limits are separate for each instruction set, starting with AVX-512, AVX2 and NEON.
- Decisions that a mode does not pay wait until all modes are in place and all platforms are measured.
