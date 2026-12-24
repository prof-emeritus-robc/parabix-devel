/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <kernel/core/kernel.h>

namespace kernel {

//
// ReversedStashSource: the bit streams of a stash in memory, read in reverse
// order.  A stash is a stream set written by an earlier pipeline over the
// whole text (a ReturnedBuffer output, say): blocks of BlockWidth positions of
// each stream in turn, from block 0 at the address stash (of any alignment),
// readable to the end of the last block.
//
// For a text of N = positions positions, let M be N rounded up to a whole
// block.  Position p of the output is position M - 1 - p of the stash, so that
// each output block is one stash block with its bits reversed.  The M - N
// positions of padding are at the end of the text and at the start of the
// reversed text:
//
//   StashOrder::Text      the stash is in text order; M positions are produced,
//                         the first M - N of them 0 in every stream, whatever
//                         the stash has after position N.
//   StashOrder::Reversed  the stash is in the reversed order of the above, with
//                         M positions; its N positions of text are produced, in
//                         text order.
//
// Reading a stash as Text, and a stash of the result as Reversed, gives the
// original streams.
//
enum class StashOrder {Text, Reversed};

class ReversedStashSource final : public SegmentOrientedKernel {
public:
    ReversedStashSource(LLVMTypeSystemInterface & ts, Scalar * stash, Scalar * positions, StreamSet * Output, StashOrder order);
protected:
    void generateDoSegmentMethod(KernelBuilder & b) override;
    llvm::Value * generateExpectedOutputSizeMethod(KernelBuilder & b) override;
private:
    llvm::Value * outputPositions(KernelBuilder & b) const;
    const unsigned mStreams;
    const StashOrder mOrder;
};

}
