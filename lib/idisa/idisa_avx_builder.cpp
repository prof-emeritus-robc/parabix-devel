/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <idisa/idisa_avx_builder.h>
#include <util/bit_math.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/IntrinsicsX86.h>
#include <sstream>
#include <llvm/TargetParser/Host.h>
using util::floor_log2;

#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
#define getOrInsertDeclaration getDeclaration
#endif

#define ADD_IF_FOUND(Flag, Value) if (features.lookup(Value)) featureSet.set((size_t)Feature::Flag)

using namespace llvm;

namespace IDISA {

std::string IDISA_AVX_Builder::getBuilderUniqueName() {
    std::stringstream uname;
    uname << "AVX";
    if (mBitBlockWidth != AVX_width) {
        uname << "_" << mBitBlockWidth;
    }
    if (IDISA::IDISA_Experiment != "") {
        uname << IDISA::IDISA_Experiment;
    }
    return uname.str();
}

Value * IDISA_AVX_Builder::hsimd_signmask(unsigned fw, Value * a) {
    // AVX2 special cases
    if (getVectorBitWidth(a) == AVX_width) {
        if (fw == 64) {
            Function * signmask_f64func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx_movmsk_pd_256);
            Type * bitBlock_f64type = FixedVectorType::get(getDoubleTy(), AVX_width / 64);
            Value * a_as_pd = CreateBitCast(a, bitBlock_f64type);
            return CreateCall(signmask_f64func->getFunctionType(), signmask_f64func, a_as_pd);
        } else if (fw == 32) {
            Function * signmask_f32func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx_movmsk_ps_256);
            Type * bitBlock_f32type = FixedVectorType::get(getFloatTy(), AVX_width / 32);
            Value * a_as_ps = CreateBitCast(a, bitBlock_f32type);
            return CreateCall(signmask_f32func->getFunctionType(), signmask_f32func, a_as_ps);
        }
    }
    // Otherwise use default SSE2 logic.
    return IDISA_SSE2_Builder::hsimd_signmask(fw, a);
}

Value * IDISA_AVX_Builder::CreateZeroHiBitsFrom(Value * bits, Value * pos, const Twine Name) {
    if (hasFeature(Feature::AVX_BMI)) {
        Type * const Ty = bits->getType();
        if (Ty == getInt64Ty()) {
            Function * bzhi_64 = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_bmi_bzhi_64);
            return CreateCall(bzhi_64->getFunctionType(), bzhi_64, {bits, pos}, Name);
        }
        if (Ty == getInt32Ty()) {
            Function * bzhi_32 = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_bmi_bzhi_32);
            return CreateCall(bzhi_32->getFunctionType(), bzhi_32, {bits, pos}, Name);
        }
    }
    return CBuilder::CreateZeroHiBitsFrom(bits, pos, Name);
}

// The BMI2 PEXT and PDEP of 32- or 64-bit integers: llvm.x86.bmi.pext/pdep up
// to LLVM 22; LLVM 23 removed those for the generic llvm.pext and llvm.pdep,
// which select PEXT and PDEP when the target has BMI2.
static Function * bmiPext(Module * m, unsigned width) {
#if LLVM_VERSION_INTEGER >= LLVM_VERSION_CODE(23, 0, 0)
    return Intrinsic::getOrInsertDeclaration(m, Intrinsic::pext, {IntegerType::get(m->getContext(), width)});
#else
    return Intrinsic::getOrInsertDeclaration(m, (width == 64) ? Intrinsic::x86_bmi_pext_64 : Intrinsic::x86_bmi_pext_32);
#endif
}

static Function * bmiPdep(Module * m, unsigned width) {
#if LLVM_VERSION_INTEGER >= LLVM_VERSION_CODE(23, 0, 0)
    return Intrinsic::getOrInsertDeclaration(m, Intrinsic::pdep, {IntegerType::get(m->getContext(), width)});
#else
    return Intrinsic::getOrInsertDeclaration(m, (width == 64) ? Intrinsic::x86_bmi_pdep_64 : Intrinsic::x86_bmi_pdep_32);
#endif
}

Value * IDISA_AVX_Builder::CreatePextract(Value * bits, Value * mask, const Twine Name) {
    if (hasFeature(Feature::AVX_BMI2)) {
        Type * Ty = bits->getType();
        unsigned width = Ty->getPrimitiveSizeInBits();
        if (width == 64) {
            Function * pext64 = bmiPext(getModule(), 64);
            return CreateCall(pext64->getFunctionType(), pext64, {bits, mask}, Name);
        }
        if (width <= 32) {
            Function * pext32 = bmiPext(getModule(), 32);
            if (width < 32) {
                assert (bits->getType()->getIntegerBitWidth() <= 32);
                bits = CreateZExt(bits, getInt32Ty());
                assert (mask->getType()->getIntegerBitWidth() <= 32);
                mask = CreateZExt(mask, getInt32Ty());
            }
            Value * r = CreateCall(pext32->getFunctionType(), pext32, {bits, mask}, Name);
            if (width == 32) return r;
            return CreateTrunc(r, bits->getType());
        }
    }
    return IDISA_Builder::CreatePextract(bits, mask, Name);
}

Value * IDISA_AVX_Builder::CreatePdeposit(Value * bits, Value * mask, const Twine Name) {
    if (hasFeature(Feature::AVX_BMI2)) {
        Type * Ty = bits->getType();
        unsigned width = Ty->getPrimitiveSizeInBits();
        if (width == 64) {
            Function * pdep64 = bmiPdep(getModule(), 64);
            return CreateCall(pdep64->getFunctionType(), pdep64, {bits, mask}, Name);
        }
        if (width <= 32) {
            Function * pdep32 = bmiPdep(getModule(), 32);
            if (width < 32) {
                assert (bits->getType()->getIntegerBitWidth() <= 32);
                bits = CreateZExt(bits, getInt32Ty());
                assert (mask->getType()->getIntegerBitWidth() <= 32);
                mask = CreateZExt(mask, getInt32Ty());
            }
            Value * r = CreateCall(pdep32->getFunctionType(), pdep32, {bits, mask}, Name);
            if (width == 32) return r;
            return CreateTrunc(r, bits->getType());
        }
    }
    return IDISA_Builder::CreatePdeposit(bits, mask, Name);
}

// (AVX implies SSSE3: see IDISA_SSE2_Builder::x86_simd_bitreverse.)
Value * IDISA_AVX_Builder::simd_bitreverse(unsigned fw, Value * a) {
    return x86_simd_bitreverse(fw, a, true);
}

std::string IDISA_AVX2_Builder::getBuilderUniqueName() {
    return (mBitBlockWidth != AVX_width ? "AVX2_" + std::to_string(mBitBlockWidth) : "AVX2") + IDISA::IDISA_Experiment;
}

Value * IDISA_AVX2_Builder::hsimd_packh(unsigned fw, Value * a, Value * b) {
    if (getVectorBitWidth(a) == AVX_width) {
        if ((fw > 8) && (fw <= 64)) {
            Value * aVec = fwCast(fw / 2, a);
            Value * bVec = fwCast(fw / 2, b);
            const auto field_count = 2 * AVX_width / fw;
            SmallVector<Constant *, 32> Idxs(field_count);
            const auto H = (field_count / 2);
            const auto Q = (field_count / 4);
            for (unsigned i = 0; i < Q; i++) {
                Idxs[i] = getInt32(2 * i);
                Idxs[i + Q] = getInt32((2 * i) + 1);
                Idxs[i + H] = getInt32((2 * i) + H);
                Idxs[i + H + Q] = getInt32((2 * i) + 1 + H);
            }
            Constant * const IdxVec = ConstantVector::get(Idxs);
            Value * shufa = CreateShuffleVector(aVec, aVec, IdxVec);
            Value * shufb = CreateShuffleVector(bVec, bVec, IdxVec);
            return hsimd_packh(AVX_width / 2, shufa, shufb);
        }
    }
    return IDISA_SSE2_Builder::hsimd_packh(fw, a, b);
}

Value * IDISA_AVX2_Builder::hsimd_packl(unsigned fw, Value * a, Value * b) {
    if (getVectorBitWidth(a) == AVX_width) {
        if ((fw > 8) && (fw <= 64)) {
            Value * aVec = fwCast(fw / 2, a);
            Value * bVec = fwCast(fw / 2, b);
            const auto field_count = 2 * AVX_width / fw;
            SmallVector<Constant *, 16> Idxs(field_count);
            const auto H = (field_count / 2);
            const auto Q = (field_count / 4);
            for (unsigned i = 0; i < Q; i++) {
                Idxs[i] = getInt32(2 * i);
                Idxs[i + Q] = getInt32((2 * i) + 1);
                Idxs[i + H] = getInt32((2 * i) + H);
                Idxs[i + H + Q] = getInt32((2 * i) + H + 1);
            }
            Constant * const IdxVec = ConstantVector::get(Idxs);
            Value * shufa = CreateShuffleVector(aVec, aVec, IdxVec);
            Value * shufb = CreateShuffleVector(bVec, bVec, IdxVec);
            return hsimd_packl(AVX_width / 2, shufa, shufb);
        }
    }
    // Otherwise use default SSE logic.
    return IDISA_SSE2_Builder::hsimd_packl(fw, a, b);
}

Value * IDISA_AVX2_Builder::esimd_mergeh(unsigned fw, Value * a, Value * b) {
    if (getVectorBitWidth(a) == mNativeBitBlockWidth) {
        if ((fw == 1) || (fw == 2)) {
            // Bit interleave using shuffle.
            Function * shufFn = Intrinsic::getOrInsertDeclaration(getModule(),  Intrinsic::x86_avx2_pshuf_b);
            // Make a shuffle table that translates the lower 4 bits of each byte in
            // order to spread out the bits: xxxxdcba => .d.c.b.a
            // We use two copies of the table for the AVX2 _mm256_shuffle_epi8
            Constant * interleave_table = bit_interleave_byteshuffle_table(fw);
            // Merge the bytes.
            Value * byte_merge = esimd_mergeh(8, a, b);
            Value * low_bits = CreateCall(shufFn->getFunctionType(), shufFn, {interleave_table,  fwCast(8, simd_select_lo(8, byte_merge))});
            Value * high_bits = simd_slli(16, CreateCall(shufFn->getFunctionType(), shufFn, {interleave_table, fwCast(8, simd_srli(8, byte_merge, 4))}), fw);
            // For each 16-bit field, interleave the low bits of the two bytes.
            low_bits = simd_or(simd_select_lo(16, low_bits), simd_srli(16, low_bits, 8-fw));
            // For each 16-bit field, interleave the high bits of the two bytes.
            high_bits = simd_or(simd_select_hi(16, high_bits), simd_slli(16, high_bits, 8-fw));
            return simd_or(low_bits, high_bits);
        }
    }
    // Otherwise use default SSE logic.
    return IDISA_SSE2_Builder::esimd_mergeh(fw, a, b);
}

Value * IDISA_AVX2_Builder::esimd_mergel(unsigned fw, Value * a, Value * b) {
    if (getVectorBitWidth(a) == mNativeBitBlockWidth) {
        if ((fw == 1) || (fw == 2)) {
            // Bit interleave using shuffle.
            Function * shufFn = Intrinsic::getOrInsertDeclaration(getModule(),  Intrinsic::x86_avx2_pshuf_b);
            // Make a shuffle table that translates the lower 4 bits of each byte in
            // order to spread out the bits: xxxxdcba => .d.c.b.a
            // We use two copies of the table for the AVX2 _mm256_shuffle_epi8
            Constant * interleave_table = bit_interleave_byteshuffle_table(fw);
            // Merge the bytes.
            Value * byte_merge = esimd_mergel(8, a, b);
            Value * low_bits = CreateCall(shufFn->getFunctionType(), shufFn, {interleave_table,  fwCast(8, simd_select_lo(8, byte_merge))});
            Value * high_bits = simd_slli(16, CreateCall(shufFn->getFunctionType(), shufFn, {interleave_table, fwCast(8, simd_srli(8, byte_merge, 4))}), fw);
            // For each 16-bit field, interleave the low bits of the two bytes.
            low_bits = simd_or(simd_select_lo(16, low_bits), simd_srli(16, low_bits, 8-fw));
            // For each 16-bit field, interleave the high bits of the two bytes.
            high_bits = simd_or(simd_select_hi(16, high_bits), simd_slli(16, high_bits, 8-fw));
            return simd_or(low_bits, high_bits);
        }
    }
    // Otherwise use default SSE logic.
    return IDISA_SSE_Builder::esimd_mergel(fw, a, b);
}

Value * IDISA_AVX2_Builder::hsimd_packl_in_lanes(unsigned lanes, unsigned fw, Value * a, Value * b) {
    if ((fw == 16)  && (lanes == 2)) {
        Function * vpackuswbfunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx2_packuswb);
        Value * a_low = fwCast(16, simd_and(a, simd_lomask(fw)));
        Value * b_low = fwCast(16, simd_and(b, simd_lomask(fw)));
        return CreateCall(vpackuswbfunc->getFunctionType(), vpackuswbfunc, {a_low, b_low});
    }
    // Otherwise use default SSE logic.
    return IDISA_SSE_Builder::hsimd_packl_in_lanes(lanes, fw, a, b);
}

Value * IDISA_AVX2_Builder::hsimd_packh_in_lanes(unsigned lanes, unsigned fw, Value * a, Value * b) {
    if ((fw == 16)  && (lanes == 2)) {
        Function * vpackuswbfunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx2_packuswb);
        Value * a_low = simd_srli(fw, a, fw/2);
        Value * b_low = simd_srli(fw, b, fw/2);
        return CreateCall(vpackuswbfunc->getFunctionType(), vpackuswbfunc, {a_low, b_low});
    }
    // Otherwise use default SSE logic.
    return IDISA_SSE_Builder::hsimd_packh_in_lanes(lanes, fw, a, b);
}


Value * IDISA_AVX2_Builder::hsimd_packus(unsigned fw, Value * a, Value * b) {
    if (((fw == 32) || (fw == 16)) && (getVectorBitWidth(a) == AVX_width)) {
        Function * pack_func = Intrinsic::getOrInsertDeclaration(getModule(), fw == 16 ? Intrinsic::x86_avx2_packuswb : Intrinsic::x86_avx2_packusdw);
        Value * packed = fwCast(64, CreateCall(pack_func->getFunctionType(), pack_func, {fwCast(fw, a), fwCast(fw, b)}));
        auto field_count = AVX_width/64;
        SmallVector<Constant *, 4> Idxs(field_count);
        for (unsigned int i = 0; i < field_count/2; i++) {
            Idxs[i] = getInt32(2*i);
            Idxs[i + field_count/2] = getInt32(2*i + 1);
        }
        Constant * shuffleMask = ConstantVector::get(Idxs);
        return CreateShuffleVector(packed, UndefValue::get(fwVectorType(64)), shuffleMask);
    }
    // Otherwise use default logic.
    return IDISA_Builder::hsimd_packus(fw, a, b);
}

Value * IDISA_AVX2_Builder::hsimd_packss(unsigned fw, Value * a, Value * b) {
    if (((fw == 32) || (fw == 16)) && (getVectorBitWidth(a) == AVX_width)) {
        Function * pack_func = Intrinsic::getOrInsertDeclaration(getModule(), fw == 16 ? Intrinsic::x86_avx2_packsswb : Intrinsic::x86_avx2_packssdw);
        Value * packed = fwCast(64, CreateCall(pack_func->getFunctionType(), pack_func, {fwCast(fw, a), fwCast(fw, b)}));
        auto field_count = AVX_width/64;
        SmallVector<Constant *, 4> Idxs(field_count);
        for (unsigned int i = 0; i < field_count/2; i++) {
            Idxs[i] = getInt32(2*i);
            Idxs[i + field_count/2] = getInt32(2*i + 1);
        }
        Constant * shuffleMask = ConstantVector::get(Idxs);
        return CreateShuffleVector(packed, UndefValue::get(fwVectorType(64)), shuffleMask);
    }
    // Otherwise use default logic.
    return IDISA_Builder::hsimd_packss(fw, a, b);
}

std::pair<Value *, Value *> IDISA_AVX2_Builder::bitblock_add_with_carry(Value * e1, Value * e2, Value * carryin) {
    // using LONG_ADD
    if (getVectorBitWidth(e1) == AVX_width) {
        Type * carryTy = carryin->getType();
        if (carryTy == mBitBlockType) {
            carryin = mvmd_extract(32, carryin, 0);
        } else if (carryTy->getIntegerBitWidth() < 32) {
            assert (carryTy->isIntegerTy());
            carryin = CreateZExt(carryin, getInt32Ty());
        }
        Value * carrygen = simd_and(e1, e2);
        Value * carryprop = simd_or(e1, e2);
        Value * digitsum = simd_add(64, e1, e2);
        Value * digitcarry = simd_or(carrygen, simd_and(carryprop, CreateNot(digitsum)));
        Value * carryMask = hsimd_signmask(64, digitcarry);
        Value * carryMask2 = CreateOr(CreateAdd(carryMask, carryMask), carryin);
        Value * bubble = simd_eq(64, digitsum, allOnes());
        Value * bubbleMask = hsimd_signmask(64, bubble);
        Value * incrementMask = CreateXor(CreateAdd(bubbleMask, carryMask2), bubbleMask);
        Value * increments = esimd_bitspread(AVX_width, 64, CreateTrunc(incrementMask, getIntNTy(4)));
        Value * sum = simd_add(64, digitsum, increments);
        Value * carry_out = CreateLShr(incrementMask, AVX_width / 64);
        assert (carry_out->getType()->getIntegerBitWidth() == 32);
        if (carryTy == e1->getType()) {
            carry_out = CreateZExtOrTrunc(carry_out, mBitBlockType->getElementType());
            carry_out = CreateInsertElement(ConstantVector::getNullValue(e1->getType()), carry_out, getInt32(0));
        } else if (carryTy != carry_out->getType()) {
            carry_out = CreateZExtOrTrunc(carry_out, carryTy);
        }
        return std::pair<Value *, Value *>{carry_out, bitCast(sum)};
    }
    return IDISA_Builder::bitblock_add_with_carry(e1, e2, carryin);
}

std::pair<Value *, Value *> IDISA_AVX2_Builder::bitblock_advance(Value * a, Value * shiftin, unsigned shift) {
    if (getVectorBitWidth(a) == AVX_width) {
        if (shiftin->getType() == getInt8Ty() && shift == 1) {
            const uint32_t fw = AVX_width / 8;
            Type * const v32xi8Ty = FixedVectorType::get(getInt8Ty(), 32);
            Type * const v32xi32Ty = FixedVectorType::get(getInt32Ty(), 32);
            Value * shiftin_block = CreateInsertElement(Constant::getNullValue(v32xi8Ty), shiftin, (uint64_t) 0);
            shiftin_block = CreateShuffleVector(shiftin_block, UndefValue::get(v32xi8Ty), Constant::getNullValue(v32xi32Ty));
            shiftin_block = bitCast(shiftin_block);
            Value * field_shift = bitCast(mvmd_dslli(fw, a, shiftin_block, 1));
            Value * shifted = bitCast(CreateOr(CreateLShr(field_shift, fw - shift), CreateShl(a, shift)));
            Value * shiftout = hsimd_signmask(fw, a);
            shiftout = CreateTrunc(shiftout, getInt8Ty());
            shiftout = CreateAnd(shiftout, getInt8(0x80));
            return std::make_pair(shiftout, shifted);
        }
    }
    return IDISA_SSE2_Builder::bitblock_advance(a, shiftin, shift);
}

std::vector<Value *> IDISA_AVX2_Builder::simd_pext(unsigned fieldwidth, std::vector<Value *> v, Value * extract_mask, unsigned maskUses) {
    if (hasFeature(Feature::AVX_BMI2)) {
        const auto n = getVectorBitWidth(v[0]) / fieldwidth;
        std::vector<Value *> mask(n);
        for (unsigned i = 0; i < n; i++) {
            mask[i] = mvmd_extract(fieldwidth, extract_mask, i);
        }
        std::vector<Value *> w(v.size());
        for (unsigned j = 0; j < v.size(); j++) {
            Value * result = UndefValue::get(v[j]->getType());
            for (unsigned i = 0; i < n; i++) {
                Value * v_i = mvmd_extract(fieldwidth, v[j], i);
                Value * bits = CreatePextract(v_i, mask[i]);
                result = mvmd_insert(fieldwidth, result, bits, i);
            }
            w[j] = fwCast(fieldwidth, result);
        }
        return w;
    }
    return IDISA_Builder::simd_pext(fieldwidth, v, extract_mask, maskUses);
}

Value * IDISA_AVX2_Builder::simd_pdep(unsigned fieldwidth, Value * v, Value * deposit_mask) {
    if (hasFeature(Feature::AVX_BMI2)) {
        const auto n = getVectorBitWidth(v) / fieldwidth;
        Value * result = UndefValue::get(v->getType());
        for (unsigned i = 0; i < n; i++) {
            Value * v_i = mvmd_extract(fieldwidth, v, i);
            Value * mask_i = mvmd_extract(fieldwidth, deposit_mask, i);
            Value * bits = CreatePdeposit(v_i, mask_i);
            result = mvmd_insert(fieldwidth, result, bits, i);
        }
        return fwCast(fieldwidth, result);
    }
    return IDISA_Builder::simd_pdep(fieldwidth, v, deposit_mask);
}

std::vector<Value *> IDISA_AVX2_Builder::simd_pdep(unsigned fieldwidth, std::vector<Value *> v, Value * deposit_mask, unsigned maskUses) {
    if (hasFeature(Feature::AVX_BMI2)) {
        std::vector<Value *> w(v.size());
        for (unsigned i = 0; i < v.size(); i++) {
            w[i] = simd_pdep(fieldwidth, v[i], deposit_mask);
        }
        return w;
    }
    return IDISA_Builder::simd_pdep(fieldwidth, v, deposit_mask, maskUses);
}

std::pair<Value *, Value *> IDISA_AVX2_Builder::bitblock_indexed_advance(Value * strm, Value * index_strm, Value * shiftIn, unsigned shiftAmount) {
    const unsigned bitWidth = getSizeTy()->getBitWidth();
    if (hasFeature(Feature::AVX_BMI2) && ((bitWidth == 64) || (bitWidth == 32))) {
        Function * PEXT_f = (bitWidth == 64) ? bmiPext(getModule(), 64)
                                          : bmiPext(getModule(), 32);
        Function * PDEP_f = (bitWidth == 64) ? bmiPdep(getModule(), 64)
                                          : bmiPdep(getModule(), 32);
        Function * const popcount = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::ctpop, getSizeTy());
        Type * iBitBlock = getIntNTy(getBitBlockWidth());
        Value * shiftVal = getSize(shiftAmount);
        const auto n = getBitBlockWidth() / bitWidth;
        FixedVectorType * const vecTy = FixedVectorType::get(getSizeTy(), n);
        if (LLVM_LIKELY(shiftAmount < bitWidth)) {
            Value * carry = mvmd_extract(bitWidth, shiftIn, 0);
            Value * result = UndefValue::get(vecTy);
            for (unsigned i = 0; i < n; i++) {
                Value * s = mvmd_extract(bitWidth, strm, i);
                Value * ix = mvmd_extract(bitWidth, index_strm, i);
                Value * ix_popcnt = CreateCall(popcount->getFunctionType(), popcount, {ix});
                Value * bits = CreateCall(PEXT_f->getFunctionType(), PEXT_f, {s, ix});
                Value * adv = CreateOr(CreateShl(bits, shiftAmount), carry);
                // We have two cases depending on whether the popcount of the index pack is < shiftAmount or not.
                Value * popcount_small = CreateICmpULT(ix_popcnt, shiftVal);
                Value * carry_if_popcount_small =
                    CreateOr(CreateShl(bits, CreateSub(shiftVal, ix_popcnt)),
                                CreateLShr(carry, ix_popcnt));
                Value * carry_if_popcount_large = CreateLShr(bits, CreateSub(ix_popcnt, shiftVal));
                carry = CreateSelect(popcount_small, carry_if_popcount_small, carry_if_popcount_large);
                result = mvmd_insert(bitWidth, result, CreateCall(PDEP_f->getFunctionType(), PDEP_f, {adv, ix}), i);
            }
            Value * carryOut = mvmd_insert(bitWidth, allZeroes(), carry, 0);
            return std::pair<Value *, Value *>{bitCast(carryOut), bitCast(result)};
        } else if (shiftAmount <= mBitBlockWidth) {
            // The shift amount is always greater than the popcount of the individual
            // elements that we deal with.   This simplifies some of the logic.
            Value * carry = CreateBitCast(shiftIn, iBitBlock);
            Value * result = UndefValue::get(vecTy);
            for (unsigned i = 0; i < n; i++) {
                Value * s = mvmd_extract(bitWidth, strm, i);
                Value * ix = mvmd_extract(bitWidth, index_strm, i);
                Value * ix_popcnt = CreateCall(popcount->getFunctionType(), popcount, {ix});
                Value * bits = CreateCall(PEXT_f->getFunctionType(), PEXT_f, {s, ix});  // All these bits are shifted out (appended to carry).
                result = mvmd_insert(bitWidth, result, CreateCall(PDEP_f->getFunctionType(), PDEP_f, {mvmd_extract(bitWidth, carry, 0), ix}), i);
                carry = CreateLShr(carry, CreateZExt(ix_popcnt, iBitBlock)); // Remove the carry bits consumed, make room for new bits.
                carry = CreateOr(carry, CreateShl(CreateZExt(bits, iBitBlock), CreateZExt(CreateSub(shiftVal, ix_popcnt), iBitBlock)));
            }
            return std::pair<Value *, Value *>{bitCast(carry), bitCast(result)};
        } else {
            // The shift amount is greater than the total popcount.   We will consume popcount
            // bits from the shiftIn value only, and produce a carry out value of the selected bits.
            // elements that we deal with.   This simplifies some of the logic.
            Value * carry = CreateBitCast(shiftIn, iBitBlock);
            Value * result = UndefValue::get(vecTy);
            Value * carryOut = ConstantInt::getNullValue(iBitBlock);
            Value * generated = getSize(0);
            for (unsigned i = 0; i < n; i++) {
                Value * s = mvmd_extract(bitWidth, strm, i);
                Value * ix = mvmd_extract(bitWidth, index_strm, i);
                Value * ix_popcnt = CreateCall(popcount->getFunctionType(), popcount, {ix});
                Value * bits = CreateCall(PEXT_f->getFunctionType(), PEXT_f, {s, ix});  // All these bits are shifted out (appended to carry).
                result = mvmd_insert(bitWidth, result, CreateCall(PDEP_f->getFunctionType(), PDEP_f, {mvmd_extract(bitWidth, carry, 0), ix}), i);
                carry = CreateLShr(carry, CreateZExt(ix_popcnt, iBitBlock)); // Remove the carry bits consumed.
                carryOut = CreateOr(carryOut, CreateShl(CreateZExt(bits, iBitBlock), CreateZExt(generated, iBitBlock)));
                generated = CreateAdd(generated, ix_popcnt);
            }
            return std::pair<Value *, Value *>{bitCast(carryOut), bitCast(result)};
        }
    }
    return IDISA_Builder::bitblock_indexed_advance(strm, index_strm, shiftIn, shiftAmount);
}

Value * IDISA_AVX2_Builder::hsimd_signmask(unsigned fw, Value * a) {
    // AVX2 special cases
    if (getVectorBitWidth(a) == AVX_width) {
        if (fw == 8) {
            Function * signmask_f8func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx2_pmovmskb);
            return CreateCall(signmask_f8func->getFunctionType(), signmask_f8func, fwCast(8, a));
        }
    }
    // Otherwise use default SSE logic.
    return IDISA_AVX_Builder::hsimd_signmask(fw, a);
}

Value * IDISA_AVX2_Builder::mvmd_srl(unsigned fw, Value * a, Value * shift, const bool safe) {
    // Intrinsic::x86_avx2_permd) allows an efficient implementation for field width 32.
    // Translate larger field widths to 32 bits.
    if (LLVM_LIKELY(getVectorBitWidth(a) == AVX_width)) {
        if (fw > 32) {
            return fwCast(fw, mvmd_srl(32, a, CreateMul(shift, ConstantInt::get(shift->getType(), fw/32)), safe));
        } else if (fw == 32) {
            Function * permuteFunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx2_permd);
            const unsigned fieldCount = AVX_width/fw;
            Type * fieldTy = getIntNTy(fw);
            SmallVector<Constant *, 16> indexes(fieldCount);
            for (unsigned int i = 0; i < fieldCount; i++) {
                indexes[i] = ConstantInt::get(fieldTy, i);
            }
            Constant * indexVec = ConstantVector::get(indexes);
            Constant * fieldCountSplat = getSplat(fieldCount, ConstantInt::get(fieldTy, fieldCount));
            Value * shiftSplat = simd_fill(fw, CreateZExtOrTrunc(shift, fieldTy));
            Value * permuteVec = CreateAdd(indexVec, shiftSplat);
            // Zero out fields that are above the max.
            permuteVec = simd_and(permuteVec, simd_ult(fw, permuteVec, fieldCountSplat));
            // Insert a zero value at position 0 (OK for shifts > 0)
            Value * a0 = mvmd_insert(fw, a, Constant::getNullValue(fieldTy), 0);
            Value * shifted = CreateCall(permuteFunc->getFunctionType(), permuteFunc, {a0, permuteVec});
            return fwCast(32, simd_if(1, simd_eq(fw, shiftSplat, allZeroes()), a, shifted));
        }
    }
    return IDISA_AVX_Builder::mvmd_srl(fw, a, shift, safe);
}

Value * IDISA_AVX2_Builder::mvmd_sll(unsigned fw, Value * a, Value * shift, const bool safe) {
    // Intrinsic::x86_avx2_permd) allows an efficient implementation for field width 32.
    // Translate larger field widths to 32 bits.
    if (getVectorBitWidth(a) == AVX_width) {
        if (fw > 32) {
            return fwCast(fw, mvmd_sll(32, a, CreateMul(shift, ConstantInt::get(shift->getType(), fw/32)), safe));
        } else if (fw == 32) {
            Function * permuteFunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx2_permd);
            const unsigned fieldCount = AVX_width/fw;
            Type * fieldTy = getIntNTy(fw);
            SmallVector<Constant *, 16> indexes(fieldCount);
            for (unsigned int i = 0; i < fieldCount; i++) {
                indexes[i] = ConstantInt::get(fieldTy, i);
            }
            Constant * indexVec = ConstantVector::get(indexes);
            Value * shiftSplat = simd_fill(fw, CreateZExtOrTrunc(shift, fieldTy));
            Value * permuteVec = CreateSub(indexVec, shiftSplat);
            // Negative indexes are for fields that must be zeroed.  Convert the
            // permute constant to an all ones value, that will select item 7.
            permuteVec = simd_or(permuteVec, simd_lt(fw, permuteVec, fwCast(fw, allZeroes())));
            // Insert a zero value at position 7 (OK for shifts > 0)
            Value * a0 = mvmd_insert(fw, a, Constant::getNullValue(fieldTy), 7);
            Value * shifted = CreateCall(permuteFunc->getFunctionType(), permuteFunc, {a0, permuteVec});
            return fwCast(32, simd_if(1, simd_eq(fw, shiftSplat, allZeroes()), a, shifted));
        }
    }
    return IDISA_Builder::mvmd_sll(fw, a, shift, safe);
}


Value * IDISA_AVX2_Builder::mvmd_shuffle(unsigned fw, Value * a, Value * index_vector, ShuffleMode mode) {
    if (getVectorBitWidth(a) == AVX_width && fw == 64 && mode == ShuffleMode::TruncateIndex) {
        // each 64-bit index as a pair of 32-bit ones, for vpermd (which truncates to 3 bits)
        Value * twice = CreateShl(fwCast(64, index_vector), 1);
        Value * ix = CreateShuffleVector(fwCast(32, twice), ArrayRef<int>{0, 0, 2, 2, 4, 4, 6, 6});
        ix = CreateOr(fwCast(64, ix), getSplat(4, getInt64(0x0000000100000000ULL)));
        return fwCast(64, mvmd_shuffle(32, a, fwCast(32, ix), mode));
    }
    if (getVectorBitWidth(a) == AVX_width && (fw == 32)) {
        auto fieldCount = AVX_width/fw;
        // x86_avx2_permd truncates indices to 3 bits, does not zero.
        Function * shuf32Func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx2_permd);
        Value * shuf = CreateCall(shuf32Func->getFunctionType(), shuf32Func, {fwCast(32, a), fwCast(32, index_vector)});
        if (mode == ShuffleMode::ZeroOnHighIndexBit) {
            Constant * high_bit = Constant::getIntegerValue(getInt32Ty(), APInt::getHighBitsSet(fw, 1));
            Value * enable_shuf = simd_ult(fw, index_vector, getSplat(fieldCount, high_bit));
            return simd_and(shuf, enable_shuf);
        } else if (mode == ShuffleMode::ZeroOnIndexOver) {
            Value * enable_shuf = simd_ult(fw, index_vector, getSplat(fieldCount, getInt32(fieldCount)));
            return simd_and(shuf, enable_shuf);
        }
        return shuf;  // if (mode == ShuffleMode::TruncateIndex)
    }
    if (getVectorBitWidth(a) == AVX_width && (fw == 8)) {
        // x86_avx2_pshuf_b shuffles within 128 bit lanes, zeroing if the high bit is set.
        constexpr unsigned fieldCount = AVX_width / 8;
        Value * mask = getSplat(fieldCount, getInt8(fieldCount - 1));
        Value * base_index = simd_and(index_vector, mask);
        Value * over = nullptr;
        if (mode == ShuffleMode::TruncateIndex) {
            over = allZeroes();
        } else if (mode == ShuffleMode::ZeroOnIndexOver) {
            over = simd_ugt(fw, index_vector, mask);
        } else { // ZeroOnHighBit
            over = simd_uge(fw, index_vector, getSplat(fieldCount, getInt8(1<<7)));
        }

        Value * const a64 = fwCast(64, a);
        auto createShuffleVec = [&](int a, int b, int c, int d) {
            FixedArray<Constant *, 4> idx;
            idx[0] = getInt32(a);
            idx[1] = getInt32(b);
            idx[2] = getInt32(c);
            idx[3] = getInt32(d);
            return ConstantVector::get(idx);
        };
        Value * lane_switched = fwCast(8, CreateShuffleVector(a64, a64, createShuffleVec(2, 3, 0, 1)));

        Function * shufFunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx2_pshuf_b);
        index_vector = fwCast(8, simd_or(base_index, over));
        Value * shuffled_from_lane = CreateCall(shufFunc->getFunctionType(), shufFunc, {fwCast(8,a), index_vector});
        Value * shuffled_from_other_lane = CreateCall(shufFunc->getFunctionType(), shufFunc, {lane_switched, index_vector});

        Constant * hi_lane = Constant::getIntegerValue(getIntNTy(AVX_width), APInt::getHighBitsSet(AVX_width, AVX_width/2));
        Value * select_hi_lane = simd_uge(8, base_index, getSplat(fieldCount, getInt8(fieldCount/2)));
        Value * select_other_lane = simd_xor(select_hi_lane, hi_lane);
        Value * rslt = simd_if(8, select_other_lane, shuffled_from_other_lane, shuffled_from_lane);
        return rslt;
    }
    return IDISA_Builder::mvmd_shuffle(fw, a, index_vector, mode);
}

llvm::Value * IDISA_AVX2_Builder::mvmd_shuffle2(unsigned fw, llvm::Value * table0, llvm::Value * table1, llvm::Value * index_vector, ShuffleMode mode) {
    if (getVectorBitWidth(table0) == AVX_width && fw == 64 && mode == ShuffleMode::TruncateIndex) {
        Value * s0 = mvmd_shuffle(64, table0, index_vector, mode);
        Value * s1 = mvmd_shuffle(64, table1, index_vector, mode);
        // bit 2 of the index, moved to the sign bit, selects the table (vblendvpd)
        Value * sel = CreateICmpSLT(CreateShl(fwCast(64, index_vector), 61), Constant::getNullValue(fwVectorType(64)));
        return CreateSelect(sel, s1, s0);
    }
    return IDISA_Builder::mvmd_shuffle2(fw, table0, table1, index_vector, mode);
}

Value * IDISA_AVX2_Builder::mvmd_compress(unsigned fw, Value * a, Value * select_mask) {
    if (hasFeature(Feature::AVX_BMI2) && (getVectorBitWidth(a) == AVX_width)) {
        if (fw == 64) {
            Function * PDEP_func = bmiPdep(getModule(), 32);
            Value * mask = CreateZExtOrTrunc(select_mask, getInt32Ty());
            Value * mask32 = CreateMul(CreateCall(PDEP_func->getFunctionType(), PDEP_func, {mask, getInt32(0x55)}), getInt32(3));
            Value * result = fwCast(fw, mvmd_compress(32, fwCast(32, a), CreateTrunc(mask32, getInt8Ty())));
            return result;
        } else if (fw == 32) {
            Type * v1xi32Ty = FixedVectorType::get(getInt32Ty(), 1);
            Type * v8xi32Ty = FixedVectorType::get(getInt32Ty(), 8);
            Type * v8xi1Ty = FixedVectorType::get(getInt1Ty(), 8);
            Constant * mask0000000Fsplaat = getSplat(8, ConstantInt::get(getInt32Ty(), 0xF));
            Function * PEXT_func = bmiPext(getModule(), 32);
            Function * PDEP_func = bmiPdep(getModule(), 32);
            Function * const popcount_func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::ctpop, getInt32Ty());
            // First duplicate each mask bit to select 4-bit fields
            Value * mask = CreateZExtOrTrunc(select_mask, getInt32Ty());
            Value * field_count = CreateCall(popcount_func->getFunctionType(), popcount_func, mask);
            assert (field_count->getType()->getIntegerBitWidth() >= 32);
            Value * spread = CreateCall(PDEP_func->getFunctionType(), PDEP_func, {mask, getInt32(0x11111111)});
            Value * ext_mask = CreateMul(spread, getInt32(0xF));
            // Now extract the 4-bit index values for the required fields.
            Value * indexes = CreateCall(PEXT_func->getFunctionType(), PEXT_func, {getInt32(0x76543210), ext_mask});
            // Broadcast to all fields
            Value * bdcst = CreateShuffleVector(CreateBitCast(indexes, v1xi32Ty),
                                                UndefValue::get(v1xi32Ty),
                                                ConstantVector::getNullValue(v8xi32Ty));
            Constant * Shifts[8];
            for (unsigned i = 0; i < 8; i++) {
                Shifts[i] = getInt32(i * 4);
            }
            Value * shuf = CreateAnd(CreateLShr(bdcst, ConstantVector::get({Shifts, 8})), mask0000000Fsplaat);

            Value * compress = mvmd_shuffle(32, a, shuf);
            Value * field_mask = CreateTrunc(CreateSub(CreateShl(getInt32(1), field_count), getInt32(1)), getInt8Ty());
            return CreateAnd(compress, CreateSExt(CreateBitCast(field_mask, v8xi1Ty), v8xi32Ty));
        } else if (fw >= 8) {

            unsigned fieldCount = 256 / fw;

            // Step 1: Initialize indices as 6-bit bixnum in an array of 64-bit integers
            uint64_t indices[6] = {
                0xAAAAAAAAAAAAAAAA,
                0xCCCCCCCCCCCCCCCC,
                0xF0F0F0F0F0F0F0F0,
                0xFF00FF00FF00FF00,
                0xFFFF0000FFFF0000,
                0xFFFFFFFF00000000
            };

            // Step 2: Use PEXT instruction to select only the bixnum values for the bytes to be selected
            Function * pextFunc = nullptr;
            if (LLVM_LIKELY(fieldCount == 64)) {
                pextFunc = bmiPext(getModule(), 64);
            } else {
                assert (fieldCount <= 32);
                pextFunc = bmiPext(getModule(), 32);
                if (LLVM_UNLIKELY(fieldCount < 32)) {
                    assert (select_mask->getType()->getIntegerBitWidth() <= 32);
                    select_mask = CreateZExt(select_mask, getInt32Ty());
                }
            }

            // Step 2: Use PEXT instruction to select only the bixnum values for the bytes to be selected

            Value * permute_vec = nullptr;
            const auto m = floor_log2(fieldCount);
            FixedArray<Value *, 2> args;
            args[1] = select_mask;

            IntegerType * intTy = getIntNTy((fieldCount == 64) ? 64 : 32);

            Type * resultTy = fwVectorType(fw);

            for (unsigned i = 0; i < m; ++i) {
                args[0] = ConstantInt::get(intTy, indices[i]);
                Value * const expanded = CreateCall(pextFunc->getFunctionType(), pextFunc, args);
                Value * byteExpanded = esimd_bitspread(AVX_width, fw, expanded);
                if (i == 0) {
                    permute_vec = byteExpanded;
                } else {
                    Value * shiftedExpand = simd_slli(64, byteExpanded, i);
                    permute_vec = simd_or(permute_vec, shiftedExpand);
                }
            }
            // // Step 4: Use mvmd_shuffle2 to shuffle using permute_vec
            Value * const shuffled = mvmd_shuffle(fw, a, permute_vec);
            Value * const count = CreatePopcount(select_mask);
            Constant * ALL_ONES = ConstantVector::getAllOnesValue(resultTy);
            Value * mask = CreateNot(mvmd_sll(fw, ALL_ONES, count));
            mask = CreateSelect(CreateICmpNE(count, ConstantInt::get(intTy, fieldCount)), mask, ALL_ONES);
            assert (shuffled->getType() == mask->getType());
            return CreateAnd(shuffled, mask);
        }
    }

    return IDISA_Builder::mvmd_compress(fw, a, select_mask);
}

Value * IDISA_AVX2_Builder::mvmd_expand(unsigned fw, Value * a, Value * select_mask) {
// Generic mvmd_expand is faster
#if 0
    if (hasFeature(Feature::AVX_BMI2) && (getVectorBitWidth(a) == AVX_width)) {
         if (fw >= 8) {

             const auto fieldCount = 256 / fw;

             uint64_t indices[6] = {
                 0xAAAAAAAAAAAAAAAA,
                 0xCCCCCCCCCCCCCCCC,
                 0xF0F0F0F0F0F0F0F0,
                 0xFF00FF00FF00FF00,
                 0xFFFF0000FFFF0000,
                 0xFFFFFFFF00000000
             };

             Function * pdepFunc = nullptr;
             if (LLVM_LIKELY(fieldCount == 64)) {
                 pdepFunc = bmiPdep(getModule(), 64);
             } else {
                 assert (fieldCount <= 32);
                 pdepFunc = bmiPdep(getModule(), 32);
                 if (LLVM_UNLIKELY(fieldCount < 32)) {
                     assert (select_mask->getType()->getIntegerBitWidth() <= 32);
                     select_mask = CreateZExt(select_mask, getInt32Ty());
                 }
             }

             // Step 2: Use PEXT instruction to select only the bixnum values for the bytes to be selected

             Value * permute_vec = nullptr;
             const auto m = floor_log2(fieldCount);
             FixedArray<Value *, 2> args;
             args[1] = select_mask;

             IntegerType * intTy = getIntNTy((fieldCount == 64) ? 64 : 32);
             for (unsigned i = 0; i < m; ++i) {
                 args[0] = ConstantInt::get(intTy, indices[i]);
                 Value * const expanded = CreateCall(pdepFunc->getFunctionType(), pdepFunc, args);
                 Value * byteExpanded = esimd_bitspread(AVX_width, fw, expanded);
                 if (i == 0) {
                     permute_vec = byteExpanded;
                 } else {
                     Value * shiftedExpand = simd_slli(64, byteExpanded, i);
                     permute_vec = simd_or(permute_vec, shiftedExpand);
                 }
             }

             // // Step 4: Use mvmd_shuffle to shuffle using permute_vec
             Value * const shuffled = mvmd_shuffle(fw, a, permute_vec);
             Value * const mask = simd_any(fw, esimd_bitspread(AVX_width, fw, select_mask));
             assert (shuffled->getType() == mask->getType());
             return CreateAnd(shuffled, mask);
         }
    }
#endif
    return IDISA_AVX_Builder::mvmd_expand(fw, a, select_mask);
}

std::string IDISA_AVX512F_Builder::getBuilderUniqueName() {
    std::stringstream uname;
    uname << "AVX512F";
    if (mBitBlockWidth != AVX512_width) {
        uname << "_" << mBitBlockWidth;
    }
    if (IDISA::IDISA_Experiment != "") {
        uname << IDISA::IDISA_Experiment;
    }
    return uname.str();
}

Value * IDISA_AVX512F_Builder::hsimd_packh(unsigned fw, Value * a, Value * b) {
    if ((getVectorBitWidth(a) == AVX512_width) && (fw == 16) && hasFeature(Feature::AVX512_BW)) {
        return hsimd_packus(16, CreateLShr(fwCast(16, a), 8), CreateLShr(fwCast(16, b), 8));
    }
    if ((getVectorBitWidth(a) == AVX512_width) && (fw == 16)) {
        a = fwCast(fw, a);
        a = IDISA_Builder::simd_srli(fw, a, fw/2);
        b = fwCast(fw, b);
        b = IDISA_Builder::simd_srli(fw, b, fw/2);
        return hsimd_packl(fw, a, b);
    }
    return IDISA_Builder::hsimd_packh(fw, a, b);
}

Value * IDISA_AVX512F_Builder::hsimd_packl(unsigned fw, Value * a, Value * b) {
    if ((getVectorBitWidth(a) == AVX512_width) && (fw == 16) && hasFeature(Feature::AVX512_BW)) {
        // two port-5 operations (vpackuswb, vpermq) instead of five (2 x vpmovwb, vinserti64x4)
        return hsimd_packus(16, simd_select_lo(16, a), simd_select_lo(16, b));
    }
    if ((getVectorBitWidth(a) == AVX512_width) && (fw == 16)) {

        const unsigned int field_count = 64;
        Constant * Idxs[field_count];
        for (unsigned int i = 0; i < field_count; i++) {
            Idxs[i] = getInt32(i);
        }
        Constant * shuffleMask = ConstantVector::get({Idxs, 64});
        Value * a1 = CreateTrunc(fwCast(fw, a), FixedVectorType::get(getInt8Ty(), 32));
        Value * b1 = CreateTrunc(fwCast(fw, b), FixedVectorType::get(getInt8Ty(), 32));
        return CreateShuffleVector(a1, b1, shuffleMask);
    }
    return IDISA_Builder::hsimd_packl(fw, a, b);
}

Value * IDISA_AVX512F_Builder::hsimd_packus(unsigned fw, Value * a, Value * b) {
    if (hasFeature(Feature::AVX512_BW) && ((fw == 16) || (fw == 32)) && (getVectorBitWidth(a) == AVX512_width)) {
        Function * pack_func = Intrinsic::getOrInsertDeclaration(getModule(), fw == 16 ? Intrinsic::x86_avx512_packuswb_512 : Intrinsic::x86_avx512_packusdw_512);
        Value * packed = CreateCall(pack_func->getFunctionType(), pack_func, {fwCast(fw, a), fwCast(fw, b)});
        auto field_count = AVX512_width/64;
        SmallVector<Constant *, 16> Idxs(field_count);
        for (unsigned int i = 0; i < field_count/2; i++) {
            Idxs[i] = getInt32(2*i);
            Idxs[i + field_count/2] = getInt32(2*i + 1);
        }
        Constant * shuffleMask = ConstantVector::get(Idxs);
        return CreateShuffleVector(fwCast(64, packed), UndefValue::get(fwVectorType(64)), shuffleMask);
    }
    // Otherwise use default logic.
    return IDISA_Builder::hsimd_packus(fw, a, b);
}

Value * IDISA_AVX512F_Builder::hsimd_packss(unsigned fw, Value * a, Value * b) {
    if (hasFeature(Feature::AVX512_BW) && ((fw == 16) || (fw == 32)) && (getVectorBitWidth(a) == AVX512_width)) {
        Function * pack_func = Intrinsic::getOrInsertDeclaration(getModule(), fw == 16 ? Intrinsic::x86_avx512_packsswb_512 : Intrinsic::x86_avx512_packssdw_512);
        Value * packed = CreateCall(pack_func->getFunctionType(), pack_func, {fwCast(fw, a), fwCast(fw, b)});
        auto field_count = AVX512_width/64;
        SmallVector<Constant *, 16> Idxs(field_count);
        for (unsigned int i = 0; i < field_count/2; i++) {
            Idxs[i] = getInt32(2*i);
            Idxs[i + field_count/2] = getInt32(2*i + 1);
        }
        Constant * shuffleMask = ConstantVector::get(Idxs);
        return CreateShuffleVector(fwCast(64, packed), UndefValue::get(fwVectorType(64)), shuffleMask);
    }
    // Otherwise use default logic.
    return IDISA_Builder::hsimd_packss(fw, a, b);
}

Value * IDISA_AVX512F_Builder::mvmd_srl(unsigned fw, Value * a, Value * shift, const bool safe) {
    if (getVectorBitWidth(a) == AVX512_width && fw >= 8) {
        const auto fieldCount = 512 / fw;
        Type * fieldTy = getIntNTy(fw);
        SmallVector<Constant *, 64> indexes(fieldCount);
        for (unsigned i = 0; i < fieldCount; i++) {
            indexes[i] = ConstantInt::get(fieldTy, i);
        }
        Constant * indexVec = ConstantVector::get(indexes);
        Value * broadcast = simd_fill(fw, CreateZExtOrTrunc(shift, fieldTy));
        Value * permuteVec = CreateAdd(indexVec, broadcast);
        return mvmd_shuffle2(fw, fwCast(fw, a), fwCast(fw, allZeroes()), permuteVec);
    }
    return IDISA_Builder::mvmd_srl(fw, a, shift, safe);
}

Value * IDISA_AVX512F_Builder::mvmd_sll(unsigned fw, Value * a, Value * shift, const bool safe) {
    if (getVectorBitWidth(a) == AVX512_width && fw >= 8) {
        const auto fieldCount = 512 / fw;
        Type * fieldTy = getIntNTy(fw);
        SmallVector<Constant *, 64> indexes(fieldCount);
        for (unsigned i = 0; i < fieldCount; i++) {
            indexes[i] = ConstantInt::get(fieldTy, fieldCount + i);
        }
        Constant * indexVec = ConstantVector::get(indexes);
        Value * broadcast = simd_fill(fw, CreateZExtOrTrunc(shift, fieldTy));
        Value * permuteVec = CreateSub(indexVec, broadcast);
        return mvmd_shuffle2(fw, fwCast(fw, allZeroes()), fwCast(fw, a), permuteVec);
    }
    return IDISA_Builder::mvmd_sll(fw, a, shift);
}

Value * IDISA_AVX512F_Builder::mvmd_shuffle(unsigned fw, Value * data_table, Value * index_vector, ShuffleMode mode) {
    if (getVectorBitWidth(data_table) == AVX512_width) {
        auto fieldCount = AVX512_width/fw;
        Type * fwTy = getIntNTy(fw);
        Value * shuf = nullptr;
        Intrinsic::ID permId = Intrinsic::not_intrinsic;
        if (fw == 64) permId = Intrinsic::x86_avx512_permvar_di_512;
        else if (fw == 32) permId = Intrinsic::x86_avx512_permvar_si_512;
        else if (fw == 16 && hasFeature(Feature::AVX512_BW)) permId = Intrinsic::x86_avx512_permvar_hi_512;
        else if (fw == 8 && hasFeature(Feature::AVX512_VBMI)) permId = Intrinsic::x86_avx512_permvar_qi_512;
        if (permId != Intrinsic::not_intrinsic) {
            Function * f = Intrinsic::getOrInsertDeclaration(getModule(), permId);
            shuf = CreateCall(f->getFunctionType(), f, {fwCast(fw, data_table), fwCast(fw, index_vector)});
        } else {
            shuf = mvmd_shuffle2(fw, data_table, data_table, index_vector, ShuffleMode::TruncateIndex);
        }
        if (mode == ShuffleMode::ZeroOnHighIndexBit) {
            Constant * high_bit = Constant::getIntegerValue(fwTy, APInt::getHighBitsSet(fw, 1));
            Value * enable_shuf = simd_ult(fw, index_vector, getSplat(fieldCount, high_bit));
            return simd_and(shuf, enable_shuf);
        } else if (mode == ShuffleMode::ZeroOnIndexOver) {
            Value * enable_shuf = simd_ult(fw, index_vector, getSplat(fieldCount, ConstantInt::get(fwTy, fieldCount)));
            return simd_and(shuf, enable_shuf);
        }
        return shuf;
    }
    return IDISA_AVX_Builder::mvmd_shuffle(fw, data_table, index_vector, mode);
}

#define AVX512_MASK_PERMUTE_INTRINSIC(i) Intrinsic::x86_avx512_vpermi2##i

Value * IDISA_AVX512F_Builder::mvmd_shuffle2(unsigned fw, Value * table0, Value * table1, Value * index_vector, ShuffleMode mode) {
    if (getVectorBitWidth(table0) == AVX512_width) {
        const unsigned fieldCount = AVX512_width/fw;
        const unsigned tableSize = 2 * fieldCount;
        Type * fwTy = getIntNTy(fw);
        Function * permuteFunc = nullptr;
        // First consider the family of x86_avx512_vpermi2 intrinsics
        if (fw == 32) {
            permuteFunc = Intrinsic::getOrInsertDeclaration(getModule(), AVX512_MASK_PERMUTE_INTRINSIC(var_d_512));
        } else if (fw == 64) {
            permuteFunc = Intrinsic::getOrInsertDeclaration(getModule(), AVX512_MASK_PERMUTE_INTRINSIC(var_q_512));
        } else if (fw == 16 && hasFeature(Feature::AVX512_BW)) {
            permuteFunc = Intrinsic::getOrInsertDeclaration(getModule(), AVX512_MASK_PERMUTE_INTRINSIC(var_hi_512));
        } else if (fw == 8 && hasFeature(Feature::AVX512_VBMI)) {
            permuteFunc = Intrinsic::getOrInsertDeclaration(getModule(), AVX512_MASK_PERMUTE_INTRINSIC(var_qi_512));
        }
        if (permuteFunc) {
            Value * shuf = CreateCall(permuteFunc->getFunctionType(), permuteFunc, {fwCast(fw, table0), fwCast(fw, index_vector), fwCast(fw, table1)});
            if (mode == ShuffleMode::ZeroOnHighIndexBit) {
                Value * enable_shuf = simd_ult(fw, index_vector, getSplat(fieldCount, Constant::getIntegerValue(fwTy, APInt::getHighBitsSet(fw, 1))));
                return simd_and(shuf, enable_shuf);
            } else if (mode == ShuffleMode::ZeroOnIndexOver) {
                Value * enable_shuf = simd_ult(fw, index_vector, getSplat(fieldCount, ConstantInt::get(fwTy, tableSize)));
                return simd_and(shuf, enable_shuf);
            }
            return shuf; // if (mode == ShuffleMode::TruncateIndex)
        }
        if (fw == 8 && hasFeature(Feature::AVX512_BW)) {

            // If we have AVX512BW but not AVX512VBMI, look up the bytes of each table, zero
            // extended to 16-bit fields, by a 16-bit shuffle of 64 fields.  That shuffle uses
            // only the low 6 bits of an index, and bit 6 selects the table.

            VectorType * vty = fwVectorType(8);
            Constant * const ZEROES = ConstantVector::getNullValue(vty);
            Value * const index8 = fwCast(8, index_vector);
            Value * const IL = esimd_mergel(8, index8, ZEROES);
            Value * const IH = esimd_mergeh(8, index8, ZEROES);
            auto SelectFromTable = [&](Value * table) {
                Value * T0 = esimd_mergel(8, table, ZEROES);
                Value * T1 = esimd_mergeh(8, table, ZEROES);
                Value * const A = mvmd_shuffle2(16, T0, T1, IL);
                Value * const B = mvmd_shuffle2(16, T0, T1, IH);
                return fwCast(8, hsimd_packl(16, A, B));
            };
            Value * const fromTable0 = SelectFromTable(table0);
            Value * shuf = fromTable0;
            if (table1 != table0) {
                Value * const second = CreateICmpNE(CreateAnd(index8, getSplat(64, getInt8(64))), ZEROES);
                shuf = CreateSelect(second, SelectFromTable(table1), fromTable0);
            }
            if (mode == ShuffleMode::ZeroOnHighIndexBit) {
                Constant * high_bit = Constant::getIntegerValue(fwTy, APInt::getHighBitsSet(fw, 1));
                Value * enable_shuf = simd_ult(fw, index_vector, getSplat(fieldCount, high_bit));
                return simd_and(shuf, enable_shuf);
            } else if (mode == ShuffleMode::ZeroOnIndexOver) {
                Value * enable_shuf = simd_ult(fw, index_vector, getSplat(fieldCount, ConstantInt::get(fwTy, tableSize)));
                return simd_and(shuf, enable_shuf);
            }
            return shuf; // if (mode == ShuffleMode::TruncateIndex)
        }
    }
    return IDISA_AVX_Builder::mvmd_shuffle2(fw, table0, table1, index_vector, mode);
}

Value * IDISA_AVX512F_Builder::mvmd_compress(unsigned fw, Value * a, Value * select_mask) {
    if (getVectorBitWidth(a) == AVX512_width) {
        unsigned fieldCount = getVectorBitWidth(a) / fw;
        Value * mask = CreateZExtOrTrunc(select_mask, getIntNTy(fieldCount));
        if (fw == 32) {
            Type * maskTy = FixedVectorType::get(getInt1Ty(), fieldCount);
            Function * compressFunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx512_mask_compress, fwVectorType(fw));
            return CreateCall(compressFunc->getFunctionType(), compressFunc, {fwCast(32, a), fwCast(32, allZeroes()), CreateBitCast(mask, maskTy)});
        }
        if (fw == 64) {
            Type * maskTy = FixedVectorType::get(getInt1Ty(), fieldCount);
            Function * compressFunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx512_mask_compress, fwVectorType(fw));
            return CreateCall(compressFunc->getFunctionType(), compressFunc, {fwCast(64, a), fwCast(64, allZeroes()), CreateBitCast(mask, maskTy)});
        }

        if (fw == 16 && hasFeature(Feature::AVX512_VBMI2)) {
            Function * compressFunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx512_mask_compress, fwVectorType(fw));
            return CreateCall(compressFunc->getFunctionType(), compressFunc, {fwCast(16, a), fwCast(16, allZeroes()), CreateBitCast(mask, FixedVectorType::get(getInt1Ty(), fieldCount))});
        }
        if (fw == 8) {
            if (hasFeature(Feature::AVX512_VBMI2)){
                Type * maskTy = FixedVectorType::get(getInt1Ty(), fieldCount);
                Function * compressFunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx512_mask_compress, fwVectorType(fw));
                return CreateCall(compressFunc->getFunctionType(), compressFunc, {fwCast(8, a), fwCast(8, allZeroes()), CreateBitCast(mask, maskTy)});
            } else if (hasFeature(Feature::AVX512_VBMI) || hasFeature(Feature::AVX512_BW)) {

                // Step 1: Initialize indices as 6-bit bixnum in an array of 64-bit integers
                uint64_t indices[6] = {
                    0xAAAAAAAAAAAAAAAA,
                    0xCCCCCCCCCCCCCCCC,
                    0xF0F0F0F0F0F0F0F0,
                    0xFF00FF00FF00FF00,
                    0xFFFF0000FFFF0000,
                    0xFFFFFFFF00000000
                };

                // Step 2: Use PEXT instruction to select only the bixnum values for the bytes to be selected
                Function * pextFunc = nullptr;
                if (LLVM_LIKELY(fieldCount == 64)) {
                    pextFunc = bmiPext(getModule(), 64);
                } else {
                    assert (fieldCount <= 32);
                    pextFunc = bmiPext(getModule(), 32);
                    if (LLVM_UNLIKELY(fieldCount < 32)) {
                        mask = CreateZExt(mask, getInt32Ty());
                    }
                }

                // Step 2: Use PEXT instruction to select only the bixnum values for the bytes to be selected

                Value * permute_vec = nullptr;
                const auto m = floor_log2(fieldCount);
                FixedArray<Value *, 2> args;
                args[1] = select_mask;

                IntegerType * intTy = getIntNTy((fieldCount == 64) ? 64 : 32);

                Type * vTy = fwVectorType(fw);

                for (unsigned i = 0; i < m; ++i) {
                    args[0] = ConstantInt::get(intTy, indices[i]);
                    Value * const expanded = CreateCall(pextFunc->getFunctionType(), pextFunc, args);
                    Value * byteExpanded = esimd_bitspread(AVX512_width, fw, expanded);
                    if (i == 0) {
                        permute_vec = byteExpanded;
                    } else {
                        Value * shiftedExpand = simd_slli(64, byteExpanded, i);
                        permute_vec = simd_or(permute_vec, shiftedExpand);
                    }
                }

                // // Step 4: Use mvmd_shuffle2 to shuffle using permute_vec
                Constant * zero_vec = ConstantVector::getNullValue(vTy);
                Value * const shuffled = mvmd_shuffle2(fw, a, zero_vec, CreateBitCast(permute_vec, vTy));
                Value * const count = CreatePopcount(CreateZExt(select_mask, intTy));
                assert (count->getType() == intTy);
                // try a bitspread + any? check ASM
                Constant * ALL_ONES = ConstantVector::getAllOnesValue(vTy);
                Value * mask = CreateNot(mvmd_sll(fw, ALL_ONES, count, false));
                mask = CreateSelect(CreateICmpNE(count, ConstantInt::get(intTy, fieldCount)), mask, ALL_ONES);
                assert (shuffled->getType() == mask->getType());
                return CreateAnd(shuffled, mask);
            }
        }
    }
    return IDISA_AVX2_Builder::mvmd_compress(fw, a, select_mask);
}

#define MVMD_EXPAND_BY_INDUCTIVE_DOUBLING
Value * IDISA_AVX512F_Builder::mvmd_expand(unsigned fw, Value * a, Value * select_mask) {
    if (getVectorBitWidth(a) == AVX512_width) {
        const auto fieldCount = getVectorBitWidth(a) / fw;
        Value * mask = CreateZExtOrTrunc(select_mask, getIntNTy(fieldCount));
        bool has_avx_512_mask_expand = (fw == 32) || (fw == 64) || (hasFeature(Feature::AVX512_VBMI2) && ((fw == 16) | (fw == 8)));
        if (has_avx_512_mask_expand) {
            Type * maskTy = FixedVectorType::get(getInt1Ty(), fieldCount);
            Function * expandFunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx512_mask_expand, fwVectorType(fw));
            return CreateCall(expandFunc->getFunctionType(), expandFunc, {fwCast(fw, a), fwCast(fw, allZeroes()), CreateBitCast(mask, maskTy)});
        } else if ((fw == 8) || (fw == 16)) {
    #ifdef MVMD_EXPAND_BY_INDUCTIVE_DOUBLING
            Value * hi_mask = CreateLShr(mask, Constant::getIntegerValue(mask->getType(), APInt(fieldCount, fieldCount/2)));
            hi_mask = CreateTrunc(hi_mask, getIntNTy(fieldCount/2));
            Value * lo_mask = CreateTrunc(mask, getIntNTy(fieldCount/2));
            Value * lo_to_hi = CreatePopcount(CreateNot(lo_mask));
            Value * lo_vec = esimd_mergel(fw, a, allZeroes());
            Value * hi_vec = esimd_mergeh(fw, mvmd_sll(fw, a, lo_to_hi, true), allZeroes());
            Value * expand_lo = mvmd_expand(fw * 2, lo_vec, lo_mask);
            Value * expand_hi = mvmd_expand(fw * 2, hi_vec, hi_mask);
            Value * packed = bitCast(hsimd_packl(fw * 2, expand_lo, expand_hi));
            return packed;
    #else
            uint64_t indices[6] = {
                0xAAAAAAAAAAAAAAAA,
                0xCCCCCCCCCCCCCCCC,
                0xF0F0F0F0F0F0F0F0,
                0xFF00FF00FF00FF00,
                0xFFFF0000FFFF0000,
                0xFFFFFFFF00000000
            };

            Function * pdepFunc = nullptr;
            if (LLVM_LIKELY(fieldCount == 64)) {
                pdepFunc = bmiPdep(getModule(), 64);
            } else {
                assert (fieldCount <= 32);
                pdepFunc = bmiPdep(getModule(), 32);
                if (LLVM_UNLIKELY(fieldCount < 32)) {
                    mask = CreateZExt(mask, getInt32Ty());
                }
            }

            // Step 2: Use PEXT instruction to select only the bixnum values for the bytes to be selected

            Value * permute_vec = nullptr;
            const auto m = floor_log2(fieldCount);
            FixedArray<Value *, 2> args;
            args[1] = mask;
            const auto popFW = (fieldCount == 64) ? 64U : 32U;
            for (unsigned i = 0; i < m; ++i) {
                args[0] = getIntN(popFW, indices[i]);
                Value * const expanded = CreateCall(pdepFunc->getFunctionType(), pdepFunc, args);
                assert (expanded->getType()->getIntegerBitWidth() == popFW);
                Value * byteExpanded = esimd_bitspread(AVX512_width, fw, expanded);
                if (i == 0) {
                    permute_vec = byteExpanded;
                } else {
                    Value * shiftedExpand = simd_slli(64, byteExpanded, i);
                    permute_vec = simd_or(permute_vec, shiftedExpand);
                }
            }

            a = fwCast(fw, a);
            permute_vec = fwCast(fw, permute_vec);

            // // Step 4: Use mvmd_shuffle2 to shuffle using permute_vec
            Constant * zero_vec = ConstantVector::getNullValue(a->getType());
            Value * const shuffled = mvmd_shuffle2(fw, a, zero_vec, permute_vec);
            return CreateAnd(shuffled, simd_any(fw, esimd_bitspread(AVX512_width, fw, mask)));
    #endif
        }
    }
    return IDISA_AVX2_Builder::mvmd_expand(fw, a, select_mask);
}

Value * IDISA_AVX512F_Builder:: mvmd_slli(unsigned fw, Value * a, unsigned shift) {
    if (getVectorBitWidth(a) == AVX512_width) {
        if (shift == 0) return a;
        if (fw > 32) {
            return fwCast(fw, mvmd_slli(32, a, shift * (fw/32)));
        } else if (((shift % 2) == 0) && (fw < 32)) {
            return fwCast(fw, mvmd_slli(2 * fw, a, shift / 2));
        }
        if ((fw == 32) || (hasFeature(Feature::AVX512_BW) && (fw == 16)))   {
            return mvmd_dslli(fw, a, allZeroes(), shift);
        } else {
            unsigned field32_shift = (shift * fw) / 32;
            unsigned bit_shift = (shift * fw) % 32;
            Value * const L = simd_slli(32, mvmd_slli(32, a, field32_shift), bit_shift);
            Value * const R = simd_srli(32, mvmd_slli(32, a, field32_shift + 1), 32-bit_shift);
            assert (L->getType() == R->getType());
            return fwCast(fw, CreateOr(L, R));
        }
    }
    return IDISA_AVX2_Builder::mvmd_slli(fw, a, shift);
}

Value * IDISA_AVX512F_Builder:: mvmd_dslli(unsigned fw, Value * a, Value * b, unsigned shift) {
    if (getVectorBitWidth(a) == AVX512_width) {
        if (shift == 0) return a;
        if (fw > 32) {
            return fwCast(fw, mvmd_dslli(32, a, b, shift * (fw/32)));
        } else if (((shift % 2) == 0) && (fw < 32)) {
            return fwCast(fw, mvmd_dslli(2 * fw, a, b, shift / 2));
        }
        const unsigned fieldCount = AVX512_width/fw;
        if ((fw == 32) || (hasFeature(Feature::AVX512_BW) && (fw == 16)))   {
            //llvm::errs() << " fw = " << fw << ", shift = " << shift << "\n";
            Type * fwTy = getIntNTy(fw);
            SmallVector<Constant *, 16> indices(fieldCount);
            for (unsigned i = 0; i < fieldCount; i++) {
                indices[i] = ConstantInt::get(fwTy, i + fieldCount - shift);
            }
            return mvmd_shuffle2(fw, fwCast(fw, b), fwCast(fw, a), ConstantVector::get(indices));
        } else {
            unsigned field32_shift = (shift * fw) / 32;
            unsigned bit_shift = (shift * fw) % 32;
            Value * const L = simd_slli(32, mvmd_dslli(32, a, b, field32_shift), bit_shift);
            Value * const R = simd_srli(32, mvmd_dslli(32, a, b, field32_shift + 1), 32-bit_shift);
            assert (L->getType() == R->getType());
            return fwCast(fw, CreateOr(L, R));
        }
    }
    return IDISA_AVX2_Builder::mvmd_dslli(fw, a, b, shift);
}

Value * IDISA_AVX512F_Builder::simd_popcount(unsigned fw, Value * a) {
     if (getVectorBitWidth(a) == AVX512_width) {
         if (fw == 512) {
             Constant * zero16xi8 = Constant::getNullValue(FixedVectorType::get(getInt8Ty(), 16));
             Constant * zeroInt32 = Constant::getNullValue(getInt32Ty());
             Value * c = simd_popcount(64, a);
             //  Should probably use _mm512_reduce_add_epi64, but not found in LLVM 3.8
             Function * pack64_8_func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx512_mask_pmov_qb_512);
             // popcounts of 64 bit fields will always fit in 8 bit fields.
             // We don't need the masked version of this, but the unmasked intrinsic was not found.
             c = CreateCall(pack64_8_func->getFunctionType(), pack64_8_func, {c, zero16xi8, Constant::getAllOnesValue(getInt8Ty())});
             Function * horizSADfunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_sse2_psad_bw);
             c = CreateCall(horizSADfunc->getFunctionType(), horizSADfunc, {c, zero16xi8});
             return CreateInsertElement(allZeroes(), CreateExtractElement(c, zeroInt32), zeroInt32);
        }
        if (hasFeature(Feature::AVX512_VPOPCNTDQ) && (fw == 32 || fw == 64)) {
            //llvm should use vpopcntd or vpopcntq instructions
            return CreatePopcount(fwCast(fw, a));
        }
        if (hasFeature(Feature::AVX512_BW) && (fw == 64)) {
            Function * horizSADfunc = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx512_psad_bw_512);
            return CreateCall(horizSADfunc->getFunctionType(), horizSADfunc, {fwCast(8, simd_popcount(8, a)), fwCast(8, allZeroes())});
        }
        //https://en.wikipedia.org/wiki/Hamming_weight#Efficient_implementation
        if (fw == 64) {
            Constant * m1Arr[8];
            Constant * m1;
            for (unsigned int i = 0; i < 8; i++) {
                m1Arr[i] = getInt64(0x5555555555555555);
            }
            m1 = ConstantVector::get({m1Arr, 8});

            Constant * m2Arr[8];
            Constant * m2;
            for (unsigned int i = 0; i < 8; i++) {
                m2Arr[i] = getInt64(0x3333333333333333);
            }
            m2 = ConstantVector::get({m2Arr, 8});

            Constant * m4Arr[8];
            Constant * m4;
            for (unsigned int i = 0; i < 8; i++) {
                m4Arr[i] = getInt64(0x0f0f0f0f0f0f0f0f);
            }
            m4 = ConstantVector::get({m4Arr, 8});

            Constant * h01Arr[8];
            Constant * h01;
            for (unsigned int i = 0; i < 8; i++) {
                h01Arr[i] = getInt64(0x0101010101010101);
            }
            h01 = ConstantVector::get({h01Arr, 8});

            a = simd_sub(fw, a, simd_and(simd_srli(fw, a, 1), m1));
            a = simd_add(fw, simd_and(a, m2), simd_and(simd_srli(fw, a, 2), m2));
            a = simd_and(simd_add(fw, a, simd_srli(fw, a, 4)), m4);
            return simd_srli(fw, simd_mult(fw, a, h01), 56);

        }
    }
    return IDISA_Builder::simd_popcount(fw, a);
}

Value * IDISA_AVX512F_Builder::hsimd_signmask(unsigned fw, Value * a) {
    //IDISA_Builder::hsimd_signmask outperforms IDISA_AVX2_Builder::hsimd_signmask
    //when run with BlockSize=512
    return IDISA_Builder::hsimd_signmask(fw, a);
}

Value * IDISA_AVX512F_Builder::esimd_mergeh(unsigned fw, Value * a, Value * b) {
    if (getVectorBitWidth(a) == AVX512_width) {
        if (hasFeature(Feature::AVX512_BW) && ((fw == 1) || (fw == 2))) {
            // Bit interleave using shuffle.
            // Make a shuffle table that translates the lower 4 bits of each byte in
            // order to spread out the bits: xxxxdcba => .d.c.b.a
            // We use two copies of the table for the AVX2 _mm256_shuffle_epi8
            Constant * interleave_table = bit_interleave_byteshuffle_table(fw);
            // Merge the bytes.
            Value * byte_merge = esimd_mergeh(8, a, b);
            Function * shufFn = Intrinsic::getOrInsertDeclaration(getModule(),  Intrinsic::x86_avx512_pshuf_b_512);
            Value * low_bits = CreateCall(shufFn->getFunctionType(), shufFn, {interleave_table, fwCast(8, simd_and(byte_merge, simd_lomask(8)))});
            Value * high_bits = simd_slli(16, CreateCall(shufFn->getFunctionType(), shufFn, {interleave_table, fwCast(8, simd_srli(8, byte_merge, 4))}), fw);
            Value * lo_move_back = simd_srli(16, low_bits, 8-fw);
            Value * hi_move_fwd = simd_slli(16, high_bits, 8-fw);
            return simd_or(simd_if(1, simd_himask(16), high_bits, low_bits), simd_or(lo_move_back, hi_move_fwd));
        }
    }
    // Otherwise use default AVX2 logic.
    return IDISA_AVX2_Builder::esimd_mergeh(fw, a, b);
}

Value * IDISA_AVX512F_Builder::esimd_mergel(unsigned fw, Value * a, Value * b) {
    if ((getVectorBitWidth(a) == AVX512_width) && hasFeature(Feature::AVX512_BW) && ((fw == 1) || (fw == 2))) {
        // Bit interleave using shuffle.
        // Make a shuffle table that translates the lower 4 bits of each byte in
        // order to spread out the bits: xxxxdcba => .d.c.b.a
        // We use two copies of the table for the AVX2 _mm256_shuffle_epi8
        Constant * interleave_table = bit_interleave_byteshuffle_table(fw);
        // Merge the bytes.
        Value * byte_merge = esimd_mergel(8, a, b);
        Function * shufFn = Intrinsic::getOrInsertDeclaration(getModule(),  Intrinsic::x86_avx512_pshuf_b_512);
        Value * low_bits = CreateCall(shufFn->getFunctionType(), shufFn, {interleave_table, fwCast(8, simd_and(byte_merge, simd_lomask(8)))});
        Value * high_bits = simd_slli(16, CreateCall(shufFn->getFunctionType(), shufFn, {interleave_table, fwCast(8, simd_srli(8, byte_merge, 4))}), fw);
        Value * lo_move_back = simd_srli(16, low_bits, 8-fw);
        Value * hi_move_fwd = simd_slli(16, high_bits, 8-fw);
        return simd_or(simd_if(1, simd_himask(16), high_bits, low_bits), simd_or(lo_move_back, hi_move_fwd));
    }
    // Otherwise use default AVX2 logic.
    return IDISA_AVX2_Builder::esimd_mergel(fw, a, b);
}

Value * IDISA_AVX512F_Builder::simd_if(unsigned fw, Value * cond, Value * a, Value * b) {
    if ((getVectorBitWidth(a) == AVX512_width) && (fw == 1)) {
        // Form the 8-bit table for simd-if based on the bitwise values from cond, a and b.
        //   (cond, a, b) =  (111), (110), (101), (100), (011), (010), (001), (000)
        // if(cond, a, b) =    1      1      0      0      1      0      1      0    = 0xCA
        return simd_ternary(0xCA, bitCast(cond), bitCast(a), bitCast(b));
    }
    return IDISA_AVX2_Builder::simd_if(fw, cond, a, b);
}

Value * IDISA_AVX512F_Builder::simd_ternary(unsigned char mask, Value * a, Value * b, Value * c) {
    if (getVectorBitWidth(a) == AVX512_width) {
        assert (a->getType() == b->getType());
        assert (b->getType() == c->getType());

        if (mask == 0) {
            return allZeroes();
        }
        if (mask == 0xFF) {
            return allOnes();
        }

        unsigned char not_a_mask = mask & 0x0F;
        unsigned char a_mask = (mask >> 4) & 0x0F;
        if (a_mask == not_a_mask) {
            return simd_binary(a_mask, b, c);
        }

        unsigned char b_mask = ((mask & 0xC0) >> 4) | ((mask & 0x0C) >> 2);
        unsigned char not_b_mask = ((mask & 0x30) >> 2) | (mask & 0x03);
        if (b_mask == not_b_mask) {
            return simd_binary(b_mask, a, c);
        }

        unsigned char c_mask = ((mask & 0x80) >> 4) | ((mask & 0x20) >> 3) | ((mask & 0x08) >> 2) | ((mask & 02) >> 1);
        unsigned char not_c_mask = ((mask & 0x40) >> 3) | ((mask & 0x10) >> 2) | ((mask & 0x04) >> 1) | (mask & 01);
        if (c_mask == not_c_mask) {
            return simd_binary(c_mask, a, b);
        }

        Constant * simd_mask = ConstantInt::get(getInt32Ty(), mask);
        Function * ternLogicFn = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx512_pternlog_d_512);
        Value * args[4] = {fwCast(32, a), fwCast(32, b), fwCast(32, c), simd_mask};
        return bitCast(CreateCall(ternLogicFn->getFunctionType(), ternLogicFn, args));
    }
    return IDISA_Builder::simd_ternary(mask, a, b, c);
}

//  simd_pext and simd_pdep of 512-bit vectors by vector instructions.
//
//  With BMI2, PEXT and PDEP take one field at a time, one per cycle (on one
//  port): 8 cycles per vector of 64-bit fields, and nearly as much again to
//  move the fields to general registers and back.  The algorithm here first
//  computes all that depends on the mask alone, and then takes for each value
//
//    pext:  3 fixed shifts and 3 variable rotates, each with a bit select
//           (VPTERNLOG), and an AND;
//    pdep:  VPMULTISHIFTQB (AVX512-VBMI), 3 fixed shifts with a bit select each,
//           and an AND; without VBMI, 3 variable rotates with a bit select each
//           in place of VPMULTISHIFTQB.
//
//  (For 64-bit fields: one rotate fewer for each halving of the field width.)
//
//  Within bytes, bits move by 1, 2 and 4 as in the compress algorithm of
//  Hacker's Delight (see idisa_builder.cpp), whose prefix XORs of bytes are one
//  VGF2P8AFFINEQB each with GFNI.  Between bytes the packed halves of each field
//  are joined: the high half moves right by the number of 0s in the mask of the
//  low half, a rotate given by the popcount of the low half's mask.  For pdep
//  that is the reverse, but as each byte of the result takes at most 8 successive
//  bits of its field, starting at the popcount of the mask below that byte,
//  VPMULTISHIFTQB fetches them for all bytes at once.
//
//  The bit selects leave bits that were not selected by the mask where they are;
//  they never displace a selected bit, and the final AND removes them.

// The choice, for 64-bit fields, between the vector algorithm, PEXT/PDEP with
// moves to and from general registers, and PEXT/PDEP with each result field
// stored by itself (for kernels that write the results to memory: see
// preferScalarPext and preferScalarPdep).  For narrower fields PEXT and PDEP take
// twice as long for each halving of the field width, and the vector algorithm is
// always used.  The limits are from the kernels of filterbymask.cpp and
// spreadbymask.cpp (tests/filter_spread_merge.cpp, -EnableCycleCounter) on
// Sapphire Rapids, with LLVM 18 and 23, for 1 to 16 streams; the features of older
// CPUs were given by --cpu-features.  The operations by themselves, in core
// cycles per 512-bit block for N values:
//     PEXT or PDEP, with moves                               15 N
//     PEXT or PDEP, result fields stored                      8.5 N
//     vector pext, with GFNI, VBMI2, BITALG... (Ice Lake)     13 + 7.5 N
//     vector pdep, with these and VBMI                        11 + 5 N
//     vector pext or pdep, with AVX512BW only (Skylake)       25 + 7.5 N  (pdep 8 N)
constexpr unsigned MinValuesVectorPextFast = 1;
constexpr unsigned MinValuesVectorPextBW = 3;
constexpr unsigned MaxValuesScalarPextFast = 8;
constexpr unsigned MaxValuesScalarPdepFast = 2;
constexpr unsigned MaxValuesScalarPdepBW = 8;

bool IDISA_AVX512F_Builder::hasVectorPext(unsigned fw, Value * v) const {
    return hasFeature(Feature::AVX512_BW) && (getVectorBitWidth(v) == AVX512_width)
        && ((fw == 8) || (fw == 16) || (fw == 32) || (fw == 64));
}

bool IDISA_AVX512F_Builder::hasFastVectorPext() const {
    return hasFeature(Feature::GFNI) && hasFeature(Feature::AVX512_VBMI)
        && hasFeature(Feature::AVX512_VBMI2) && hasFeature(Feature::AVX512_VPOPCNTDQ)
        && hasFeature(Feature::AVX512_BITALG);
}

// (maskUses: the number of values the mask is applied to in all, as in simd_pext)
bool IDISA_AVX512F_Builder::useVectorPext(unsigned fw, Value * mask, unsigned maskUses) const {
    if (!hasVectorPext(fw, mask)) return false;
    if (!hasFeature(Feature::AVX_BMI2) || (fw < 64)) return true;
    return maskUses >= (hasFastVectorPext() ? MinValuesVectorPextFast : MinValuesVectorPextBW);
}

bool IDISA_AVX512F_Builder::preferScalarPext(unsigned fw, unsigned valueCount) const {
    if (!hasFeature(Feature::AVX_BMI2) || (fw != 64)) return false;
    return !hasFastVectorPext() || (valueCount <= MaxValuesScalarPextFast);
}

// (Provisional, from tests/filter_spread_merge.cpp on a virtual machine: to be set from
// measurements on each of AVX-512, AVX2 and NEON.)
unsigned IDISA_AVX512F_Builder::maxRunsForRunExtraction(unsigned, unsigned valueCount) const {
    return (valueCount >= 4) ? 2 : 1;
}

unsigned IDISA_AVX2_Builder::maxRunsForRunExtraction(unsigned, unsigned valueCount) const {
    if (hasFeature(Feature::AVX_BMI2)) return (valueCount >= 8) ? 1 : 0;
    return (valueCount >= 4) ? 2 : 0;
}

// (From tests/filter_spread_merge.cpp on Sapphire Rapids with 1, 8 and 16 streams: see
// doc/working/spread-by-mask.md.  With PDEP, words take half the time of vectors on AVX2; on
// AVX-512 they take as long with 1 stream, and longer with more.  Shifts for few runs save time
// only without PDEP.)
bool IDISA_AVX2_Builder::preferSpreadByWords(unsigned) const {
    return hasFeature(Feature::AVX_BMI2);
}

bool IDISA_AVX2_Builder::preferSpreadByRuns(unsigned streamCount) const {
    return !hasFeature(Feature::AVX_BMI2) && (streamCount >= 4);
}

bool IDISA_AVX512F_Builder::preferSpreadByWords(unsigned) const {
    return false;
}

bool IDISA_AVX512F_Builder::preferSpreadByRuns(unsigned) const {
    return false;
}

bool IDISA_AVX512F_Builder::preferScalarPdep(unsigned fw, unsigned valueCount) const {
    if (!hasFeature(Feature::AVX_BMI2) || (fw != 64)) return false;
    return valueCount <= (hasFastVectorPext() ? MaxValuesScalarPdepFast : MaxValuesScalarPdepBW);
}

IDISA_AVX512F_Builder::ByteMoves IDISA_AVX512F_Builder::pextByteMoves(Value * mask) {
    const bool gfni = hasFeature(Feature::GFNI);
    Value * m = fwCast(64, mask);
    auto splat8 = [&](unsigned byte) { return fwCast(64, getSplat(64, getInt8(byte))); };
    // Bit i of each byte: the parity of the bits of x selected by byte 7 - i of the matrix.
    auto affine = [&](Value * x, uint64_t matrix, unsigned complement) {
        Function * const f = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_vgf2p8affineqb_512);
        return fwCast(64, CreateCall(f->getFunctionType(), f, {fwCast(8, x), fwCast(8, getSplat(8, getInt64(matrix))), getInt8(complement)}));
    };
    auto prefixXor8 = [&](Value * x) -> Value * {
        if (gfni) return affine(x, 0x0103070F1F3F7FFFULL, 0);
        x = CreateXor(x, fwCast(64, simd_add(8, x, x)));
        x = fwCast(64, simd_ternary(0x78, x, CreateShl(x, 2), splat8(0xFC)));   // x ^ ((x << 2) & 0xFC)
        return fwCast(64, simd_ternary(0x78, x, CreateShl(x, 4), splat8(0xF0)));
    };
    // mk: the bits with a 0 of the mask immediately to their right (within the byte)
    // mp: the bits with an odd number of 0s to their right
    Value * const m2 = fwCast(64, simd_add(8, m, m));
    Value * mk = nullptr;
    Value * mp = nullptr;
    if (gfni) {
        mp = affine(m, 0x000103070F1F3F7FULL, 0xAA);
    } else {
        mk = CreateAnd(CreateNot(m2), splat8(0xFE));
        mp = prefixXor8(mk);
    }
    ByteMoves r;
    for (unsigned i = 0; i < 3; i++) {
        r.source[i] = CreateAnd(mp, m);
        r.target[i] = CreateLShr(r.source[i], 1U << i);  // (the bits stay within their bytes)
        m = fwCast(64, simd_ternary(0xBA, m, mp, r.target[i]));  // (m & ~mp) | target
        if (i < 2) {
            // the 0s left to be counted: every other one of mk
            mk = (i == 0) ? fwCast(64, simd_ternary(0x02, m2, mp, splat8(0xFE))) : CreateAnd(mk, CreateNot(mp));
            mp = prefixXor8(mk);
        }
    }
    r.packed = m;
    return r;
}

// The popcount of the low half of each field of the mask (fw 16, 32 or 64).
Value * IDISA_AVX512F_Builder::popcountOfLowHalves(unsigned fw, Value * mask, Value * bytePopcounts) {
    Value * c = bytePopcounts;
    if ((fw == 64) ? hasFeature(Feature::AVX512_VPOPCNTDQ) : ((fw == 32) && hasFeature(Feature::AVX512_BITALG))) {
        c = CreatePopcount(fwCast(fw/2, mask));
    } else {
        for (unsigned w = 16; w < fw; w *= 2) {
            c = simd_add(w, simd_select_lo(w, c), simd_srli(w, c, w/2));
        }
    }
    return fwCast(fw, simd_select_lo(fw, c));
}

static Value * rotateLeft(IDISA_Builder & b, Value * v, Value * amount) {
    Function * const f = Intrinsic::getOrInsertDeclaration(b.getModule(), Intrinsic::fshl, v->getType());
    return b.CreateCall(f->getFunctionType(), f, {v, v, amount});
}

static Value * rotateRight(IDISA_Builder & b, Value * v, Value * amount) {
    Function * const f = Intrinsic::getOrInsertDeclaration(b.getModule(), Intrinsic::fshr, v->getType());
    return b.CreateCall(f->getFunctionType(), f, {v, v, amount});
}

std::vector<Value *> IDISA_AVX512F_Builder::simd_pext(unsigned fw, std::vector<Value *> v, Value * extract_mask, unsigned maskUses) {
    if (!useVectorPext(fw, extract_mask, std::max<unsigned>(maskUses, v.size()))) {
        return IDISA_AVX2_Builder::simd_pext(fw, v, extract_mask, maskUses);
    }
    Value * const mask = fwCast(64, extract_mask);
    const ByteMoves moves = pextByteMoves(mask);
    // To join the halves of fields of width w, the high half moves right by
    // w/2 - n, where n is the number of 1s in the mask of the low half: that is
    // a left rotate by w/2 + n (mod w).  It is selected from bit n of the field.
    std::vector<Value *> rotates;
    std::vector<Value *> selects;
    Value * const bytePopcounts = (fw > 8) ? CreatePopcount(fwCast(8, mask)) : nullptr;
    for (unsigned w = 16; w <= fw; w *= 2) {
        const unsigned n = AVX512_width / w;
        Value * const lowCount = popcountOfLowHalves(w, mask, bytePopcounts);
        if ((w == 16) && !hasFeature(Feature::AVX512_VBMI2)) {
            // (no 16-bit rotates)
            rotates.push_back(CreateSub(getSplat(n, getInt16(8)), lowCount));
            selects.push_back(CreateShl(Constant::getAllOnesValue(lowCount->getType()), lowCount));
        } else {
            rotates.push_back(CreateXor(lowCount, getSplat(n, getIntN(w, w/2))));
            selects.push_back(rotateLeft(*this, getSplat(n, ConstantInt::get(getContext(), APInt::getHighBitsSet(w, w/2))), rotates.back()));
        }
    }
    // The low popcount bits of each field (by VPSLLV, which gives 0 for a shift by fw).
    Value * packedMask = moves.packed;
    if (fw > 8) {
        const auto id = (fw == 64) ? Intrinsic::x86_avx512_psllv_q_512 : (fw == 32) ? Intrinsic::x86_avx512_psllv_d_512 : Intrinsic::x86_avx512_psllv_w_512;
        Value * count = nullptr;
        if ((fw >= 32) ? hasFeature(Feature::AVX512_VPOPCNTDQ) : hasFeature(Feature::AVX512_BITALG)) {
            count = CreatePopcount(fwCast(fw, mask));
        } else {
            count = bytePopcounts;
            for (unsigned w = 16; w <= fw; w *= 2) {
                count = simd_add(w, simd_select_lo(w, count), simd_srli(w, count, w/2));
            }
        }
        Function * const sllv = Intrinsic::getOrInsertDeclaration(getModule(), id);
        packedMask = fwCast(64, CreateNot(CreateCall(sllv->getFunctionType(), sllv, {Constant::getAllOnesValue(fwVectorType(fw)), fwCast(fw, count)})));
    }
    std::vector<Value *> r(v.size());
    for (unsigned j = 0; j < v.size(); j++) {
        Value * x = fwCast(64, v[j]);
        for (unsigned i = 0; i < 3; i++) {
            x = fwCast(64, simd_if(1, moves.target[i], CreateLShr(x, 1U << i), x));
        }
        for (unsigned i = 0, w = 16; w <= fw; i++, w *= 2) {
            Value * const f = fwCast(w, x);
            Value * const moved = ((w == 16) && !hasFeature(Feature::AVX512_VBMI2)) ? CreateLShr(f, rotates[i]) : rotateLeft(*this, f, rotates[i]);
            x = fwCast(64, simd_if(1, fwCast(64, selects[i]), fwCast(64, moved), x));
        }
        r[j] = fwCast(fw, CreateAnd(x, packedMask));
    }
    return r;
}

Value * IDISA_AVX512F_Builder::simd_pdep(unsigned fw, Value * v, Value * deposit_mask) {
    return simd_pdep(fw, std::vector<Value *>{v}, deposit_mask)[0];
}

std::vector<Value *> IDISA_AVX512F_Builder::simd_pdep(unsigned fw, std::vector<Value *> v, Value * deposit_mask, unsigned maskUses) {
    if (!useVectorPext(fw, deposit_mask, std::max<unsigned>(maskUses, v.size()))) {
        std::vector<Value *> r(v.size());
        for (unsigned j = 0; j < v.size(); j++) {
            r[j] = IDISA_AVX2_Builder::simd_pdep(fw, v[j], deposit_mask);
        }
        return r;
    }
    Value * const mask = fwCast(64, deposit_mask);
    const ByteMoves moves = pextByteMoves(mask);
    const bool multishift = hasFeature(Feature::AVX512_VBMI);
    Value * const bytePopcounts = (fw > 8) ? CreatePopcount(fwCast(8, mask)) : nullptr;
    Value * offsets = nullptr;          // with VPMULTISHIFTQB: of the bits of each byte in the 64-bit lane
    std::vector<Value *> rotates;       // without: the reverse of the rotates of simd_pext
    if ((fw > 8) && multishift) {
        // the sum of the popcounts of the lower bytes of the field
        offsets = simd_slli(fw, bytePopcounts, 8);
        for (unsigned s = 8; (s < fw) && (fw > 16); s *= 2) {
            offsets = simd_add(8, offsets, simd_slli(fw, offsets, s));
        }
        if (fw < 64) {
            SmallVector<Constant *, 64> base(64);
            for (unsigned i = 0; i < 64; i++) {
                base[i] = getInt8(((i * 8) % 64) & ~(fw - 1));
            }
            offsets = simd_add(8, offsets, ConstantVector::get(base));
        }
    } else {
        for (unsigned w = 16; w <= fw; w *= 2) {
            const unsigned n = AVX512_width / w;
            Value * const lowCount = popcountOfLowHalves(w, mask, bytePopcounts);
            rotates.push_back(((w == 16) && !hasFeature(Feature::AVX512_VBMI2))
                              ? CreateSub(getSplat(n, getInt16(8)), lowCount)
                              : CreateXor(lowCount, getSplat(n, getIntN(w, w/2))));
        }
    }
    std::vector<Value *> r(v.size());
    for (unsigned j = 0; j < v.size(); j++) {
        Value * x = fwCast(64, v[j]);
        if (offsets) {
            Function * const f = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::x86_avx512_pmultishift_qb_512);
            x = fwCast(64, CreateCall(f->getFunctionType(), f, {fwCast(8, offsets), fwCast(8, x)}));
        } else {
            for (unsigned i = rotates.size(), w = fw; i-- > 0; w /= 2) {
                Value * const f = fwCast(w, x);
                Value * const moved = ((w == 16) && !hasFeature(Feature::AVX512_VBMI2)) ? CreateShl(f, rotates[i]) : rotateRight(*this, f, rotates[i]);
                x = fwCast(64, simd_if(1, fwCast(64, simd_himask(w)), fwCast(64, moved), x));
            }
        }
        for (unsigned i = 3; i-- > 0; ) {
            x = fwCast(64, simd_if(1, moves.source[i], CreateShl(x, 1U << i), x));
        }
        r[j] = fwCast(fw, CreateAnd(x, mask));
    }
    return r;
}

// Long addition: 64-bit sums, with the carries generated by the lanes and those
// passing through lanes of all ones resolved in general registers by one addition.
std::pair<Value *, Value *> IDISA_AVX512F_Builder::bitblock_add_with_carry(Value * e1, Value * e2, Value * carryin) {
    if (getVectorBitWidth(e1) == AVX512_width && carryin->getType()->isIntegerTy()) {
        Type * const i32 = getInt32Ty();
        auto toMask = [&](Value * v) { return CreateZExt(CreateBitCast(v, getInt8Ty()), i32); };
        Value * a = fwCast(64, e1), * b = fwCast(64, e2);
        Value * sum = CreateAdd(a, b);
        Value * gen = toMask(CreateICmpULT(sum, b));
        Value * prop = toMask(CreateICmpEQ(sum, Constant::getAllOnesValue(sum->getType())));
        Value * c = CreateOr(CreateShl(gen, 1), CreateZExtOrTrunc(carryin, i32));
        Value * inc = CreateXor(CreateAdd(c, prop), prop);
        Value * incMask = CreateBitCast(CreateTrunc(inc, getInt8Ty()), FixedVectorType::get(getInt1Ty(), 8));
        Value * result = CreateSub(sum, CreateSExt(incMask, sum->getType()));
        return std::make_pair(CreateZExtOrTrunc(CreateLShr(inc, 8), carryin->getType()), bitCast(result));
    }
    return IDISA_AVX2_Builder::bitblock_add_with_carry(e1, e2, carryin);
}

std::pair<Value *, Value *> IDISA_AVX512F_Builder::bitblock_subtract_with_borrow(Value * e1, Value * e2, Value * borrowin) {
    if (getVectorBitWidth(e1) == AVX512_width && borrowin->getType()->isIntegerTy()) {
        Type * const i32 = getInt32Ty();
        auto toMask = [&](Value * v) { return CreateZExt(CreateBitCast(v, getInt8Ty()), i32); };
        Value * a = fwCast(64, e1), * b = fwCast(64, e2);
        Value * diff = CreateSub(a, b);
        Value * gen = toMask(CreateICmpULT(a, b));
        Value * prop = toMask(CreateICmpEQ(diff, Constant::getNullValue(diff->getType())));
        Value * c = CreateOr(CreateShl(gen, 1), CreateZExtOrTrunc(borrowin, i32));
        Value * dec = CreateXor(CreateAdd(c, prop), prop);
        Value * decMask = CreateBitCast(CreateTrunc(dec, getInt8Ty()), FixedVectorType::get(getInt1Ty(), 8));
        Value * result = CreateAdd(diff, CreateSExt(decMask, diff->getType()));
        return std::make_pair(CreateZExtOrTrunc(CreateLShr(dec, 8), borrowin->getType()), bitCast(result));
    }
    return IDISA_AVX2_Builder::bitblock_subtract_with_borrow(e1, e2, borrowin);
}

std::pair<Value *, Value *> IDISA_AVX512F_Builder::bitblock_advance(Value * a, Value * shiftin, unsigned shift) {
    if (getVectorBitWidth(a) == AVX512_width) {
        if (shift == 1 && shiftin->getType() == getInt8Ty()) {
            const uint32_t fw = 64;
            Value * const ci_mask = CreateBitCast(shiftin, FixedVectorType::get(getInt1Ty(), 8));
            Value * const v8xi64_1 = simd_fill(fw, ConstantInt::get(getInt64Ty(), 0x8000000000000000));
            Value * const ecarry_in = CreateSelect(ci_mask, v8xi64_1, Constant::getNullValue(FixedVectorType::get(getInt64Ty(), 8)));
            Value * const a1 = mvmd_dslli(fw, a, ecarry_in, shift);
            Value * const result = simd_or(CreateLShr(a1, fw - shift), CreateShl(fwCast(fw, a), shift));

            std::vector<Constant *> v(8, ConstantInt::get(getInt64Ty(), (uint64_t) -1));
            v[7] = ConstantInt::get(getInt64Ty(), 0x7fffffffffffffff);
            Value * const v8xi64_cout_mask = ConstantVector::get(ArrayRef<Constant *>(v));
            Value * shiftout = CreateICmpUGT(a, v8xi64_cout_mask);
            shiftout = CreateBitCast(shiftout, getInt8Ty());
            return std::make_pair(shiftout, result);
        }
    }
    return IDISA_AVX2_Builder::bitblock_advance(a, shiftin, shift);
}

IDISA_AVX_Builder::IDISA_AVX_Builder(LLVMContext & C, const FeatureSet & featureSet, unsigned vectorWidth, unsigned laneWidth)
: llvm::IRBuilder<>(C)
, IDISA_Builder(C, featureSet, AVX_width, vectorWidth, laneWidth)
, IDISA_SSE2_Builder(C, featureSet, vectorWidth, laneWidth) {

}

IDISA_AVX2_Builder::IDISA_AVX2_Builder(LLVMContext & C, const FeatureSet & featureSet, unsigned vectorWidth, unsigned laneWidth)
: llvm::IRBuilder<>(C)
, IDISA_Builder(C, featureSet, AVX_width, vectorWidth, laneWidth)
, IDISA_AVX_Builder(C, featureSet, vectorWidth, laneWidth) {

}

IDISA_AVX512F_Builder::IDISA_AVX512F_Builder(LLVMContext & C, const FeatureSet & featureSet, unsigned vectorWidth, unsigned laneWidth)
: llvm::IRBuilder<>(C)
, IDISA_Builder(C, featureSet, AVX512_width, vectorWidth, laneWidth)
, IDISA_AVX2_Builder(C, featureSet, vectorWidth, laneWidth) {

}

}
