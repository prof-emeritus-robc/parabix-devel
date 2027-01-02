#pragma once

/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <idisa/idisa_builder.h>

namespace IDISA {

constexpr unsigned SSE_width = 128;
    
class IDISA_SSE_Builder : public virtual IDISA_Builder {
public:
    static constexpr unsigned NativeBitBlockWidth = SSE_width;
    IDISA_SSE_Builder(llvm::LLVMContext & C, const FeatureSet & featureSet, unsigned bitBlockWidth, unsigned laneWidth)
    : llvm::IRBuilder<>(C)
    , IDISA_Builder(C, featureSet, SSE_width, bitBlockWidth, laneWidth) {

    }

    virtual std::string getBuilderUniqueName() override;
    llvm::Value * hsimd_signmask(unsigned fw, llvm::Value * a) override;
    llvm::Value * mvmd_compress(unsigned fw, llvm::Value * a, llvm::Value * select_mask) override;
    ~IDISA_SSE_Builder() {}
protected:
    // The byte shuffle of a 128-bit vector (PSHUFB, SSSE3), also for the builders of wider vectors.
    llvm::Value * shuffleBytes(llvm::Value * data_table, llvm::Value * index_vector, ShuffleMode mode);
public:
};

class IDISA_SSE2_Builder : public IDISA_SSE_Builder {
public:
    static constexpr unsigned NativeBitBlockWidth = SSE_width;
    IDISA_SSE2_Builder(llvm::LLVMContext & C, const FeatureSet & featureSet, unsigned bitBlockWidth, unsigned laneWidth)
    : llvm::IRBuilder<>(C)
    , IDISA_Builder(C, featureSet, SSE_width, bitBlockWidth, laneWidth)
    , IDISA_SSE_Builder(C, featureSet, bitBlockWidth, laneWidth) {

    }

    virtual std::string getBuilderUniqueName() override;
    llvm::Value * hsimd_signmask(unsigned fw, llvm::Value * a) override;
    llvm::Value * hsimd_packh(unsigned fw, llvm::Value * a, llvm::Value * b) override;
    llvm::Value * hsimd_packl(unsigned fw, llvm::Value * a, llvm::Value * b) override;
    llvm::Value * hsimd_packus(unsigned fw, llvm::Value * a, llvm::Value * b) override;
    llvm::Value * mvmd_shuffle(unsigned fw, llvm::Value * data_table, llvm::Value * index_vector,
                               ShuffleMode m = ShuffleMode::TruncateIndex) override;
    virtual std::vector<llvm::Value *> simd_pext(unsigned fw, std::vector<llvm::Value *>, llvm::Value * extract_mask, unsigned maskUses = 0) override;
    llvm::Value * simd_bitreverse(unsigned fw, llvm::Value * a) override;
    ~IDISA_SSE2_Builder() {}
protected:
    // simd_bitreverse for the x86 builders: GFNI where IDISA has the feature,
    // else PSHUFB nibble tables (by LLVM's bitreverse) where pshufb is true.
    llvm::Value * x86_simd_bitreverse(unsigned fw, llvm::Value * a, bool pshufb);
};

class IDISA_SSSE3_Builder : public IDISA_SSE2_Builder {
public:
    static constexpr unsigned NativeBitBlockWidth = SSE_width;
    IDISA_SSSE3_Builder(llvm::LLVMContext & C, const FeatureSet & featureSet, unsigned bitBlockWidth, unsigned laneWidth)
    : llvm::IRBuilder<>(C)
    , IDISA_Builder(C, featureSet, SSE_width, bitBlockWidth, laneWidth)
    , IDISA_SSE2_Builder(C, featureSet, bitBlockWidth, laneWidth) {

    }
    
    virtual std::string getBuilderUniqueName() override;
    llvm::Value * esimd_mergeh(unsigned fw, llvm::Value * a, llvm::Value * b) override;
    llvm::Value * esimd_mergel(unsigned fw, llvm::Value * a, llvm::Value * b) override;
    llvm::Value * mvmd_shuffle(unsigned fw, llvm::Value * data_table, llvm::Value * index_vector,
                               ShuffleMode m = ShuffleMode::TruncateIndex) override;
    llvm::Value * mvmd_compress(unsigned fw, llvm::Value * a, llvm::Value * select_mask) override;
    llvm::Value * mvmd_expand(unsigned fw, llvm::Value * a, llvm::Value * select_mask) override;
    llvm::Value * simd_bitreverse(unsigned fw, llvm::Value * a) override;
    bool hasByteShuffle() const override { return true; }
    ~IDISA_SSSE3_Builder() {}

};

}

