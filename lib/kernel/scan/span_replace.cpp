/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/scan/span_replace.h>
#include <kernel/core/kernel_builder.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <algorithm>
#include <boost/intrusive/detail/math.hpp>

using namespace llvm;
using boost::intrusive::detail::floor_log2;

namespace kernel {

static const unsigned SCAN_WORD_BITS = 64;

static bool isByteStream(StreamSet * s) {
    return s->getNumElements() == 1 && s->getFieldWidth() == 8;
}

static bool isBasisBits(StreamSet * s) {
    return s->getNumElements() == 8 && s->getFieldWidth() == 1;
}

static std::string spanReplaceName(const std::vector<uint8_t> & replacement, unsigned strideBlocks, bool basisBits) {
    std::string tmp;
    raw_string_ostream nm(tmp);
    nm << "ScanSpanReplace" << (basisBits ? "Bits" : "");
    if (replacement.empty()) {
        nm << "_drop";
    } else {
        nm << "_r";
        for (const uint8_t c : replacement) nm << format_hex_no_prefix(c, 2);
    }
    nm << "_s" << strideBlocks;
    return nm.str();
}

//  In basis bits mode, the partial 64-bit word of each output stream, which a
//  later invocation completes.
static Kernel::InternalScalars stateScalars(LLVMTypeSystemInterface & ts, StreamSet * Bytes) {
    Kernel::InternalScalars scalars;
    //  where the copying has reached, when a span carries it past the end of the strides
    //  (the data processed count, Deferred, may not exceed that of the starts)
    scalars.push_back(Kernel::InternalScalar{ts.getSizeTy(), "skipTo"});
    if (isBasisBits(Bytes)) {
        for (unsigned s = 0; s < 8; s++) {
            scalars.push_back(Kernel::InternalScalar{ts.getSizeTy(), "pending" + std::to_string(s)});
        }
    }
    return scalars;
}

ScanSpanReplaceKernel::ScanSpanReplaceKernel(LLVMTypeSystemInterface & ts,
                                             StreamSet * Starts, StreamSet * Ends, StreamSet * Bytes, StreamSet * Output,
                                             const std::vector<uint8_t> & replacement, unsigned strideBlocks)
: MultiBlockKernel(ts, spanReplaceName(replacement, strideBlocks, isBasisBits(Bytes)),
// inputs: the ends are looked at by the starts of the spans at the end of a stride.
{Binding{"starts", Starts},
 Binding{"ends", Ends, FixedRate(), LookAhead(MaxSpan - 1)},
 Binding{"data", Bytes, FixedRate(), Deferred()}},
// outputs: the replacements may make the output longer than the input.
{Binding{"output", Output, BoundedRate(0, std::max<size_t>(1, replacement.size()))}},
{}, {}, stateScalars(ts, Bytes))
, mReplacement(replacement)
, mBasisBits(isBasisBits(Bytes)) {
    if (LLVM_UNLIKELY(Starts->getNumElements() != 1 || Starts->getFieldWidth() != 1
                      || Ends->getNumElements() != 1 || Ends->getFieldWidth() != 1)) {
        report_fatal_error("ScanSpanReplaceKernel: the starts and ends must be single bit streams");
    }
    if (LLVM_UNLIKELY(!(isByteStream(Bytes) || isBasisBits(Bytes))
                      || Output->getNumElements() != Bytes->getNumElements() || Output->getFieldWidth() != Bytes->getFieldWidth())) {
        report_fatal_error("ScanSpanReplaceKernel: the data and the output must both be byte streams or both be 8 basis bit streams");
    }
    // The stride is limited so that the mask of nonzero scan words is a single 64-bit value.
    setStride(std::min(ts.getBitBlockWidth() * strideBlocks, SCAN_WORD_BITS * SCAN_WORD_BITS));
}

void ScanSpanReplaceKernel::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    const unsigned BW = b.getBitBlockWidth();
    assert ((mStride % BW) == 0);
    const unsigned blocksPerStride = mStride / BW;
    const unsigned wordsPerBlock = BW / SCAN_WORD_BITS;
    IntegerType * const sizeTy = b.getSizeTy();
    IntegerType * const i8Ty = b.getInt8Ty();
    assert (sizeTy->getBitWidth() == SCAN_WORD_BITS);
    Constant * const ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    Constant * const SZ_WORD_BITS = b.getSize(SCAN_WORD_BITS);
    Constant * const SZ_STRIDE = b.getSize(mStride);
    Constant * const SZ_BLOCKS_PER_STRIDE = b.getSize(blocksPerStride);
    const unsigned R = mReplacement.size();
    const unsigned LOG_BW = floor_log2(BW);
    const unsigned LOG_WPB = floor_log2(wordsPerBlock);

    //  The state of the copying: how far the input has been dealt with (a span
    //  can carry it past the end of the strides), and what has been produced.
    Value * const cursorVar = b.CreateAllocaAtEntryPoint(sizeTy);
    Value * const producedVar = b.CreateAllocaAtEntryPoint(sizeTy);
    {
        Value * const processed = b.getProcessedItemCount("data");
        Value * const skipTo = b.getScalarField("skipTo");
        b.CreateStore(b.CreateSelect(b.CreateICmpUGT(skipTo, processed), skipTo, processed), cursorVar);
    }
    b.CreateStore(b.getProducedItemCount("output"), producedVar);

    //  In basis bits mode, the output is built a 64-bit word of each of the 8 streams
    //  at a time: the bits of the word in progress are in accVars (the low
    //  (produced mod 64) bits), saved between invocations as kernel state.
    std::vector<Value *> accVars;
    Value * inBlock0 = nullptr;
    Value * outBlock0 = nullptr;
    std::vector<Value *> inBase, outBase;
    if (mBasisBits) {
        for (unsigned s = 0; s < 8; s++) {
            Value * const acc = b.CreateAllocaAtEntryPoint(sizeTy);
            b.CreateStore(b.getScalarField("pending" + std::to_string(s)), acc);
            accVars.push_back(acc);
        }
        //  The blocks of the streams are addressed relative to those of the processed
        //  and produced positions of this invocation.
        inBlock0 = b.CreateLShr(b.getProcessedItemCount("data"), LOG_BW);
        outBlock0 = b.CreateLShr(b.getProducedItemCount("output"), LOG_BW);
        //  The addresses of the streams in the blocks of the processed and produced positions:
        //  the blocks of a streamset are contiguous, each (the 8 streams of BW bits) BW bytes.
        for (unsigned s = 0; s < 8; s++) {
            inBase.push_back(b.getInputStreamBlockPtr("data", b.getSize(s)));
            outBase.push_back(b.getOutputStreamBlockPtr("output", b.getSize(s)));
        }
    }

    Value * const initialPos = b.getProcessedItemCount("starts");
    Value * const avail = b.getAvailableItemCount("data");
    Value * const stridesEnd = b.CreateAdd(initialPos, b.CreateMul(numOfStrides, SZ_STRIDE));
    //  The end of the input to be dealt with: at the end of the input, all of it.
    Value * const endPos = b.CreateSelect(b.isFinal(), avail, stridesEnd, "endPos");

    //  ---- basis bits mode ----

    //  The address of the 64-bit word W (an absolute index) of stream s of the data or the output.
    auto wordPtr = [&](Value * const base, Value * const block0, Value * const W) {
        Value * const block = b.CreateSub(b.CreateLShr(W, LOG_WPB), block0);
        Value * const offset = b.CreateAdd(b.CreateShl(block, LOG_BW),
                                           b.CreateShl(b.CreateAnd(W, b.getSize(wordsPerBlock - 1)), 3));
        return b.CreateGEP(i8Ty, base, offset);
    };
    auto inWordPtr = [&](unsigned s, Value * const W) { return wordPtr(inBase[s], inBlock0, W); };
    auto outWordPtr = [&](unsigned s, Value * const W) { return wordPtr(outBase[s], outBlock0, W); };
    //  Append n (1 to 64) bits, the low bits of chunk[s] for each stream s, to
    //  the output.  The word being filled is stored each time (the carry into the
    //  next word is stored with the next append, or at the end of the invocation).
    auto appendBits = [&](const std::vector<Value *> & chunk, Value * const n) {
        Value * const produced = b.CreateLoad(sizeTy, producedVar);
        Value * const fill = b.CreateAnd(produced, b.getSize(SCAN_WORD_BITS - 1));
        Value * const completes = b.CreateICmpUGE(b.CreateAdd(fill, n), SZ_WORD_BITS);
        Value * const wordIdx = b.CreateLShr(produced, 6);
        Value * const carryShift = b.CreateSub(b.getSize(SCAN_WORD_BITS - 1), fill);
        for (unsigned s = 0; s < 8; s++) {
            Value * const word = b.CreateOr(b.CreateLoad(sizeTy, accVars[s]), b.CreateShl(chunk[s], fill));
            b.CreateAlignedStore(word, outWordPtr(s, wordIdx), 8);
            //  the bits that did not fit, for the next word (shifted in two steps for fill = 0)
            Value * const carry = b.CreateLShr(b.CreateLShr(chunk[s], ONE), carryShift);
            b.CreateStore(b.CreateSelect(completes, carry, word), accVars[s]);
        }
        b.CreateStore(b.CreateAdd(produced, n), producedVar);
    };
    //  Append the data positions from, up to (not including) to, if from < to, which are in one
    //  64-bit word of the data.
    auto copyBitsOfWord = [&](Value * const from, Value * const to) {
        BasicBlock * const copyBits = b.CreateBasicBlock("copyBitsOfWord");
        BasicBlock * const copyBitsDone = b.CreateBasicBlock("copyBitsOfWordDone");
        b.CreateCondBr(b.CreateICmpULT(from, to), copyBits, copyBitsDone);
        b.SetInsertPoint(copyBits);
        Value * const lo = b.CreateAnd(from, b.getSize(SCAN_WORD_BITS - 1));
        Value * const n = b.CreateSub(to, from);
        //  the mask of n bits (n = 64: all)
        Value * const mask = b.CreateSelect(b.CreateICmpEQ(n, SZ_WORD_BITS), ConstantInt::getAllOnesValue(sizeTy),
                                            b.CreateSub(b.CreateShl(ONE, b.CreateAnd(n, b.getSize(SCAN_WORD_BITS - 1))), ONE));
        Value * const W = b.CreateLShr(from, 6);
        std::vector<Value *> chunk(8);
        for (unsigned s = 0; s < 8; s++) {
            chunk[s] = b.CreateAnd(b.CreateLShr(b.CreateLoad(sizeTy, inWordPtr(s, W)), lo), mask);
        }
        appendBits(chunk, n);
        b.CreateBr(copyBitsDone);
        b.SetInsertPoint(copyBitsDone);
    };
    //  Append the whole data words firstW up to (not including) endW, if firstW < endW.  The
    //  words are all shifted alike to the output position, so that each completes an output word.
    auto copyWholeWords = [&](Value * const firstW, Value * const endW) {
        BasicBlock * const entry = b.GetInsertBlock();
        BasicBlock * const wordLoop = b.CreateBasicBlock("copyWholeWords");
        BasicBlock * const wordsDone = b.CreateBasicBlock("copyWholeWordsDone");
        //  (everything the loop and the code after it need of the state, before the loop)
        Value * const produced = b.CreateLoad(sizeTy, producedVar);
        Value * const count = b.CreateSub(endW, firstW);
        Value * const producedEnd = b.CreateAdd(produced, b.CreateShl(count, 6));
        Value * const fill = b.CreateAnd(produced, b.getSize(SCAN_WORD_BITS - 1));
        Value * const carryShift = b.CreateSub(b.getSize(SCAN_WORD_BITS - 1), fill);
        Value * const outW0 = b.CreateLShr(produced, 6);
        std::vector<Value *> accIn(8);
        for (unsigned s = 0; s < 8; s++) accIn[s] = b.CreateLoad(sizeTy, accVars[s]);
        b.CreateCondBr(b.CreateICmpULT(firstW, endW), wordLoop, wordsDone);

        b.SetInsertPoint(wordLoop);
        PHINode * const k = b.CreatePHI(sizeTy, 2);
        std::vector<PHINode *> acc(8);
        for (unsigned s = 0; s < 8; s++) acc[s] = b.CreatePHI(sizeTy, 2);
        k->addIncoming(ZERO, entry);
        Value * const inW = b.CreateAdd(firstW, k);
        Value * const outW = b.CreateAdd(outW0, k);
        std::vector<Value *> carryOut(8);
        for (unsigned s = 0; s < 8; s++) {
            Value * const w = b.CreateLoad(sizeTy, inWordPtr(s, inW));
            b.CreateAlignedStore(b.CreateOr(acc[s], b.CreateShl(w, fill)), outWordPtr(s, outW), 8);
            carryOut[s] = b.CreateLShr(b.CreateLShr(w, ONE), carryShift);
            acc[s]->addIncoming(accIn[s], entry);
            acc[s]->addIncoming(carryOut[s], wordLoop);
        }
        Value * const nextK = b.CreateAdd(k, ONE);
        k->addIncoming(nextK, wordLoop);
        b.CreateCondBr(b.CreateICmpEQ(nextK, count), wordsDone, wordLoop);

        //  the carries of the last word are the bits in progress
        b.SetInsertPoint(wordsDone);
        PHINode * const producedAfter = b.CreatePHI(sizeTy, 2);
        std::vector<PHINode *> after(8);
        for (unsigned s = 0; s < 8; s++) after[s] = b.CreatePHI(sizeTy, 2);
        producedAfter->addIncoming(produced, entry);
        producedAfter->addIncoming(producedEnd, wordLoop);
        for (unsigned s = 0; s < 8; s++) {
            after[s]->addIncoming(accIn[s], entry);
            after[s]->addIncoming(carryOut[s], wordLoop);
        }
        b.CreateStore(producedAfter, producedVar);
        for (unsigned s = 0; s < 8; s++) b.CreateStore(after[s], accVars[s]);
    };
    //  Copy the data positions from, up to (not including) to: the parts of the words at
    //  its ends and the whole words between.
    auto copyBitsByWords = [&](Value * const from, Value * const to) {
        Value * const firstEnd = b.CreateShl(b.CreateAdd(b.CreateLShr(from, 6), ONE), 6);
        Value * const oneWord = b.CreateICmpULE(to, firstEnd);
        Value * const headEnd = b.CreateSelect(oneWord, to, firstEnd);
        copyBitsOfWord(from, headEnd);
        Value * const lastStart = b.CreateShl(b.CreateLShr(to, 6), 6);
        Value * const wholeEnd = b.CreateSelect(oneWord, headEnd, lastStart);
        copyWholeWords(b.CreateLShr(headEnd, 6), b.CreateLShr(wholeEnd, 6));
        copyBitsOfWord(wholeEnd, to);
    };

    //  Copy the data from the cursor to upTo (if any) to the output.
    auto copyUpTo = [&](Value * const upTo) {
        Value * const cursor = b.CreateLoad(sizeTy, cursorVar);
        if (!mBasisBits) {
            Value * const produced = b.CreateLoad(sizeTy, producedVar);
            Value * const len = b.CreateSelect(b.CreateICmpUGT(upTo, cursor), b.CreateSub(upTo, cursor), ZERO);
            b.CreateMemCpy(b.getRawOutputPointer("output", produced), b.getRawInputPointer("data", cursor), len, 1);
            b.CreateStore(b.CreateAdd(produced, len), producedVar);
            return;
        }
        //  When the data and the output are aligned alike within their blocks (as when
        //  nothing has been deleted or inserted), the whole blocks of a long run are
        //  copied by one memcpy (the 8 streams of a block are contiguous); the rest, by words.
        BasicBlock * const copyBlocks = b.CreateBasicBlock("copyBlocks");
        BasicBlock * const copyShifted = b.CreateBasicBlock("copyShifted");
        BasicBlock * const copyDone = b.CreateBasicBlock("copyDone");
        Value * const produced = b.CreateLoad(sizeTy, producedVar);
        Value * const len = b.CreateSelect(b.CreateICmpUGT(upTo, cursor), b.CreateSub(upTo, cursor), ZERO);
        Value * const alignedAlike = b.CreateICmpEQ(b.CreateAnd(b.CreateXor(cursor, produced), b.getSize(BW - 1)), ZERO);
        b.CreateCondBr(b.CreateAnd(alignedAlike, b.CreateICmpUGE(len, b.getSize(2 * BW))), copyBlocks, copyShifted);

        b.SetInsertPoint(copyBlocks);
        Value * const headEnd = b.CreateAnd(b.CreateAdd(cursor, b.getSize(BW - 1)), b.getSize(~uint64_t(BW - 1)));
        copyBitsByWords(cursor, headEnd);
        Value * const blocks = b.CreateLShr(b.CreateSub(upTo, headEnd), LOG_BW);
        Value * const producedAtBlocks = b.CreateLoad(sizeTy, producedVar);
        Value * const srcPtr = b.getInputStreamBlockPtr("data", ZERO, b.CreateSub(b.CreateLShr(headEnd, LOG_BW), inBlock0));
        Value * const dstPtr = b.getOutputStreamBlockPtr("output", ZERO, b.CreateSub(b.CreateLShr(producedAtBlocks, LOG_BW), outBlock0));
        b.CreateMemCpy(dstPtr, srcPtr, b.CreateMul(blocks, b.getSize(BW)), 1);
        Value * const afterBlocks = b.CreateAdd(headEnd, b.CreateShl(blocks, LOG_BW));
        b.CreateStore(b.CreateAdd(producedAtBlocks, b.CreateShl(blocks, LOG_BW)), producedVar);
        copyBitsByWords(afterBlocks, upTo);
        b.CreateBr(copyDone);

        b.SetInsertPoint(copyShifted);
        copyBitsByWords(cursor, upTo);
        b.CreateBr(copyDone);
        b.SetInsertPoint(copyDone);
    };

    //  Whether the ends stream has a 1 bit at an absolute position (within the
    //  strides or at most MaxSpan - 1 past them).
    auto endAt = [&](Value * const pos) {
        Value * const rel = b.CreateSub(pos, initialPos);
        Value * const blockIndex = b.CreateUDiv(rel, b.getSize(BW));
        Value * const inBlock = b.CreateURem(rel, b.getSize(BW));
        Value * const blockPtr = b.getInputStreamBlockPtr("ends", ZERO, blockIndex);
        Value * const bytePtr = b.CreateGEP(i8Ty, blockPtr, b.CreateUDiv(inBlock, b.getSize(8)));
        Value * const byte = b.CreateZExt(b.CreateLoad(i8Ty, bytePtr), sizeTy);
        Value * const bit = b.CreateAnd(b.CreateLShr(byte, b.CreateURem(inBlock, b.getSize(8))), ONE);
        return b.CreateICmpNE(bit, ZERO);
    };

    BasicBlock * const entryBlock = b.GetInsertBlock();
    BasicBlock * const strideLoop = b.CreateBasicBlock("strideLoop");
    BasicBlock * const startLoop = b.CreateBasicBlock("startLoop");
    BasicBlock * const nextStart = b.CreateBasicBlock("nextStart");
    BasicBlock * const strideDone = b.CreateBasicBlock("strideDone");
    BasicBlock * const stridesDone = b.CreateBasicBlock("stridesDone");

    b.CreateCondBr(b.CreateICmpNE(numOfStrides, ZERO), strideLoop, stridesDone);

    b.SetInsertPoint(strideLoop);
    PHINode * const strideNo = b.CreatePHI(sizeTy, 2);
    strideNo->addIncoming(ZERO, entryBlock);
    Value * const stridePos = b.CreateAdd(initialPos, b.CreateMul(strideNo, SZ_STRIDE));
    Value * const strideBlockOffset = b.CreateMul(strideNo, SZ_BLOCKS_PER_STRIDE);
    //  First level: the mask of the scan words of the stride that have any start.
    Value * startMask = ZERO;
    for (unsigned blk = 0; blk < blocksPerStride; blk++) {
        Value * const blockIndex = b.CreateAdd(strideBlockOffset, b.getSize(blk));
        Value * const bits = b.loadInputStreamBlock("starts", ZERO, blockIndex);
        Value * const anyBits = b.simd_any(SCAN_WORD_BITS, bits);
        Value * const wordMask = b.CreateZExtOrTrunc(b.hsimd_signmask(SCAN_WORD_BITS, anyBits), sizeTy);
        startMask = b.CreateOr(startMask, b.CreateShl(wordMask, b.getSize(blk * wordsPerBlock)));
    }
    Value * const wordBasePtr = b.getInputStreamBlockPtr("starts", ZERO, strideBlockOffset);
    //  Strides with no spans are the usual case: nothing is done for them.
    b.CreateLikelyCondBr(b.CreateICmpEQ(startMask, ZERO), strideDone, startLoop);

    //  Second level: the starts of the words with any.  Precondition: the mask has at least one more word.
    b.SetInsertPoint(startLoop);
    PHINode * const maskPhi = b.CreatePHI(sizeTy, 2);
    maskPhi->addIncoming(startMask, strideLoop);
    PHINode * const wordPhi = b.CreatePHI(sizeTy, 2);
    wordPhi->addIncoming(ZERO, strideLoop);
    Value * const wordIdx = b.CreateCountForwardZeroes(maskPhi, "wordIdx");
    Value * const loadedWord = b.CreateLoad(sizeTy, b.CreateGEP(sizeTy, wordBasePtr, wordIdx));
    Value * const theWord = b.CreateSelect(b.CreateICmpEQ(wordPhi, ZERO), loadedWord, wordPhi);
    Value * const wordPos = b.CreateAdd(stridePos, b.CreateMul(wordIdx, SZ_WORD_BITS));
    Value * const spanStart = b.CreateAdd(wordPos, b.CreateCountForwardZeroes(theWord), "spanStart");

    //  The data before the span, copied; then the replacement, if any.
    copyUpTo(spanStart);
    if (R > 0) {
        if (mBasisBits) {
            //  the bits of each stream of the replacement bytes, the first in the lowest
            std::vector<Value *> chunk(8);
            for (unsigned s = 0; s < 8; s++) {
                uint64_t bits = 0;
                for (unsigned k = 0; k < R; k++) bits |= uint64_t((mReplacement[k] >> s) & 1) << k;
                chunk[s] = b.getSize(bits);
            }
            appendBits(chunk, b.getSize(R));
        } else {
            Value * const produced = b.CreateLoad(sizeTy, producedVar);
            Value * const outPtr = b.getRawOutputPointer("output", produced);
            for (unsigned k = 0; k < R; k++) {
                b.CreateAlignedStore(b.getInt8(mReplacement[k]), b.CreateGEP(i8Ty, outPtr, b.getSize(k)), 1);
            }
            b.CreateStore(b.CreateAdd(produced, b.getSize(R)), producedVar);
        }
    }
    //  The span ends at the first end at or after its start.
    Value * const endsHere = endAt(spanStart);
    Value * const endsNext = endAt(b.CreateAdd(spanStart, ONE));
    Value * const spanLength = b.CreateSelect(endsHere, ONE, b.CreateSelect(endsNext, b.getSize(2), b.getSize(3)));
    b.CreateStore(b.CreateAdd(spanStart, spanLength), cursorVar);

    b.CreateBr(nextStart);
    b.SetInsertPoint(nextStart);
    Value * const dropStart = b.CreateResetLowestBit(theWord, "dropStart");
    Value * const nextMask = b.CreateSelect(b.CreateICmpEQ(dropStart, ZERO), b.CreateResetLowestBit(maskPhi), maskPhi);
    maskPhi->addIncoming(nextMask, nextStart);
    wordPhi->addIncoming(dropStart, nextStart);
    b.CreateCondBr(b.CreateICmpNE(nextMask, ZERO), startLoop, strideDone);

    b.SetInsertPoint(strideDone);
    Value * const nextStrideNo = b.CreateAdd(strideNo, ONE);
    strideNo->addIncoming(nextStrideNo, strideDone);
    b.CreateCondBr(b.CreateICmpULT(nextStrideNo, numOfStrides), strideLoop, stridesDone);

    //  The data after the last span of the strides (or of the whole segment, if
    //  it has none) are copied in one piece.
    b.SetInsertPoint(stridesDone);
    copyUpTo(endPos);
    Value * const cursor = b.CreateLoad(sizeTy, cursorVar);
    Value * const dealtWith = b.CreateSelect(b.CreateICmpUGT(cursor, endPos), cursor, endPos);
    //  (The stream block pointers are relative to the processed and produced item counts as
    //  they are when used: the counts are set last.)
    if (mBasisBits) {
        //  The word in progress (if it has any bits) is written, as the items produced
        //  are to be in the output; it is kept, to be completed by the next invocation.
        BasicBlock * const writePartial = b.CreateBasicBlock("writePartialWord");
        BasicBlock * const partialDone = b.CreateBasicBlock("partialWordDone");
        Value * const produced = b.CreateLoad(sizeTy, producedVar);
        b.CreateCondBr(b.CreateICmpNE(b.CreateAnd(produced, b.getSize(SCAN_WORD_BITS - 1)), ZERO), writePartial, partialDone);
        b.SetInsertPoint(writePartial);
        Value * const wordIdx = b.CreateLShr(produced, 6);
        Value * const rel = b.CreateSub(b.CreateLShr(wordIdx, LOG_WPB), outBlock0);
        Value * const inWord = b.CreateAnd(wordIdx, b.getSize(wordsPerBlock - 1));
        for (unsigned s = 0; s < 8; s++) {
            Value * const blockPtr = b.getOutputStreamBlockPtr("output", b.getSize(s), rel);
            b.CreateAlignedStore(b.CreateLoad(sizeTy, accVars[s]), b.CreateGEP(sizeTy, blockPtr, inWord), 8);
        }
        b.CreateBr(partialDone);
        b.SetInsertPoint(partialDone);
        for (unsigned s = 0; s < 8; s++) {
            b.setScalarField("pending" + std::to_string(s), b.CreateLoad(sizeTy, accVars[s]));
        }
    }
    //  A span that reaches past the end of the strides: the data processed count stops at the end of
    //  the strides (it may not be more than that of the starts) and the rest is skipped by the next invocation.
    b.setScalarField("skipTo", b.CreateSelect(b.CreateICmpUGT(dealtWith, endPos), dealtWith, ZERO));
    b.setProcessedItemCount("data", b.CreateSelect(b.isFinal(), avail, endPos));
    b.setProducedItemCount("output", b.CreateLoad(sizeTy, producedVar));
}

}
