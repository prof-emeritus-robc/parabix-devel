/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>
#include <kernel/scan/base.h>
#include <functional>
#include <llvm/IR/Value.h>
#include <kernel/streamutils/stream_select.h>

namespace IDISA { class IDISA_Builder; }

namespace kernel {

/*  FilterByMask - extract selected bits of input streams according to a mask.

    One output bit is produced for every 1 bit in the mask stream.

    Input stream:    abcdefghjklmnpqra
    Mask stream:     ...1.1...111..1..     . represents 0
    Output stream:   dfjklmq

    The output stream is produced at the Popcount rate of the mask stream.

    The number of streams to process is governed by the size of the output stream set.
    The input streams to process are selected sequentially from the stream set,
    starting from the position indicated by the streamOffset value.

*/
    
void FilterByMask(PipelineBuilder & P,
                  StreamSet * mask, StreamSet * inputs, StreamSet * outputs,
                  unsigned streamOffset = 0,
                  unsigned extractionFieldWidth = 64);

struct FilterByMaskOptions {
    // The field width for extraction, before the fields are joined.
    unsigned fieldWidth = 64;
    // The input bit streams are already compressed within fields (their selected bits at the
    // low end of each field, and 0s above them).
    bool inputsFieldCompressed = false;
};

/*  FilterByMask of several stream sets by one mask: outputs[i] is inputs[i] filtered, with
    the same number of streams and field width.  All the bit streams are filtered by one
    kernel, which does the work of the mask once: give the stream sets to be filtered by the
    same mask together where one does not depend on the output of another.  */
void FilterByMask(PipelineBuilder & P, StreamSet * mask,
                  const std::vector<StreamSet *> & inputs,
                  const std::vector<StreamSet *> & outputs,
                  const FilterByMaskOptions & options = FilterByMaskOptions());

/*  The general form: outputs[i] is the result of the selection inputs[i] (stream_select.h),
    filtered.  (Not an overload of FilterByMask: {A, B} for two stream sets A and B would then
    be ambiguous, as a vector can also be constructed from two pointers as iterators.)  */
void FilterSelectionsByMask(PipelineBuilder & P, StreamSet * mask,
                            const SelectOperationList & inputs,
                            const std::vector<StreamSet *> & outputs,
                            const FilterByMaskOptions & options = FilterByMaskOptions());

//  FilterByMask of bit streams that are already compressed within 64-bit fields.
inline void FilterFieldCompressedByMask(PipelineBuilder & P, StreamSet * mask, StreamSet * inputs, StreamSet * outputs) {
    FilterByMaskOptions options;
    options.inputsFieldCompressed = true;
    FilterByMask(P, mask, std::vector<StreamSet *>{inputs}, std::vector<StreamSet *>{outputs}, options);
}

// Compress within fields of size fieldWidth.
class FieldCompressKernel final : public MultiBlockKernel {
public:
    FieldCompressKernel(LLVMTypeSystemInterface & ts,
                        SelectOperation const & maskOp, SelectOperationList const & inputOps, StreamSet * outputStreamSet,
                        unsigned fieldWidth = 64);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
private:
    const unsigned mFW;
    SelectedInput mMaskOp;
    SelectedInputList mInputOps;

};

//  How the bit streams of FilterByMask are filtered.  FilterByMask takes them from the options
//  (-filter-by-mask-fused, -filter-shift-copy, -filter-max-runs, -filter-run-copy,
//  -filter-run-recheck, -filter-shift-parts, -filter-state, -filter-window).
struct BitFilterModes {
    enum class ShiftCopy {None, Window, Block};
    enum class State {Kernel, Output, Parallel};
    enum class Join {Vector, Words};
    // Extract the selected bits of each field in the kernel itself (parallel extract).
    // Otherwise the sources are already compressed within fields (by FieldCompressKernel).
    bool fuseFieldCompress = true;
    // Extract the bits of a block only where its mask has bits to delete.
    bool checkEachBlock = true;
    // Copy windows, or also blocks, with nothing to delete by a shift when the output is not
    // aligned with the input.
    ShiftCopy shiftCopy = ShiftCopy::None;
    // Extract the bits of a block run by run where no field of its mask has more than this
    // many runs of 1s (0: never; -1: IDISA_Builder::maxRunsForRunExtraction).
    int maxRuns = 0;
    // Copy the runs of 1s one by one, with neither extraction nor the joining of fields, in
    // windows with at most this many runs in 512 positions (0: never).  A run is counted in
    // each block that it crosses.
    unsigned runCopy = 0;
    // Where the items of the last, partly filled output block are kept between segments: in the
    // state of the kernel, or in the output itself.  With Parallel, segments are processed in
    // parallel, each writing only its own bits.
    State state = State::Kernel;
    // The number of mask positions for which a mode is chosen: a power of 2, at most MaxWindow.
    // At least a block is taken, and fewer blocks where a segment does not have them.
    unsigned window = 2048;
    // With runCopy: the number of windows whose runs are not counted, after one with too many.
    unsigned runRecheck = 0;
    // With runCopy: in windows with few runs, copy stretches of blocks of all 1s of at least this
    // many positions (a power of 2; at least a block) by a shift (0: never).
    unsigned shiftParts = 0;
    // How the selected bits of the 64-bit fields are joined: a block at a time, by moves of fields in
    // vectors, or a word at a time, appended to the output.
    Join join = Join::Vector;
    static constexpr unsigned MaxWindow = 4096;
};

//
//  The bit streams of FilterByMask: the results of the selections sources, in order, are
//  compressed by the mask into the streams of the output stream sets, in order.
//
//  The stride is a block; the blocks of a segment are taken in windows (MultiStrideKernel).  A
//  window with nothing to delete is copied as it is while the output is aligned with the
//  input, and one with nothing selected is skipped.  Otherwise, unless another of the modes
//  is chosen, the selected bits of each field are extracted, and the fields joined.
class StreamCompressKernel final : public MultiStrideKernel {
public:
    StreamCompressKernel(LLVMTypeSystemInterface & ts
                         , StreamSet * extractionMask
                         , const SelectOperationList & sources
                         , const std::vector<StreamSet *> & compressedOutputs
                         , const BitFilterModes & modes = BitFilterModes()
                         , const unsigned FieldWidth = sizeof(size_t) * 8);
protected:
    void initialize(KernelBuilder & b) override;
    void strideLogic(KernelBuilder & b, llvm::Value * priorBlocksDone, llvm::Value * blocksToDo,
                     std::vector<llvm::PHINode *> loopVarPhi, std::vector<llvm::Value *> & loopVarUpdates) override;
    void finalize(KernelBuilder & b, std::vector<llvm::Value *> & finalState) override;
private:
    // The state of the filter: the output block offset, the number of pending items and the
    // pending data of each stream, as the loop variables of MultiStrideKernel.
    using State = std::vector<llvm::Value *>;
    State forEachBlock(KernelBuilder & b, llvm::Value * n, const State & initial, std::function<State(llvm::Value *, const State &)> body);
    static State mergeStates(KernelBuilder & b, const std::vector<std::pair<llvm::BasicBlock *, State>> & results);
    State copyRuns(KernelBuilder & b, llvm::Value * firstBlock, llvm::Value * n, const State & initial);
    State shiftBlocks(KernelBuilder & b, llvm::Value * firstBlock, llvm::Value * n, const State & state);
    unsigned blocksOfShiftParts(KernelBuilder & b) const;
    State copyRunsAndShiftParts(KernelBuilder & b, llvm::Value * firstBlock, llvm::Value * n, llvm::Value * mayHaveParts,
                                const State & initial);
    State filterWords(KernelBuilder & b, llvm::Value * firstBlock, llvm::Value * n, const State & initial);
    State filterBlock(KernelBuilder & b, llvm::Value * inputOffset, const State & state);
    State joinFields(KernelBuilder & b, llvm::Value * mask, std::vector<llvm::Value *> sourceBlock, const State & state);
    std::vector<llvm::Value *> extractFields(KernelBuilder & b, const std::vector<llvm::Value *> & source, llvm::Value * mask);
    llvm::Value * outputBlockPtr(KernelBuilder & b, unsigned stream, llvm::Value * blockOffset);
    void storeOutputBlock(KernelBuilder & b, unsigned stream, llvm::Value * blockOffset, llvm::Value * value, llvm::Value * complete = nullptr);
    void writeOwnBits(KernelBuilder & b, llvm::Value * blocks, llvm::Value * blockOffset, llvm::Value * from, llvm::Value * to);
private:
    const unsigned mFW;
    const unsigned mStreamCount;
    const BitFilterModes mModes;
    SelectedInputList mSources;
    // The binding and stream index of each output stream.
    std::vector<std::pair<std::string, unsigned>> mOutputs;
    // With parallel segments: the first output blocks, kept for the end of the segment.
    llvm::Value * mFirstBlocks = nullptr;
    // The position in its block of the first output item of the segment.
    llvm::Value * mFirstPosition = nullptr;
};

class ByteFilterByMaskKernel final : public MultiBlockKernel {
public:
    ByteFilterByMaskKernel(LLVMTypeSystemInterface & b, StreamSet * const byteStream, StreamSet * const filter, StreamSet * const output, Scalar * streamOffset = nullptr);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

}

