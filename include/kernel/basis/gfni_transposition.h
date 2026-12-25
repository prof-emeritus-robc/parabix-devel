#pragma once

/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/core/kernel_builder.h>
#include <toolchain/toolchain.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/IntrinsicsX86.h>
#include <llvm/IR/Module.h>
#include <functional>

#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
#define PARABIX_GET_INTRINSIC getDeclaration
#else
#define PARABIX_GET_INTRINSIC getOrInsertDeclaration
#endif

namespace kernel {

// PROTOTYPE: 8 x 512-bit transposition with VBMI and GFNI.
inline llvm::Value * gf2p8_transpose8x8(KernelBuilder & b, llvm::Value * v) {
    llvm::Function * f = llvm::Intrinsic::PARABIX_GET_INTRINSIC(b.getModule(), llvm::Intrinsic::x86_vgf2p8affineqb_512);
    llvm::Constant * id = b.getSplat(8, b.getInt64(0x8040201008040201ULL));
    return b.CreateCall(f->getFunctionType(), f, {b.fwCast(8, id), b.fwCast(8, v), b.getInt8(0)});
}
inline llvm::Value * constPermB(KernelBuilder & b, llvm::Value * v, const std::function<unsigned(unsigned)> & ix) {
    llvm::Constant * c[64];
    for (unsigned i = 0; i < 64; i++) c[i] = b.getInt8(ix(i));
    llvm::Function * f = llvm::Intrinsic::PARABIX_GET_INTRINSIC(b.getModule(), llvm::Intrinsic::x86_avx512_permvar_qi_512);
    return b.CreateCall(f->getFunctionType(), f, {b.fwCast(8, v), llvm::ConstantVector::get(c)});
}
inline void transpose8x8q(KernelBuilder & b, llvm::Value * r[8]) {
    for (unsigned d = 4; d; d >>= 1) {
        llvm::Value * t[8];
        for (unsigned i = 0; i < 8; i++) if (!(i & d)) {
            llvm::SmallVector<int, 8> lo(8), hi(8);
            for (unsigned k = 0; k < 8; k++) { lo[k] = (k & d) ? 8 + (k ^ d) : k; hi[k] = (k & d) ? 8 + k : (k | d); }
            t[i] = b.CreateShuffleVector(r[i], r[i | d], lo);
            t[i | d] = b.CreateShuffleVector(r[i], r[i | d], hi);
        }
        for (unsigned i = 0; i < 8; i++) r[i] = t[i];
    }
}

// The host (as changed by --cpu-features) must have both VGF2P8AFFINEQB and VPERMB.
inline bool useGFNITransposition(KernelBuilder & b) {
    return IDISA::IDISA_Exp('t') && (b.getBitBlockWidth() == 512)
        && b.hasFeature(IDISA::Feature::GFNI) && b.hasFeature(IDISA::Feature::AVX512_VBMI);
}

}

#undef PARABIX_GET_INTRINSIC
