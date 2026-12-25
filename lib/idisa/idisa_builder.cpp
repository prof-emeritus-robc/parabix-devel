/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <idisa/idisa_builder.h>

#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Module.h>
#include <llvm/ADT/APInt.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/CommandLine.h>
#include <toolchain/toolchain.h>
#include <unistd.h>
#include <util/bit_math.h>
#include <pthread.h>

using util::floor_log2;

// #define PRINT_DEBUG_MESSAGES_INCLUDE_THREAD_NUM

using namespace llvm;

namespace IDISA {

std::string IDISA_Experiment;
static cl::opt<std::string, true> IDISA_Experiment_Option("idisa_experiment", cl::location(IDISA::IDISA_Experiment), cl::init(""), cl::cat(codegen::CodeGenOptions));

constexpr unsigned bitManipFW = 32;

bool isStreamTy(const Type * const t) {
    return isa<FixedVectorType>(t) && (cast<FixedVectorType>(t)->getNumElements() == 0);
}

bool isStreamSetTy(const Type * const t) {
    return t->isArrayTy() && (isStreamTy(t->getArrayElementType()));
}

unsigned getNumOfStreams (const Type * const t) {
    if (isStreamTy(t)) return 1;
    assert(isStreamSetTy(t));
    return cast<ArrayType>(t)->getNumElements();
}

unsigned getStreamFieldWidth (const Type * const t) {
    if (isStreamTy(t)) return t->getScalarSizeInBits();
    assert(isStreamSetTy(t));
    return cast<ArrayType>(t)->getElementType()->getScalarSizeInBits();
}

unsigned getVectorBitWidth(Value * a) {
    Type * aTy = a->getType();
    if (isa<IntegerType>(aTy)) return aTy->getPrimitiveSizeInBits();
    return cast<FixedVectorType>(aTy)->getPrimitiveSizeInBits();
}

FixedVectorType * IDISA_Builder::fwVectorType(const unsigned fw) {
    return FixedVectorType::get(getIntNTy(fw), mBitBlockWidth / fw);
}

Value * IDISA_Builder::fwCast(const unsigned fw, Value * const a) {
    unsigned vecWidth = getVectorBitWidth(a);
    Type * vecTy = FixedVectorType::get(getIntNTy(fw), vecWidth / fw);
    if (a->getType() == vecTy) return a;
    return CreateBitCast(a, vecTy);
}

[[noreturn]] void IDISA_Builder::UnsupportedFieldWidthError(const unsigned fw, std::string op_name) {
    report_fatal_error(StringRef(op_name) + ": Unsupported field width: " +  std::to_string(fw));
}

CallInst * IDISA_Builder::CallPrintRegister(StringRef name, Value * const value, const STD_FD fd) {
    Module * const m = getModule();
    unsigned vec_width = getVectorBitWidth(value);
    std::string fn_name = "print_register_" + std::to_string(vec_width);
    Function * printRegister = m->getFunction(fn_name);
    if (LLVM_UNLIKELY(printRegister == nullptr)) {
        FunctionType *FT = FunctionType::get(getVoidTy(), { getInt32Ty(), getInt8PtrTy(0), bitCast(value)->getType() }, false);
        Function * function = Function::Create(FT, Function::InternalLinkage, fn_name, m);
        auto arg = function->arg_begin();
        std::string tmp;
        raw_string_ostream out(tmp);
        #ifdef PRINT_DEBUG_MESSAGES_INCLUDE_THREAD_NUM
        out << "%016" PRIx64 "  ";
        #endif
        out << "%-40s =";
        for(unsigned i = 0; i < (vec_width / 8); ++i) {
            out << " %02" PRIx32;
        }
        out << '\n';
        BasicBlock * entry = BasicBlock::Create(m->getContext(), "entry", function);
        IRBuilder<> builder(entry);
        Value * const fdInt = &*(arg++);
        Value * const name = &*(arg++);
        name->setName("name");
        Value * value = &*arg;
        value->setName("value");
        Type * const byteFixedVectorType = FixedVectorType::get(getInt8Ty(), (vec_width / 8));
        value = builder.CreateBitCast(value, byteFixedVectorType);
        std::vector<Value *> args;
        args.push_back(fdInt);
        args.push_back(GetString(out.str()));
        #ifdef PRINT_DEBUG_MESSAGES_INCLUDE_THREAD_NUM
        Function * pthreadSelfFn = m->getFunction("pthread_self");
        if (pthreadSelfFn == nullptr) {
            IntegerType * const pThreadTy = IntegerType::getIntNTy(getContext(), sizeof(pthread_t) * CHAR_BIT);
            FunctionType * funTy = FunctionType::get(pThreadTy, false);
            pthreadSelfFn = LinkFunction("pthread_self", funTy, (void*)&pthread_self);
        }
        args.push_back(builder.CreateCall(pthreadSelfFn));
        #endif
        args.push_back(name);
        for(unsigned i = (vec_width / 8); i != 0; --i) {
            args.push_back(builder.CreateZExt(builder.CreateExtractElement(value, builder.getInt32(i - 1)), builder.getInt32Ty()));
        }
        Function * Dprintf = GetDprintf();
        builder.CreateCall(Dprintf->getFunctionType(), Dprintf, args);
        builder.CreateRetVoid();
        printRegister = function;
    }
    return CreateCall(printRegister->getFunctionType(), printRegister, {getInt32(static_cast<uint32_t>(fd)), GetString(name), bitCast(value)});
}

Constant *IDISA_Builder::getSplat(const unsigned fieldCount, Constant *Elt) {
    return ConstantVector::getSplat(ElementCount::get(fieldCount, false), Elt);
}

Constant * IDISA_Builder::simd_himask(unsigned fw) {
    return simd_himask(mBitBlockWidth, fw);
}

Constant * IDISA_Builder::simd_lomask(unsigned fw) {
    return simd_lomask(mBitBlockWidth, fw);
}

Constant * IDISA_Builder::simd_himask(unsigned vector_width, unsigned fw) {
    return getSplat(vector_width/fw, Constant::getIntegerValue(getIntNTy(fw), APInt::getHighBitsSet(fw, fw/2)));
}

Constant * IDISA_Builder::simd_lomask(unsigned vector_width, unsigned fw) {
    return getSplat(vector_width/fw, Constant::getIntegerValue(getIntNTy(fw), APInt::getLowBitsSet(fw, fw/2)));
}

Value * IDISA_Builder::simd_select_hi(unsigned fw, Value * a) {
    return simd_and(a, simd_himask(getVectorBitWidth(a), fw));
}

Value * IDISA_Builder::simd_select_lo(unsigned fw, Value * a) {
    return simd_and(a, simd_lomask(getVectorBitWidth(a), fw));
}

Constant * IDISA_Builder::getConstantVectorSequence(unsigned fw, unsigned first, unsigned last, unsigned by) {
    const unsigned seqLgth = (last - first)/by + 1;
    assert(((first + (seqLgth - 1) * by) == last) && "invalid element sequence");
    Type * fwTy = getIntNTy(fw);
    SmallVector<Constant *, 16> elements(seqLgth);
    for (unsigned i = 0; i < seqLgth; i++) {
        elements[i] = ConstantInt::get(fwTy, i*by + first);
    }
    return ConstantVector::get(elements);
}

Constant * IDISA_Builder::getRepeatingConstantVectorSequence(unsigned fw, unsigned repeat, unsigned first, unsigned last, unsigned by) {
    const unsigned seqLgth = (last - first)/by + 1;
    assert(((first + (seqLgth - 1) * by) == last) && "invalid element sequence");
    Type * fwTy = getIntNTy(fw);
    SmallVector<Constant *, 16> elements(seqLgth * repeat);
    for (unsigned i = 0; i < seqLgth; i++) {
        Constant * c = ConstantInt::get(fwTy, i*by + first);
        for (unsigned j = 0; j < repeat; j++) {
            elements[i + j * seqLgth] = c;
        }
    }
    return ConstantVector::get(elements);
}

Value * IDISA_Builder::CreateHalfVectorHigh(Value * vec) {
    Value * v = fwCast(mLaneWidth, vec);
    const unsigned N = getVectorBitWidth(v)/mLaneWidth;
    return CreateShuffleVector(v, UndefValue::get(v->getType()), getConstantVectorSequence(32, N/2, N-1));
}

Value * IDISA_Builder::CreateHalfVectorLow(Value * vec) {
    Value * v = fwCast(mLaneWidth, vec);
    const unsigned N = getVectorBitWidth(v)/mLaneWidth;
    return CreateShuffleVector(v, UndefValue::get(v->getType()), getConstantVectorSequence(32, 0, N/2-1));
}

Value * IDISA_Builder::CreateDoubleVector(Value * lo, Value * hi) {
    const unsigned N = getVectorBitWidth(lo)/mLaneWidth;
    return CreateShuffleVector(fwCast(mLaneWidth, lo), fwCast(mLaneWidth, hi), getConstantVectorSequence(32, 0, 2*N-1));
}

Value * IDISA_Builder::simd_fill(unsigned fw, Value * a) {
    return simd_fill(mBitBlockWidth, fw, a);
}

Value * IDISA_Builder::simd_fill(unsigned vec_width, unsigned fw, Value * a) {
    const unsigned field_count = vec_width/fw;
    Type * singleFieldVecTy = FixedVectorType::get(getIntNTy(fw), 1);
    Value * aVec = CreateBitCast(CreateZExtOrTrunc(a, getIntNTy(fw)), singleFieldVecTy);
    return CreateShuffleVector(aVec, UndefValue::get(singleFieldVecTy), Constant::getNullValue(FixedVectorType::get(getInt32Ty(), field_count)));
}

Value * IDISA_Builder::simd_add(unsigned fw, Value * a, Value * b) {
    const unsigned vectorWidth = getVectorBitWidth(a);
    if (fw == 1) {
        return fwCast(1, simd_xor(a, b));
    } else if (fw < 8) {
        Constant * hi_bit_mask = Constant::getIntegerValue(getIntNTy(vectorWidth),
                                                           APInt::getSplat(vectorWidth, APInt::getHighBitsSet(fw, 1)));
        Constant * lo_bit_mask = Constant::getIntegerValue(getIntNTy(vectorWidth),
                                                           APInt::getSplat(vectorWidth, APInt::getLowBitsSet(fw, fw-1)));
        Value * hi_xor = simd_xor(simd_and(a, hi_bit_mask), simd_and(b, hi_bit_mask));
        Value * part_sum = simd_add(bitManipFW, simd_and(a, lo_bit_mask), simd_and(b, lo_bit_mask));
        return fwCast(fw, simd_xor(part_sum, hi_xor));
    }
    return CreateAdd(fwCast(fw, a), fwCast(fw, b));
}

Value * IDISA_Builder::simd_sub(unsigned fw, Value * a, Value * b) {
    const unsigned vectorWidth = getVectorBitWidth(a);
    if (fw == 1) {
        return fwCast(1, simd_xor(a, b));
    } else if (fw < 8) {
        Constant * ones = Constant::getIntegerValue(getIntNTy(vectorWidth),
                                                            APInt::getSplat(vectorWidth, APInt::getLowBitsSet(fw, 1)));
        Constant * hi_bit_mask = Constant::getIntegerValue(getIntNTy(vectorWidth),
                                                           APInt::getSplat(vectorWidth, APInt::getHighBitsSet(fw, 1)));
        Constant * lo_bit_mask = Constant::getIntegerValue(getIntNTy(vectorWidth),
                                                           APInt::getSplat(vectorWidth, APInt::getLowBitsSet(fw, fw-1)));
        Value * not_b = simd_not(b);
        Value * hi_xor = simd_xor(simd_and(a, hi_bit_mask), simd_and(not_b, hi_bit_mask));
        Value * part_diff = simd_add(bitManipFW, simd_add(bitManipFW, simd_and(a, lo_bit_mask), simd_and(not_b, lo_bit_mask)), ones);
        return fwCast(fw, simd_xor(part_diff, hi_xor));
    }
    return CreateSub(fwCast(fw, a), fwCast(fw, b));
}

Value * IDISA_Builder::simd_mult(unsigned fw, Value * a, Value * b) {
    if (fw == 1) {
        return simd_and(a, b);
    } else if (fw == 2) {
        Value * hi_b_mask = simd_select_hi(fw, b);
        Value * lo_b_mask = simd_select_lo(fw, b);
        lo_b_mask = simd_or(lo_b_mask, simd_slli(bitManipFW, lo_b_mask, 1));
        Value * hi_a = simd_slli(bitManipFW, a, 1);
        return simd_add(fw, simd_and(a, lo_b_mask), simd_and(hi_a, hi_b_mask));
    } else if (fw == 4) {
        // Do 4-bit multiply using 2 8-bit multiplies
        // We do the 8-bit multiply with junk in the top nybbles. This only affects output top nybbles.
        // The subsequent selects mask off the junk.
        Value * bot_prod = simd_select_lo(8, simd_mult(8, a, b));
        Value * top_prod = simd_select_lo(8, simd_mult(8, simd_srli(bitManipFW, a, 4), simd_srli(bitManipFW, b, 4)));
        return simd_or(simd_slli(bitManipFW, simd_select_lo(8, top_prod), 4), simd_select_lo(8, bot_prod));
    }
    return CreateMul(fwCast(fw, a), fwCast(fw, b));
}

Value * IDISA_Builder::simd_eq(unsigned fw, Value * a, Value * b) {
    if (fw < 8) {
        Value * eq_bits = simd_not(simd_xor(a, b));
        if (fw == 1) return eq_bits;
        eq_bits = simd_or(simd_and(simd_srli(bitManipFW, simd_select_hi(2, eq_bits), 1), eq_bits),
                          simd_and(simd_slli(bitManipFW, simd_select_lo(2, eq_bits), 1), eq_bits));
        if (fw == 2) return eq_bits;
        eq_bits = simd_or(simd_and(simd_srli(bitManipFW, simd_select_hi(4, eq_bits), 2), eq_bits),
                          simd_and(simd_slli(bitManipFW, simd_select_lo(4, eq_bits), 2), eq_bits));
        return eq_bits;
    }
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpEQ(a1, b1), a1->getType());
}

Value * IDISA_Builder::simd_any(unsigned fw, Value * a) {
    return CreateNot(simd_eq(fw, a, ConstantVector::getNullValue(a->getType())));
}

Value * IDISA_Builder::simd_ne(unsigned fw, Value * a, Value * b) {
    if (fw < 8) {
        Value *ne_bits = simd_xor(a, b);
        if (fw == 1) return ne_bits;
        ne_bits = simd_or(simd_or(simd_srli(bitManipFW, simd_select_hi(2, ne_bits), 1), ne_bits),
                          simd_or(simd_slli(bitManipFW, simd_select_lo(2, ne_bits), 1), ne_bits));
        if (fw == 2) return ne_bits;
        ne_bits = simd_or(simd_or(simd_srli(bitManipFW, simd_select_hi(4, ne_bits), 2), ne_bits),
                          simd_or(simd_slli(bitManipFW, simd_select_lo(4, ne_bits), 2), ne_bits));
        return ne_bits;
    }
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpNE(a1, b1), a1->getType());
}

Value * IDISA_Builder::simd_gt(unsigned fw, Value * a, Value * b) {
    if (fw == 1)
        return simd_and(simd_not(a), b);
    if (fw < 8) {
        Value * hi_rslt = simd_select_hi(2 * fw, simd_gt(2 * fw, simd_select_hi(2 * fw, a), simd_select_hi(2 * fw, b)));
        Value * lo_rslt = simd_select_lo(2 * fw, simd_gt(2 * fw, simd_slli(2 * fw, a, fw), simd_slli(2 * fw, b, fw)));
        return simd_or(hi_rslt, lo_rslt);
    }
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpSGT(a1, b1), a1->getType());
}

Value * IDISA_Builder::simd_ge(unsigned fw, Value * a, Value * b) {
    if (fw == 1)
        return simd_or(simd_not(a), b);
    if (fw < 8) {
        Value *hi_rslt = simd_select_hi(2 * fw, simd_ge(2 * fw, simd_select_hi(2 * fw, a), simd_select_hi(2 * fw, b)));
        Value *lo_rslt = simd_select_lo(2 * fw, simd_ge(2 * fw, simd_slli(2 * fw, a, fw), simd_slli(2 * fw, b, fw)));
        return simd_or(hi_rslt, lo_rslt);
    }
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpSGE(a1, b1), a1->getType());
}

Value * IDISA_Builder::simd_ugt(unsigned fw, Value * a, Value * b) {
    if (fw == 1)
        return simd_and(a, simd_not(b));
    if (fw < 8) {
        Value * hi_rslt = simd_select_hi(2 * fw, simd_ugt(2 * fw, simd_select_hi(2 * fw, a), simd_select_hi(2 * fw, b)));
        Value * lo_rslt = simd_select_lo(2 * fw, simd_ugt(2 * fw, simd_slli(2 * fw, a, fw), simd_slli(2 * fw, b, fw)));
        return simd_or(hi_rslt, lo_rslt);
    }
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpUGT(a1, b1), a1->getType());
}

Value * IDISA_Builder::simd_lt(unsigned fw, Value * a, Value * b) {
    if (fw == 1)
        return simd_and(a, simd_not(b));
    if (fw < 8) {
        Value *hi_rslt = simd_select_hi(2 * fw, simd_lt(2 * fw, simd_select_hi(2 * fw, a), simd_select_hi(2 * fw, b)));
        Value *lo_rslt = simd_select_lo(2 * fw, simd_lt(2 * fw, simd_slli(2 * fw, a, fw), simd_slli(2 * fw, b, fw)));
        return simd_or(hi_rslt, lo_rslt);
    }
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpSLT(a1, b1), a1->getType());
}

Value * IDISA_Builder::simd_le(unsigned fw, Value * a, Value * b) {
    return simd_ge(fw, b, a);
#if 0
    if (fw == 1)
        return simd_or(a, simd_not(b));
    if (fw < 8) {
        Value * hi_rslt = simd_select_hi(2 * fw, simd_le(2 * fw, simd_select_hi(2 * fw, a), simd_select_hi(2 * fw, b)));
        Value * lo_rslt = simd_select_lo(2 * fw, simd_le(2 * fw, simd_slli(2 * fw, a, fw), simd_slli(2 * fw, b, fw)));
        return simd_or(hi_rslt, lo_rslt);
    }
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpSLE(a1, b1), a1->getType());
#endif
}

Value * IDISA_Builder::simd_ult(unsigned fw, Value * a, Value * b) {
    if (fw == 1)
        return simd_and(simd_not(a), b);
    if (fw < 8) {
        Value * hi_rslt = simd_select_hi(2 * fw, simd_ult(2 * fw, simd_select_hi(2 * fw, a), simd_select_hi(2 * fw, b)));
        Value * lo_rslt = simd_select_lo(2 * fw, simd_ult(2 * fw, simd_slli(2 * fw, a, fw), simd_slli(2 * fw, b, fw)));
        return simd_or(hi_rslt, lo_rslt);
    }
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpULT(a1, b1), a1->getType());
}

Value * IDISA_Builder::simd_ule(unsigned fw, Value * a, Value * b) {
    if (fw == 1) return simd_or(simd_not(a), b);
    if (fw < 8) {
        Value * hi_rslt = simd_select_hi(2*fw, simd_ule(2*fw, simd_select_hi(2*fw, a), b));
        Value * lo_rslt = simd_select_lo(2*fw, simd_ule(2*fw, simd_select_lo(2*fw, a), simd_select_lo(2*fw, b)));
        return simd_or(hi_rslt, lo_rslt);
    }
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpULE(a1, b1), a1->getType());
}

Value * IDISA_Builder::simd_uge(unsigned fw, Value * a, Value * b) {
    if (fw == 1) return simd_or(a, simd_not(b));
    if (fw < 8) {
        Value * hi_rslt = simd_select_hi(2*fw, simd_uge(2*fw, a, simd_select_hi(2*fw, b)));
        Value * lo_rslt = simd_select_lo(2*fw, simd_uge(2*fw, simd_select_lo(2*fw, a), simd_select_lo(2*fw, b)));
        return simd_or(hi_rslt, lo_rslt);
    }
    if (fw < 8) UnsupportedFieldWidthError(fw, "ult");
    Value * a1 = fwCast(fw, a);
    Value * b1 = fwCast(fw, b);
    return CreateSExt(CreateICmpUGE(a1, b1), a1->getType());
}

Value * IDISA_Builder::simd_max(unsigned fw, Value * a, Value * b) {
    if (fw == 1)
        return simd_and(a, b);
    if (fw < 8) {
        Value * test = simd_gt(fw, a, b);
        return simd_or(simd_and(test, a), simd_and(simd_not(test), b));
    }
    Value * aVec = fwCast(fw, a);
    Value * bVec = fwCast(fw, b);
    return CreateSelect(CreateICmpSGT(aVec, bVec), aVec, bVec);
}

Value * IDISA_Builder::simd_umax(unsigned fw, Value * a, Value * b) {
    if (fw == 1) return simd_or(a, b);
    if (fw < 8) {
        Value * hi_rslt = simd_select_hi(2*fw, simd_umax(2*fw, a, b));
        Value * lo_rslt = simd_umax(2*fw, simd_select_lo(2*fw, a), simd_select_lo(2*fw, b));
        return simd_or(hi_rslt, lo_rslt);
    }
    Value * aVec = fwCast(fw, a);
    Value * bVec = fwCast(fw, b);
    return CreateSelect(CreateICmpUGT(aVec, bVec), aVec, bVec);
}

Value * IDISA_Builder::simd_min(unsigned fw, Value * a, Value * b) {
    if (fw == 1)
        return simd_or(a, b);
    if (fw < 8) {
        Value *test = simd_lt(fw, a, b);
        return simd_or(simd_and(test, a), simd_and(simd_not(test), b));
    }
    Value * aVec = fwCast(fw, a);
    Value * bVec = fwCast(fw, b);
    return CreateSelect(CreateICmpSLT(aVec, bVec), aVec, bVec);
}

Value * IDISA_Builder::simd_umin(unsigned fw, Value * a, Value * b) {
    if (fw == 1) return simd_and(a, b);
    if (fw < 8) {
        Value * hi_rslt = simd_select_hi(2*fw, simd_umin(2*fw, a, b));
        Value * lo_rslt = simd_umin(2*fw, simd_select_lo(2*fw, a), simd_select_lo(2*fw, b));
        return simd_or(hi_rslt, lo_rslt);
    }
    Value * aVec = fwCast(fw, a);
    Value * bVec = fwCast(fw, b);
    return CreateSelect(CreateICmpULT(aVec, bVec), aVec, bVec);
}

Value * IDISA_Builder::mvmd_sll(unsigned fw, Value * a, Value * shift, const bool safe) {
    unsigned vec_width = getVectorBitWidth(a);
    Type * shiftTy = shift->getType();
    if (LLVM_UNLIKELY(!shiftTy->isIntegerTy())) {
        report_fatal_error("shift value type must be an integer");
    }
    Type * sizeTy = getSizeTy();
    if (shiftTy != sizeTy) {
        shift = CreateZExtOrTrunc(shift, sizeTy);
    }
    shift = CreateMul(shift, getSize(fw));
    if (LLVM_UNLIKELY(safe && codegen::AssertionIsEnabled(codegen::ValueAsserts))) {
        Value * const inbounds = CreateICmpULT(shift, getSize(vec_width));
        CreateAssert(inbounds, "poison shift value: >= vector width");
    }

    IntegerType * const intTy = getIntNTy(vec_width);
    Value * result = nullptr;

    a = CreateBitCast(a, intTy);
//    if (safe) {
        shift = CreateZExtOrTrunc(shift, intTy);
        result = CreateShl(a, shift);
//    } else {
//        // TODO: check the ASM generated by this to see what the select generates
//        Value * const moddedShift = CreateURem(shift, BLOCK_WIDTH);
//        Value * const inbounds = CreateICmpEQ(moddedShift, shift);
//        shift = CreateZExtOrTrunc(moddedShift, intTy);
//        Constant * const ZEROES = Constant::getNullValue(intTy);
//        result = CreateShl(value, shift);
//        result = CreateSelect(inbounds, result, ZEROES);
//    }
    return fwCast(fw, result);
}

Value * IDISA_Builder::mvmd_dsll(unsigned fw, Value * a, Value * b, Value * shift) {
    if (fw < 8) UnsupportedFieldWidthError(fw, "mvmd_dsll");
    unsigned vec_width = getVectorBitWidth(a);
    const auto field_count = vec_width/fw;
    Type * fwTy = getIntNTy(fw);
    SmallVector<Constant *, 16> Idxs(field_count);
    for (unsigned i = 0; i < field_count; i++) {
        Idxs[i] = ConstantInt::get(fwTy, i + field_count);
    }
    Value * shuffle_indexes = simd_sub(fw, ConstantVector::get(Idxs), simd_fill(vec_width, fw, shift));
    return mvmd_shuffle2(fw, fwCast(fw, b), fwCast(fw, a), shuffle_indexes);
}

Value * IDISA_Builder::mvmd_srl(unsigned fw, Value * a, Value * shift, const bool safe) {
    unsigned vec_width = getVectorBitWidth(a);
    Type * shiftTy = shift->getType();
    if (LLVM_UNLIKELY(!shiftTy->isIntegerTy())) {
        report_fatal_error("shift value type must be an integer");
    }
    Type * sizeTy = getSizeTy();
    if (shiftTy != sizeTy) {
        shift = CreateZExtOrTrunc(shift, sizeTy);
    }
    shift = CreateMul(shift, getSize(fw));
    if (LLVM_UNLIKELY(safe && codegen::AssertionIsEnabled(codegen::ValueAsserts))) {
        Value * const inbounds = CreateICmpULT(shift, getSize(vec_width));
        CreateAssert(inbounds, "poison shift value: >= vector width");
    }

    IntegerType * const intTy = getIntNTy(vec_width);
    Value * result = nullptr;

    a = CreateBitCast(a, intTy);
//    if (safe) {
        shift = CreateZExtOrTrunc(shift, intTy);
        result = CreateLShr(a, shift);
//    } else {
//        // TODO: check the ASM generated by this to see what the select generates
//        Value * const moddedShift = CreateURem(shift, BLOCK_WIDTH);
//        Value * const inbounds = CreateICmpEQ(moddedShift, shift);
//        shift = CreateZExtOrTrunc(moddedShift, intTy);
//        Constant * const ZEROES = Constant::getNullValue(intTy);
//        result = CreateLShr(value, shift);
//        result = CreateSelect(inbounds, result, ZEROES);
//    }
    return fwCast(fw, result);
}

Value * IDISA_Builder::simd_slli(unsigned fw, Value * a, unsigned shift) {
    if (shift == 0) return a;
    const unsigned vectorWidth = getVectorBitWidth(a);
    if (fw > MAX_NATIVE_SIMD_SHIFT) {
        unsigned fullFieldShift = shift / MAX_NATIVE_SIMD_SHIFT;
        unsigned subFieldShift = shift % MAX_NATIVE_SIMD_SHIFT;
        Value * fieldShifted = a;
        if (fullFieldShift > 0) {
            fieldShifted = mvmd_slli(MAX_NATIVE_SIMD_SHIFT, a, fullFieldShift);
            unsigned remaining = fw - fullFieldShift * MAX_NATIVE_SIMD_SHIFT;
            Constant * mask = Constant::getIntegerValue(getIntNTy(fw),
                                                        APInt::getSplat(vectorWidth, APInt::getHighBitsSet(fw, remaining)));
            fieldShifted = simd_and(fieldShifted, mask);
        }
        if (subFieldShift == 0) return fieldShifted;
        Value * extendedShift = simd_slli(MAX_NATIVE_SIMD_SHIFT, fieldShifted, subFieldShift);
        if ((fullFieldShift + 1) * MAX_NATIVE_SIMD_SHIFT >= fw) {
            // No additional bits to combine
            return extendedShift;
        }
        // The bits that cross a lane boundary within the field, from the lane
        // fullFieldShift + 1 away; the mask keeps those of other fields out.
        Value * overShifted = mvmd_slli(MAX_NATIVE_SIMD_SHIFT, a, fullFieldShift + 1);
        Constant * overMask = Constant::getIntegerValue(getIntNTy(fw),
            APInt::getSplat(vectorWidth, APInt::getHighBitsSet(fw, fw - (fullFieldShift + 1) * MAX_NATIVE_SIMD_SHIFT)));
        unsigned backShift = MAX_NATIVE_SIMD_SHIFT - subFieldShift;
        Value * backShifted = simd_srli(MAX_NATIVE_SIMD_SHIFT, simd_and(overShifted, overMask), backShift);
        return simd_or(extendedShift, backShifted);
    }
    if (fw < MIN_NATIVE_SIMD_SHIFT) {
        Constant * value_mask = Constant::getIntegerValue(getIntNTy(vectorWidth),
                                                          APInt::getSplat(vectorWidth, APInt::getLowBitsSet(fw, fw-shift)));
        return CreateShl(fwCast(MIN_NATIVE_SIMD_SHIFT, simd_and(a, value_mask)), shift);
    }
    return CreateShl(fwCast(fw, a), shift);
}

Value * IDISA_Builder::simd_srli(unsigned fw, Value * a, unsigned shift) {
    if (shift == 0) return a;
    const unsigned vectorWidth = getVectorBitWidth(a);
    if (fw > MAX_NATIVE_SIMD_SHIFT) {
        unsigned fullFieldShift = shift / MAX_NATIVE_SIMD_SHIFT;
        unsigned subFieldShift = shift % MAX_NATIVE_SIMD_SHIFT;
        Value * fieldShifted = a;
        if (fullFieldShift > 0) {
            fieldShifted = mvmd_srli(MAX_NATIVE_SIMD_SHIFT, a, fullFieldShift);
            unsigned remaining = fw - fullFieldShift * MAX_NATIVE_SIMD_SHIFT;
            Constant * mask = Constant::getIntegerValue(getIntNTy(fw),
                                                        APInt::getSplat(vectorWidth, APInt::getLowBitsSet(fw, remaining)));
            fieldShifted = simd_and(fieldShifted, mask);
        }
        if (subFieldShift == 0) return fieldShifted;
        Value * extendedShift = simd_srli(MAX_NATIVE_SIMD_SHIFT, fieldShifted, subFieldShift);
        if ((fullFieldShift + 1) * MAX_NATIVE_SIMD_SHIFT >= fw) {
            // No additional bits to combine
            return extendedShift;
        }
        // The bits that cross a lane boundary within the field, from the lane
        // fullFieldShift + 1 away; the mask keeps those of other fields out.
        Value * overShifted = mvmd_srli(MAX_NATIVE_SIMD_SHIFT, a, fullFieldShift + 1);
        Constant * overMask = Constant::getIntegerValue(getIntNTy(fw),
            APInt::getSplat(vectorWidth, APInt::getLowBitsSet(fw, fw - (fullFieldShift + 1) * MAX_NATIVE_SIMD_SHIFT)));
        unsigned backShift = MAX_NATIVE_SIMD_SHIFT - subFieldShift;
        Value * backShifted = simd_slli(MAX_NATIVE_SIMD_SHIFT, simd_and(overShifted, overMask), backShift);
        return simd_or(extendedShift, backShifted);
    }
    if (fw < MIN_NATIVE_SIMD_SHIFT) {
        Constant * value_mask = Constant::getIntegerValue(getIntNTy(vectorWidth),
                                                          APInt::getSplat(vectorWidth, APInt::getHighBitsSet(fw, fw-shift)));
        return CreateLShr(fwCast(MIN_NATIVE_SIMD_SHIFT, simd_and(a, value_mask)), shift);
    }
    return CreateLShr(fwCast(fw, a), shift);
}

Value * IDISA_Builder::simd_srai(unsigned fw, Value * a, unsigned shift) {
    if (shift == 0) return a;
    const unsigned vectorWidth = getVectorBitWidth(a);
    if (fw < MIN_NATIVE_SIMD_SHIFT) {
        Constant * sign_mask = Constant::getIntegerValue(getIntNTy(vectorWidth),
                                                       APInt::getSplat(vectorWidth, APInt::getHighBitsSet(fw, 1)));
        Value * sign = simd_and(sign_mask, a);
        sign = simd_or(sign, simd_sub(MIN_NATIVE_SIMD_SHIFT, sign, simd_srli(MIN_NATIVE_SIMD_SHIFT, sign, shift)));
        return simd_or(sign, simd_srli(fw, a, shift));
    }
    return CreateAShr(fwCast(fw, a), shift);
}

Value * IDISA_Builder::simd_sllv(unsigned fw, Value * v, Value * shifts) {
    auto vec_width = getVectorBitWidth(v);
    if ((fw == 2 || fw == 4)) {
        auto splat8 = [&](uint8_t x) { return getSplat(vec_width/8, getInt8(x)); };
        if (fw == 4) {
            // remask each nibble after the byte shift so bits never carry across the nibble boundary
            Value * loData = simd_and(v, splat8(0x0F));
            Value * hiData = simd_and(v, splat8(0xF0));
            Value * loAmt = simd_and(shifts, splat8(0x0F));
            Value * hiAmt = simd_srli(8, shifts, 4);
            Value * loSh = simd_and(CreateShl(fwCast(8, loData), fwCast(8, loAmt)), splat8(0x0F));
            Value * hiSh = simd_and(CreateShl(fwCast(8, hiData), fwCast(8, hiAmt)), splat8(0xF0));
            return simd_or(loSh, hiSh);
        }
        // fw == 2: amount is one bit per field; expand it to a full 0b11 field mask and BSL-select
        Value * shifted = simd_and(CreateShl(fwCast(8, v), splat8(1)), splat8(0xAA));
        Value * a = simd_and(shifts, splat8(0x55));
        Value * sel = simd_or(a, CreateShl(fwCast(8, a), splat8(1)));
        return simd_or(simd_and(shifted, sel), simd_and(v, simd_not(sel)));
    }
    return CreateShl(fwCast(fw, v), fwCast(fw, shifts));
}

Value * IDISA_Builder::simd_srlv(unsigned fw, Value * v, Value * shifts) {
    auto vec_width = getVectorBitWidth(v);
    if ((fw == 2 || fw == 4)) {
        auto splat8 = [&](uint8_t x) { return getSplat(vec_width/8, getInt8(x)); };
        if (fw == 4) {
            Value * loData = simd_and(v, splat8(0x0F));
            Value * hiData = simd_and(v, splat8(0xF0));
            Value * loAmt = simd_and(shifts, splat8(0x0F));
            Value * hiAmt = simd_srli(8, shifts, 4);
            Value * loSh = simd_and(CreateLShr(fwCast(8, loData), fwCast(8, loAmt)), splat8(0x0F));
            Value * hiSh = simd_and(CreateLShr(fwCast(8, hiData), fwCast(8, hiAmt)), splat8(0xF0));
            return simd_or(loSh, hiSh);
        }
        Value * shifted = simd_and(CreateLShr(fwCast(8, v), splat8(1)), splat8(0x55));
        Value * a = simd_and(shifts, splat8(0x55));
        Value * sel = simd_or(a, CreateShl(fwCast(8, a), splat8(1)));
        return simd_or(simd_and(shifted, sel), simd_and(v, simd_not(sel)));
    }
    return CreateLShr(fwCast(fw, v), fwCast(fw, shifts));
}

Value * IDISA_Builder::simd_rotl(unsigned fw, Value * v, Value * rotates) {
    Type * fwTy = getIntNTy(fw);
    unsigned numFields = getVectorBitWidth(v)/fw;
    Constant * fw_mask =  getSplat(numFields, ConstantInt::get(fwTy, fw - 1));
    Constant * fw_splat =  getSplat(numFields, ConstantInt::get(fwTy, fw));
    Value * shft = simd_and(fw_mask, rotates);
    Value * fwd = simd_sllv(fw, v, shft);
    // Masking is necessary to avoid a srlv by fw (poison value) when the
    // rotate amount is 0.
    Value * back = simd_srlv(fw, v, simd_and(fw_mask, simd_sub(fw, fw_splat, shft)));
    return simd_or(fwd, back);
}

Value * IDISA_Builder::simd_rotr(unsigned fw, Value * v, Value * rotates) {
    Type * fwTy = getIntNTy(fw);
    unsigned numFields = getVectorBitWidth(v)/fw;
    Constant * fw_mask =  getSplat(numFields, ConstantInt::get(fwTy, fw - 1));
    Constant * fw_splat =  getSplat(numFields, ConstantInt::get(fwTy, fw));
    Value * shft = simd_and(fw_mask, rotates);
    // Masking is necessary to avoid a sllv by fw (poison value) when the
    // rotate amount is 0.
    Value * fwd = simd_sllv(fw, v, simd_and(fw_mask, simd_sub(fw, fw_splat, shft)));
    Value * back = simd_srlv(fw, v, shft);
    return simd_or(fwd, back);
}

// simd_pext and simd_pdep of a single value: by deletion counts.  Field width
// by field width, the bits of each half field move by the number of mask 0s
// below them in the field, found by adding the counts of the half fields.
static std::vector<Value *> pext_by_deletion_counts(IDISA_Builder & b, unsigned fieldwidth, std::vector<Value *> v, Value * extract_mask) {
    Value * delcounts = b.CreateNot(extract_mask);  // initially deletion counts per 1-bit field
    std::vector<Value *> w(v.size());
    for (unsigned i = 0; i < v.size(); i++) {
        w[i] = b.simd_and(extract_mask, v[i]);
    }
    for (unsigned fw = 2; fw < fieldwidth; fw = fw * 2) {
        Value * shift_fwd_amts = b.simd_srli(fw, b.simd_select_lo(fw*2, delcounts), fw/2);
        Value * shift_back_amts = b.simd_select_lo(fw, b.simd_select_hi(fw*2, delcounts));
        for (unsigned i = 0; i < v.size(); i++) {
            w[i] = b.simd_or(b.simd_sllv(fw, b.simd_select_lo(fw*2, w[i]), shift_fwd_amts),
                           b.simd_srlv(fw, b.simd_select_hi(fw*2, w[i]), shift_back_amts));
        }
        delcounts = b.simd_add(fw, b.simd_select_lo(fw, delcounts), b.simd_srli(fw, delcounts, fw/2));
    }
    // Now shift back all fw fields.
    Value * shift_back_amts = b.simd_select_lo(fieldwidth, delcounts);
    for (unsigned i = 0; i < v.size(); i++) {
        w[i] = b.simd_srlv(fieldwidth, w[i], shift_back_amts);
    }
    return w;
}

static Value * pdep_by_deletion_counts(IDISA_Builder & b, unsigned fieldwidth, Value * v, Value * deposit_mask) {
    // simd_pdep is implemented by reversing the process of simd_pext.
    // First determine the deletion counts necessary for each stage of the process.
    std::vector<Value *> delcounts;
    delcounts.push_back(b.simd_not(deposit_mask)); // initially deletion counts per 1-bit field
    for (unsigned fw = 2; fw < fieldwidth; fw = fw * 2) {
        delcounts.push_back(b.simd_add(fw, b.simd_select_lo(fw, delcounts.back()), b.simd_srli(fw, delcounts.back(), fw/2)));
    }
    //
    // Now reverse the pext process.  First reverse the final shift_back.
    Value * pext_shift_back_amts = b.simd_select_lo(fieldwidth, delcounts.back());
    Value * w = b.simd_sllv(fieldwidth, v, pext_shift_back_amts);
    //
    // No work through the smaller field widths.
    for (unsigned fw = fieldwidth/2; fw >= 2; fw = fw/2) {
        delcounts.pop_back();
        Value * pext_shift_fwd_amts = b.simd_srli(fw, b.simd_select_lo(fw * 2, delcounts.back()), fw/2);
        Value * pext_shift_back_amts = b.simd_select_lo(fw, b.simd_select_hi(fw*2, delcounts.back()));
        w = b.simd_or(b.simd_srlv(fw, b.simd_select_lo(fw * 2, w), pext_shift_fwd_amts),
                    b.simd_sllv(fw, b.simd_select_hi(fw * 2, w), pext_shift_back_amts));
    }
    return b.simd_and(w, deposit_mask);
}

// simd_pext and simd_pdep by the compress and expand algorithms of Hacker's
// Delight (2nd ed., §7-4 and §7-5).  All that depends on the mask alone, the
// log2(fw) move masks, is computed first; for each value, step i then moves the
// bits of move mask i right (pext) or left (pdep) by 2^i, with a fixed shift and
// a bit select.  The move masks cost log2(fw) prefix XORs, more than the
// deletion counts, and each value then costs less than by deletion counts: the
// vector forms of simd_pext and simd_pdep use this algorithm for a mask applied
// to two or more values (the streams of a stream set; or a value's pext and
// then pdep, as IndexedShiftBack's), and deletion counts for one.
Value * IDISA_Builder::simd_prefix_xor(unsigned fw, Value * a) {
    Value * p = a;
    for (unsigned t = 1; t < fw; t *= 2) {
        p = simd_xor(p, simd_slli(fw, p, t));
    }
    return p;
}

// x shifted by s < fw within each field of width fw, except that bits may
// cross into the neighbouring field: only for bits that are masked to their
// own field afterwards, as the moving bits of pext and pdep are.  Fields of 64
// bits or less are shifted within 64-bit lanes, wider ones across them.
static Value * shiftUnmasked(IDISA_Builder & b, unsigned fw, Value * x, unsigned s, bool left) {
    constexpr unsigned L = 64;
    const unsigned q = (fw <= L) ? 0 : s / L;
    const unsigned r = (fw <= L) ? s : s % L;
    Value * near = b.fwCast(L, x);
    if (q > 0) near = b.fwCast(L, left ? b.mvmd_slli(L, x, q) : b.mvmd_srli(L, x, q));
    if (r == 0) return near;
    near = left ? b.CreateShl(near, r) : b.CreateLShr(near, r);
    if (fw <= L) return near;
    Value * far = b.fwCast(L, left ? b.mvmd_slli(L, x, q + 1) : b.mvmd_srli(L, x, q + 1));
    far = left ? b.CreateLShr(far, L - r) : b.CreateShl(far, L - r);
    return b.simd_or(near, far);
}

std::vector<Value *> IDISA_Builder::simd_pext_move_masks(unsigned fw, Value * mask) {
    std::vector<Value *> mv;
    Value * m = fwCast(fw, mask);
    // mk: the bits that have a 0 of the mask to their right that is yet to be deleted.
    Value * mk = simd_slli(fw, simd_not(m), 1);
    for (unsigned s = 1; s < fw; s *= 2) {
        // mp: the parity of the number of 0s to the right, by a prefix XOR.
        Value * const mp = simd_prefix_xor(fw, mk);
        // The bits that move s to the right; each has at least s positions of
        // its field to its right.
        Value * const v = simd_and(mp, m);
        mv.push_back(v);
        m = simd_or(simd_xor(m, v), shiftUnmasked(*this, fw, v, s, false));
        mk = simd_and(mk, simd_not(mp));
    }
    return mv;
}

std::vector<Value *> IDISA_Builder::simd_pext(unsigned fieldwidth, std::vector<Value *> v, Value * extract_mask, unsigned maskUses) {
    if (std::max<size_t>(maskUses, v.size()) < 2) return pext_by_deletion_counts(*this, fieldwidth, v, extract_mask);
    const std::vector<Value *> mv = simd_pext_move_masks(fieldwidth, extract_mask);
    std::vector<Value *> w(v.size());
    for (unsigned i = 0; i < v.size(); i++) {
        Value * x = simd_and(v[i], extract_mask);
        for (unsigned j = 0, s = 1; j < mv.size(); j++, s *= 2) {
            Value * const t = simd_and(x, mv[j]);
            x = simd_or(simd_xor(x, t), shiftUnmasked(*this, fieldwidth, t, s, false));
        }
        w[i] = fwCast(fieldwidth, x);
    }
    return w;
}

Value * IDISA_Builder::simd_pext(unsigned fieldwidth, Value * v, Value * extract_mask) {
    return simd_pext(fieldwidth, std::vector<Value *>{v}, extract_mask)[0];
}

Value * IDISA_Builder::CreatePextract(Value * v, Value * mask, const Twine Name) {
    Type * Ty = v->getType();
    unsigned width = Ty->getPrimitiveSizeInBits();
    return CreateBitCast(IDISA_Builder::simd_pext(width, fwCast(width, v), fwCast(width, mask)), Ty);
}

Value * IDISA_Builder::simd_pdep(unsigned fieldwidth, Value * v, Value * deposit_mask) {
    return pdep_by_deletion_counts(*this, fieldwidth, v, deposit_mask);
}

std::vector<Value *> IDISA_Builder::simd_pdep(unsigned fieldwidth, std::vector<Value *> v, Value * deposit_mask, unsigned maskUses) {
    std::vector<Value *> w(v.size());
    if (std::max<size_t>(maskUses, v.size()) < 2) {
        for (unsigned i = 0; i < v.size(); i++) {
            w[i] = simd_pdep(fieldwidth, v[i], deposit_mask);
        }
        return w;
    }
    const std::vector<Value *> mv = simd_pext_move_masks(fieldwidth, deposit_mask);
    for (unsigned i = 0; i < v.size(); i++) {
        Value * x = v[i];
        for (unsigned j = mv.size(); j-- > 0; ) {
            Value * const t = shiftUnmasked(*this, fieldwidth, x, 1U << j, true);
            x = simd_or(simd_and(x, simd_not(mv[j])), simd_and(t, mv[j]));
        }
        w[i] = fwCast(fieldwidth, simd_and(x, deposit_mask));
    }
    return w;
}

Value * IDISA_Builder::CreatePdeposit(Value * v, Value * mask, const Twine Name) {
    Type * Ty = v->getType();
    unsigned width = Ty->getPrimitiveSizeInBits();
    return CreateBitCast(simd_pdep(width, fwCast(width, v), fwCast(width, mask)), Ty);
}

Value * IDISA_Builder::simd_popcount(unsigned fw, Value * a) {
    if (fw == 1) {
        return a;
    } else if (fw == 2) {
        // For each 2-bit field ab we can use the subtraction ab - 0a to generate
        // the popcount without carry/borrow from the neighbouring 2-bit field.
        // case 00:  ab - 0a = 00 - 00 = 00
        // case 01:  ab - 0a = 01 - 00 = 01
        // case 10:  ab - 0a = 10 - 01 = 01 (no borrow)
        // case 11:  ab - 0a = 11 - 01 = 10
        return simd_sub(64, a, simd_srli(64, simd_select_hi(2, a), 1));
    } else if (fw <= 64) {
        Value * c = simd_popcount(fw/2, a);
        c = simd_add(64, simd_select_lo(fw, c), simd_srli(fw, c, fw/2));
        return c;
    } else {
        return CreatePopcount(fwCast(fw, a));
    }
}

Value * IDISA_Builder::hsimd_partial_sum(unsigned fw, Value * a) {
    const unsigned vectorWidth = getVectorBitWidth(a);
    Value * partial_sum = fwCast(fw, a);
    const auto count = vectorWidth / fw;
    for (unsigned move = 1; move < count; move *= 2) {
        partial_sum = simd_add(fw, partial_sum, mvmd_slli(fw, partial_sum, move));
    }
    return partial_sum;
}

Value * IDISA_Builder::simd_cttz(unsigned fw, Value * a) {
    if (fw == 1) {
        return simd_not(a);
    } else {
        Value * v = simd_sub(fw, a, simd_fill(fw, getIntN(fw, 1)));
        v = simd_or(v, a);
        v = simd_xor(v, a);
        v = simd_popcount(fw, v);
        return v;
    }
}

Value * IDISA_Builder::simd_bitreverse(unsigned fw, Value * a) {
    /*  Pure sequential solution too slow!
     Function * func = Intrinsic::getOrInsertDeclaration(getModule(), Intrinsic::bitreverse, fwVectorType(fw));
     return CreateCall(func->getFunctionType(), func, fwCast(fw, a));
     */
    if (fw == 1) {
        return a;
    }
    if (fw <= MIN_NATIVE_SIMD_SHIFT) {
        if (fw > 2) {
            a = simd_bitreverse(fw / 2, a);
        }
        return simd_or(simd_srli(MIN_NATIVE_SIMD_SHIFT, simd_select_hi(fw, a), fw / 2),
                       simd_slli(MIN_NATIVE_SIMD_SHIFT, simd_select_lo(fw, a), fw / 2));
    }
    assert(fw >= MIN_NATIVE_SIMD_SHIFT);
    // Reverse the bits of each byte and then use a byte shuffle to complete the job.
    Value * bitrev8 = fwCast(8, simd_bitreverse(8, a));
    const auto bytes_per_field = fw/8;
    const unsigned vectorWidth = getVectorBitWidth(a);
    const auto byte_count = vectorWidth / 8;
    SmallVector<Constant *, 16> Idxs(byte_count);
    for (unsigned i = 0; i < byte_count; i += bytes_per_field) {
        for (unsigned j = 0; j < bytes_per_field; j++) {
            Idxs[i + j] = getInt32(i + bytes_per_field - j - 1);
        }
    }
    return CreateShuffleVector(bitrev8, UndefValue::get(bitrev8->getType()), ConstantVector::get(Idxs));
}

Value * IDISA_Builder::simd_if(unsigned fw, Value * cond, Value * a, Value * b) {
    if (fw < 8) {
        // simd_srai(..., 0) generates a no-op when fw=1
        Value * c = simd_srai(fw, cond, fw - 1);
        return simd_or(simd_and(a, c), simd_and(simd_xor(c, b), b));
    } else {
        if (fw < 8) UnsupportedFieldWidthError(fw, "simd_if");
        Value * aVec = fwCast(fw, a);
        Value * bVec = fwCast(fw, b);
        return CreateSelect(CreateICmpSLT(fwCast(fw, cond), ConstantVector::getNullValue(aVec->getType())), aVec, bVec);
    }
}

//
// Return a logic expression in terms of bitwise And, Or and Not for an
// arbitrary two-operand binary function corresponding to a 4-bit truth table mask.
// The 4-bit mask xyzw specifies the two-operand function fn defined by
// the following table.
//  bit_1  bit_0   fn
//    0      0     w
//    0      1     z
//    1      0     y
//    1      1     x
Value * IDISA_Builder::simd_binary(unsigned char truth_table_mask, Value * bit_1, Value * bit_0) {
    assert (bit_1->getType() == bit_0->getType());
    switch(truth_table_mask) {
        case 0x00:
            return Constant::getNullValue(bit_1->getType());
        case 0x01:
            return CreateNot(CreateOr(bit_1, bit_0));
        case 0x02:
            return CreateAnd(CreateNot(bit_1), bit_0);
        case 0x03:
            return CreateNot(bit_1);
        case 0x04:
            return CreateAnd(bit_1, CreateNot(bit_0));
        case 0x05:
            return CreateNot(bit_0);
        case 0x06:
            return CreateXor(bit_1, bit_0);
        case 0x07:
            return CreateNot(CreateAnd(bit_1, bit_0));
        case 0x08:
            return CreateAnd(bit_1, bit_0);
        case 0x09:
            return CreateNot(CreateXor(bit_1, bit_0));
        case 0x0A:
            return bit_0;
        case 0x0B:
            return CreateOr(CreateNot(bit_1), bit_0);
        case 0x0C:
            return bit_1;
        case 0x0D:
            return CreateOr(bit_1, CreateNot(bit_0));
        case 0x0E:
            return CreateOr(bit_1, bit_0);
        case 0x0F:
            return Constant::getAllOnesValue(bit_1->getType());
        default: report_fatal_error("simd_binary mask is in wrong format!");
    }
}

Value * IDISA_Builder::simd_ternary(unsigned char mask, Value * a, Value * b, Value * c) {
    assert (a->getType() == b->getType());
    assert (b->getType() == c->getType());

    if (mask == 0) {
        return Constant::getNullValue(a->getType());
    }
    if (mask == 0xFF) {
        return Constant::getAllOnesValue(a->getType());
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

    Value * bc_hi = simd_binary(a_mask, b, c);
    Value * bc_lo = simd_binary(not_a_mask, b, c);
    Value * a_bc = CreateAnd(a, bc_hi);
    Value * not_a_bc = CreateAnd(CreateNot(a), bc_lo);
    return CreateOr(a_bc, not_a_bc);
}

Value * IDISA_Builder::esimd_mergeh(unsigned fw, Value * a, Value * b) {
    if (fw < 8) {
        if (getVectorBitWidth(a) > mNativeBitBlockWidth) {
            Value * a_hi = CreateHalfVectorHigh(a);
            Value * b_hi = CreateHalfVectorHigh(b);
            return CreateDoubleVector(esimd_mergel(fw, a_hi, b_hi), esimd_mergeh(fw, a_hi, b_hi));
        }
        Value * abh = simd_or(simd_select_hi(fw*2, b), simd_srli(32, simd_select_hi(fw*2, a), fw));
        Value * abl = simd_or(simd_slli(32, simd_select_lo(fw*2, b), fw), simd_select_lo(fw*2, a));
        return esimd_mergeh(fw * 2, abl, abh);
    }
    const auto field_count = getVectorBitWidth(a) / fw;

    SmallVector<Constant *, 16> Idxs(field_count);
    for (unsigned i = 0; i < field_count / 2; i++) {
        Idxs[2 * i] = getInt32(i + field_count / 2); // selects elements from first reg.
        Idxs[2 * i + 1] = getInt32(i + field_count / 2 + field_count); // selects elements from second reg.
    }
    return CreateShuffleVector(fwCast(fw, a), fwCast(fw, b), ConstantVector::get(Idxs));
}

Value * IDISA_Builder::esimd_mergel(unsigned fw, Value * a, Value * b) {
    if (fw < 8) {
        if (getVectorBitWidth(a) > mNativeBitBlockWidth) {
            Value * a_lo = CreateHalfVectorLow(a);
            Value * b_lo = CreateHalfVectorLow(b);
            return CreateDoubleVector(esimd_mergel(fw, a_lo, b_lo), esimd_mergeh(fw, a_lo, b_lo));
        }
        Value * abh = simd_or(simd_select_hi(fw*2, b), simd_srli(32, simd_select_hi(fw*2, a), fw));
        Value * abl = simd_or(simd_slli(32, simd_select_lo(fw*2, b), fw), simd_select_lo(fw*2, a));
        return esimd_mergel(fw * 2, abl, abh);
    }
    const auto field_count = getVectorBitWidth(a) / fw;
    SmallVector<Constant *, 16> Idxs(field_count);
    for (unsigned i = 0; i < field_count / 2; i++) {
        Idxs[2 * i] = getInt32(i); // selects elements from first reg.
        Idxs[2 * i + 1] = getInt32(i + field_count); // selects elements from second reg.
    }
    return CreateShuffleVector(fwCast(fw, a), fwCast(fw, b), ConstantVector::get(Idxs));
}

Value * IDISA_Builder::esimd_bitspread(unsigned vec_width, unsigned fw, Value * bitmask) {
    const size_t fieldCount = vec_width/fw;
    Type * maskVecTy = FixedVectorType::get(getInt1Ty(), fieldCount);
    Type * spreadVecTy = FixedVectorType::get(getIntNTy(fw), fieldCount);
    return CreateZExt(CreateBitCast(CreateZExtOrTrunc(bitmask, getIntNTy(fieldCount)), maskVecTy), spreadVecTy);
}

Value * IDISA_Builder::hsimd_packh(unsigned fw, Value * a, Value * b) {
    if (fw < 2) UnsupportedFieldWidthError(fw, "hsimd_packh");
    if (fw <= 8) {
        const unsigned fw_wkg = 32;
        Value * aLo = simd_srli(fw_wkg, a, fw/2);
        Value * bLo = simd_srli(fw_wkg, b, fw/2);
        return hsimd_packl(fw, aLo, bLo);
    }
    Value * aVec = fwCast(fw/2, a);
    Value * bVec = fwCast(fw/2, b);
    const auto field_count = 2 * getVectorBitWidth(a) / fw;
    SmallVector<Constant *, 16> Idxs(field_count);
    for (unsigned i = 0; i < field_count; i++) {
        Idxs[i] = getInt32(2 * i + 1);
    }
    return CreateShuffleVector(aVec, bVec, ConstantVector::get(Idxs));
}

Value * IDISA_Builder::hsimd_packl(unsigned fw, Value * a, Value * b) {
    if (fw < 2) UnsupportedFieldWidthError(fw, "hsimd_packl");
    if (fw <= 8) {
        const unsigned fw_wkg = 32;
        Value * aLo = simd_srli(fw_wkg, a, fw/2);
        Value * bLo = simd_srli(fw_wkg, b, fw/2);
        return hsimd_packl(fw*2,
                           simd_or(simd_select_hi(fw, aLo), simd_select_lo(fw, a)),
                           simd_or(simd_select_hi(fw, bLo), simd_select_lo(fw, b)));
    }
    Value * aVec = fwCast(fw/2, a);
    Value * bVec = fwCast(fw/2, b);
    const auto field_count = 2 *  getVectorBitWidth(a) / fw;
    SmallVector<Constant *, 16> Idxs(field_count);
    for (unsigned i = 0; i < field_count; i++) {
        Idxs[i] = getInt32(2 * i);
    }
    return CreateShuffleVector(aVec, bVec, ConstantVector::get(Idxs));
}

Value * IDISA_Builder::hsimd_packss(unsigned fw, Value * a, Value * b) {
    if (fw < 2) UnsupportedFieldWidthError(fw, "hsimd_packss");
    const unsigned vectorWidth = getVectorBitWidth(a);
    Constant * top_bit = Constant::getIntegerValue(getIntNTy(vectorWidth),
                                                  APInt::getSplat(vectorWidth, APInt::getHighBitsSet(fw/2, 1)));
    Value * hi = hsimd_packh(fw, a, b);
    Value * lo = hsimd_packl(fw, a, b);
    Value * bits_that_must_match_sign = simd_if(1, top_bit, lo, hi);
    Value * sign_mask = simd_srai(fw/2, hi, fw/2 - 1);
    Value * safe = simd_eq(fw/2, sign_mask, bits_that_must_match_sign);
    return simd_if(fw/2, safe, lo, simd_eq(1, top_bit, sign_mask));
}

Value * IDISA_Builder::hsimd_packus(unsigned fw, Value * a, Value * b) {
    if (fw < 2) UnsupportedFieldWidthError(fw, "hsimd_packus");
    Value * hi = hsimd_packh(fw, a, b);
    Value * lo = hsimd_packl(fw, a, b);
    Value * high_mask = simd_gt(fw/2, hi, ConstantVector::getNullValue(a->getType()));
    Value * low_mask = simd_ge(fw/2, hi, ConstantVector::getNullValue(a->getType()));
    return simd_and(simd_or(high_mask, lo), low_mask);
}

Value * IDISA_Builder::hsimd_packh_in_lanes(unsigned lanes, unsigned fw, Value * a, Value * b) {
    if (fw < 16) UnsupportedFieldWidthError(fw, "packh_in_lanes");
    const unsigned fw_out = fw / 2;
    const unsigned fields_per_lane = mBitBlockWidth / (fw_out * lanes);
    const unsigned field_offset_for_b = mBitBlockWidth / fw_out;
    const unsigned field_count = mBitBlockWidth / fw_out;
    SmallVector<Constant *, 16> Idxs(field_count);
    for (unsigned lane = 0, j = 0; lane < lanes; lane++) {
        const unsigned first_field_in_lane = lane * fields_per_lane; // every second field
        for (unsigned i = 0; i < fields_per_lane / 2; i++) {
            Idxs[j++] = getInt32(first_field_in_lane + (2 * i) + 1);
        }
        for (unsigned i = 0; i < fields_per_lane / 2; i++) {
            Idxs[j++] = getInt32(field_offset_for_b + first_field_in_lane + (2 * i) + 1);
        }
    }
    return CreateShuffleVector(fwCast(fw_out, a), fwCast(fw_out, b), ConstantVector::get(Idxs));
}

Value * IDISA_Builder::hsimd_packl_in_lanes(unsigned lanes, unsigned fw, Value * a, Value * b) {
    if (fw < 16) UnsupportedFieldWidthError(fw, "packl_in_lanes");
    const unsigned fw_out = fw / 2;
    const unsigned fields_per_lane = mBitBlockWidth / (fw_out * lanes);
    const unsigned field_offset_for_b = mBitBlockWidth / fw_out;
    const unsigned field_count = mBitBlockWidth / fw_out;
    SmallVector<Constant *, 16> Idxs(field_count);
    for (unsigned lane = 0, j = 0; lane < lanes; lane++) {
        const unsigned first_field_in_lane = lane * fields_per_lane; // every second field
        for (unsigned i = 0; i < fields_per_lane / 2; i++) {
            Idxs[j++] = getInt32(first_field_in_lane + (2 * i));
        }
        for (unsigned i = 0; i < fields_per_lane / 2; i++) {
            Idxs[j++] = getInt32(field_offset_for_b + first_field_in_lane + (2 * i));
        }
    }
    return CreateShuffleVector(fwCast(fw_out, a), fwCast(fw_out, b), ConstantVector::get(Idxs));
}

Value * IDISA_Builder::hsimd_signmask(unsigned fw, Value * a) {
    if (fw < 8) UnsupportedFieldWidthError(fw, "hsimd_signmask");
    Value * a1 = fwCast(fw, a);
    Value * mask = CreateICmpSLT(a1, ConstantAggregateZero::get(a1->getType()));
    const auto maskWidth = mBitBlockWidth / fw;
    mask = CreateBitCast(mask, getIntNTy(maskWidth));
    if (maskWidth < 32)  {
        mask = CreateZExt(mask, getInt32Ty());
    }
    return mask;
}

Value * IDISA_Builder::mvmd_extract(unsigned fw, Value * a, unsigned fieldIndex) {
    if (fw < 8) {
        unsigned byte_no = (fieldIndex * fw) / 8;
        unsigned intrabyte_shift = (fieldIndex * fw) % 8;
        Value * byte = CreateExtractElement(fwCast(8, a), getInt32(byte_no));
        return CreateTrunc(CreateLShr(byte, getInt8(intrabyte_shift)), getIntNTy(fw));
    }
    return CreateExtractElement(fwCast(fw, a), getInt32(fieldIndex));
}

Value * IDISA_Builder::mvmd_insert(unsigned fw, Value * a, Value * elt, unsigned fieldIndex) {
    if (fw < 8) {
        unsigned byte_no = (fieldIndex * fw) / 8;
        unsigned intrabyte_shift = (fieldIndex * fw) % 8;
        unsigned field_mask = ((1 << fw) - 1) << intrabyte_shift;
        Value * byte = CreateAnd(CreateExtractElement(fwCast(8, a), getInt32(byte_no)), getInt8(0xFF &~ field_mask));
        byte = CreateOr(byte, CreateShl(CreateZExtOrTrunc(elt, getInt8Ty()), getInt8(intrabyte_shift)));
        return CreateInsertElement(fwCast(8, a), byte, getInt32(byte_no));
    }
    return CreateInsertElement(fwCast(fw, a), elt, getInt32(fieldIndex));
}

Value * IDISA_Builder::mvmd_slli(unsigned fw, Value * a, unsigned shift) {
    if (shift == 0) return a;
    Value * a1 = fwCast(fw, a);
    Value * r = mvmd_dslli(fw, a1, Constant::getNullValue(a1->getType()), shift);
    assert (r->getType() == a1->getType());
    return r;
}

Value * IDISA_Builder::mvmd_srli(unsigned fw, Value * a, unsigned shift) {
    if (shift == 0) return a;
    const auto field_count = getVectorBitWidth(a) / fw;
    Value * a1 = fwCast(fw, a);
    return mvmd_dslli(fw, Constant::getNullValue(a1->getType()), a1, field_count - shift);
}

Value * IDISA_Builder::mvmd_dslli(unsigned fw, Value * a, Value * b, unsigned shift) {
    if (shift == 0) return a;
    if (fw > 32) {
        return fwCast(fw, mvmd_dslli(32, a, b, shift * (fw/32)));
    } else if (((shift % 2) == 0) && (fw < 32)) {
        return fwCast(fw, mvmd_dslli(2 * fw, a, b, shift / 2));
    }
    if (fw >= 16) {
        const auto field_count = getVectorBitWidth(a) / fw;
        SmallVector<Constant *, 16> Idxs(field_count);
        for (unsigned i = 0; i < field_count; i++) {
            Idxs[i] = getInt32(i + field_count - shift);
        }
        return CreateShuffleVector(fwCast(fw, b), fwCast(fw, a), ConstantVector::get(Idxs));
    } else {
        unsigned field32_shift = (shift * fw) / 32;
        unsigned bit_shift = (shift * fw) % 32;
        Value * const L = simd_slli(32, mvmd_dslli(32, a, b, field32_shift), bit_shift);
        Value * const R = simd_srli(32, mvmd_dslli(32, a, b, field32_shift + 1), 32 - bit_shift);
        return fwCast(fw, CreateOr(L, R));
    }
}

//
//  Generic mvmd_shuffle reduces to byte shuffling at the native SIMD width.
Value * IDISA_Builder::mvmd_shuffle(unsigned fw, Value * data_table, Value * index_vector, ShuffleMode mode) {
    auto vec_width = getVectorBitWidth(data_table);
    auto fieldCount = vec_width/fw;
    if (vec_width > mNativeBitBlockWidth) {
        if (fw >= 16) {
            Value * t0 = CreateHalfVectorLow(data_table);
            Value * t1 = CreateHalfVectorHigh(data_table);
            Value * hi_fields = hsimd_packh(fw, t0, t1);
            Value * lo_fields = hsimd_packl(fw, t0, t1);
            if (mode == ShuffleMode::ZeroOnHighIndexBit) {
                // Modify the index fields so that the low half of
                // each field is the proper index with high bit set
                // for the narrower shuffle.
                Value * shifted_idx = simd_srli(fw, index_vector, fw/2);
                Value * high_bit_of_low_half = getSplat(fieldCount, ConstantInt::get(getIntNTy(fw), 1 << (fw/2-1)));
                index_vector = simd_if(1, high_bit_of_low_half, shifted_idx, index_vector);
            } else if (mode == ShuffleMode::ZeroOnIndexOver) {
                Value * over = simd_uge(fw, index_vector, getSplat(fieldCount, ConstantInt::get(getIntNTy(fw), fieldCount)));
                index_vector = simd_or(over, index_vector);
            }
            Value * ix0 = CreateHalfVectorLow(index_vector);
            Value * ix1 = CreateHalfVectorHigh(index_vector);
            Value * packed_ix = hsimd_packl(fw, ix0, ix1);
            Value * shuf_lo = mvmd_shuffle(fw/2, lo_fields, packed_ix, mode);
            Value * shuf_hi = mvmd_shuffle(fw/2, hi_fields, packed_ix, mode);
            Value * merge0 = esimd_mergel(fw/2, shuf_lo, shuf_hi);
            Value * merge1 = esimd_mergeh(fw/2, shuf_lo, shuf_hi);
            return fwCast(fw, CreateDoubleVector(merge0, merge1));
        } else if (fw == 8) {
            Value * t0 = CreateHalfVectorLow(data_table);
            Value * t1 = CreateHalfVectorHigh(data_table);
            Value * ix0 = CreateHalfVectorLow(index_vector);
            Value * ix1 = CreateHalfVectorHigh(index_vector);
            Value * shuf0 = mvmd_shuffle2(fw, t0, t1, ix0, mode);
            Value * shuf1 = mvmd_shuffle2(fw, t0, t1, ix1, mode);
            return fwCast(fw, CreateDoubleVector(shuf0, shuf1));
        }
    }
    if ((fieldCount > 2) && ((fw == 16) || (fw == 32) || (fw == 64))) {
        // Create a table for shuffling with smaller field widths.
        Constant * fieldMask = getSplat(fieldCount, ConstantInt::get(getIntNTy(fw), fieldCount - 1));
        Value * inbounds_idx = simd_and(index_vector, fieldMask);
        ConstantInt * multiplier = 0;
        ConstantInt * addition = 0;
        if (fw == 64) {
            multiplier = getInt64(0x0808080808080808ULL);
            addition =   getInt64(0x0706050403020100ULL);
        } else if (fw == 32) {
            multiplier = getInt32(0x04040404);
            addition =   getInt32(0x03020100);
        } else if (fw == 16) {
            multiplier = getInt16(0x0202);
            addition =   getInt16(0x0100);
        }
        Value * narrowed_idx = CreateMul(fwCast(fw, inbounds_idx), getSplat(fieldCount, multiplier));
        narrowed_idx = CreateOr(narrowed_idx, getSplat(fieldCount, addition));
        if (mode == ShuffleMode::ZeroOnHighIndexBit) {
            narrowed_idx = simd_or(narrowed_idx, simd_lt(fw, index_vector, allZeroes()));
        } else if (mode == ShuffleMode::ZeroOnIndexOver) {
            Value * out_of_bounds = simd_ugt(fw, index_vector, fieldMask);
            narrowed_idx = simd_or(out_of_bounds, narrowed_idx);
        }
        return fwCast(fw, mvmd_shuffle(8, data_table, narrowed_idx, mode));
    }
    data_table = fwCast(fw, data_table);
    index_vector = fwCast(fw, index_vector);
    Value * outMask = nullptr;
    Value * fnMaskVec = ConstantVector::getSplat(ElementCount::getFixed(fieldCount),
                                                 ConstantInt::get(getContext(), APInt(fw, fieldCount - 1)));
    switch (mode) {
    default:
    case ShuffleMode::TruncateIndex:
        assert(mode == ShuffleMode::TruncateIndex || "Bad ShuffleMode");
        assert(floor_log2(fieldCount) <= fw);
        break;
    case ShuffleMode::ZeroOnIndexOver:
        assert(floor_log2(fieldCount) < fw);
        outMask = CreateSExt(CreateICmpULE(index_vector, fnMaskVec), fwVectorType(fw));
        break;
    case ShuffleMode::ZeroOnHighIndexBit:
        assert(floor_log2(fieldCount) < fw);
        outMask = CreateNot(CreateAShr(index_vector, fw - 1));
        break;
    }
    Value *result = PoisonValue::get(fwVectorType(fw));
    index_vector = CreateAnd(index_vector, fnMaskVec);
    for (unsigned i = 0; i < fieldCount; ++i) {
        Value *idx = CreateExtractElement(index_vector, i);
        result = CreateInsertElement(result, CreateExtractElement(data_table, idx), i);
    }
    if (outMask) {
        result = CreateAnd(result, outMask);
    }
    return result;
}

Value * IDISA_Builder::mvmd_shuffle2(unsigned fw, Value * table0, Value * table1, Value * index_vector, ShuffleMode mode) {
    auto vec_width = getVectorBitWidth(table0);
    //  Use two shuffles, with selection by the bit value within the shuffle_table.
    const auto field_count = vec_width/fw;
    Constant * selectorSplat = getSplat(field_count, ConstantInt::get(getIntNTy(fw), field_count));
    Value * selectMask = simd_eq(fw, simd_and(index_vector, selectorSplat), selectorSplat);
    Value * idx = simd_and(index_vector, simd_not(selectorSplat));
    return simd_or(simd_and(mvmd_shuffle(fw, table0, idx, mode), simd_not(selectMask)), 
                   simd_and(mvmd_shuffle(fw, table1, idx, mode), selectMask));
}


Value * IDISA_Builder::mvmd_compress(unsigned fw, Value * v, Value * select_mask) {
    unsigned vec_width = getVectorBitWidth(v);
    if (LLVM_UNLIKELY(fw < 8)) {
        UnsupportedFieldWidthError(fw, "mvmd_compress");
    } else {
        IntegerType *  const fieldTy = getIntNTy(fw);
        const auto fieldCount = vec_width / fw;
        Type * maskTy = select_mask->getType();
        if (maskTy->isIntegerTy()) {
            if (fieldCount <= fw) {
                SmallVector<Constant *, 16> elements(fieldCount);
                for (unsigned i = 0; i < fieldCount; i++) {
                    elements[i] = ConstantInt::get(fieldTy, 1ULL << i);
                }
                Constant * seq = ConstantVector::get(elements);
                select_mask = simd_eq(fw, simd_and(simd_fill(fw, select_mask), seq), seq);
            } else {
                Value * const spread_mask = esimd_bitspread(vec_width, fw, select_mask);
                select_mask = simd_any(fw, spread_mask);
            }
        }
        Value * selected = simd_and(v, select_mask);
        Constant * oneSplat = getSplat(fieldCount, ConstantInt::get(fieldTy, 1));
        Value * deletion_counts = simd_add(fw, oneSplat, select_mask);
        Value * deletion_totals = hsimd_partial_sum(fw, deletion_counts);
        unsigned shiftAmount = 1;
        while (shiftAmount < fieldCount) {
            Value * shift_splat = getSplat(fieldCount, ConstantInt::get(fieldTy, shiftAmount));
            Value * shift_select = simd_and(deletion_totals, shift_splat);
            Value * shift_mask = simd_eq(fw, shift_select, shift_splat);
            Value * to_shift = simd_and(shift_mask, selected);
            Value * shifted = mvmd_srli(fw, to_shift, shiftAmount);
            deletion_totals = simd_sub(fw, deletion_totals, shift_select);
            selected = simd_or(shifted, simd_xor(selected, to_shift));
            shiftAmount *= 2;
        }
        return selected;
    }
}

Value * IDISA_Builder::mvmd_expand(unsigned fw, Value * v, Value * select_mask) {
    unsigned vec_width = getVectorBitWidth(v);
    unsigned field_count = vec_width/fw;
    Type * maskTy = select_mask->getType();
    if (maskTy->isIntegerTy()) {
        select_mask = esimd_bitspread(vec_width, fw, select_mask);
    } else {
        Constant * oneSplat = getSplat(field_count, ConstantInt::get(getIntNTy(fw), 1));
        select_mask = simd_and(select_mask, oneSplat);
    }
    Value * prior_counts = mvmd_slli(fw, hsimd_partial_sum(fw, select_mask), 1);
    Value * spread_data = mvmd_shuffle(fw, v, prior_counts);
    return CreateAnd(spread_data, simd_any(fw, select_mask));
}

Value * IDISA_Builder::bitblock_any(Value * a) {
    Type * aType = a->getType();
    if (aType->isIntegerTy()) {
        return CreateICmpNE(a, ConstantInt::getNullValue(aType));
    } else {
        // Compare the whole block as one integer: LLVM lowers this to ptest/vptest
        // (SSE4.1/AVX2), vptestmd+kortest (AVX-512) and pcmpeqd/movmskps on plain SSE2.
        Value * r = CreateBitCast(a, getIntNTy(getVectorBitWidth(a)));
        return CreateICmpNE(r, ConstantInt::getNullValue(r->getType()), "bitblock_any");
    }
}

// full add producing {carryout, sum}
std::pair<Value *, Value *> IDISA_Builder::bitblock_add_with_carry(Value * a, Value * b, Value * carryin) {
    Type * const carryTy = carryin->getType();
    if (carryTy != mBitBlockType) {
        assert (carryTy->isIntegerTy());
        if (LLVM_LIKELY(carryTy->getIntegerBitWidth() < mLaneWidth)) {
            carryin = CreateZExt(carryin, getIntNTy(mLaneWidth));
        }
        carryin = CreateInsertElement(ConstantVector::getNullValue(a->getType()), carryin, getInt32(0));
    }
    Value * carrygen = simd_and(a, b);
    Value * carryprop = simd_or(a, b);
    Value * sum = simd_add(mBitBlockWidth, simd_add(mBitBlockWidth, a, b), carryin);
    Value * carryout = simd_or(carrygen, simd_and(carryprop, CreateNot(sum)));
    carryout = simd_srli(mBitBlockWidth, carryout, mBitBlockWidth - 1);
    carryout = CreateBitCast(carryout, mBitBlockType);
    if (carryout->getType() != carryTy) {
        carryout = CreateExtractElement(carryout, getInt32(0));
        carryout = CreateZExtOrTrunc(carryout, carryTy);
    }
    return std::pair<Value *, Value *>(carryout, bitCast(sum));
}

// full subtract producing {borrowOut, difference}
std::pair<Value *, Value *> IDISA_Builder::bitblock_subtract_with_borrow(Value * a, Value * b, Value * borrowIn) {
    Value * in = borrowIn;
    Type * borrowInTy = borrowIn->getType();
    if (borrowInTy != mBitBlockType) {
        assert (borrowInTy->isIntegerTy());
        in = CreateZExtOrTrunc(in, mBitBlockType->getElementType());
        in = CreateInsertElement(Constant::getNullValue(mBitBlockType), in, getInt32(0));
    }
    Value * partial = simd_sub(mBitBlockWidth, simd_sub(mBitBlockWidth, a, b), in);
    // Borrow out of the top bit: generated by ~a & b, or passed on where a and b agree.
    Value * notA = simd_not(a);
    Value * borrowOut = simd_or(simd_and(notA, b), simd_and(simd_or(notA, b), partial));
    borrowOut = simd_srli(mBitBlockWidth, borrowOut, mBitBlockWidth - 1);

    borrowOut = CreateBitCast(borrowOut, mBitBlockType);
    if (borrowInTy != mBitBlockType) {
        borrowOut = CreateExtractElement(borrowOut, getInt32(0));
        borrowOut = CreateZExtOrTrunc(borrowOut, borrowInTy);
    }
    return std::make_pair(borrowOut, bitCast(partial));
}

// full shift producing {shiftout, shifted}
std::pair<Value *, Value *> IDISA_Builder::bitblock_advance(Value * const a, Value * shiftin, const unsigned shift) {
    Value * shifted = nullptr;
    Value * shiftout = nullptr;
    Type * shiftTy = shiftin->getType();
    assert (a->getType() == mBitBlockType);
    assert (mBitBlockType->getElementType()->getIntegerBitWidth() == mLaneWidth);
    if (LLVM_UNLIKELY(shift == 0)) {
        return std::pair<Value *, Value *>(Constant::getNullValue(shiftTy), a);
    }
    if (shiftTy != mBitBlockType) {
        assert (shiftTy->isIntegerTy());
        if (LLVM_LIKELY(shiftTy->getIntegerBitWidth() < mLaneWidth)) {
            shiftin = CreateZExt(shiftin, getIntNTy(mLaneWidth));
        }
        shiftin = CreateInsertElement(ConstantVector::getNullValue(a->getType()), shiftin, getInt32(0));
    }
    assert (shiftin->getType() == mBitBlockType);

    auto getShiftout = [&](Value * v) {
        if (v->getType() != shiftTy) {
            v = CreateExtractElement(v, getInt32(0));
            if (LLVM_LIKELY(shiftTy->getIntegerBitWidth() < mLaneWidth)) {
                v = CreateTrunc(v, shiftTy);
            }
        }
        return v;
    };

    if (LLVM_UNLIKELY(shift == mBitBlockWidth)) {
        return std::pair<Value *, Value *>(getShiftout(a), shiftin);
    }
#ifndef LEAVE_CARRY_UNNORMALIZED
    if (LLVM_UNLIKELY((shift % 8) == 0)) { // Use a single whole-byte shift, if possible.
        shifted = CreateOr(bitCast(mvmd_slli(8, a, shift / 8)), shiftin);
        shiftout = bitCast(mvmd_srli(8, a, (mBitBlockWidth - shift) / 8));
    } else {
        Value * shiftback = simd_srli(mLaneWidth, a, mLaneWidth - (shift % mLaneWidth));
        Value * shiftfwd = simd_slli(mLaneWidth, a, shift % mLaneWidth);
        if (LLVM_LIKELY(shift < mLaneWidth)) {
            shiftout = mvmd_srli(mLaneWidth, shiftback, mBitBlockWidth/mLaneWidth - 1);
            shifted = CreateOr(CreateOr(shiftfwd, shiftin), mvmd_slli(mLaneWidth, shiftback, 1));
        } else {
            shiftout = CreateOr(shiftback, mvmd_srli(mLaneWidth, shiftfwd, 1));
            shifted = CreateOr(shiftin, mvmd_slli(mLaneWidth, shiftfwd, (mBitBlockWidth - shift) / mLaneWidth));
            if ((shift + mLaneWidth) < mBitBlockWidth) {
                shiftout = mvmd_srli(mLaneWidth, shiftout, (mBitBlockWidth - shift) / mLaneWidth);
                shifted = CreateOr(shifted, mvmd_slli(mLaneWidth, shiftback, shift/mLaneWidth + 1));
            }
        }
    }
#else
    shiftout = a;
    if (LLVM_UNLIKELY((shift % 8) == 0)) { // Use a single whole-byte shift, if possible.
        shifted = mvmd_dslli(8, a, shiftin, (mBitBlockWidth - shift) / 8);
    }
    else if (LLVM_LIKELY(shift < mLaneWidth)) {
        Value * ahead = mvmd_dslli(mLaneWidth, a, shiftin, mBitBlockWidth / mLaneWidth - 1);
        shifted = simd_or(simd_srli(mLaneWidth, ahead, mLaneWidth - shift), simd_slli(mLaneWidth, a, shift));
    }
    else {
        throw std::runtime_error("Unsupported shift.");
    }
#endif
    assert (shifted->getType() == mBitBlockType);
    assert (shiftout->getType() == mBitBlockType);
    return std::pair<Value *, Value *>(getShiftout(shiftout), shifted);
}

// full shift producing {shiftout, shifted}
std::pair<Value *, Value *> IDISA_Builder::bitblock_indexed_advance(Value * strm, Value * index_strm, Value * shiftIn, unsigned shiftAmount) {
    const unsigned bitWidth = getSizeTy()->getBitWidth();
    Type * const iBitBlock = getIntNTy(getBitBlockWidth());
    Value * const shiftVal = getSize(shiftAmount);
    Value * const extracted_bits = simd_pext(bitWidth, strm, index_strm);
    Value * const ix_popcounts = simd_popcount(bitWidth, index_strm);
    const auto n = getBitBlockWidth() / bitWidth;
    FixedVectorType * const vecTy = FixedVectorType::get(getSizeTy(), n);

    Value * carryOut = nullptr;
    Value * result = UndefValue::get(vecTy);
    if (LLVM_LIKELY(shiftAmount < bitWidth)) {
        Value * carry = mvmd_extract(bitWidth, shiftIn, 0);
        for (unsigned i = 0; i < n; i++) {
            Value * ix_popcnt = mvmd_extract(bitWidth, ix_popcounts, i);
            Value * bits = mvmd_extract(bitWidth, extracted_bits, i);
            Value * adv = CreateOr(CreateShl(bits, shiftVal), carry);
            // We have two cases depending on whether the popcount of the index pack is < shiftAmount or not.
            Value * popcount_small = CreateICmpULT(ix_popcnt, shiftVal);
            Value * carry_if_popcount_small =
                CreateOr(CreateShl(bits, CreateSub(shiftVal, ix_popcnt)),
                            CreateLShr(carry, ix_popcnt));
            Value * carry_if_popcount_large = CreateLShr(bits, CreateSub(ix_popcnt, shiftVal));
            carry = CreateSelect(popcount_small, carry_if_popcount_small, carry_if_popcount_large);
            result = mvmd_insert(bitWidth, result, adv, i);
        }
        carryOut = mvmd_insert(bitWidth, allZeroes(), carry, 0);
    }
    else if (shiftAmount <= mBitBlockWidth) {
        // The shift amount is always greater than the popcount of the individual
        // elements that we deal with.   This simplifies some of the logic.
        Value * carry = CreateBitCast(shiftIn, iBitBlock);
        for (unsigned i = 0; i < n; i++) {
            Value * ix_popcnt = mvmd_extract(bitWidth, ix_popcounts, i);
            Value * bits = mvmd_extract(bitWidth, extracted_bits, i);  // All these bits are shifted out (appended to carry).
            result = mvmd_insert(bitWidth, result, mvmd_extract(bitWidth, carry, 0), i);
            carry = CreateLShr(carry, CreateZExt(ix_popcnt, iBitBlock)); // Remove the carry bits consumed, make room for new bits.
            carry = CreateOr(carry, CreateShl(CreateZExt(bits, iBitBlock), CreateZExt(CreateSub(shiftVal, ix_popcnt), iBitBlock)));
        }
        carryOut = carry;
    }
    else {
        // The shift amount is greater than the total popcount.   We will consume popcount
        // bits from the shiftIn value only, and produce a carry out value of the selected bits.
        Value * carry = CreateBitCast(shiftIn, iBitBlock);
        carryOut = ConstantInt::getNullValue(iBitBlock);
        Value * generated = getSize(0);
        for (unsigned i = 0; i < n; i++) {
            Value * ix_popcnt = mvmd_extract(bitWidth, ix_popcounts, i);
            Value * bits = mvmd_extract(bitWidth, extracted_bits, i);  // All these bits are shifted out (appended to carry).
            result = mvmd_insert(bitWidth, result, mvmd_extract(bitWidth, carry, 0), i);
            carry = CreateLShr(carry, CreateZExt(ix_popcnt, iBitBlock)); // Remove the carry bits consumed.
            carryOut = CreateOr(carryOut, CreateShl(CreateZExt(bits, iBitBlock), CreateZExt(generated, iBitBlock)));
            generated = CreateAdd(generated, ix_popcnt);
        }
    }
    return std::pair<Value *, Value *>{bitCast(carryOut), simd_pdep(bitWidth, result, index_strm)};
}

Value * IDISA_Builder::bitblock_mask_from(Value * const position, const bool safe) {
    Value * const originalPos = CreateZExtOrTrunc(position, getSizeTy());
    if (LLVM_UNLIKELY(safe && codegen::AssertionIsEnabled(codegen::ValueAsserts))) {
        Constant * const BLOCK_WIDTH = getSize(mBitBlockWidth);
        CreateAssert(CreateICmpULT(originalPos, BLOCK_WIDTH), "position exceeds block width");
    }
    Value * const pos = safe ? position : CreateAnd(originalPos, getSize(mBitBlockWidth - 1));
    const unsigned fieldWidth = getSizeTy()->getBitWidth();
    const auto fieldCount = mBitBlockWidth / fieldWidth;
    SmallVector<Constant *, 16> posBase(fieldCount);
    for (unsigned i = 0; i < fieldCount; i++) {
        posBase[i] = ConstantInt::get(getSizeTy(), fieldWidth * i);
    }
    Value * const posBaseVec = ConstantVector::get(posBase);
    Value * const positionVec = simd_fill(fieldWidth, pos);
    Value * const fullFieldWidthMasks = CreateSExt(CreateICmpUGT(posBaseVec, positionVec), fwVectorType(fieldWidth));
    Constant * const FIELD_ONES = ConstantInt::getAllOnesValue(getSizeTy());
    Value * const bitField = CreateShl(FIELD_ONES, CreateAnd(pos, getSize(fieldWidth - 1)));
    Value * const fieldNo = CreateLShr(pos, getSize(floor_log2(fieldWidth)));
    Value * result = CreateInsertElement(fullFieldWidthMasks, bitField, fieldNo);
    if (!safe) { // if the originalPos doesn't match the moddedPos then the originalPos must exceed the block width.
        Constant * const VECTOR_ZEROES = Constant::getNullValue(fwVectorType(fieldWidth));
        result = CreateSelect(CreateICmpEQ(originalPos, pos), result, VECTOR_ZEROES);
    }
    return bitCast(result);
}

Value * IDISA_Builder::bitblock_mask_to(Value * const position, const bool safe) {
    Value * const originalPos = CreateZExtOrTrunc(position, getSizeTy());
    if (LLVM_UNLIKELY(safe && codegen::AssertionIsEnabled(codegen::ValueAsserts))) {
        Constant * const BLOCK_WIDTH = getSize(mBitBlockWidth);
        CreateAssert(CreateICmpULT(originalPos, BLOCK_WIDTH), "position exceeds block width");
    }
    Value * const pos = safe ? position : CreateAnd(originalPos, getSize(mBitBlockWidth - 1));
    const unsigned fieldWidth = getSizeTy()->getBitWidth();
    const auto fieldCount = mBitBlockWidth / fieldWidth;
    SmallVector<Constant *, 16> posBase(fieldCount);
    for (unsigned i = 0; i < fieldCount; i++) {
        posBase[i] = ConstantInt::get(getSizeTy(), fieldWidth * i);
    }
    Value * const posBaseVec = ConstantVector::get(posBase);
    Value * const positionVec = simd_fill(fieldWidth, pos);
    Value * const fullFieldWidthMasks = CreateSExt(CreateICmpULT(posBaseVec, positionVec), fwVectorType(fieldWidth));
    Constant * const FIELD_ONES = ConstantInt::getAllOnesValue(getSizeTy());
    Value * const bitField = CreateLShr(FIELD_ONES, CreateAnd(getSize(fieldWidth - 1), CreateNot(pos)));
    Value * const fieldNo = CreateLShr(pos, getSize(floor_log2(fieldWidth)));
    Value * result = CreateInsertElement(fullFieldWidthMasks, bitField, fieldNo);
    if (!safe) { // if the originalPos doesn't match the moddedPos then the originalPos must exceed the block width.
        Constant * const VECTOR_ONES = Constant::getAllOnesValue(fwVectorType(fieldWidth));
        result = CreateSelect(CreateICmpEQ(originalPos, pos), result, VECTOR_ONES);
    }
    return bitCast(result);
}

Value * IDISA_Builder::bitblock_set_bit(Value * const position, const bool safe) {
    Value * const originalPos = CreateZExtOrTrunc(position, getSizeTy());
    if (LLVM_UNLIKELY(safe && codegen::AssertionIsEnabled(codegen::ValueAsserts))) {
        Constant * const BLOCK_WIDTH = getSize(mBitBlockWidth);
        CreateAssert(CreateICmpULT(originalPos, BLOCK_WIDTH), "position exceeds block width");
    }
    const unsigned fieldWidth = getSizeTy()->getBitWidth();
    Value * const bitField = CreateShl(getSize(1), CreateAnd(originalPos, getSize(fieldWidth - 1)));
    Value * const pos = safe ? position : CreateAnd(originalPos, getSize(mBitBlockWidth - 1));
    Value * const fieldNo = CreateLShr(pos, getSize(floor_log2(fieldWidth)));
    Constant * const VECTOR_ZEROES = Constant::getNullValue(fwVectorType(fieldWidth));
    Value * result = CreateInsertElement(VECTOR_ZEROES, bitField, fieldNo);
    if (!safe) { // If the originalPos doesn't match the moddedPos then the originalPos must exceed the block width.
        result = CreateSelect(CreateICmpEQ(originalPos, pos), result, VECTOR_ZEROES);
    }
    return bitCast(result);
}

Value * IDISA_Builder::bitblock_popcount(Value * const to_count) {
    const auto fieldWidth = getSizeTy()->getBitWidth();
    auto fields = (getBitBlockWidth() / fieldWidth);
    Value * fieldCounts = simd_popcount(fieldWidth, to_count);
    while (fields > 1) {
        fields /= 2;
        fieldCounts = CreateAdd(fieldCounts, mvmd_srli(fieldWidth, fieldCounts, fields));
    }
    return mvmd_extract(fieldWidth, fieldCounts, 0);
}

Value * IDISA_Builder::simd_and(Value * a, Value * b, StringRef s) {
    return a->getType() == b->getType() ? CreateAnd(a, b, s) : CreateAnd(bitCast(a), bitCast(b), s);
}

Value * IDISA_Builder::simd_or(Value * a, Value * b, StringRef s) {
    return a->getType() == b->getType() ? CreateOr(a, b, s) : CreateOr(bitCast(a), bitCast(b), s);
}

Value * IDISA_Builder::simd_xor(Value * a, Value * b, StringRef s) {
    return a->getType() == b->getType() ? CreateXor(a, b, s) : CreateXor(bitCast(a), bitCast(b), s);
}

Value * IDISA_Builder::simd_not(Value * a, StringRef s) {
    return simd_xor(a, Constant::getAllOnesValue(a->getType()), s);
}

Constant * IDISA_Builder::bit_interleave_byteshuffle_table(unsigned fw) {
    const unsigned fieldCount = mNativeBitBlockWidth/8;
    if (fw > 2) report_fatal_error("bit_interleave_byteshuffle_table requires fw == 1 or fw == 2");
    // Bit interleave using shuffle.
    // Make a shuffle table that translates the lower 4 bits of each byte in
    // order to spread out the bits: xxxxdcba => .d.c.b.a (fw = 1)
    SmallVector<Constant *, 64> bit_interleave(fieldCount);
    for (unsigned i = 0; i < fieldCount; i++) {
        if (fw == 1)
            bit_interleave[i] = getInt8((i & 1) | ((i & 2) << 1) | ((i & 4) << 2) | ((i & 8) << 3));
        else bit_interleave[i] = getInt8((i & 3) | ((i & 0x0C) << 2));
    }
    return ConstantVector::get(bit_interleave);
}

IDISA_Builder::IDISA_Builder(LLVMContext & C, const FeatureSet &featureSet, unsigned nativeVectorWidth,
                             unsigned vectorWidth, unsigned laneWidth, unsigned maxShiftFw, unsigned minShiftFw)
: IRBuilder<>(C)
, CBuilder(C)
, mNativeBitBlockWidth(nativeVectorWidth)
, mBitBlockWidth(vectorWidth)
, mLaneWidth(laneWidth)
, MAX_NATIVE_SIMD_SHIFT(maxShiftFw)
, MIN_NATIVE_SIMD_SHIFT(minShiftFw)
, mBitBlockType(FixedVectorType::get(IntegerType::get(C, mLaneWidth), vectorWidth / mLaneWidth))
, mZeroInitializer(Constant::getNullValue(mBitBlockType))
, mOneInitializer(Constant::getAllOnesValue(mBitBlockType))
, mPrintRegisterFunction(nullptr)
, mFeatureSet(featureSet) {

}

IDISA_Builder::~IDISA_Builder() {

}

}
