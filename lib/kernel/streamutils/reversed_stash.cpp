/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/streamutils/reversed_stash.h>

#include <kernel/core/kernel_builder.h>
#include <llvm/Support/ErrorHandling.h>
#include <string>

using namespace llvm;

namespace kernel {

ReversedStashSource::ReversedStashSource(LLVMTypeSystemInterface & ts, Scalar * stash, Scalar * positions, StreamSet * Output, StashOrder order)
: SegmentOrientedKernel(ts, "ReversedStashSource" + std::to_string(Output->getNumElements())
                            + (order == StashOrder::Text ? "_text" : "_reversed"),
{},
{Binding{"Output", Output}},
{Binding{"stash", stash}, Binding{"positions", positions}},
{},
{})
, mStreams(Output->getNumElements())
, mOrder(order) {
    if (Output->getFieldWidth() != 1) {
        report_fatal_error("ReversedStashSource: the output must be bit streams");
    }
    addAttribute(MustExplicitlyTerminate());
}

Value * ReversedStashSource::outputPositions(KernelBuilder & b) const {
    Value * const positions = b.getScalarField("positions");
    if (mOrder == StashOrder::Reversed) return positions;
    return b.CreateRoundUp(positions, b.getSize(b.getBitBlockWidth()));
}

Value * ReversedStashSource::generateExpectedOutputSizeMethod(KernelBuilder & b) {
    return outputPositions(b);
}

void ReversedStashSource::generateDoSegmentMethod(KernelBuilder & b) {
    const unsigned blockWidth = b.getBitBlockWidth();
    Constant * const sz_ZERO = b.getSize(0);
    Constant * const sz_ONE = b.getSize(1);
    Constant * const sz_BLOCKWIDTH = b.getSize(blockWidth);

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const blockLoop = b.CreateBasicBlock("blockLoop");
    BasicBlock * const blocksDone = b.CreateBasicBlock("blocksDone");
    BasicBlock * const finalSegment = b.CreateBasicBlock("finalSegment");
    BasicBlock * const segmentDone = b.CreateBasicBlock("segmentDone");

    Value * const stash = b.getScalarField("stash");
    Value * const positions = b.getScalarField("positions");
    Value * const paddedPositions = b.CreateRoundUp(positions, sz_BLOCKWIDTH);
    Value * const padding = b.CreateSub(paddedPositions, positions);
    Value * const stashBlocks = b.CreateUDiv(paddedPositions, sz_BLOCKWIDTH);
    Value * const firstBlock = b.CreateUDiv(b.getProducedItemCount("Output"), sz_BLOCKWIDTH);
    Value * const blocksRemaining = b.CreateSub(stashBlocks, firstBlock);
    // (a stride is a block)
    assert (getStride() == blockWidth);
    Value * const blocksToDo = b.CreateUMin(b.getNumOfStrides(), blocksRemaining);

    // The output block with the padding (at its start or at its end), and the
    // positions of that block that are in the text.
    Value * paddedBlock = nullptr;
    Value * textMask = nullptr;
    if (mOrder == StashOrder::Text) {
        paddedBlock = sz_ZERO;
        textMask = b.bitblock_mask_from(padding);
    } else {
        paddedBlock = b.CreateSub(stashBlocks, sz_ONE);
        textMask = b.bitblock_mask_to(b.CreateSub(b.getSize(blockWidth - 1), padding));
    }
    b.CreateLikelyCondBr(b.CreateIsNotNull(blocksToDo), blockLoop, blocksDone);

    b.SetInsertPoint(blockLoop);
    PHINode * const blockNo = b.CreatePHI(b.getSizeTy(), 2);
    blockNo->addIncoming(sz_ZERO, entry);
    Value * const outputBlock = b.CreateAdd(firstBlock, blockNo);
    Value * const stashBlock = b.CreateSub(b.CreateSub(stashBlocks, sz_ONE), outputBlock);
    Value * const stashBase = b.CreateMul(stashBlock, b.getSize(mStreams));
    Value * const mask = b.CreateSelect(b.CreateICmpEQ(outputBlock, paddedBlock), textMask, b.allOnes());
    for (unsigned j = 0; j < mStreams; ++j) {
        Value * const ptr = b.CreateGEP(b.getBitBlockType(), stash, b.CreateAdd(stashBase, b.getSize(j)));
        Value * const bits = b.CreateAlignedLoad(b.getBitBlockType(), ptr, 1);
        // (native operations of the target for the bits of each byte, and a
        // constant shuffle for the order of the bytes)
        Value * const reversed = b.bitCast(b.simd_bitreverse(blockWidth, bits));
        b.storeOutputStreamBlock("Output", b.getInt32(j), blockNo, b.simd_and(reversed, mask));
    }
    Value * const nextBlock = b.CreateAdd(blockNo, sz_ONE);
    blockNo->addIncoming(nextBlock, blockLoop);
    b.CreateCondBr(b.CreateICmpULT(nextBlock, blocksToDo), blockLoop, blocksDone);

    b.SetInsertPoint(blocksDone);
    b.CreateUnlikelyCondBr(b.CreateICmpULE(blocksRemaining, b.getNumOfStrides()), finalSegment, segmentDone);

    b.SetInsertPoint(finalSegment);
    b.setTerminationSignal();
    b.setProducedItemCount("Output", outputPositions(b));
    b.CreateBr(segmentDone);

    b.SetInsertPoint(segmentDone);
}

}
