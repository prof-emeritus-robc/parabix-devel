/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>
#include <kernel/scan/base.h>
#include <pablo/toolchain/pablo_toolchain.h>
#include <ucd/algo/name_algorithms.h>

namespace kernel { class PipelineBuilder; }

namespace kernel {

/*  Name writers write \N{...} names of the characters at marked positions into a byte
    stream.  They are two-level scan kernels with these streams:

    - Scan (1 x i1): marks the positions of the characters to name.
    - Basis: either the 21 bit streams of a Unicode basis, with one position per
      character, or the 8 bit streams of a UTF-8 basis.  With a UTF-8 basis, the mode
      says which byte of each UTF-8 sequence Scan marks: LookAhead, the first;
      Advance, the last.
    - OutputEnd (1 x i64): for each position, the position in the output byte stream
      where the output of that item ends (a cumulative length).  It is indexed 1-to-1
      with Scan and Basis.
    - BytesIn / BytesOut (1 x i8): the output byte stream, updated in place (InOut).
      Both are bound with the rate PartialSum("outputEnd"), so that for the items of
      each call, the pipeline provides exactly the bytes up to the output end of the
      last item (e.g. a zero-filled stream made by ExtendLength from OutputEnd).  The
      name of the character at position i fills the bytes [OutputEnd[i] - len,
      OutputEnd[i]), where len is the length of the name.

    Scan may have several streams: scanIndex selects the one scanned (so that the
    writers of different kinds can share one stream set of masks).
*/
class NameWriterKernel : public TwoLevelScanKernel {
public:
    static const unsigned ScanWordWidth = 64;
protected:
    NameWriterKernel(LLVMTypeSystemInterface & ts, std::string && name,
                     StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                     StreamSet * BytesIn, StreamSet * BytesOut,
                     pablo::BitMovementMode mode, unsigned scanIndex);
    // "U21", or "U8_" and the mode: part of the kernel name.
    static std::string basisName(StreamSet * Basis, pablo::BitMovementMode mode);
    // Set up the constants of the name (e.g. as global byte arrays).
    virtual void initializeNameConstants(KernelBuilder & b) = 0;
    // Write the name of codepoint cp (an i32) ending at output position end.
    virtual void writeName(KernelBuilder & b, llvm::Value * cp, llvm::Value * end) = 0;
    // With --asserts=kernels, check that [start, end) lies within the bytes of this call.
    void assertNameRange(KernelBuilder & b, llvm::Value * start, llvm::Value * end);
    // A constant byte array in the module (created once per name).
    llvm::Value * constantBytes(KernelBuilder & b, llvm::StringRef name, const std::string & bytes);
private:
    void initialize(KernelBuilder & b) final;
    void wordPrologueLogic(KernelBuilder & b, llvm::Value * absWordPos,
                           std::vector<llvm::Value *> indexWord,
                           std::vector<llvm::Value *> & loopVars) final;
    void generateProcessingLogic(KernelBuilder & b, llvm::Value * absItemPos,
                                 std::vector<llvm::Value *> & loopVars) final;
    void finalize(KernelBuilder & b, std::vector<llvm::Value *> & loopVarFinalValues) final;
    llvm::Value * readBit(KernelBuilder & b, unsigned k, llvm::Value * pos);
    llvm::Value * byteAt(KernelBuilder & b, llvm::Value * pos);
    llvm::Value * codepointAt(KernelBuilder & b, llvm::Value * pos);
    const bool mUnicodeBasis;
    const pablo::BitMovementMode mMode;
    llvm::Value * mBasisBaseBlock = nullptr;  // the block of the processed position of the basis
};

/*  HangulNameWriter: Scan marks precomposed Hangul syllables (U+AC00..U+D7A3).  The
    name is "\N{", then NamePrefix(Hangul) ("HANGUL SYLLABLE "), then the L, V and T
    suffixes of the syllable (Hangul_L/V/T_suffix of ucd/algo/name_algorithms), and
    then "}".  The kernel has built-in tables of the suffixes; "}" is appended to each
    T suffix.  */
class HangulNameWriter final : public NameWriterKernel {
public:
    HangulNameWriter(LLVMTypeSystemInterface & ts,
                     StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                     StreamSet * BytesIn, StreamSet * BytesOut,
                     pablo::BitMovementMode mode = pablo::BitMovementMode::LookAhead,
                     unsigned scanIndex = 0);
protected:
    void initializeNameConstants(KernelBuilder & b) override;
    void writeName(KernelBuilder & b, llvm::Value * cp, llvm::Value * end) override;
private:
    llvm::Value * mPrefix = nullptr;          // "\N{HANGUL SYLLABLE "
    llvm::Value * mLTable = nullptr;          // suffixes, right-aligned in 4-byte entries
    llvm::Value * mVTable = nullptr;
    llvm::Value * mTTable = nullptr;
    llvm::Value * mLLength = nullptr;         // suffix lengths (i8)
    llvm::Value * mVLength = nullptr;
    llvm::Value * mTLength = nullptr;
};

/*  AsciiCharNameWriter: names of single ASCII characters of one of the NameKinds
    ASCII_Small_Letter (U+0061..U+007A, "LATIN SMALL LETTER ") or ASCII_Capital_Letter
    (U+0041..U+005A, "LATIN CAPITAL LETTER "): "\N{", then NamePrefix(kind), then the
    final character, then "}".  The final
    character is the codepoint (equivalently, for a UTF-8 basis, the source byte)
    itself, except for ASCII_Small_Letter, whose upper-case letter is the codepoint
    with bit 0x20 cleared by a bitwise AND with 0x5F.  Scan should mark only
    characters of the kind (AlgorithmicCodepointSet(kind)).  */
class AsciiCharNameWriter final : public NameWriterKernel {
public:
    AsciiCharNameWriter(LLVMTypeSystemInterface & ts, UnicodeNames::NameKind kind,
                     StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                     StreamSet * BytesIn, StreamSet * BytesOut,
                     pablo::BitMovementMode mode = pablo::BitMovementMode::LookAhead,
                     unsigned scanIndex = 0);
protected:
    void initializeNameConstants(KernelBuilder & b) override;
    void writeName(KernelBuilder & b, llvm::Value * cp, llvm::Value * end) override;
private:
    const UnicodeNames::NameKind mKind;
    llvm::Value * mPrefix = nullptr;          // "\N{" + NamePrefix(kind)
};

/*  CodepointNameWriter: names (or code point labels) made of a prefix and the
    codepoint in hexadecimal, for one of the NameKinds other than Hangul: "\N{", then
    NamePrefix(kind), then 4 hexadecimal digits (uppercase) for codepoints below
    0x10000, 5 for 0x10000..0xFFFFF and 6 otherwise, then ">}" if the prefix begins
    with '<' (a code point label such as <control-0009>), or "}" otherwise.  The kind
    is not checked against the codepoint: Scan should mark only characters of the
    kind (AlgorithmicCodepointSet(kind)).  */
class CodepointNameWriter final : public NameWriterKernel {
public:
    CodepointNameWriter(LLVMTypeSystemInterface & ts, UnicodeNames::NameKind kind,
                        StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                        StreamSet * BytesIn, StreamSet * BytesOut,
                        pablo::BitMovementMode mode = pablo::BitMovementMode::LookAhead,
                        unsigned scanIndex = 0);
protected:
    void initializeNameConstants(KernelBuilder & b) override;
    void writeName(KernelBuilder & b, llvm::Value * cp, llvm::Value * end) override;
private:
    const UnicodeNames::NameKind mKind;
    const std::string mPrefixBytes;           // "\N{" + NamePrefix(kind)
    const std::string mTerminator;            // ">}" or "}"
    llvm::Value * mPrefix = nullptr;
    llvm::Value * mTerminatorBytes = nullptr;
};

/*  NameLookupWriter: names of individually named characters (those not in any
    AlgorithmicCodepointSet), from the Name property of the UCD (UCD::na): "\N{", the
    name, then "}".  The names are in built-in tables, made when the kernel is
    compiled: a two-level index (by 256-codepoint page, then by codepoint) of the
    offset and length of each name in an array of the name bytes.  Scan should mark
    only individually named characters: other characters get the empty name, \N{}.  */
class NameLookupWriter final : public NameWriterKernel {
public:
    NameLookupWriter(LLVMTypeSystemInterface & ts,
                     StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                     StreamSet * BytesIn, StreamSet * BytesOut,
                     pablo::BitMovementMode mode = pablo::BitMovementMode::LookAhead,
                     unsigned scanIndex = 0);
    // The codepoints whose names are looked up: those of no AlgorithmicCodepointSet.
    static const UCD::UnicodeSet & IndividuallyNamed();
protected:
    void initializeNameConstants(KernelBuilder & b) override;
    void writeName(KernelBuilder & b, llvm::Value * cp, llvm::Value * end) override;
private:
    llvm::Value * mPageIndex = nullptr;       // i32 per page: the first entry of its page
    llvm::Value * mEntries = nullptr;         // i32 per codepoint of a named page: offset << 7 | length
    llvm::Value * mNameBytes = nullptr;       // the names, concatenated
    llvm::Value * mOpen = nullptr;            // "\N{"
};

/*  The lengths of the names written by the name writers ("\N{...}"), by codepoint:
    for each length, the codepoints whose names have it.  */
std::vector<std::pair<unsigned, UCD::UnicodeSet>> UnicodeNameLengthSets();

/*  The same lengths as a 7-bit bixnum: for each bit, the codepoints whose name
    length has the bit set.  */
std::vector<UCD::UnicodeSet> UnicodeNameLengthBixNum();

/*  The names ("\N{...}") of the characters of a basis, as ASCII bytes (NameBytes:
    1 x i8).  The basis is either 21-bit codepoints (one position per character) or
    the 8 bit streams of well-formed UTF-8, whose names are written for the first
    byte of each character (the other bytes have empty names), so that the output is
    the UTF-8 text of the names.  The name lengths give the
    output end positions (an inclusive cumulative sum); ExtendLength makes the
    output buffer, and the name writers fill it in: Hangul, one per other NameKind
    (with code point labels such as <control-0009> and <reserved-0378>), and the
    individually named characters.  */
void UnicodeNamePipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * NameBytes);

}
