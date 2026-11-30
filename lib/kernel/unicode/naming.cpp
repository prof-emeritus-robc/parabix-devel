/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/unicode/naming.h>

#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamset.h>
#include <ucd/algo/name_algorithms.h>
#include <ucd/algo/normalization.h>
#include <toolchain/toolchain.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/ErrorHandling.h>
#include <boost/intrusive/detail/math.hpp>

using namespace llvm;
using boost::intrusive::detail::floor_log2;

namespace kernel {

namespace {

// Each suffix is right-aligned in a 4-byte entry (padded with 0 bytes on the left),
// so that it can be written with one 4-byte copy ending at the end of the suffix.
const unsigned EntryBytes = 4;

struct SuffixTable {
    std::string entries;
    std::string lengths;
};

template<typename SuffixFn>
SuffixTable makeTable(unsigned count, SuffixFn suffix, const std::string & append) {
    SuffixTable t;
    for (unsigned i = 0; i < count; ++i) {
        const std::string s = suffix(i) + append;
        assert (s.size() <= EntryBytes);
        t.entries += std::string(EntryBytes - s.size(), '\0') + s;
        t.lengths += static_cast<char>(s.size());
    }
    return t;
}

const SuffixTable & LTable() {
    static const SuffixTable t = makeTable(Hangul::LCount, UnicodeNames::Hangul_L_suffix, "");
    return t;
}

const SuffixTable & VTable() {
    static const SuffixTable t = makeTable(Hangul::VCount, UnicodeNames::Hangul_V_suffix, "");
    return t;
}

const SuffixTable & TTable() {
    static const SuffixTable t = makeTable(Hangul::TCount, UnicodeNames::Hangul_T_suffix, "}");
    return t;
}

const std::string & NamePrefixBytes() {
    static const std::string p = "\\N{" + UnicodeNames::NamePrefix(UnicodeNames::Hangul);
    return p;
}

Value * constantBytes(KernelBuilder & b, StringRef name, const std::string & bytes) {
    Module * const m = b.getModule();
    if (GlobalVariable * const g = m->getNamedGlobal(name)) {
        return g;
    }
    Constant * const init = ConstantDataArray::getString(b.getContext(), bytes, false);
    return new GlobalVariable(*m, init->getType(), true, GlobalValue::PrivateLinkage, init, name);
}

std::string writerName(StreamSet * Basis, pablo::BitMovementMode mode) {
    if (Basis->getNumElements() == 21) {
        return "HangulNameWriter_U21";
    }
    return "HangulNameWriter_U8_" + pablo::BitMovementMode_string(mode);
}

} // anonymous namespace

HangulNameWriter::HangulNameWriter(LLVMTypeSystemInterface & ts,
                                   StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                                   StreamSet * BytesIn, StreamSet * BytesOut,
                                   pablo::BitMovementMode mode)
: TwoLevelScanKernel(ts, writerName(Basis, mode), ScanWordWidth, "scan", {})
, mUnicodeBasis(Basis->getNumElements() == 21)
, mMode(mode) {
    if (LLVM_UNLIKELY(Scan->getNumElements() != 1 || Scan->getFieldWidth() != 1)) {
        report_fatal_error("HangulNameWriter: the scan stream must be a single bit stream");
    }
    if (LLVM_UNLIKELY(Basis->getFieldWidth() != 1 || (Basis->getNumElements() != 8 && Basis->getNumElements() != 21))) {
        report_fatal_error("HangulNameWriter: the basis must be 8 (UTF-8) or 21 (Unicode) bit streams");
    }
    if (LLVM_UNLIKELY(OutputEnd->getNumElements() != 1 || OutputEnd->getFieldWidth() != 64)) {
        report_fatal_error("HangulNameWriter: the output position stream must be a single i64 stream");
    }
    if (LLVM_UNLIKELY(BytesIn->getNumElements() != 1 || BytesIn->getFieldWidth() != 8 ||
                      BytesOut->getNumElements() != 1 || BytesOut->getFieldWidth() != 8)) {
        report_fatal_error("HangulNameWriter: the output bytes must be a single i8 stream");
    }
    mInputStreamSets.push_back(Binding{"scan", Scan, FixedRate(1), Principal()});
    if (mUnicodeBasis) {
        mInputStreamSets.push_back(Binding{"basis", Basis, FixedRate(1)});
    } else if (mode == pablo::BitMovementMode::LookAhead) {
        mInputStreamSets.push_back(Binding{"basis", Basis, FixedRate(1), LookAhead(2)});
    } else {
        mInputStreamSets.push_back(Binding{"basis", Basis, FixedRate(1), LookBehind(2)});
    }
    mInputStreamSets.push_back(Binding{"outputEnd", OutputEnd, FixedRate(1)});
    mInputStreamSets.push_back(Binding{"bytesIn", BytesIn, PartialSum("outputEnd")});
    mOutputStreamSets.push_back(Binding{"bytes", BytesOut, PartialSum("outputEnd"), InOut("bytesIn")});
}

void HangulNameWriter::initialize(KernelBuilder & b) {
    mPrefix = constantBytes(b, "HangulNamePrefix", NamePrefixBytes());
    mLTable = constantBytes(b, "HangulLSuffix", LTable().entries);
    mVTable = constantBytes(b, "HangulVSuffix", VTable().entries);
    mTTable = constantBytes(b, "HangulTSuffix", TTable().entries);
    mLLength = constantBytes(b, "HangulLLength", LTable().lengths);
    mVLength = constantBytes(b, "HangulVLength", VTable().lengths);
    mTLength = constantBytes(b, "HangulTLength", TTable().lengths);
    mBasisBaseBlock = b.CreateLShr(b.getProcessedItemCount("basis"), floor_log2(b.getBitBlockWidth()));
    mLoopVarInitialValues = {};
}

void HangulNameWriter::wordPrologueLogic(KernelBuilder &, Value *, std::vector<Value *>, std::vector<Value *> &) {
}

Value * HangulNameWriter::readBit(KernelBuilder & b, unsigned k, Value * pos) {
    const unsigned BW = b.getBitBlockWidth();
    const unsigned log2BW = floor_log2(BW);
    Type * const i8Ty = b.getInt8Ty();
    // Block offsets are relative to the block of the processed position of the basis;
    // with a LookBehind, they may be negative (computed modulo 2^64).
    Value * const blockOffset = b.CreateSub(b.CreateLShr(pos, log2BW), mBasisBaseBlock);
    Value * const blockPtr = b.getInputStreamBlockPtr("basis", b.getSize(k), blockOffset);
    Value * const posInBlock = b.CreateAnd(pos, b.getSize(BW - 1));
    Value * const byte = b.CreateLoad(i8Ty, b.CreateGEP(i8Ty, blockPtr, b.CreateLShr(posInBlock, 3)));
    Value * const shift = b.CreateTrunc(b.CreateAnd(pos, b.getSize(7)), i8Ty);
    return b.CreateZExt(b.CreateAnd(b.CreateLShr(byte, shift), b.getInt8(1)), b.getInt32Ty());
}

Value * HangulNameWriter::codepointAt(KernelBuilder & b, Value * pos) {
    Type * const i32Ty = b.getInt32Ty();
    if (mUnicodeBasis) {
        Value * cp = ConstantInt::get(i32Ty, 0);
        for (unsigned k = 0; k < 21; ++k) {
            cp = b.CreateOr(cp, b.CreateShl(readBit(b, k, pos), k));
        }
        return cp;
    }
    auto byteAt = [&](Value * p) {
        Value * v = ConstantInt::get(i32Ty, 0);
        for (unsigned k = 0; k < 8; ++k) {
            v = b.CreateOr(v, b.CreateShl(readBit(b, k, p), k));
        }
        return v;
    };
    // the first byte of the 3-byte sequence
    Value * const first = (mMode == pablo::BitMovementMode::LookAhead) ? pos : b.CreateSub(pos, b.getSize(2));
    Value * const b0 = byteAt(first);
    Value * const b1 = byteAt(b.CreateAdd(first, b.getSize(1)));
    Value * const b2 = byteAt(b.CreateAdd(first, b.getSize(2)));
    Value * cp = b.CreateShl(b.CreateAnd(b0, 0x0F), 12);
    cp = b.CreateOr(cp, b.CreateShl(b.CreateAnd(b1, 0x3F), 6));
    return b.CreateOr(cp, b.CreateAnd(b2, 0x3F));
}

void HangulNameWriter::generateProcessingLogic(KernelBuilder & b, Value * pos, std::vector<Value *> &) {
    IntegerType * const sizeTy = b.getSizeTy();
    Type * const i8Ty = b.getInt8Ty();
    Type * const i64Ty = b.getInt64Ty();
    Constant * const ENTRY_BYTES = b.getSize(EntryBytes);
    const auto prefixLength = NamePrefixBytes().size();

    Value * const cp = b.CreateZExt(codepointAt(b, pos), sizeTy);
    if (LLVM_UNLIKELY(codegen::DebugOptionIsSet(codegen::EnableAsserts))) {
        Value * const inRange = b.CreateAnd(b.CreateICmpUGE(cp, b.getSize(Hangul::SBase)),
                                            b.CreateICmpULE(cp, b.getSize(Hangul::MaxPrecomposed)));
        b.CreateAssert(inRange, "HangulNameWriter: marked position is not a precomposed Hangul syllable");
    }
    Value * const SIndex = b.CreateSub(cp, b.getSize(Hangul::SBase));
    Value * const LIndex = b.CreateUDiv(SIndex, b.getSize(Hangul::NCount));
    Value * const VIndex = b.CreateUDiv(b.CreateURem(SIndex, b.getSize(Hangul::NCount)), b.getSize(Hangul::TCount));
    Value * const TIndex = b.CreateURem(SIndex, b.getSize(Hangul::TCount));
    auto lengthOf = [&](Value * table, Value * index) {
        return b.CreateZExt(b.CreateLoad(i8Ty, b.CreateGEP(i8Ty, table, index)), sizeTy);
    };
    Value * const LLen = lengthOf(mLLength, LIndex);
    Value * const VLen = lengthOf(mVLength, VIndex);
    Value * const TLen = lengthOf(mTLength, TIndex);
    Value * const nameLength = b.CreateAdd(b.getSize(prefixLength), b.CreateAdd(LLen, b.CreateAdd(VLen, TLen)));
    Value * const end = b.CreateZExtOrTrunc(b.CreateLoad(i64Ty, b.getRawInputPointer("outputEnd", pos)), sizeTy);
    Value * const start = b.CreateSub(end, nameLength);
    if (LLVM_UNLIKELY(codegen::DebugOptionIsSet(codegen::EnableAsserts))) {
        b.CreateAssert(b.CreateICmpUGE(start, b.getProducedItemCount("bytes")),
                       "HangulNameWriter: name starts before the bytes of this call");
        b.CreateAssert(b.CreateICmpULE(end, b.getAvailableItemCount("bytesIn")),
                       "HangulNameWriter: name ends past the available bytes");
    }
    // Write the T, V and L suffixes from the end, each as a 4-byte copy of its
    // right-aligned table entry; the padding bytes of each entry fall on bytes written
    // afterwards (the L entry's on the prefix, written last), so that no byte outside
    // [end - nameLength, end) is written.
    auto copyEntry = [&](Value * table, Value * index, Value * entryEnd) {
        Value * const src = b.CreateGEP(i8Ty, table, b.CreateMul(index, ENTRY_BYTES));
        Value * const dst = b.getRawOutputPointer("bytes", b.CreateSub(entryEnd, ENTRY_BYTES));
        b.CreateMemCpy(dst, src, ENTRY_BYTES, 1);
    };
    Value * const VEnd = b.CreateSub(end, TLen);
    Value * const LEnd = b.CreateSub(VEnd, VLen);
    copyEntry(mTTable, TIndex, end);
    copyEntry(mVTable, VIndex, VEnd);
    copyEntry(mLTable, LIndex, LEnd);
    b.CreateMemCpy(b.getRawOutputPointer("bytes", start), mPrefix, b.getSize(prefixLength), 1);
}

void HangulNameWriter::finalize(KernelBuilder &, std::vector<Value *> &) {
}

}
