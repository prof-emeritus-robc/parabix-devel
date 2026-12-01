/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/unicode/naming.h>

#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamset.h>
#include <ucd/algo/name_algorithms.h>
#include <ucd/algo/normalization.h>
#include <ucd/core/unicode_set.h>
#include <ucd/data/PropertyAliases.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <re/adt/re_cc.h>
#include <kernel/pipeline/pipeline_builder.h>
#include <kernel/unicode/charclasses.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/streamutils/cumulative_sum.h>
#include <kernel/streamutils/extend_length.h>
#include <map>
#include <algorithm>
#include <toolchain/toolchain.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/ErrorHandling.h>
#include <boost/intrusive/detail/math.hpp>

using namespace llvm;
using boost::intrusive::detail::floor_log2;

namespace kernel {

namespace {

const unsigned NameLengthBits = 7;  // name lengths up to 127 (the longest is 92)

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
                                   pablo::BitMovementMode mode, unsigned scanIndex)
: TwoLevelScanKernel(ts, std::move(name), ScanWordWidth, "scan", {},
                     Scan->getNumElements() == 1 ? -1 : static_cast<int>(scanIndex))
, mUnicodeBasis(Basis->getNumElements() == 21)
, mMode(mode) {
    if (LLVM_UNLIKELY(Scan->getFieldWidth() != 1 || scanIndex >= Scan->getNumElements())) {
        report_fatal_error("NameWriter: the scan stream must be a bit stream of the scan stream set");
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
                                   pablo::BitMovementMode mode, unsigned scanIndex)
: NameWriterKernel(ts, "HangulNameWriter_" + basisName(Basis, mode), Scan, Basis, OutputEnd, BytesIn, BytesOut, mode, scanIndex) {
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
// AsciiCharNameWriter

namespace {

std::string AsciiCharPrefixBytes(UnicodeNames::NameKind kind) {
    return "\\N{" + UnicodeNames::NamePrefix(kind);
}

} // anonymous namespace

AsciiCharNameWriter::AsciiCharNameWriter(LLVMTypeSystemInterface & ts, UnicodeNames::NameKind kind,
                                   StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                                   StreamSet * BytesIn, StreamSet * BytesOut,
                                   pablo::BitMovementMode mode, unsigned scanIndex)
: NameWriterKernel(ts, "AsciiCharNameWriter" + std::to_string(static_cast<unsigned>(kind)) + "_" + basisName(Basis, mode),
                   Scan, Basis, OutputEnd, BytesIn, BytesOut, mode, scanIndex)
, mKind(kind) {
    if (LLVM_UNLIKELY(kind != UnicodeNames::ASCII_Small_Letter && kind != UnicodeNames::ASCII_Capital_Letter)) {
        report_fatal_error("AsciiCharNameWriter: kind must be ASCII_Small_Letter or ASCII_Capital_Letter");
    }
}

void AsciiCharNameWriter::initializeNameConstants(KernelBuilder & b) {
    const auto k = std::to_string(static_cast<unsigned>(mKind));
    mPrefix = constantBytes(b, "AsciiCharNamePrefix" + k, AsciiCharPrefixBytes(mKind));
}

void AsciiCharNameWriter::writeName(KernelBuilder & b, Value * codepoint, Value * end) {
    const auto prefixLength = AsciiCharPrefixBytes(mKind).size();
    // "\N{" + prefix + 1 final character + "}"
    Constant * const nameLength = b.getSize(prefixLength + 2);
    Value * const start = b.CreateSub(end, nameLength);
    assertNameRange(b, start, end);
    if (LLVM_UNLIKELY(codegen::DebugOptionIsSet(codegen::EnableAsserts))) {
        const bool small = (mKind == UnicodeNames::ASCII_Small_Letter);
        const char lo = small ? 'a' : 'A', hi = small ? 'z' : 'Z';
        Value * const cp = b.CreateZExt(codepoint, b.getSizeTy());
        Value * const inRange = b.CreateAnd(b.CreateICmpUGE(cp, b.getSize(lo)), b.CreateICmpULE(cp, b.getSize(hi)));
        b.CreateAssert(inRange, "AsciiCharNameWriter: marked position is not of the expected kind");
    }
    // The final character: the codepoint (equivalently, for a UTF-8 basis, the source
    // byte) itself, except for ASCII_Small_Letter, whose upper-case letter is the
    // codepoint with bit 0x20 cleared by a bitwise AND with 0x5F.
    Value * const byte = b.CreateTrunc(codepoint, b.getInt8Ty());
    Value * const ch = (mKind == UnicodeNames::ASCII_Small_Letter) ? b.CreateAnd(byte, b.getInt8(0x5F)) : byte;
    b.CreateStore(ch, b.getRawOutputPointer("bytes", b.CreateSub(end, b.getSize(2))));
    b.CreateStore(b.getInt8('}'), b.getRawOutputPointer("bytes", b.CreateSub(end, b.getSize(1))));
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
                                         pablo::BitMovementMode mode, unsigned scanIndex)
: NameWriterKernel(ts, "CodepointNameWriter" + std::to_string(static_cast<unsigned>(kind)) + "_" + basisName(Basis, mode),
                   Scan, Basis, OutputEnd, BytesIn, BytesOut, mode, scanIndex)
, mKind(kind)
, mPrefixBytes("\\N{" + UnicodeNames::NamePrefix(kind))
, mTerminator(UnicodeNames::NamePrefix(kind)[0] == '<' ? ">}" : "}") {
    if (LLVM_UNLIKELY(kind == UnicodeNames::Hangul)) {
        report_fatal_error("CodepointNameWriter: Hangul names are written by HangulNameWriter");
    }
    if (LLVM_UNLIKELY(kind == UnicodeNames::ASCII_Small_Letter || kind == UnicodeNames::ASCII_Capital_Letter)) {
        report_fatal_error("CodepointNameWriter: ASCII_Small_Letter and ASCII_Capital_Letter names are written by AsciiCharNameWriter");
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

// ---------------------------------------------------------------------------------------
// NameLookupWriter

namespace {

const unsigned PageBits = 8;
const unsigned PageSize = 1U << PageBits;
const unsigned NumOfPages = (UCD::UNICODE_MAX + 1) >> PageBits;
const unsigned LengthFieldBits = 7;     // names are at most 127 bytes (the longest is 88)

// The index of the names: entries for each 256-codepoint page that has a named
// codepoint (page 0 of the entries is all 0, for the pages with none), each the offset
// of the name in the name bytes << 7 | the length of the name.
struct NameTables {
    std::vector<uint32_t> pageIndex;
    std::vector<uint32_t> entries;
    std::string nameBytes;
};

const NameTables & LookupTables() {
    static const NameTables t = [] {
        NameTables t;
        t.pageIndex.assign(NumOfPages, 0);
        t.entries.assign(PageSize, 0);
        auto names = cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::na));
        for (const UCD::interval_t range : NameLookupWriter::IndividuallyNamed()) {
            for (UCD::codepoint_t cp = range.first; cp <= range.second; ++cp) {
                const std::string name = names->GetStringValue(cp);
                if (name.empty()) continue;
                if (LLVM_UNLIKELY(name.size() >= (1U << LengthFieldBits))) {
                    report_fatal_error("NameLookupWriter: name too long");
                }
                const unsigned page = cp >> PageBits;
                if (t.pageIndex[page] == 0) {
                    t.pageIndex[page] = t.entries.size();
                    t.entries.resize(t.entries.size() + PageSize, 0);
                }
                t.entries[t.pageIndex[page] + (cp & (PageSize - 1))] =
                    (static_cast<uint32_t>(t.nameBytes.size()) << LengthFieldBits) | name.size();
                t.nameBytes += name;
            }
        }
        return t;
    }();
    return t;
}

Value * constantWords(KernelBuilder & b, StringRef name, const std::vector<uint32_t> & words) {
    Module * const m = b.getModule();
    if (GlobalVariable * const g = m->getNamedGlobal(name)) {
        return g;
    }
    Constant * const init = ConstantDataArray::get(b.getContext(), ArrayRef<uint32_t>(words));
    return new GlobalVariable(*m, init->getType(), true, GlobalValue::PrivateLinkage, init, name);
}

} // anonymous namespace

const UCD::UnicodeSet & NameLookupWriter::IndividuallyNamed() {
    static const UCD::UnicodeSet named = [] {
        UCD::UnicodeSet algorithmic;
        for (unsigned i = 0; i <= static_cast<unsigned>(UnicodeNames::Reserved); i++) {
            algorithmic = algorithmic + UnicodeNames::AlgorithmicCodepointSet(static_cast<UnicodeNames::NameKind>(i));
        }
        return ~algorithmic;
    }();
    return named;
}

NameLookupWriter::NameLookupWriter(LLVMTypeSystemInterface & ts,
                                   StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                                   StreamSet * BytesIn, StreamSet * BytesOut,
                                   pablo::BitMovementMode mode, unsigned scanIndex)
: NameWriterKernel(ts, "NameLookupWriter_" + basisName(Basis, mode), Scan, Basis, OutputEnd, BytesIn, BytesOut, mode, scanIndex) {
}

void NameLookupWriter::initializeNameConstants(KernelBuilder & b) {
    // The tables are built only when the kernel is compiled (not when it is cached).
    const NameTables & t = LookupTables();
    mPageIndex = constantWords(b, "NamePageIndex", t.pageIndex);
    mEntries = constantWords(b, "NameEntries", t.entries);
    mNameBytes = constantBytes(b, "NameBytes", t.nameBytes);
    mOpen = constantBytes(b, "NameOpen", "\\N{");
}

void NameLookupWriter::writeName(KernelBuilder & b, Value * codepoint, Value * end) {
    IntegerType * const sizeTy = b.getSizeTy();
    Type * const i8Ty = b.getInt8Ty();
    Type * const i32Ty = b.getInt32Ty();
    Value * const cp = b.CreateZExt(codepoint, sizeTy);
    Value * const page = b.CreateLShr(cp, PageBits);
    Value * const pageStart = b.CreateZExt(b.CreateLoad(i32Ty, b.CreateGEP(i32Ty, mPageIndex, page)), sizeTy);
    Value * const entryNo = b.CreateAdd(pageStart, b.CreateAnd(cp, b.getSize(PageSize - 1)));
    Value * const entry = b.CreateZExt(b.CreateLoad(i32Ty, b.CreateGEP(i32Ty, mEntries, entryNo)), sizeTy);
    Value * const length = b.CreateAnd(entry, b.getSize((1U << LengthFieldBits) - 1));
    Value * const offset = b.CreateLShr(entry, LengthFieldBits);
    if (LLVM_UNLIKELY(codegen::DebugOptionIsSet(codegen::EnableAsserts))) {
        b.CreateAssert(b.CreateICmpNE(length, b.getSize(0)),
                       "NameLookupWriter: marked character has no individual name");
    }
    // "\N{" + name + "}"
    Value * const start = b.CreateSub(end, b.CreateAdd(length, b.getSize(4)));
    assertNameRange(b, start, end);
    b.CreateMemCpy(b.getRawOutputPointer("bytes", start), mOpen, b.getSize(3), 1);
    b.CreateMemCpy(b.getRawOutputPointer("bytes", b.CreateAdd(start, b.getSize(3))),
                   b.CreateGEP(i8Ty, mNameBytes, offset), length, 1);
    b.CreateStore(b.getInt8('}'), b.getRawOutputPointer("bytes", b.CreateSub(end, b.getSize(1))));
}

// ---------------------------------------------------------------------------------------
// Name lengths and the name pipeline

std::vector<std::pair<unsigned, UCD::UnicodeSet>> UnicodeNameLengthSets() {
    static const std::vector<std::pair<unsigned, UCD::UnicodeSet>> result = [] {
        std::map<unsigned, UCD::UnicodeSet> byLength;
        //  Codepoints listed one by one, by length.
        std::map<unsigned, std::vector<UCD::interval_t>> listed;
        auto list = [&](unsigned length, UCD::codepoint_t cp) {
            auto & v = listed[length];
            if (!v.empty() && v.back().second + 1 == cp) {
                v.back().second = cp;
            } else {
                v.emplace_back(cp, cp);
            }
        };
        //  Some names end with the codepoint in 4 to 6 hexadecimal digits.
        const UCD::UnicodeSet BMP(0x00000, 0xFFFF);           // 4 digits
        const UCD::UnicodeSet Plane1_15(0x10000, 0xFFFFF);    // 5 digits
        const UCD::UnicodeSet Plane16(0x100000, 0x10FFFF);    // 6 digits
        for (unsigned i = 0; i <= static_cast<unsigned>(UnicodeNames::Reserved); i++) {
            const UnicodeNames::NameKind k = static_cast<UnicodeNames::NameKind>(i);
            const std::string & prefix = UnicodeNames::NamePrefix(k);
            const UCD::UnicodeSet & codepoints = UnicodeNames::AlgorithmicCodepointSet(k);
            //  "\N{" + prefix + ... + "}", and ">" for a code point label
            const unsigned base = prefix.size() + 4 + (prefix[0] == '<' ? 1 : 0);
            if (k == UnicodeNames::Hangul) {
                for (unsigned s = 0; s < Hangul::SCount; s++) {
                    const unsigned suffix = UnicodeNames::Hangul_L_suffix(s / Hangul::NCount).size()
                                          + UnicodeNames::Hangul_V_suffix((s % Hangul::NCount) / Hangul::TCount).size()
                                          + UnicodeNames::Hangul_T_suffix(s % Hangul::TCount).size();
                    list(base + suffix, Hangul::SBase + s);
                }
            } else if (k == UnicodeNames::ASCII_Small_Letter || k == UnicodeNames::ASCII_Capital_Letter) {
                //  "\N{" + prefix + 1 final character + "}"
                byLength[base + 1] = byLength[base + 1] + codepoints;
            } else {
                byLength[base + 4] = byLength[base + 4] + (codepoints & BMP);
                byLength[base + 5] = byLength[base + 5] + (codepoints & Plane1_15);
                byLength[base + 6] = byLength[base + 6] + (codepoints & Plane16);
            }
        }
        auto names = cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::na));
        for (const UCD::interval_t range : NameLookupWriter::IndividuallyNamed()) {
            for (UCD::codepoint_t cp = range.first; cp <= range.second; cp++) {
                list(names->GetStringValue(cp).size() + 4, cp);    // "\N{" + name + "}"
            }
        }
        //  (The Hangul syllables are listed before the individually named characters:
        //  sort the intervals, as the UnicodeSet constructor requires.)
        for (auto & l : listed) {
            std::vector<UCD::interval_t> & v = l.second;
            std::sort(v.begin(), v.end());
            std::vector<UCD::interval_t> merged;
            for (const auto & r : v) {
                if (!merged.empty() && merged.back().second + 1 == r.first) {
                    merged.back().second = r.second;
                } else {
                    merged.push_back(r);
                }
            }
            byLength[l.first] = byLength[l.first] + UCD::UnicodeSet(merged.begin(), merged.end());
        }
        std::vector<std::pair<unsigned, UCD::UnicodeSet>> result;
        for (auto & l : byLength) {
            if (!l.second.empty()) {
                if (LLVM_UNLIKELY(l.first >= (1U << NameLengthBits))) {
                    report_fatal_error("UnicodeNameLengthSets: name length exceeds the bixnum");
                }
                result.emplace_back(l.first, l.second);
            }
        }
        return result;
    }();
    return result;
}

std::vector<UCD::UnicodeSet> UnicodeNameLengthBixNum() {
    std::vector<UCD::UnicodeSet> bixnum(NameLengthBits);
    for (const auto & l : UnicodeNameLengthSets()) {
        for (unsigned bit = 0; bit < NameLengthBits; bit++) {
            if ((l.first >> bit) & 1) {
                bixnum[bit] = bixnum[bit] + l.second;
            }
        }
    }
    return bixnum;
}

void UnicodeNamePipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * NameBytes) {
    if (LLVM_UNLIKELY(Basis->getNumElements() != 8 && Basis->getNumElements() != 21)) {
        report_fatal_error("UnicodeNamePipeline: the basis must be 8 (UTF-8) or 21 (Unicode) bit streams");
    }
    //  With a UTF-8 basis, the classes and the writers mark the first byte of each
    //  character (LookAhead); the other bytes have names of length 0.  (The writers
    //  do not use the mode with a 21-bit basis, and the classes keep their default.)
    const auto mode = pablo::BitMovementMode::LookAhead;
    const auto classMode = Basis->getNumElements() == 8 ? mode : pablo::BitMovementMode::Advance;
    //  The length of each name, and the position in the output where it ends.
    std::vector<re::CC *> lengthCCs;
    for (const UCD::UnicodeSet & bit : UnicodeNameLengthBixNum()) {
        lengthCCs.push_back(re::makeCC(bit));
    }
    StreamSet * const LengthBixNum = P.CreateStreamSet(lengthCCs.size());
    P.CreateKernelCall<CharClassesKernel>(lengthCCs, Basis, LengthBixNum, classMode);
    StreamSet * const Lengths = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(LengthBixNum, Lengths);
    StreamSet * const OutputEnd = P.CreateStreamSet(1, 64);
    P.CreateKernelCall<CumulativeSumKernel>(Lengths, OutputEnd, /* inclusive = */ true);
    //  The output buffer, filled in by the name writers.
    StreamSet * Bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ExtendLength>(OutputEnd, Bytes);
    //  The characters of each writer: Hangul, the other NameKinds, then the
    //  individually named characters.
    std::vector<re::CC *> kindCCs;
    std::vector<UnicodeNames::NameKind> kinds;
    for (unsigned i = 0; i <= static_cast<unsigned>(UnicodeNames::Reserved); i++) {
        const UnicodeNames::NameKind k = static_cast<UnicodeNames::NameKind>(i);
        if (UnicodeNames::AlgorithmicCodepointSet(k).empty()) continue;
        kindCCs.push_back(re::makeCC(UnicodeNames::AlgorithmicCodepointSet(k)));
        kinds.push_back(k);
    }
    kindCCs.push_back(re::makeCC(NameLookupWriter::IndividuallyNamed()));
    StreamSet * const KindMarks = P.CreateStreamSet(kindCCs.size());
    P.CreateKernelCall<CharClassesKernel>(kindCCs, Basis, KindMarks, classMode);
    //  The writers, each filling in the names of its characters (InOut).
    for (unsigned i = 0; i <= kinds.size(); i++) {
        StreamSet * const Filled = (i == kinds.size()) ? NameBytes : P.CreateStreamSet(1, 8);
        if (i == kinds.size()) {
            P.CreateKernelCall<NameLookupWriter>(KindMarks, Basis, OutputEnd, Bytes, Filled, mode, i);
        } else if (kinds[i] == UnicodeNames::Hangul) {
            P.CreateKernelCall<HangulNameWriter>(KindMarks, Basis, OutputEnd, Bytes, Filled, mode, i);
        } else if (kinds[i] == UnicodeNames::ASCII_Small_Letter || kinds[i] == UnicodeNames::ASCII_Capital_Letter) {
            P.CreateKernelCall<AsciiCharNameWriter>(kinds[i], KindMarks, Basis, OutputEnd, Bytes, Filled, mode, i);
        } else {
            P.CreateKernelCall<CodepointNameWriter>(kinds[i], KindMarks, Basis, OutputEnd, Bytes, Filled, mode, i);
        }
        Bytes = Filled;
    }
}

}
