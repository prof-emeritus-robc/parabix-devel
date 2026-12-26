/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>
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
//  (-filter-by-mask-fused, -filter-shift-copy, -filter-max-runs,
//  -filter-run-copy, -filter-state).
struct BitFilterModes {
    enum class ShiftCopy {None, Stride, Block};
    enum class State {Kernel, Output, Parallel};
    // Extract the selected bits of each field in the kernel itself (parallel extract).
    // Otherwise the sources are already compressed within fields (by FieldCompressKernel).
    bool fuseFieldCompress = true;
    // Extract the bits of a block only where its mask has bits to delete.
    bool checkEachBlock = true;
    // Copy strides, or also blocks, with nothing to delete by a shift when the output is not
    // aligned with the input.
    ShiftCopy shiftCopy = ShiftCopy::None;
    // Extract the bits of a block run by run where no field of its mask has more than this
    // many runs of 1s (0: never; -1: IDISA_Builder::maxRunsForRunExtraction).
    int maxRuns = 0;
    // Copy the runs of 1s one by one, with neither extraction nor the joining of fields, in
    // strides with at most this many runs (0: never).
    unsigned runCopy = 0;
    // Where the items of the last, partly filled output block are kept between segments: in the
    // state of the kernel, or in the output itself.  With Parallel, segments are processed in
    // parallel, each writing only its own bits.
    State state = State::Kernel;
};

//
//  The bit streams of FilterByMask: the results of the selections sources, in order, are
//  compressed by the mask into the streams of the output stream sets, in order.
//
//  A stride with nothing to delete is copied as it is while the output is aligned with the
//  input, and a stride with nothing selected is skipped.  Otherwise the selected bits of
//  each field are extracted, and the fields joined.
class StreamCompressKernel final : public MultiBlockKernel {
public:
    StreamCompressKernel(LLVMTypeSystemInterface & ts
                         , StreamSet * extractionMask
                         , const SelectOperationList & sources
                         , const std::vector<StreamSet *> & compressedOutputs
                         , const BitFilterModes & modes = BitFilterModes()
                         , const unsigned FieldWidth = sizeof(size_t) * 8);
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfBlocks) override;
private:
    // The state between strides.
    struct FilterState {
        llvm::Value * inputOffset = nullptr;
        llvm::Value * outputOffset = nullptr;
        llvm::Value * pendingItems = nullptr;
        std::vector<llvm::Value *> pendingData;
    };
    FilterState copyRuns(KernelBuilder & b, llvm::Value * boundaries, llvm::Value * nonEmpty, const FilterState & initial);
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
};

class ByteFilterByMaskKernel final : public MultiBlockKernel {
public:
    ByteFilterByMaskKernel(LLVMTypeSystemInterface & b, StreamSet * const byteStream, StreamSet * const filter, StreamSet * const output, Scalar * streamOffset = nullptr);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

}

