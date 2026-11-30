/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/streamutils/extend_length.h>

#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamset.h>
#include <llvm/Support/ErrorHandling.h>

using namespace llvm;

namespace kernel {

ExtendLength::ExtendLength(LLVMTypeSystemInterface & ts, StreamSet * Lengths, StreamSet * Extended)
: MultiBlockKernel(ts, "ExtendLength" + std::to_string(Extended->getFieldWidth()),
{Binding{"lengths", Lengths}},
{Binding{"extended", Extended, PartialSum("lengths")}},
{}, {}, {}) {
    if (LLVM_UNLIKELY(Lengths->getNumElements() != 1 || Lengths->getFieldWidth() != 64)) {
        report_fatal_error("ExtendLength: the lengths must be a single i64 stream");
    }
    const auto fw = Extended->getFieldWidth();
    if (LLVM_UNLIKELY(Extended->getNumElements() != 1 || fw < 8 || fw > 64 || (fw & (fw - 1)) != 0)) {
        report_fatal_error("ExtendLength: the output must be a single stream of 8, 16, 32 or 64-bit items");
    }
    // Each call zeroes exactly its own output items.
    addAttribute(Statefree());
}

void ExtendLength::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    IntegerType * const sizeTy = b.getSizeTy();
    Type * const i64Ty = b.getInt64Ty();
    Constant * const ZERO = b.getSize(0);
    const unsigned itemBytes = getOutputStreamSet(0)->getFieldWidth() / 8;

    // The output items of this call end at the length of its last input item.
    Value * const processed = b.getProcessedItemCount("lengths");
    Value * const strideItems = b.CreateMul(numOfStrides, b.getSize(getStride()));
    Value * const accessible = b.getAccessibleItemCount("lengths");
    Value * const items = b.CreateSelect(b.isFinal(), b.CreateUMin(accessible, strideItems), strideItems);

    BasicBlock * const fill = b.CreateBasicBlock("fill");
    BasicBlock * const done = b.CreateBasicBlock("done");
    b.CreateCondBr(b.CreateICmpNE(items, ZERO), fill, done);

    b.SetInsertPoint(fill);
    Value * const last = b.CreateAdd(processed, b.CreateSub(items, b.getSize(1)));
    Value * const end = b.CreateZExtOrTrunc(b.CreateLoad(i64Ty, b.getRawInputPointer("lengths", last)), sizeTy);
    Value * const produced = b.getProducedItemCount("extended");
    Value * const count = b.CreateSub(end, produced);
    b.CreateMemZero(b.getRawOutputPointer("extended", produced), b.CreateMul(count, b.getSize(itemBytes)), 1);
    b.CreateBr(done);

    b.SetInsertPoint(done);
}

}
