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

} // anonymous namespace

// ---------------------------------------------------------------------------------------
// NameWriterKernel

NameWriterKernel::NameWriterKernel(LLVMTypeSystemInterface & ts, std::string && name,
                                   StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                                   StreamSet * BytesIn, StreamSet * BytesOut,
                                   pablo::BitMovementMode mode)
: TwoLevelScanKernel(ts, std::move(name), ScanWordWidth, "scan", {})
, mUnicodeBasis(Basis->getNumElements() == 21)
, mMode(mode) {
    if (LLVM_UNLIKELY(Scan->getNumElements() != 1 || Scan->getFieldWidth() != 1)) {
        report_fatal_error("NameWriter: the scan stream must be a single bit stream");
    }
    if (LLVM_UNLIKELY(Basis->getFieldWidth() != 1 || (Basis->getNumElements() != 8 && Basis->getNumElements() != 21))) {
        report_fatal_error("NameWriter: the basis must be 8 (UTF-8) or 21 (Unicode) bit streams");
    }
    if (LLVM_UNLIKELY(OutputEnd->getNumElements() != 1 || OutputEnd->getFieldWidth() != 64)) {
        report_fatal_error("NameWriter: the output position stream must be a single i64 stream");
    }
    if (LLVM_UNLIKELY(BytesIn->getNumElements() != 1 || BytesIn->getFieldWidth() != 8 ||
                      BytesOut->getNumElements() != 1 || BytesOut->getFieldWidth() != 8)) {
        report_fatal_error("NameWriter: the output bytes must be a single i8 stream");
    }
    mInputStreamSets.push_back(Binding{"scan", Scan, FixedRate(1), Principal()});
    // A UTF-8 sequence has up to 3 bytes after its first (LookAhead) or before its last (Advance).
    if (mUnicodeBasis) {
        mInputStreamSets.push_back(Binding{"basis", Basis, FixedRate(1)});
    } else if (mode == pablo::BitMovementMode::LookAhead) {
        mInputStreamSets.push_back(Binding{"basis", Basis, FixedRate(1), LookAhead(3)});
    } else {
        mInputStreamSets.push_back(Binding{"basis", Basis, FixedRate(1), LookBehind(3)});
    }
    mInputStreamSets.push_back(Binding{"outputEnd", OutputEnd, FixedRate(1)});
    mInputStreamSets.push_back(Binding{"bytesIn", BytesIn, PartialSum("outputEnd")});
    mOutputStreamSets.push_back(Binding{"bytes", BytesOut, PartialSum("outputEnd"), InOut("bytesIn")});
}

std::string NameWriterKernel::basisName(StreamSet * Basis, pablo::BitMovementMode mode) {
    if (Basis->getNumElements() == 21) {
        return "U21";
    }
    return "U8_" + pablo::BitMovementMode_string(mode);
}

Value * NameWriterKernel::constantBytes(KernelBuilder & b, StringRef name, const std::string & bytes) {
    Module * const m = b.getModule();
    if (GlobalVariable * const g = m->getNamedGlobal(name)) {
        return g;
    }
    Constant * const init = ConstantDataArray::getString(b.getContext(), bytes, false);
    return new GlobalVariable(*m, init->getType(), true, GlobalValue::PrivateLinkage, init, name);
}

void NameWriterKernel::initialize(KernelBuilder & b) {
    mBasisBaseBlock = b.CreateLShr(b.getProcessedItemCount("basis"), floor_log2(b.getBitBlockWidth()));
    initializeNameConstants(b);
    mLoopVarInitialValues = {};
}

void NameWriterKernel::wordPrologueLogic(KernelBuilder &, Value *, std::vector<Value *>, std::vector<Value *> &) {
}

void NameWriterKernel::finalize(KernelBuilder &, std::vector<Value *> &) {
}

void NameWriterKernel::generateProcessingLogic(KernelBuilder & b, Value * pos, std::vector<Value *> &) {
    Value * const cp = codepointAt(b, pos);
    Value * const end = b.CreateZExtOrTrunc(b.CreateLoad(b.getInt64Ty(), b.getRawInputPointer("outputEnd", pos)), b.getSizeTy());
    writeName(b, cp, end);
}

void NameWriterKernel::assertNameRange(KernelBuilder & b, Value * start, Value * end) {
    if (LLVM_UNLIKELY(codegen::DebugOptionIsSet(codegen::EnableAsserts))) {
        b.CreateAssert(b.CreateICmpUGE(start, b.getProducedItemCount("bytes")),
                       "NameWriter: name starts before the bytes of this call");
        b.CreateAssert(b.CreateICmpULE(end, b.getAvailableItemCount("bytesIn")),
                       "NameWriter: name ends past the available bytes");
    }
}

Value * NameWriterKernel::readBit(KernelBuilder & b, unsigned k, Value * pos) {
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

Value * NameWriterKernel::byteAt(KernelBuilder & b, Value * pos) {
    Value * v = b.getInt32(0);
    for (unsigned k = 0; k < 8; ++k) {
        v = b.CreateOr(v, b.CreateShl(readBit(b, k, pos), k));
    }
    return v;
}

Value * NameWriterKernel::codepointAt(KernelBuilder & b, Value * pos) {
    if (mUnicodeBasis) {
        Value * cp = b.getInt32(0);
        for (unsigned k = 0; k < 21; ++k) {
            cp = b.CreateOr(cp, b.CreateShl(readBit(b, k, pos), k));
        }
        return cp;
    }
    auto bits = [&](Value * byte, unsigned mask, unsigned shift) {
        return b.CreateShl(b.CreateAnd(byte, mask), shift);
    };
    auto lt = [&](Value * byte, unsigned bound) {
        return b.CreateICmpULT(byte, b.getInt32(bound));
    };
    if (mMode == pablo::BitMovementMode::LookAhead) {
        // pos is the first byte of the sequence; the length follows from it.
        Value * const b0 = byteAt(b, pos);
        Value * const b1 = byteAt(b, b.CreateAdd(pos, b.getSize(1)));
        Value * const b2 = byteAt(b, b.CreateAdd(pos, b.getSize(2)));
        Value * const b3 = byteAt(b, b.CreateAdd(pos, b.getSize(3)));
        Value * const cp2 = b.CreateOr(bits(b0, 0x1F, 6), bits(b1, 0x3F, 0));
        Value * const cp3 = b.CreateOr(b.CreateOr(bits(b0, 0x0F, 12), bits(b1, 0x3F, 6)), bits(b2, 0x3F, 0));
        Value * const cp4 = b.CreateOr(b.CreateOr(bits(b0, 0x07, 18), bits(b1, 0x3F, 12)),
                                       b.CreateOr(bits(b2, 0x3F, 6), bits(b3, 0x3F, 0)));
        return b.CreateSelect(lt(b0, 0x80), b0,
               b.CreateSelect(lt(b0, 0xE0), cp2,
               b.CreateSelect(lt(b0, 0xF0), cp3, cp4)));
    }
    // pos is the last byte of the sequence: its first is the nearest prior byte that is
    // not a continuation byte.  (Positions before the stream start are clamped to 0; their
    // bytes are not used for well-formed UTF-8.)
    Value * const c3 = byteAt(b, pos);
    Value * const c2 = byteAt(b, b.CreateUnsignedSaturatingSub(pos, b.getSize(1)));
    Value * const c1 = byteAt(b, b.CreateUnsignedSaturatingSub(pos, b.getSize(2)));
    Value * const c0 = byteAt(b, b.CreateUnsignedSaturatingSub(pos, b.getSize(3)));
    Value * const cp2 = b.CreateOr(bits(c2, 0x1F, 6), bits(c3, 0x3F, 0));
    Value * const cp3 = b.CreateOr(b.CreateOr(bits(c1, 0x0F, 12), bits(c2, 0x3F, 6)), bits(c3, 0x3F, 0));
    Value * const cp4 = b.CreateOr(b.CreateOr(bits(c0, 0x07, 18), bits(c1, 0x3F, 12)),
                                   b.CreateOr(bits(c2, 0x3F, 6), bits(c3, 0x3F, 0)));
    return b.CreateSelect(lt(c3, 0x80), c3,
           b.CreateSelect(b.CreateNot(lt(c2, 0xC0)), cp2,
           b.CreateSelect(b.CreateNot(lt(c1, 0xC0)), cp3, cp4)));
}

// ---------------------------------------------------------------------------------------
// HangulNameWriter

HangulNameWriter::HangulNameWriter(LLVMTypeSystemInterface & ts,
                                   StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                                   StreamSet * BytesIn, StreamSet * BytesOut,
                                   pablo::BitMovementMode mode)
: NameWriterKernel(ts, "HangulNameWriter_" + basisName(Basis, mode), Scan, Basis, OutputEnd, BytesIn, BytesOut, mode) {
}

void HangulNameWriter::initializeNameConstants(KernelBuilder & b) {
    mPrefix = constantBytes(b, "HangulNamePrefix", NamePrefixBytes());
    mLTable = constantBytes(b, "HangulLSuffix", LTable().entries);
    mVTable = constantBytes(b, "HangulVSuffix", VTable().entries);
    mTTable = constantBytes(b, "HangulTSuffix", TTable().entries);
    mLLength = constantBytes(b, "HangulLLength", LTable().lengths);
    mVLength = constantBytes(b, "HangulVLength", VTable().lengths);
    mTLength = constantBytes(b, "HangulTLength", TTable().lengths);
}

void HangulNameWriter::writeName(KernelBuilder & b, Value * codepoint, Value * end) {
    IntegerType * const sizeTy = b.getSizeTy();
    Type * const i8Ty = b.getInt8Ty();
    Constant * const ENTRY_BYTES = b.getSize(EntryBytes);
    const auto prefixLength = NamePrefixBytes().size();

    Value * const cp = b.CreateZExt(codepoint, sizeTy);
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
    Value * const start = b.CreateSub(end, nameLength);
    assertNameRange(b, start, end);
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

// ---------------------------------------------------------------------------------------
// CodepointNameWriter

// The 8 bytes written for the hexadecimal digits end at the end of the digits; those
// before the (at least 4) digits fall on the prefix, written afterwards.
static const unsigned HexBytes = 8;

CodepointNameWriter::CodepointNameWriter(LLVMTypeSystemInterface & ts, UnicodeNames::NameKind kind,
                                         StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                                         StreamSet * BytesIn, StreamSet * BytesOut,
                                         pablo::BitMovementMode mode)
: NameWriterKernel(ts, "CodepointNameWriter" + std::to_string(static_cast<unsigned>(kind)) + "_" + basisName(Basis, mode),
                   Scan, Basis, OutputEnd, BytesIn, BytesOut, mode)
, mKind(kind)
, mPrefixBytes("\\N{" + UnicodeNames::NamePrefix(kind))
, mTerminator(UnicodeNames::NamePrefix(kind)[0] == '<' ? ">}" : "}") {
    if (LLVM_UNLIKELY(kind == UnicodeNames::Hangul)) {
        report_fatal_error("CodepointNameWriter: Hangul names are written by HangulNameWriter");
    }
    if (LLVM_UNLIKELY(mPrefixBytes.size() + 4 < HexBytes)) {
        report_fatal_error("CodepointNameWriter: name prefix too short");
    }
}

void CodepointNameWriter::initializeNameConstants(KernelBuilder & b) {
    const auto k = std::to_string(static_cast<unsigned>(mKind));
    mPrefix = constantBytes(b, "CodepointNamePrefix" + k, mPrefixBytes);
    mTerminatorBytes = constantBytes(b, "CodepointNameTerminator" + k, mTerminator);
}

void CodepointNameWriter::writeName(KernelBuilder & b, Value * codepoint, Value * end) {
    IntegerType * const sizeTy = b.getSizeTy();
    Type * const i8Ty = b.getInt8Ty();
    Value * const cp = b.CreateZExt(codepoint, sizeTy);
    // 4 digits below 0x10000, 5 to 0xFFFFF, 6 otherwise
    Value * const digits = b.CreateSelect(b.CreateICmpULT(cp, b.getSize(0x10000)), b.getSize(4),
                           b.CreateSelect(b.CreateICmpULT(cp, b.getSize(0x100000)), b.getSize(5), b.getSize(6)));
    Value * const nameLength = b.CreateAdd(b.getSize(mPrefixBytes.size() + mTerminator.size()), digits);
    Value * const start = b.CreateSub(end, nameLength);
    Value * const digitsEnd = b.CreateSub(end, b.getSize(mTerminator.size()));
    assertNameRange(b, start, end);
    // The last 8 hexadecimal digits (uppercase), most significant first.
    FixedVectorType * const hexTy = FixedVectorType::get(i8Ty, HexBytes);
    Value * hex = UndefValue::get(hexTy);
    for (unsigned k = 0; k < HexBytes; ++k) {
        Value * const nibble = b.CreateTrunc(b.CreateAnd(b.CreateLShr(cp, 4 * k), b.getSize(0xF)), i8Ty);
        Value * const ch = b.CreateSelect(b.CreateICmpULT(nibble, b.getInt8(10)),
                                          b.CreateAdd(nibble, b.getInt8('0')),
                                          b.CreateAdd(nibble, b.getInt8('A' - 10)));
        hex = b.CreateInsertElement(hex, ch, b.getInt32(HexBytes - 1 - k));
    }
    // Digits, then the terminator, then the prefix (over the extra digit bytes).
    b.CreateAlignedStore(hex, b.getRawOutputPointer("bytes", b.CreateSub(digitsEnd, b.getSize(HexBytes))), 1);
    b.CreateMemCpy(b.getRawOutputPointer("bytes", digitsEnd), mTerminatorBytes, b.getSize(mTerminator.size()), 1);
    b.CreateMemCpy(b.getRawOutputPointer("bytes", start), mPrefix, b.getSize(mPrefixBytes.size()), 1);
}

}
