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

//  FilterByMask of bit streams in one kernel (StreamCompressKernel, fuseFieldCompress):
//  strides with nothing to delete are copied as they are while the output is aligned
//  with the input, and otherwise filtered, with no separate field compression kernel.
//  With checkEachBlock, the bits of a block are extracted only where its mask has bits
//  to delete, as FieldCompressKernel does (otherwise, every block of a stride that is
//  not copied).  (-filter-by-mask-fused=stride|block: FilterByMask of bit streams is
//  done this way; block is the default.)
void FilterByMaskFused(PipelineBuilder & P,
                       StreamSet * mask, StreamSet * inputs, StreamSet * outputs,
                       unsigned streamOffset = 0,
                       unsigned extractionFieldWidth = 64,
                       bool checkEachBlock = false);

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

//
//  Given streams that are compressed within fields, produced fully
//  compressed streams.
//
//  With fuseFieldCompress, the source is not compressed within fields beforehand
//  (by FieldCompressKernel): the kernel extracts the selected bits of each field
//  itself (parallel extract), where a stride has bits to delete.  A stride with
//  none, when the output is aligned as the input is, is copied as it is, so the kernel
//  copies the text until the first deletion, and from then on filters it.  The
//  source may then have more streams than the output: those from streamOffset on
//  are compressed.  With checkEachBlock, a block whose mask is all ones is taken
//  as it is, with no extraction (as FieldCompressKernel does).
class StreamCompressKernel final : public MultiBlockKernel {
public:
    StreamCompressKernel(LLVMTypeSystemInterface & ts
                         , StreamSet * extractionMask
                         , StreamSet * source
                         , StreamSet * compressedOutput
                         , const unsigned FieldWidth = sizeof(size_t) * 8
                         , const bool fuseFieldCompress = false
                         , const unsigned streamOffset = 0
                         , const bool checkEachBlock = false);
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfBlocks) override;
private:
    const unsigned mFW;
    const unsigned mStreamCount;
    const unsigned mStreamOffset;
    const bool mCheckEachBlock;
    const bool mFuseFieldCompress;
};

class ByteFilterByMaskKernel final : public MultiBlockKernel {
public:
    ByteFilterByMaskKernel(LLVMTypeSystemInterface & b, StreamSet * const byteStream, StreamSet * const filter, StreamSet * const output, Scalar * streamOffset = nullptr);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

}

