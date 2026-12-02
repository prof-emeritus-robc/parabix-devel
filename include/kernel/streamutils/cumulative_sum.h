/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>

namespace kernel {

/*
   CumulativeSumKernel computes the exclusive prefix sum of each stream of an
   N x iW stream set (W a power of 2 with 8 <= W <= 64, and W <= S).  The output
   is an N x iS stream set, where S is the width of the size type (64 on 64-bit
   architectures, 32 on 32-bit architectures).  At each position i of stream j,

       output[j][i] = input[j][0] + input[j][1] + ... + input[j][i-1]

   so output[j][0] == 0.  With inclusive, the sum includes the value at the position
   itself (output[j][i] = input[j][0] + ... + input[j][i]): e.g. for item lengths,
   the end position of each item's output, as a PartialSum rate reads them.  Sums are
   computed modulo 2^S.  The running totals are carried across strides and segments
   in kernel state.
*/

class CumulativeSumKernel final : public MultiBlockKernel {
public:
    CumulativeSumKernel(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output,
                        bool inclusive = false);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
private:
    const bool mInclusive;
};

}
