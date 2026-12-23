/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/streamutils/state_scan.h>

#include <kernel/core/kernel_builder.h>
#include <pablo/pablo.h>
#include <toolchain/toolchain.h>

using namespace llvm;
using namespace pablo;

namespace kernel {

static std::string scanName(const char * kind, unsigned numStates, unsigned codeBits) {
    return std::string(kind) + std::to_string(numStates) + "x" + std::to_string(codeBits) + "_B" + std::to_string(codegen::BlockSize);
}

BlockPrefixMaps::BlockPrefixMaps(LLVMTypeSystemInterface & ts, unsigned numStates, unsigned codeBits, StreamSet * Maps, StreamSet * Prefix)
: PabloKernel(ts, scanName("BlockPrefixMaps", numStates, codeBits), {Binding{"Maps", Maps}}, {Binding{"Prefix", Prefix}})
, mStates(numStates), mBits(codeBits) {
    //  (The Advances of a step reach back d positions, d = 1, 2, ... BW/2: less
    //  than a block in all; what they bring from the previous block is masked.)
    addAttribute(LocalCarries(0));
}

//  Step d of the prefix: at the positions d or more after the block's first,
//  the map there composed after the map d positions before (whose states
//  after are the states before the later one's first position).
void BlockPrefixMaps::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    const unsigned BW = codegen::BlockSize;
    const unsigned s = mStates, w = mBits;
    std::vector<PabloAST *> A = getInputStreamSet("Maps");
    //  The block's first position, and the first d positions.
    PabloAST * first = pb.createRepeat(BW, pb.getInteger(1, BW));
    for (unsigned d = 1; d < BW; d *= 2) {
        std::vector<PabloAST *> E(s * w);
        for (unsigned i = 0; i < s * w; i++) E[i] = pb.createAdvance(A[i], d);
        //  eq[i][t]: the earlier map takes state i to state t.
        std::vector<PabloAST *> C(s * w);
        for (unsigned i = 0; i < s; i++) {
            std::vector<PabloAST *> acc(w, pb.createZeroes());
            for (unsigned t = 0; t < s; t++) {
                PabloAST * eq = nullptr;
                for (unsigned k = 0; k < w; k++) {
                    PabloAST * const bit = E[i * w + k];
                    PabloAST * const lit = ((t >> k) & 1) ? bit : pb.createNot(bit);
                    eq = eq ? pb.createAnd(eq, lit) : lit;
                }
                for (unsigned k = 0; k < w; k++) acc[k] = pb.createOr(acc[k], pb.createAnd(eq, A[t * w + k]));
            }
            for (unsigned k = 0; k < w; k++) C[i * w + k] = acc[k];
        }
        PabloAST * const later = pb.createNot(first);
        for (unsigned i = 0; i < s * w; i++) A[i] = pb.createSel(later, C[i], A[i]);
        if (2 * d < BW) first = pb.createOr(first, pb.createAdvance(first, d));
    }
    writeOutputStreamSet("Prefix", A);
}

BlockEntryScan::BlockEntryScan(LLVMTypeSystemInterface & ts, unsigned numStates, unsigned codeBits, StreamSet * Prefix, StreamSet * StateAfter)
: BlockOrientedKernel(ts, scanName("BlockEntryScan", numStates, codeBits), {Binding{"Prefix", Prefix}}, {Binding{"StateAfter", StateAfter}},
                      {}, {}, {InternalScalar{ts.getInt32Ty(), "entry"}})
, mStates(numStates), mBits(codeBits) {}

//  The state after each position: the prefix maps of the state before the
//  block, then the state after its last position, for the next block.
void BlockEntryScan::generateDoBlockMethod(KernelBuilder & b) {
    const unsigned BW = b.getBitBlockWidth();
    Value * const entry = b.getScalarField("entry");
    Type * const intTy = b.getIntNTy(BW);
    Value * next = b.getInt32(0);
    for (unsigned k = 0; k < mBits; k++) {
        Value * const index = b.CreateAdd(b.CreateMul(entry, b.getInt32(mBits)), b.getInt32(k));
        Value * const v = b.loadInputStreamBlock("Prefix", index);
        b.storeOutputStreamBlock("StateAfter", b.getInt32(k), v);
        Value * const top = b.CreateTrunc(b.CreateLShr(b.CreateBitCast(v, intTy), BW - 1), b.getInt32Ty());
        next = b.CreateOr(next, b.CreateShl(top, k));
    }
    //  (A code that is not a state's is not given: as state 0.)
    next = b.CreateSelect(b.CreateICmpULT(next, b.getInt32(mStates)), next, b.getInt32(0));
    b.setScalarField("entry", next);
}

}
