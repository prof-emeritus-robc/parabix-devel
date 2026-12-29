/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <idisa/idisa_sse_builder.h>

#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/IntrinsicsX86.h>
#include <llvm/IR/Module.h>
#include <sstream>

#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
#define getOrInsertDeclaration getDeclaration
#endif

using namespace llvm;

namespace IDISA {

std::string IDISA_SSE_Builder::getBuilderUniqueName() {
    std::stringstream uname;
    uname << "SSE2";
    if (mBitBlockWidth != SSE_width) {
        uname << "_" << mBitBlockWidth;
    }
    if (IDISA::IDISA_Experiment != "") {
        uname << IDISA::IDISA_Experiment;
    }
    return uname.str();
}

std::string IDISA_SSE2_Builder::getBuilderUniqueName() {
    std::stringstream uname;
    uname << "SSE2";
    if (mBitBlockWidth != SSE_width) {
        uname << "_" << mBitBlockWidth;
    }
    if (IDISA::IDISA_Experiment != "") {
        uname << IDISA::IDISA_Experiment;
    }
    return uname.str();
}

std::string IDISA_SSSE3_Builder::getBuilderUniqueName() {
    std::stringstream uname;
    uname << "SSSE3";
    if (mBitBlockWidth != SSE_width) {
        uname << "_" << mBitBlockWidth;
    }
    if (IDISA::IDISA_Experiment != "") {
        uname << IDISA::IDISA_Experiment;
    }
    return uname.str();
}

Value * IDISA_SSE_Builder::hsimd_signmask(const unsigned fw, Value * a) {
    // Produces wrong result on AVX2 with fw = 16
    // const unsigned SSE_blocks = getVectorBitWidth(a)/SSE_width;
    // if (SSE_blocks > 1) {
    //     Value * a_lo = CreateHalfVectorLow(a);
    //     Value * a_hi = CreateHalfVectorHigh(a);
    //     if ((fw == 8 * SSE_blocks) || (fw >= 32 * SSE_blocks)) {
    //         return IDISA_SSE_Builder::hsimd_signmask(fw/2, IDISA_SSE_Builder::hsimd_packh(fw, a_hi, a_lo));
    //     }
    //     unsigned maskWidth = getVectorBitWidth(a)/fw;
    //     Type * maskTy = getIntNTy(maskWidth);
    //     Value * mask_lo = CreateZExtOrTrunc(hsimd_signmask(fw, a_lo), maskTy);
    //     Value * mask_hi = CreateZExtOrTrunc(hsimd_signmask(fw, a_hi), maskTy);
    //     return CreateOr(CreateShl(mask_hi, maskWidth/2), mask_lo);
    // }
    // SSE special cases using Intrinsic::x86_sse_movmsk_ps (fw=32 only)
    if ((getVectorBitWidth(a) == SSE_width) && (fw == 32)) {
        Function * signmask_f32func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_sse_movmsk_ps);
        Type * bitBlock_f32type = FixedVectorType::get(getFloatTy(), SSE_width/32);
        Value * a_as_ps = CreateBitCast(a, bitBlock_f32type);
        return CreateCall(signmask_f32func->getFunctionType(), signmask_f32func, a_as_ps);
    }
    // Otherwise use default logic.
    return IDISA_Builder::hsimd_signmask(fw, a);
}

Value * IDISA_SSE_Builder::mvmd_compress(unsigned fw, Value * a, Value * selector) {
    if (LLVM_LIKELY(getVectorBitWidth(a) == SSE_width)) {
        if (fw == 64) {
            Constant * keep[2] = {ConstantInt::get(getInt64Ty(), 1), ConstantInt::get(getInt64Ty(), 3)};
            Constant * keep_mask = ConstantVector::get({keep, 2});
            Constant * shift[2] = {ConstantInt::get(getInt64Ty(), 2), ConstantInt::get(getInt64Ty(), 0)};
            Constant * shifted_mask = ConstantVector::get({shift, 2});
            Value * a_srli1 = mvmd_srli(64, a, 1);
            Value * bdcst = simd_fill(64, CreateZExt(selector, getInt64Ty()));
            Value * kept = simd_and(simd_eq(64, simd_and(keep_mask, bdcst), keep_mask), a);
            Value * shifted = simd_and(a_srli1, simd_eq(64, shifted_mask, bdcst));
            return simd_or(kept, shifted);
        }
        else if (fw == 32) {
            Value * bdcst = simd_fill(32, CreateZExtOrTrunc(selector, getInt32Ty()));
            Constant * fieldBit[4] =
            {ConstantInt::get(getInt32Ty(), 1), ConstantInt::get(getInt32Ty(), 2),
                ConstantInt::get(getInt32Ty(), 4), ConstantInt::get(getInt32Ty(), 8)};
            Constant * fieldMask = ConstantVector::get({fieldBit, 4});
            Value * a_selected = simd_and(simd_eq(32, fieldMask, simd_and(fieldMask, bdcst)), a);
            Constant * rotateInwards[4] =
            {ConstantInt::get(getInt32Ty(), 1), ConstantInt::get(getInt32Ty(), 0),
                ConstantInt::get(getInt32Ty(), 3), ConstantInt::get(getInt32Ty(), 2)};
            Constant * rotateVector = ConstantVector::get({rotateInwards, 4});
            Value * rotated = CreateShuffleVector(fwCast(32, a_selected), UndefValue::get(fwVectorType(fw)), rotateVector);
            Constant * rotate_bit[2] = {ConstantInt::get(getInt64Ty(), 2), ConstantInt::get(getInt64Ty(), 4)};
            Constant * rotate_mask = ConstantVector::get({rotate_bit, 2});
            Value * rotateControl = simd_eq(64, fwCast(64, simd_and(bdcst, rotate_mask)), allZeroes());
            Value * centralResult = simd_if(1, rotateControl, rotated, a_selected);
            Value * delete_marks_lo = CreateAnd(CreateZExtOrTrunc(CreateNot(selector), getInt32Ty()), getInt32(3));
            Value * delCount_lo = CreateSub(delete_marks_lo, CreateLShr(delete_marks_lo, 1));
            return mvmd_srl(32, centralResult, delCount_lo);
        }
    }
    return IDISA_Builder::mvmd_compress(fw, a, selector);
}


Value * IDISA_SSE2_Builder::hsimd_packh(unsigned fw, Value * a, Value * b) {
    if ((fw == 16) && (getVectorBitWidth(a) == SSE_width)) {
        Function * packuswb_func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_sse2_packuswb_128);
        return CreateCall(packuswb_func->getFunctionType(), packuswb_func, {simd_srli(16, a, 8), simd_srli(16, b, 8)});
    }
    // Otherwise use default logic.
    return IDISA_SSE_Builder::hsimd_packh(fw, a, b);
}

Value * IDISA_SSE2_Builder::hsimd_packl(unsigned fw, Value * a, Value * b) {
    if ((fw == 16) && (getVectorBitWidth(a) == SSE_width)) {
        Value * mask = simd_lomask(16);
        return hsimd_packus(fw, fwCast(16, simd_and(a, mask)), fwCast(16, simd_and(b, mask)));
    }
    // Otherwise use default logic.
    return IDISA_SSE_Builder::hsimd_packl(fw, a, b);
}

Value * IDISA_SSE2_Builder::hsimd_packus(unsigned fw, Value * a, Value * b) {
    if ((fw == 16) && (getVectorBitWidth(a) == SSE_width)) {
        Function * packuswb_func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_sse2_packuswb_128);
        return CreateCall(packuswb_func->getFunctionType(), packuswb_func, {fwCast(16, a), fwCast(16, b)});
    }
    // Otherwise use default logic.
    return IDISA_SSE_Builder::hsimd_packus(fw, a, b);
}

Value * IDISA_SSE2_Builder::hsimd_signmask(unsigned fw, Value * a) {
    // SSE2 special case using Intrinsic::x86_sse2_movmsk_pd (fw=32 only)
    if (getVectorBitWidth(a) == SSE_width) {
        if (fw == 64) {
            Function * signmask_f64func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_sse2_movmsk_pd);
            Type * bitBlock_f64type = FixedVectorType::get(getDoubleTy(), SSE_width/64);
            Value * a_as_pd = CreateBitCast(a, bitBlock_f64type);
            return CreateCall(signmask_f64func->getFunctionType(), signmask_f64func, a_as_pd);
        }
        if (fw == 8) {
            Function * pmovmskb_func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_sse2_pmovmskb_128);
            return CreateCall(pmovmskb_func->getFunctionType(), pmovmskb_func, fwCast(8, a));
        }
    }
    // Otherwise use default SSE logic.
    return IDISA_SSE_Builder::hsimd_signmask(fw, a);
}

Value * IDISA_SSE2_Builder::mvmd_shuffle(unsigned fw, Value * a, Value * index_vector, ShuffleMode mode) {
    if ((getVectorBitWidth(a) == SSE_width) && (fw == 64) && (mode == ShuffleMode::TruncateIndex)) {
        // First create a vector with exchanged values of the 2 fields.
        Constant * idx[2] = {ConstantInt::get(getInt32Ty(), 1), ConstantInt::get(getInt32Ty(), 0)};
        Value * exchanged = CreateShuffleVector(a, UndefValue::get(fwVectorType(fw)), ConstantVector::get({idx, 2}));
        // bits that change if the value in a needs to be exchanged.
        Value * changed = simd_xor(a, exchanged);
        // Now create a mask to select between original and exchanged values.
        Constant * xchg[2] = {ConstantInt::get(getInt64Ty(), 1), ConstantInt::get(getInt64Ty(), 0)};
        Value * xchg_vec = ConstantVector::get({xchg, 2});
        Constant * oneSplat = getSplat(2, ConstantInt::get(getInt64Ty(), 1));
        Value * exchange_mask = simd_eq(fw, simd_and(index_vector, oneSplat), xchg_vec);
        Value * rslt = simd_xor(simd_and(changed, exchange_mask), a);
        return rslt;
    }
    return IDISA_Builder::mvmd_shuffle(fw, a, index_vector, mode);
}
    
std::vector<Value *> IDISA_SSE2_Builder::simd_pext(unsigned fw, std::vector<Value *> v, Value * extract_mask, unsigned maskUses) {
    if ((getVectorBitWidth(v[0]) == SSE_width) && (fw > 8)) {
        std::vector<Value *> w = v;
        w.push_back(extract_mask); // Compress the masks as well.
        w = simd_pext(fw/2, w, extract_mask);
        Value * compressed_masks = simd_select_lo(fw, w.back());
        Value * multiplier = simd_add(fw, compressed_masks, simd_fill(fw, getIntN(fw, 1)));
        std::vector<Value *> c(v.size());
        for (unsigned i = 0; i < v.size(); i++) {
            c[i] = simd_or(simd_mult(fw, multiplier, simd_srli(fw, w[i], fw/2)), simd_select_lo(fw, w[i]));
        }
        return c;
    }
    return IDISA_SSE_Builder::simd_pext(fw, v, extract_mask, maskUses);
}

//  Bit reversal on x86.  The bits within each byte are reversed by GFNI where
//  IDISA has the feature: vgf2p8affineqb with the matrix 0x8040201008040201
//  (bit i of each result byte is the parity of x AND byte 7 - i of the matrix,
//  that is, bit 7 - i of x), one instruction, in the widths the builder's
//  instruction set has (128 bits with SSE, 256 with AVX, 512 with AVX-512F).
//  Otherwise, with pshufb, by LLVM's bitreverse of bytes, which LLVM lowers to
//  two PSHUFB lookups of nibbles (or to GFNI itself, for a vector wider than
//  the builder's).  Wider fields then reverse their bytes by a constant shuffle
//  (IDISA_Builder::simd_bitreverse), which LLVM lowers to PSHUFB, VPERMQ or,
//  with AVX512-VBMI, VPERMB.
Value * IDISA_SSE2_Builder::x86_simd_bitreverse(unsigned fw, Value * a, bool pshufb) {
    if (fw == 8) {
        const unsigned width = getVectorBitWidth(a);
        const bool gfni = hasFeature(Feature::GFNI);
        if (gfni) {
            Intrinsic::ID id = Intrinsic::not_intrinsic;
            if (width == 128) {
                id = Intrinsic::x86_vgf2p8affineqb_128;
            } else if ((width == 256) && (mNativeBitBlockWidth >= 256)) {
                id = Intrinsic::x86_vgf2p8affineqb_256;
            } else if ((width == 512) && (mNativeBitBlockWidth >= 512)) {
                id = Intrinsic::x86_vgf2p8affineqb_512;
            }
            if (id != Intrinsic::not_intrinsic) {
                Value * const matrix = fwCast(8, getSplat(width / 64, getInt64(0x8040201008040201ULL)));
                Function * const f = Intrinsic::getOrInsertDeclaration(getModule(), id);
                return CreateCall(f->getFunctionType(), f, {fwCast(8, a), matrix, getInt8(0)});
            }
        }
        if (pshufb || gfni) {
            Value * const a8 = fwCast(8, a);
            Function * const f = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::bitreverse, a8->getType());
            return CreateCall(f->getFunctionType(), f, a8);
        }
    }
    return IDISA_Builder::simd_bitreverse(fw, a);
}

Value * IDISA_SSE2_Builder::simd_bitreverse(unsigned fw, Value * a) {
    return x86_simd_bitreverse(fw, a, false);
}

Value * IDISA_SSSE3_Builder::simd_bitreverse(unsigned fw, Value * a) {
    return x86_simd_bitreverse(fw, a, true);
}

Value * IDISA_SSSE3_Builder::esimd_mergeh(unsigned fw, Value * a, Value * b) {
    if ((getVectorBitWidth(a) == SSE_width) && ((fw == 1) || (fw == 2))) {
        Constant * interleave_table = bit_interleave_byteshuffle_table(fw);
        // Merge the bytes.
        Value * byte_merge = esimd_mergeh(8, a, b);
        Value * low_bits = mvmd_shuffle(8, interleave_table, fwCast(8, simd_and(byte_merge, simd_lomask(8))));
        Value * high_bits = simd_slli(16, mvmd_shuffle(8, interleave_table, fwCast(8, simd_srli(8, byte_merge, 4))), fw);
        // For each 16-bit field, interleave the low bits of the two bytes.
        low_bits = simd_or(simd_select_lo(16, low_bits), simd_srli(16, low_bits, 8-fw));
        // For each 16-bit field, interleave the high bits of the two bytes.
        high_bits = simd_or(simd_select_hi(16, high_bits), simd_slli(16, high_bits, 8-fw));
        return simd_or(low_bits, high_bits);
    }
    // Otherwise use default SSE logic.
    return IDISA_SSE2_Builder::esimd_mergeh(fw, a, b);
}

Value * IDISA_SSSE3_Builder::esimd_mergel(unsigned fw, Value * a, Value * b) {
    if ((getVectorBitWidth(a) == SSE_width) && ((fw == 1) || (fw == 2))) {
        Constant * interleave_table = bit_interleave_byteshuffle_table(fw);
        // Merge the bytes.
        Value * byte_merge = esimd_mergel(8, a, b);
        Value * low_bits = mvmd_shuffle(8, interleave_table, fwCast(8, simd_and(byte_merge, simd_lomask(8))));
        Value * high_bits = simd_slli(16, mvmd_shuffle(8, interleave_table, fwCast(8, simd_srli(8, byte_merge, 4))), fw);
        // For each 16-bit field, interleave the low bits of the two bytes.
        low_bits = simd_or(simd_select_lo(16, low_bits), simd_srli(16, low_bits, 8-fw));
        // For each 16-bit field, interleave the high bits of the two bytes.
        high_bits = simd_or(simd_select_hi(16, high_bits), simd_slli(16, high_bits, 8-fw));
        return simd_or(low_bits, high_bits);
    }
    // Otherwise use default SSE2 logic.
    return IDISA_SSE2_Builder::esimd_mergel(fw, a, b);
}

Value * IDISA_SSE_Builder::shuffleBytes(Value * data_table, Value * index_vector, ShuffleMode mode) {
    constexpr unsigned fieldCount = SSE_width / 8;
    assert (getVectorBitWidth(data_table) == SSE_width);
    Function * shuf8Func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_ssse3_pshuf_b_128);
    // Default for SSSE3 is ShuffleMode::ZeroOnHighBit
    if (mode == ShuffleMode::TruncateIndex) {
        index_vector = simd_and(index_vector, getSplat(fieldCount, getInt8(fieldCount - 1)));
    } else if (mode == ShuffleMode::ZeroOnIndexOver) {
        // PSHUFB selects zero where the high bit of the index is set.
        index_vector = simd_or(index_vector, simd_ugt(8, index_vector, getSplat(fieldCount, getInt8(fieldCount - 1))));
    }
    return CreateCall(shuf8Func->getFunctionType(), shuf8Func, {fwCast(8, data_table), fwCast(8, index_vector)});
}

Value * IDISA_SSSE3_Builder::mvmd_shuffle(unsigned fw, Value * data_table, Value * index_vector, ShuffleMode mode) {
    if ((getVectorBitWidth(data_table) == SSE_width) && (fw == 8)) {
        return shuffleBytes(data_table, index_vector, mode);
    }
    return IDISA_Builder::mvmd_shuffle(fw, data_table, index_vector, mode);
}

Value * IDISA_SSSE3_Builder::mvmd_compress(unsigned fw, Value * a, Value * select_mask) {
    //if (getVectorBitWidth(a) == SSE_width) {
        // simd_pext

    //}
    return IDISA_SSE2_Builder::mvmd_compress(fw, a, select_mask);
}

Value * IDISA_SSSE3_Builder::mvmd_expand(unsigned fw, Value * a, Value * select_mask)  {
    //if (getVectorBitWidth(a) == SSE_width) {
        // simd_pdep
    //}
    return IDISA_SSE2_Builder::mvmd_expand(fw, a, select_mask);
}

}
