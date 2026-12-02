/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>
namespace IDISA { class IDISA_Builder; }
namespace llvm { class Function; }
namespace llvm { class Module; }

namespace kernel {

//  ScanBatchKernel, MatchCoordinatesKernel and BatchCoordinatesKernel may be
//  given ContextLines, the line ends of the lines selected as context only
//  (grep -A, -B, -C): the line number reported for such a line has
//  ContextLineBit set, so that the output can mark it as context.
constexpr size_t ContextLineBit = size_t(1) << (sizeof(size_t) * 8 - 1);


class ScanMatchKernel : public MultiBlockKernel {
public:
    ScanMatchKernel(LLVMTypeSystemInterface & ts,
                    StreamSet * const Matches, StreamSet * const LineBreakStream, StreamSet * const ByteStream,
                    Scalar * const callbackObject, unsigned strideBlocks = 1);
private:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

class ScanBatchKernel : public MultiBlockKernel {
public:
    ScanBatchKernel(LLVMTypeSystemInterface & ts,
                    StreamSet * const Matches, StreamSet * const LineBreakStream, StreamSet * const ByteStream,
                    Scalar * const callbackObject, unsigned strideBlocks = 1, StreamSet * const ContextLines = nullptr);
private:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
    const bool mHasContext;
};

class MatchCoordinatesKernel : public MultiBlockKernel {
public:
    MatchCoordinatesKernel(LLVMTypeSystemInterface & ts,
                           StreamSet * const Matches, StreamSet * const LineBreakStream,
                           StreamSet * const Coordinates, unsigned strideBlocks = 1, StreamSet * const ContextLines = nullptr);
private:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
    const bool mHasContext;
};

class BatchCoordinatesKernel : public MultiBlockKernel {
public:
    BatchCoordinatesKernel(LLVMTypeSystemInterface & ts,
                           StreamSet * const Matches, StreamSet * const LineBreakStream, StreamSet * const Coordinates,
                           Scalar * const callbackObject, unsigned strideBlocks = 1, StreamSet * const ContextLines = nullptr);
private:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
    const bool mHasContext;
};

class MatchReporter : public SegmentOrientedKernel {
public:
    MatchReporter(LLVMTypeSystemInterface & ts,
                  StreamSet * ByteStream, StreamSet * const Coordinates, Scalar * const callbackObject);
private:
    void generateDoSegmentMethod(KernelBuilder & b) override;
};

class MatchFilterKernel : public MultiBlockKernel {
public:
    MatchFilterKernel(LLVMTypeSystemInterface & ts, StreamSet * const MatchStarts, StreamSet * const LineBreaks,
                      StreamSet * const ByteStream, StreamSet * Output, unsigned strideBlocks = 1);
private:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

class ColorizedReporter : public SegmentOrientedKernel {
public:
    ColorizedReporter(LLVMTypeSystemInterface & ts,
                       StreamSet * ByteStream, StreamSet * const SourceCoords, StreamSet * const ColorizedCoords,
                       Scalar * const callbackObject);
private:
    void generateDoSegmentMethod(KernelBuilder & b) override;
    unsigned mColorizedLineNumberIndex;
};

}
