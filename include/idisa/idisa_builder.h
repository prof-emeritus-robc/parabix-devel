#pragma once

/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#include <idisa/CBuilder.h>
#include <llvm/IR/DerivedTypes.h>
#include <bitset>
#include <string>

namespace llvm { class Constant; }
namespace llvm { class LoadInst; }
namespace llvm { class Module; }
namespace llvm { class Value; }
namespace llvm { class StringRef; }

namespace IDISA {

extern std::string IDISA_Experiment;

using FixedVectorType = llvm::FixedVectorType;

bool isStreamTy(const llvm::Type * const t);

bool isStreamSetTy(const llvm::Type * const t);

unsigned getNumOfStreams (const llvm::Type * const t);

unsigned getStreamFieldWidth (const llvm::Type * const t);

unsigned getVectorBitWidth(llvm::Value * vec);

// not an exhaustive list; can be extended but keep __Count as the last entry
enum class Feature : size_t {
    AVX_BMI,
    AVX_BMI2,
    // ---------------
    AVX512_CD,
    AVX512_BW,
    AVX512_DQ,
    AVX512_VL,
    AVX512_VBMI,
    AVX512_VBMI2,
    AVX512_VPOPCNTDQ,
    AVX512_BITALG,
    // ---------------
    GFNI,
    // ---------------
    AES,        // of ARM: LLVM's name for the extension that also has PMULL of 64-bit values
    __Count
};

//
// The following shuffle modes control what happens when an index value exceeds
// the number of entries in the given table.
enum class ShuffleMode {TruncateIndex, ZeroOnIndexOver, ZeroOnHighIndexBit};

class IDISA_Builder : public CBuilder {

public:

    using FeatureSet = std::bitset<(size_t)Feature::__Count>;

    IDISA_Builder(llvm::LLVMContext & C, const FeatureSet & featureSet,
                  unsigned nativeVectorWidth, unsigned vectorWidth, unsigned laneWidth, unsigned maxShiftFw = 64, unsigned minShiftFw = 16);

    bool hasFeature(const IDISA::Feature feature) const LLVM_READNONE {
        return mFeatureSet.test((size_t)feature);
    }

    virtual ~IDISA_Builder();

    virtual std::string getBuilderUniqueName() = 0;  // A name uniquely identifying builder/bitBlockWidth/stride.

    llvm::Value * bitCast(llvm::Value * a) {
        return fwCast(mLaneWidth, a);
    }

    unsigned getBitBlockWidth() const {
        return mBitBlockWidth;
    }

    llvm::Constant * allZeroes() const {
        return mZeroInitializer;
    }

    unsigned getLaneWidth() const { return mLaneWidth; }

    llvm::IntegerType * getLaneTy() const { return llvm::Type::getIntNTy(getContext(), mLaneWidth); }

    llvm::Constant * allOnes() const {
        return mOneInitializer;
    }

    llvm::Constant * getConstantVectorSequence(unsigned fw, unsigned first, unsigned last, unsigned by = 1);

    llvm::Constant * getRepeatingConstantVectorSequence(unsigned fw, unsigned repeat, unsigned first, unsigned last, unsigned by = 1);

    llvm::Value * CreateHalfVectorHigh(llvm::Value *);

    llvm::Value * CreateHalfVectorLow(llvm::Value *);

    llvm::Value * CreateDoubleVector(llvm::Value * lo, llvm::Value * hi);

    llvm::Constant * getSplat(const unsigned fieldCount, llvm::Constant * Elt);

    llvm::LoadInst * CreateBlockAlignedLoad(llvm::Type * type, llvm::Value * const ptr) {
        return CreateAlignedLoad(type, ptr, mBitBlockWidth / 8);
    }

    llvm::StoreInst * CreateBlockAlignedStore(llvm::Value * const value, llvm::Value * const ptr) {
        return CreateAlignedStore(value, ptr, mBitBlockWidth / 8);
    }

    llvm::Value * CreateBlockAlignedMalloc(llvm::Value * size) {
        return CreateAlignedMalloc(size, mBitBlockWidth / 8);
    }
    
    FixedVectorType * fwVectorType(const unsigned fw);

    llvm::Constant * simd_himask(unsigned fw);
    llvm::Constant * simd_lomask(unsigned fw);

    llvm::Constant * simd_himask(unsigned vector_width, unsigned fw);
    llvm::Constant * simd_lomask(unsigned vector_width, unsigned fw);

    llvm::Value * simd_select_hi(unsigned fw, llvm::Value * a);
    llvm::Value * simd_select_lo(unsigned fw, llvm::Value * a);

    virtual llvm::Value * simd_fill(unsigned fw, llvm::Value * a);

    virtual llvm::Value * simd_fill(unsigned vector_width, unsigned fw, llvm::Value * a);

    virtual llvm::Value * simd_add(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_sub(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_mult(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_eq(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_ne(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_gt(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_ge(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_lt(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_le(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_ugt(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_ult(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_ule(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_uge(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_max(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_umax(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_min(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_umin(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * simd_if(unsigned fw, llvm::Value * cond, llvm::Value * a, llvm::Value * b);
    //
    // Return a logic expression in terms of bitwise And, Or and Not for an
    // arbitrary two-operand boolean function corresponding to a 4-bit truth table mask.
    // The 4-bit mask dcba specifies the two-operand function fn defined by
    // the following table.
    //  bit_1  bit_0   fn
    //    0      0     a
    //    0      1     b
    //    1      0     c
    //    1      1     d
    llvm::Value * simd_binary(unsigned char mask, llvm::Value * bit_1, llvm::Value * bit_0);

    //
    // Return a logic expression in terms of bitwise And, Or and Not for an
    // arbitrary three-operand boolean function corresponding to an 8-bit truth table mask.
    // The 8-bit mask hgfedcba specifies the three-operand function fn defined by
    // the following table.
    //  bit_2  bit_1  bit_0   fn
    //    0      0      0     a
    //    0      0      1     b
    //    0      1      0     c
    //    0      1      1     d
    //    1      0      0     e
    //    1      0      1     f
    //    1      1      0     g
    //    1      1      1     h
    virtual llvm::Value * simd_ternary(unsigned char mask, llvm::Value * bit_2, llvm::Value * bit_1, llvm::Value * bit_0);

    virtual llvm::Value * simd_slli(unsigned fw, llvm::Value * a, unsigned shift);
    virtual llvm::Value * simd_srli(unsigned fw, llvm::Value * a, unsigned shift);
    virtual llvm::Value * simd_srai(unsigned fw, llvm::Value * a, unsigned shift);
    virtual llvm::Value * simd_sllv(unsigned fw, llvm::Value * a, llvm::Value * shifts);
    virtual llvm::Value * simd_srlv(unsigned fw, llvm::Value * a, llvm::Value * shifts);
    virtual llvm::Value * simd_rotl(unsigned fw, llvm::Value * a, llvm::Value * rotates);
    virtual llvm::Value * simd_rotr(unsigned fw, llvm::Value * a, llvm::Value * rotates);

    virtual std::vector<llvm::Value *> simd_pext(unsigned fw, std::vector<llvm::Value *>, llvm::Value * extract_mask, unsigned maskUses = 0);
    llvm::Value * simd_pext(unsigned fw, llvm::Value * v, llvm::Value * extract_mask);
    virtual llvm::Value * CreatePextract(llvm::Value * v, llvm::Value * mask, const llvm::Twine Name = "");
    virtual llvm::Value * simd_pdep(unsigned fw, llvm::Value * v, llvm::Value * deposit_mask);
    // simd_pext and simd_pdep of several values under one mask: give them together
    // (the mask's own work is then done once, by a different algorithm).  maskUses
    // is the number of values the caller applies the mask to in all, by simd_pext
    // and simd_pdep (if more than these values); the mask's work is then shared
    // by the calls as common subexpressions in one basic block.
    virtual std::vector<llvm::Value *> simd_pdep(unsigned fw, std::vector<llvm::Value *> v, llvm::Value * deposit_mask, unsigned maskUses = 0);
    virtual llvm::Value * CreatePdeposit(llvm::Value * v, llvm::Value * mask, const llvm::Twine Name = "");
    // Whether a kernel that writes the results of simd_pext or simd_pdep of valueCount
    // values (streams) under one mask to memory should use CreatePextract or
    // CreatePdeposit on each field, storing each result field by itself, instead.
    virtual bool preferScalarPext(unsigned fw, unsigned valueCount) const { return false; }
    virtual bool preferScalarPdep(unsigned fw, unsigned valueCount) const { return false; }
    // Whether mvmd_shuffle of 16 bytes (by indices of up to 15) is one instruction.
    virtual bool hasByteShuffle() const { return false; }
    // For SpreadByMask of a number of bit streams, whether to deposit the bits of each 64-bit
    // word by itself (CreatePdeposit), without expanding a block of them first.
    virtual bool preferSpreadByWords(unsigned streamCount) const { return false; }
    // Whether CreatePextract and CreatePdeposit of 64-bit values are single instructions.
    virtual bool hasScalarPextPdep() const { return false; }
    // Otherwise, whether to deposit the bits by shifts instead of simd_pdep in blocks with at
    // most 2 runs of 1s in each 64-bit field of the mask.
    virtual bool preferSpreadByRuns(unsigned streamCount) const { return streamCount >= 4; }
    // The prefix XOR of each field: bit i is the XOR of bits 0..i of its field.
    virtual llvm::Value * simd_prefix_xor(unsigned fw, llvm::Value * a);
    // The move masks of simd_pext and simd_pdep: everything that depends on the mask alone.
    std::vector<llvm::Value *> simd_pext_move_masks(unsigned fw, llvm::Value * mask);
    virtual llvm::Value * simd_any(unsigned fw, llvm::Value * a);
    virtual llvm::Value * simd_popcount(unsigned fw, llvm::Value * a);
    virtual llvm::Value * hsimd_partial_sum(unsigned fw, llvm::Value * a);
    virtual llvm::Value * simd_cttz(unsigned fw, llvm::Value * a);

    virtual llvm::Value * simd_bitreverse(unsigned fw, llvm::Value * a);

    virtual llvm::Value * esimd_mergeh(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * esimd_mergel(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * esimd_bitspread(unsigned vec_width, unsigned fw, llvm::Value * bitmask);

    virtual llvm::Value * hsimd_packh(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * hsimd_packl(unsigned fw, llvm::Value * a, llvm::Value * b);
    // Pack signed values with signed/unsigned saturation.
    virtual llvm::Value * hsimd_packss(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * hsimd_packus(unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * hsimd_packh_in_lanes(unsigned lanes, unsigned fw, llvm::Value * a, llvm::Value * b);
    virtual llvm::Value * hsimd_packl_in_lanes(unsigned lanes, unsigned fw, llvm::Value * a, llvm::Value * b);

    virtual llvm::Value * hsimd_signmask(unsigned fw, llvm::Value * a);

    virtual llvm::Value * mvmd_extract(unsigned fw, llvm::Value * a, unsigned fieldIndex);
    virtual llvm::Value * mvmd_insert(unsigned fw, llvm::Value * blk, llvm::Value * elt, unsigned fieldIndex);

    virtual llvm::Value * mvmd_sll(unsigned fw, llvm::Value * value, llvm::Value * shift, const bool safe = false);
    virtual llvm::Value * mvmd_srl(unsigned fw, llvm::Value * value, llvm::Value * shift, const bool safe = false);
    virtual llvm::Value * mvmd_slli(unsigned fw, llvm::Value * a, unsigned shift);
    virtual llvm::Value * mvmd_srli(unsigned fw, llvm::Value * a, unsigned shift);
    virtual llvm::Value * mvmd_dslli(unsigned fw, llvm::Value * a, llvm::Value * b, unsigned shift);
    virtual llvm::Value * mvmd_dsll(unsigned fw, llvm::Value * a, llvm::Value * b, llvm::Value * shift);
    virtual llvm::Value * mvmd_shuffle(unsigned fw, llvm::Value * data_table, llvm::Value * index_vector,
                                       ShuffleMode m = ShuffleMode::TruncateIndex);
    virtual llvm::Value * mvmd_shuffle2(unsigned fw, llvm::Value * table0, llvm::Value * table1, llvm::Value * index_vector,
                                        ShuffleMode m = ShuffleMode::TruncateIndex);
    virtual llvm::Value * mvmd_compress(unsigned fw, llvm::Value * a, llvm::Value * select_mask);
    virtual llvm::Value * mvmd_expand(unsigned fw, llvm::Value * a, llvm::Value * select_mask);


    virtual llvm::Value * bitblock_any(llvm::Value * a);
    // full add producing {carryout, sum}
    virtual std::pair<llvm::Value *, llvm::Value *> bitblock_add_with_carry(llvm::Value * a, llvm::Value * b, llvm::Value * carryin);
    virtual std::pair<llvm::Value *, llvm::Value *> bitblock_subtract_with_borrow(llvm::Value * a, llvm::Value * b, llvm::Value * borrowin);
    // full shift producing {shiftout, shifted}
    virtual std::pair<llvm::Value *, llvm::Value *> bitblock_advance(llvm::Value * a, llvm::Value * shiftin, unsigned shift);
    virtual std::pair<llvm::Value *, llvm::Value *> bitblock_indexed_advance(llvm::Value * a, llvm::Value * index_strm, llvm::Value * shiftin, unsigned shift);

    virtual llvm::Value * bitblock_mask_from(llvm::Value * const position, const bool safe = false);
    virtual llvm::Value * bitblock_mask_to(llvm::Value * const position, const bool safe = false);
    virtual llvm::Value * bitblock_set_bit(llvm::Value * const position, const bool safe = false);

    // returns a scalar with the popcount of this block
    llvm::Value * bitblock_popcount(llvm::Value * const to_count);

    virtual void CreateBaseFunctions() {}

    llvm::Value * simd_and(llvm::Value * a, llvm::Value * b, llvm::StringRef s = llvm::StringRef());
    llvm::Value * simd_or(llvm::Value * a, llvm::Value * b, llvm::StringRef s = llvm::StringRef());
    llvm::Value * simd_xor(llvm::Value * a, llvm::Value * b, llvm::StringRef s = llvm::StringRef());
    llvm::Value * simd_not(llvm::Value * a, llvm::StringRef s = llvm::StringRef());
    llvm::Value * fwCast(unsigned fw, llvm::Value * a);

    inline FixedVectorType * getBitBlockType() const {
        return mBitBlockType;
    }

    static FixedVectorType * LLVM_READNONE getStreamTy(llvm::LLVMContext & C, const unsigned FieldWidth = 1) {
        return FixedVectorType::get(llvm::IntegerType::getIntNTy(C, FieldWidth), static_cast<unsigned>(0));
    }

    static llvm::ArrayType * LLVM_READNONE getStreamSetTy(llvm::LLVMContext & C, const unsigned NumElements = 1, const unsigned FieldWidth = 1) {
        return llvm::ArrayType::get(getStreamTy(C, FieldWidth), NumElements);
    }

    FixedVectorType * getStreamTy(const unsigned FieldWidth = 1) {
        return getStreamTy(getContext(), FieldWidth);
    }

    llvm::ArrayType * getStreamSetTy(const unsigned NumElements = 1, const unsigned FieldWidth = 1) {
        return getStreamSetTy(getContext(), NumElements, FieldWidth);
    }

    llvm::CallInst * CallPrintRegister(llvm::StringRef regName, llvm::Value * const value, const STD_FD fd = STD_FD::STD_ERR);

protected:
    [[noreturn]] void UnsupportedFieldWidthError(const unsigned FieldWidth, std::string op_name);

    llvm::Constant * bit_interleave_byteshuffle_table(unsigned fw);  // support function for merge using shuffles.

    const unsigned              mNativeBitBlockWidth;
    const unsigned              mBitBlockWidth;
    const unsigned              mLaneWidth;
    const unsigned              MAX_NATIVE_SIMD_SHIFT;
    const unsigned              MIN_NATIVE_SIMD_SHIFT;
    FixedVectorType * const     mBitBlockType;
    llvm::Constant * const      mZeroInitializer;
    llvm::Constant * const      mOneInitializer;
    llvm::Constant *            mPrintRegisterFunction;
    const FeatureSet            mFeatureSet;
};

}
