/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>

namespace kernel {

/*  ExtendLength creates a zero-filled stream whose length follows a stream of 64-bit
    cumulative lengths: after the lengths of items 0..i are available, the output has
    Lengths[i] items, all 0.  The output rate is PartialSum("lengths"), so a consumer
    that binds the extended stream with PartialSum over the same lengths (e.g. an InOut
    stream filled in place, as HangulNameWriter does) gets exactly the items up to the
    end of the output of each item it processes.

    Lengths: 1 x i64, nondecreasing.  Extended: 1 x iW (W = 8, 16, 32 or 64).  */
class ExtendLength final : public MultiBlockKernel {
public:
    ExtendLength(LLVMTypeSystemInterface & ts, StreamSet * Lengths, StreamSet * Extended);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

}
