/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/scan/region_rearrangement.h>
#include <kernel/core/kernel_builder.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>

using namespace llvm;

namespace kernel {

const unsigned SCAN_WORD_BITS = 64;

static std::string rearrangementName(unsigned numRegions, const std::vector<unsigned> & regionOrder,
                                     bool inPlace, StreamSet * Data, unsigned strideBlocks) {
    std::string tmp;
    raw_string_ostream nm(tmp);
    nm << "RegionRearrangement_" << numRegions << "_";
    for (unsigned i = 0; i < regionOrder.size(); i++) {
        if (i > 0) nm << ".";
        nm << regionOrder[i];
    }
    if (inPlace) nm << "_inplace";
    nm << "_" << Data->shapeString() << "_" << strideBlocks;
    return nm.str();
}

RegionRearrangementKernel::RegionRearrangementKernel(LLVMTypeSystemInterface & ts,
                                                     unsigned numRegions, const std::vector<unsigned> & regionOrder,
                                                     StreamSet * const Starts, StreamSet * const Follows,
                                                     StreamSet * const Data, StreamSet * const Rearranged,
                                                     bool inPlace, unsigned strideBlocks)
: MultiBlockKernel(ts, rearrangementName(numRegions, regionOrder, inPlace, Data, strideBlocks),
// inputs
{Binding{"starts", Starts},
 Binding{"follows", Follows},
 Binding{"data", Data, FixedRate(), Deferred()}},
// outputs: as regions are not repeated, the output is never longer than the input (in place
// too, with the data outside the regions).  The
// pipeline provides output space for the input held back by the deferred data input.
{Binding{"rearranged", Rearranged, BoundedRate(0, 1)}},
{}, {},
// kernel state: the number of regions ended in the current record, whether a region is
// open, and the starts and follows of the regions of the record.
{InternalScalar{ts.getSizeTy(), "regionNo"},
 InternalScalar{ts.getSizeTy(), "inRegion"},
 InternalScalar{ArrayType::get(ts.getSizeTy(), numRegions), "startPos"},
 InternalScalar{ArrayType::get(ts.getSizeTy(), numRegions), "followPos"}})
, mNumRegions(numRegions)
, mRegionOrder(regionOrder)
, mInPlace(inPlace)
, mStreamCount(Data->getNumElements())
, mFieldWidth(Data->getFieldWidth()) {
    if (LLVM_UNLIKELY(numRegions == 0 || regionOrder.empty() || regionOrder.size() > numRegions)) {
        report_fatal_error("RegionRearrangementKernel: the region order must have 1 to N entries");
    }
    std::vector<bool> seen(numRegions, false);
    for (const auto r : regionOrder) {
        if (LLVM_UNLIKELY(r == 0 || r > numRegions)) {
            report_fatal_error("RegionRearrangementKernel: region numbers must be in 1..N");
        }
        if (LLVM_UNLIKELY(seen[r - 1])) {
            report_fatal_error("RegionRearrangementKernel: a region may be selected at most once");
        }
        seen[r - 1] = true;
    }
    if (LLVM_UNLIKELY(mFieldWidth < 8 || (mFieldWidth & (mFieldWidth - 1)) != 0)) {
        report_fatal_error("RegionRearrangementKernel: data field width must be a power of 2, at least 8");
    }
    if (LLVM_UNLIKELY(Starts->getNumElements() != 1 || Starts->getFieldWidth() != 1 ||
                      Follows->getNumElements() != 1 || Follows->getFieldWidth() != 1)) {
        report_fatal_error("RegionRearrangementKernel: starts and follows must be single bit streams");
    }
    if (LLVM_UNLIKELY(Rearranged->getNumElements() != mStreamCount || Rearranged->getFieldWidth() != mFieldWidth)) {
        report_fatal_error("RegionRearrangementKernel: output shape must match the data shape");
    }
    // The stride is limited so that the mask of nonzero scan words is a single 64-bit value.
    setStride(std::min(ts.getBitBlockWidth() * strideBlocks, SCAN_WORD_BITS * SCAN_WORD_BITS));
}

void RegionRearrangementKernel::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    const unsigned BW = b.getBitBlockWidth();
    assert ((mStride % BW) == 0);
    const unsigned blocksPerStride = mStride / BW;
    const unsigned wordsPerBlock = BW / SCAN_WORD_BITS;
    IntegerType * const sizeTy = b.getSizeTy();
    assert (sizeTy->getBitWidth() == SCAN_WORD_BITS);
    Constant * const ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    Constant * const SZ_BW = b.getSize(BW);
    Constant * const SZ_WORD_BITS = b.getSize(SCAN_WORD_BITS);
    Constant * const SZ_STRIDE = b.getSize(mStride);
    Constant * const SZ_BLOCKS_PER_STRIDE = b.getSize(blocksPerStride);
    Constant * const ITEM_BYTES = b.getSize(mFieldWidth / 8);
    Constant * const NUM_REGIONS = b.getSize(mNumRegions);

    const auto startArray = b.getScalarFieldPtr("startPos");
    const auto followArray = b.getScalarFieldPtr("followPos");
    auto startPosPtr = [&](Value * k) {
        return b.CreateInBoundsGEP(startArray.second, startArray.first, {b.getInt32(0), k});
    };
    auto followPosPtr = [&](Value * k) {
        return b.CreateInBoundsGEP(followArray.second, followArray.first, {b.getInt32(0), k});
    };

    //  The state of the scan is kept in variables, promoted to registers by the optimizer.
    //  recordStart: the first position of the data still needed (the start of the record
    //  under way, else the follow of the last record written; in place, the data before
    //  it has been written).
    Value * const regionNoVar = b.CreateAllocaAtEntryPoint(sizeTy);
    Value * const inRegionVar = b.CreateAllocaAtEntryPoint(sizeTy);
    Value * const recordStartVar = b.CreateAllocaAtEntryPoint(sizeTy);
    Value * const producedVar = b.CreateAllocaAtEntryPoint(sizeTy);
    b.CreateStore(b.getScalarField("regionNo"), regionNoVar);
    b.CreateStore(b.getScalarField("inRegion"), inRegionVar);
    b.CreateStore(b.getProcessedItemCount("data"), recordStartVar);
    b.CreateStore(b.getProducedItemCount("rearranged"), producedVar);

    Value * const initialPos = b.getProcessedItemCount("starts");
    Value * const avail = b.getAvailableItemCount("data");

    //  Copy len items at position src of the data to position dst of the output.  Each
    //  memcpy is a run of items within one block of both the input and the output, so
    //  that it is contiguous for both, whether a streamset has one stream or several
    //  block-interleaved streams, and whether or not its buffer wraps around.
    auto copyItems = [&](Value * const src, Value * const dst, Value * const len) {
        BasicBlock * const entry = b.GetInsertBlock();
        BasicBlock * const copyLoop = b.CreateBasicBlock("copyLoop");
        BasicBlock * const copyDone = b.CreateBasicBlock("copyDone");
        b.CreateCondBr(b.CreateICmpNE(len, ZERO), copyLoop, copyDone);
        b.SetInsertPoint(copyLoop);
        PHINode * const srcPhi = b.CreatePHI(sizeTy, 2);
        srcPhi->addIncoming(src, entry);
        PHINode * const dstPhi = b.CreatePHI(sizeTy, 2);
        dstPhi->addIncoming(dst, entry);
        PHINode * const remPhi = b.CreatePHI(sizeTy, 2);
        remPhi->addIncoming(len, entry);
        Value * const srcRoom = b.CreateSub(SZ_BW, b.CreateURem(srcPhi, SZ_BW));
        Value * const dstRoom = b.CreateSub(SZ_BW, b.CreateURem(dstPhi, SZ_BW));
        Value * const chunk = b.CreateUMin(remPhi, b.CreateUMin(srcRoom, dstRoom));
        Value * const chunkBytes = b.CreateMul(chunk, ITEM_BYTES);
        for (unsigned s = 0; s < mStreamCount; s++) {
            Value * const from = b.getRawInputPointer("data", b.getInt32(s), srcPhi);
            Value * const to = b.getRawOutputPointer("rearranged", b.getInt32(s), dstPhi);
            b.CreateMemCpy(to, from, chunkBytes, 1);
        }
        Value * const rem = b.CreateSub(remPhi, chunk);
        srcPhi->addIncoming(b.CreateAdd(srcPhi, chunk), copyLoop);
        dstPhi->addIncoming(b.CreateAdd(dstPhi, chunk), copyLoop);
        remPhi->addIncoming(rem, copyLoop);
        b.CreateCondBr(b.CreateICmpNE(rem, ZERO), copyLoop, copyDone);
        b.SetInsertPoint(copyDone);
    };

    //  Write the output record for the current record, whose regions are in startPos
    //  and followPos.
    auto emitRecord = [&]() {
        Value * produced = b.CreateLoad(sizeTy, producedVar);
        for (const unsigned r : mRegionOrder) {
            Value * const start = b.CreateLoad(sizeTy, startPosPtr(b.getSize(r - 1)));
            Value * const follow = b.CreateLoad(sizeTy, followPosPtr(b.getSize(r - 1)));
            Value * const len = b.CreateSub(follow, start);
            copyItems(start, produced, len);
            produced = b.CreateAdd(produced, len);
        }
        if (mInPlace) {
            //  The data between the regions of the record.
            for (unsigned k = 1; k < mNumRegions; k++) {
                Value * const from = b.CreateLoad(sizeTy, followPosPtr(b.getSize(k - 1)));
                Value * const len = b.CreateSub(b.CreateLoad(sizeTy, startPosPtr(b.getSize(k))), from);
                copyItems(from, produced, len);
                produced = b.CreateAdd(produced, len);
            }
        }
        b.CreateStore(produced, producedVar);
    };
    //  In place: the data from recordStart to pos, outside the regions.
    auto copyOutside = [&](Value * const pos) {
        Value * const from = b.CreateLoad(sizeTy, recordStartVar);
        Value * const len = b.CreateSub(b.CreateUMax(pos, from), from);
        Value * const produced = b.CreateLoad(sizeTy, producedVar);
        copyItems(from, produced, len);
        b.CreateStore(b.CreateAdd(produced, len), producedVar);
    };

    //  End the region open at pos: once the last of a record, the record is written.
    auto closeRegion = [&](Value * const pos) {
        BasicBlock * const lastRegion = b.CreateBasicBlock("lastRegion");
        BasicBlock * const otherRegion = b.CreateBasicBlock("otherRegion");
        BasicBlock * const closed = b.CreateBasicBlock("closed");
        Value * const regionNo = b.CreateLoad(sizeTy, regionNoVar);
        b.CreateStore(pos, followPosPtr(regionNo));
        b.CreateStore(ZERO, inRegionVar);
        Value * const nextRegionNo = b.CreateAdd(regionNo, ONE);
        b.CreateCondBr(b.CreateICmpEQ(nextRegionNo, NUM_REGIONS), lastRegion, otherRegion);
        b.SetInsertPoint(lastRegion);
        emitRecord();
        b.CreateStore(ZERO, regionNoVar);
        b.CreateStore(pos, recordStartVar);
        b.CreateBr(closed);
        b.SetInsertPoint(otherRegion);
        b.CreateStore(nextRegionNo, regionNoVar);
        b.CreateBr(closed);
        b.SetInsertPoint(closed);
    };

    BasicBlock * const entryBlock = b.GetInsertBlock();
    BasicBlock * const strideLoop = b.CreateBasicBlock("strideLoop");
    BasicBlock * const markLoop = b.CreateBasicBlock("markLoop");
    BasicBlock * const processMark = b.CreateBasicBlock("processMark");
    BasicBlock * const followFirst = b.CreateBasicBlock("followFirst");
    BasicBlock * const afterFollow = b.CreateBasicBlock("afterFollow");
    BasicBlock * const openRegion = b.CreateBasicBlock("openRegion");
    BasicBlock * const emptyRegion = b.CreateBasicBlock("emptyRegion");
    BasicBlock * const nextMark = b.CreateBasicBlock("nextMark");
    BasicBlock * const strideDone = b.CreateBasicBlock("strideDone");
    BasicBlock * const stridesDone = b.CreateBasicBlock("stridesDone");
    BasicBlock * const checkFinalRecord = b.CreateBasicBlock("checkFinalRecord");
    BasicBlock * const finalRecord = b.CreateBasicBlock("finalRecord");
    BasicBlock * const finish = b.CreateBasicBlock("finish");

    b.CreateCondBr(b.CreateICmpNE(numOfStrides, ZERO), strideLoop, stridesDone);

    b.SetInsertPoint(strideLoop);
    PHINode * const strideNo = b.CreatePHI(sizeTy, 2);
    strideNo->addIncoming(ZERO, entryBlock);
    Value * const stridePos = b.CreateAdd(initialPos, b.CreateMul(strideNo, SZ_STRIDE));
    Value * const strideBlockOffset = b.CreateMul(strideNo, SZ_BLOCKS_PER_STRIDE);
    //  The mask of the scan words of the stride that have any start or follow.
    Value * markMask = ZERO;
    for (unsigned blk = 0; blk < blocksPerStride; blk++) {
        Value * const blockIndex = b.CreateAdd(strideBlockOffset, b.getSize(blk));
        Value * const bits = b.CreateOr(b.loadInputStreamBlock("starts", ZERO, blockIndex),
                                        b.loadInputStreamBlock("follows", ZERO, blockIndex));
        Value * const anyBits = b.simd_any(SCAN_WORD_BITS, bits);
        Value * const wordMask = b.CreateZExtOrTrunc(b.hsimd_signmask(SCAN_WORD_BITS, anyBits), sizeTy);
        markMask = b.CreateOr(markMask, b.CreateShl(wordMask, b.getSize(blk * wordsPerBlock)));
    }
    Value * const startsBasePtr = b.getInputStreamBlockPtr("starts", ZERO, strideBlockOffset);
    Value * const followsBasePtr = b.getInputStreamBlockPtr("follows", ZERO, strideBlockOffset);
    b.CreateCondBr(b.CreateICmpNE(markMask, ZERO), markLoop, strideDone);

    //  Precondition: the mask has at least one more marked position.
    b.SetInsertPoint(markLoop);
    PHINode * const maskPhi = b.CreatePHI(sizeTy, 2);
    maskPhi->addIncoming(markMask, strideLoop);
    PHINode * const wordPhi = b.CreatePHI(sizeTy, 2);
    wordPhi->addIncoming(ZERO, strideLoop);
    Value * const wordIdx = b.CreateCountForwardZeroes(maskPhi, "wordIdx");
    Value * const startsWord = b.CreateLoad(sizeTy, b.CreateGEP(sizeTy, startsBasePtr, wordIdx));
    Value * const followsWord = b.CreateLoad(sizeTy, b.CreateGEP(sizeTy, followsBasePtr, wordIdx));
    Value * const theWord = b.CreateSelect(b.CreateICmpEQ(wordPhi, ZERO), b.CreateOr(startsWord, followsWord), wordPhi);
    Value * const wordPos = b.CreateAdd(stridePos, b.CreateMul(wordIdx, SZ_WORD_BITS));
    Value * const bitIdx = b.CreateCountForwardZeroes(theWord);
    Value * const markPos = b.CreateAdd(wordPos, bitIdx, "markPos");
    Value * const isStart = b.CreateTrunc(b.CreateLShr(startsWord, bitIdx), b.getInt1Ty());
    Value * const isFollow = b.CreateTrunc(b.CreateLShr(followsWord, bitIdx), b.getInt1Ty());
    //  At the end of the input, marks past its end are ignored.
    b.CreateLikelyCondBr(b.CreateICmpULT(markPos, avail), processMark, stridesDone);

    //  A follow ends the region open before a start opens the next.
    b.SetInsertPoint(processMark);
    Value * const wasOpen = b.CreateICmpNE(b.CreateLoad(sizeTy, inRegionVar), ZERO);
    b.CreateCondBr(b.CreateAnd(isFollow, wasOpen), followFirst, afterFollow);

    b.SetInsertPoint(followFirst);
    closeRegion(markPos);
    b.CreateBr(afterFollow);

    b.SetInsertPoint(afterFollow);
    b.CreateCondBr(isStart, openRegion, nextMark);

    b.SetInsertPoint(openRegion);
    Value * const regionNo = b.CreateLoad(sizeTy, regionNoVar);
    b.CreateStore(markPos, startPosPtr(regionNo));
    b.CreateStore(ONE, inRegionVar);
    Value * const firstRegion = b.CreateICmpEQ(regionNo, ZERO);
    if (mInPlace) {
        //  The data before the record.
        copyOutside(b.CreateSelect(firstRegion, markPos, b.CreateLoad(sizeTy, recordStartVar)));
    }
    Value * const recordStart = b.CreateLoad(sizeTy, recordStartVar);
    b.CreateStore(b.CreateSelect(firstRegion, markPos, recordStart), recordStartVar);
    //  A start and a follow with no region open: an empty region.
    b.CreateCondBr(b.CreateAnd(isFollow, b.CreateNot(wasOpen)), emptyRegion, nextMark);

    b.SetInsertPoint(emptyRegion);
    closeRegion(markPos);
    b.CreateBr(nextMark);

    b.SetInsertPoint(nextMark);
    Value * const dropMark = b.CreateResetLowestBit(theWord, "dropMark");
    Value * const nextMask = b.CreateSelect(b.CreateICmpEQ(dropMark, ZERO), b.CreateResetLowestBit(maskPhi), maskPhi);
    maskPhi->addIncoming(nextMask, nextMark);
    wordPhi->addIncoming(dropMark, nextMark);
    b.CreateCondBr(b.CreateICmpNE(nextMask, ZERO), markLoop, strideDone);

    b.SetInsertPoint(strideDone);
    Value * const nextStrideNo = b.CreateAdd(strideNo, ONE);
    strideNo->addIncoming(nextStrideNo, strideDone);
    b.CreateCondBr(b.CreateICmpULT(nextStrideNo, numOfStrides), strideLoop, stridesDone);

    b.SetInsertPoint(stridesDone);
    Value * const pending = b.CreateOr(b.CreateICmpNE(b.CreateLoad(sizeTy, regionNoVar), ZERO),
                                       b.CreateICmpNE(b.CreateLoad(sizeTy, inRegionVar), ZERO));
    b.CreateCondBr(b.isFinal(), checkFinalRecord, finish);

    //  At the end of the input, a record with any region started is unterminated: the
    //  region open ends at the end of the input, and the missing regions are empty.
    b.SetInsertPoint(checkFinalRecord);
    b.CreateCondBr(pending, finalRecord, finish);

    b.SetInsertPoint(finalRecord);
    Value * const finalRegionNo = b.CreateLoad(sizeTy, regionNoVar);
    Value * const finalOpen = b.CreateICmpNE(b.CreateLoad(sizeTy, inRegionVar), ZERO);
    for (unsigned k = 0; k < mNumRegions; k++) {
        Value * const K = b.getSize(k);
        Value * const ended = b.CreateICmpULT(K, finalRegionNo);
        Value * const started = b.CreateOr(ended, b.CreateAnd(finalOpen, b.CreateICmpEQ(K, finalRegionNo)));
        Value * const sp = startPosPtr(K);
        b.CreateStore(b.CreateSelect(started, b.CreateLoad(sizeTy, sp), avail), sp);
        Value * const fp = followPosPtr(K);
        b.CreateStore(b.CreateSelect(ended, b.CreateLoad(sizeTy, fp), avail), fp);
    }
    emitRecord();
    b.CreateStore(ZERO, regionNoVar);
    b.CreateStore(ZERO, inRegionVar);
    b.CreateStore(avail, recordStartVar);
    b.CreateBr(finish);

    //  With no record under way, the data scanned is no longer needed (in place, once written).
    b.SetInsertPoint(finish);
    Value * const stillPending = b.CreateOr(b.CreateICmpNE(b.CreateLoad(sizeTy, regionNoVar), ZERO),
                                            b.CreateICmpNE(b.CreateLoad(sizeTy, inRegionVar), ZERO));
    Value * const scanned = b.CreateUMin(b.CreateAdd(initialPos, b.CreateMul(numOfStrides, SZ_STRIDE)), avail);
    if (mInPlace) {
        copyOutside(b.CreateSelect(stillPending, b.CreateLoad(sizeTy, recordStartVar), scanned));
    }
    Value * const recordStartNow = b.CreateLoad(sizeTy, recordStartVar);
    b.setScalarField("regionNo", b.CreateLoad(sizeTy, regionNoVar));
    b.setScalarField("inRegion", b.CreateLoad(sizeTy, inRegionVar));
    b.setProcessedItemCount("data", b.CreateSelect(stillPending, recordStartNow, b.CreateUMax(recordStartNow, scanned)));
    b.setProducedItemCount("rearranged", b.CreateLoad(sizeTy, producedVar));
}

}
