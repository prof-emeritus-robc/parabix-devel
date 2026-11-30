/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/streamutils/cumulative_sum.h>

#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamset.h>
#include <llvm/Support/ErrorHandling.h>

using namespace llvm;

namespace kernel {

static bool isPowerOf2(const unsigned n) {
    return n && ((n & (n - 1)) == 0);
}

static std::string makeName(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output, bool inclusive) {
    return "CumulativeSum" + std::to_string(input->getNumElements())
        + "x" + std::to_string(input->getFieldWidth())
        + "_" + std::to_string(output->getFieldWidth())
        + "_bw" + std::to_string(ts.getBitBlockWidth())
        + (inclusive ? "_incl" : "");
}

CumulativeSumKernel::CumulativeSumKernel(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output,
                                         bool inclusive)
: MultiBlockKernel(ts, makeName(ts, input, output, inclusive),
// inputs
{Binding{"input", input}},
// outputs
{Binding{"output", output}},
// input scalars
{},
// output scalars
{},
// kernel state: one running total per stream
{InternalScalar{ArrayType::get(ts.getSizeTy(), input->getNumElements()), "runningTotals"}})
, mInclusive(inclusive) {
    const unsigned W = input->getFieldWidth();
    const unsigned S = ts.getSizeTy()->getBitWidth();
    if (LLVM_UNLIKELY(W < 8 || W > 64 || !isPowerOf2(W) || W > S)) {
        report_fatal_error("CumulativeSumKernel: input field width must be a power of 2 "
                           "from 8 to 64, and at most the size type width");
    }
    if (LLVM_UNLIKELY(output->getFieldWidth() != S)) {
        report_fatal_error(Twine("CumulativeSumKernel: output field width must equal the size type width (")
                           + Twine(S) + ")");
    }
    if (LLVM_UNLIKELY(output->getNumElements() != input->getNumElements())) {
        report_fatal_error("CumulativeSumKernel: input and output must have the same number of streams");
    }
}

/*
   Each stride is one block of BW items.  For stream j, the block holds W input
   packs of BW/W fields and S output packs of BW/S fields; output pack p covers
   items [p*BW/S, (p+1)*BW/S), which lie in input pack p*W/S.

   For each output pack: extract its BW/S input fields and zero-extend them to S
   bits, form the in-pack inclusive prefix sum with log2(BW/S) shift-and-add
   steps, subtract the values themselves to make the sum exclusive (unless
   inclusive), and add the running total (broadcast).  The new running total is the old one plus the last
   field of the inclusive sum.
*/
void CumulativeSumKernel::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    const Binding & input = getInputStreamSetBinding(0);
    const unsigned W = input.getFieldWidth();
    const unsigned numStreams = input.getNumElements();
    IntegerType * const sizeTy = b.getSizeTy();
    const unsigned S = sizeTy->getBitWidth();
    const unsigned BW = b.getBitBlockWidth();
    const unsigned inFieldsPerPack = BW / W;
    const unsigned outFieldsPerPack = BW / S;
    const unsigned outPacksPerInPack = S / W;

    VectorType * const inPackTy = b.fwVectorType(W);
    VectorType * const outPackTy = b.fwVectorType(S);
    VectorType * const bitBlockTy = b.getBitBlockType();
    Constant * const ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    Constant * const ZEROES = Constant::getNullValue(outPackTy);

    const auto totals = b.getScalarFieldPtr("runningTotals");
    Value * const totalsPtr = totals.first;
    Type * const totalsTy = totals.second;

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const strideLoop = b.CreateBasicBlock("strideLoop");
    BasicBlock * const streamLoop = b.CreateBasicBlock("streamLoop");
    BasicBlock * const strideDone = b.CreateBasicBlock("strideDone");
    BasicBlock * const exit = b.CreateBasicBlock("exit");
    b.CreateCondBr(b.CreateICmpEQ(numOfStrides, ZERO), exit, strideLoop);

    b.SetInsertPoint(strideLoop);
    PHINode * const strideNo = b.CreatePHI(sizeTy, 2);
    strideNo->addIncoming(ZERO, entry);
    b.CreateBr(streamLoop);

    b.SetInsertPoint(streamLoop);
    PHINode * const streamNo = b.CreatePHI(sizeTy, 2);
    streamNo->addIncoming(ZERO, strideLoop);
    Value * const totalPtr = b.CreateInBoundsGEP(totalsTy, totalsPtr, {ZERO, streamNo});
    Value * total = b.CreateLoad(sizeTy, totalPtr);

    // Shuffle masks: select output pack k's fields from an input pack, and the
    // within-pack shifts by d fields toward higher positions (zero fill).
    std::vector<Constant *> selectMask(outFieldsPerPack);
    std::vector<Constant *> shiftMask(outFieldsPerPack);
    const int32_t lastField = static_cast<int32_t>(outFieldsPerPack - 1);

    Value * inPack = nullptr;
    for (unsigned p = 0; p < S; ++p) {
        const unsigned k = p % outPacksPerInPack;
        if (k == 0) {
            Value * const block = b.loadInputStreamPack("input", streamNo, b.getSize(p / outPacksPerInPack), strideNo);
            inPack = b.CreateBitCast(block, inPackTy);
        }
        for (unsigned i = 0; i < outFieldsPerPack; ++i) {
            selectMask[i] = b.getInt32(k * outFieldsPerPack + i);
        }
        Value * vals = inPack;
        if (outFieldsPerPack != inFieldsPerPack) {
            vals = b.CreateShuffleVector(inPack, UndefValue::get(inPackTy), ConstantVector::get(selectMask));
        }
        vals = b.CreateZExt(vals, outPackTy);
        Value * incl = vals;
        for (unsigned d = 1; d < outFieldsPerPack; d *= 2) {
            // shifted[i] = (i >= d) ? incl[i - d] : 0; indices >= outFieldsPerPack select ZEROES.
            for (unsigned i = 0; i < outFieldsPerPack; ++i) {
                shiftMask[i] = b.getInt32(i >= d ? i - d : outFieldsPerPack);
            }
            Value * const shifted = b.CreateShuffleVector(incl, ZEROES, ConstantVector::get(shiftMask));
            incl = b.CreateAdd(incl, shifted);
        }
        Value * sums = mInclusive ? incl : b.CreateSub(incl, vals);
        sums = b.CreateAdd(sums, b.CreateVectorSplat(outFieldsPerPack, total));
        b.storeOutputStreamPack("output", streamNo, b.getSize(p), strideNo, b.CreateBitCast(sums, bitBlockTy));
        total = b.CreateAdd(total, b.CreateExtractElement(incl, b.getInt32(lastField)));
    }
    b.CreateStore(total, totalPtr);

    Value * const nextStreamNo = b.CreateAdd(streamNo, ONE);
    streamNo->addIncoming(nextStreamNo, b.GetInsertBlock());
    b.CreateCondBr(b.CreateICmpNE(nextStreamNo, b.getSize(numStreams)), streamLoop, strideDone);

    b.SetInsertPoint(strideDone);
    Value * const nextStrideNo = b.CreateAdd(strideNo, ONE);
    strideNo->addIncoming(nextStrideNo, strideDone);
    b.CreateCondBr(b.CreateICmpNE(nextStrideNo, numOfStrides), strideLoop, exit);

    b.SetInsertPoint(exit);
}

}
