/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>
#include <pablo/pablo.h>
#include <toolchain/toolchain.h>
namespace kernel { class PipelineBuilder; }

namespace kernel {
//
// Convert a byte stream of hexadecimal values into a bit stream.
// Each hexadecimal input byte generates 4 bits to the output stream.
//

class HexToBinary final : public kernel::BlockOrientedKernel {
public:
    HexToBinary(LLVMTypeSystemInterface & ts, StreamSet * hexStream, StreamSet * binStream);
protected:
    void generateDoBlockMethod(KernelBuilder & b) override;
};

//
// Produce a hexadecimal output stream with one hexadecimal byte
// for each 4 bits of an input bit stream.
//

class BinaryToHex final : public kernel::BlockOrientedKernel {
public:
    BinaryToHex(LLVMTypeSystemInterface & ts, StreamSet * binStream, StreamSet * hexStream);
protected:
    void generateDoBlockMethod(KernelBuilder & b) override;
    void generateFinalBlockMethod(KernelBuilder & b, llvm::Value * const remainingBits) override;
};

//
//  Given an Mx1 input stream bixData and an Nx1 output variable bixPairData,
//  where M > N and M <= 2*N, write the bits of bixData to bixPairData such that:
//  bixPairData[i] at pos p = bixData[N + i] at position p/2, if p is even and i < M
//                          = bixData[i] at position (p - 1)/2, if p is odd
//                          = 0 otherwise
//

class BixSplit final : public kernel::BlockOrientedKernel {
public:
    BixSplit(LLVMTypeSystemInterface & ts, StreamSet * bixData, StreamSet * bixPairData);
protected:
    void generateDoBlockMethod(KernelBuilder & b) override;
private:
    unsigned mInputBits;
    unsigned mOutputBits;
};

//
//  Given a 4 x i1 input stream, generate a corresponding 8 x i1 ASCII output
//  stream consisting of the hex representation of the input.
//
class Bix4toHex final : public pablo::PabloKernel {
public:
    Bix4toHex(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * hexBasis, bool LowerHex = false);
protected:
    void generatePabloMethod() override;
private:
    bool mLowerHex;
};

//  ASCII basis bits (8 x i1) zero-extended to a 21-bit codepoint basis.
class ZeroExtendASCII_to_U21 final : public pablo::PabloKernel {
public:
    ZeroExtendASCII_to_U21(LLVMTypeSystemInterface & ts, StreamSet * AsciiData, StreamSet * U21);
protected:
    void generatePabloMethod() override;
};

//
//  The Any-Hex pipelines: each character of the input replaced by its escape.
//  By default, the input and output are 21-bit codepoint basis streams (one
//  position per character).  With UTF8, they are instead UTF-8 basis bits
//  (8 x i1, one position per code unit): the input well-formed UTF-8, the
//  output the ASCII bytes of the escapes.
//
void UnicodeHexPipeline(kernel::PipelineBuilder & p, StreamSet * Basis, StreamSet * Out, bool UTF8 = false);

void JavaHexPipeline(kernel::PipelineBuilder & p, StreamSet * Basis, StreamSet * Out, bool UTF8 = false);

void CHexPipeline(kernel::PipelineBuilder & p, StreamSet * Basis, StreamSet * Out, bool UTF8 = false);

void XMLHexPipeline(kernel::PipelineBuilder & p, StreamSet * Basis, StreamSet * Out, bool UTF8 = false);

void PerlHexPipeline(kernel::PipelineBuilder & p, StreamSet * Basis, StreamSet * Out, bool UTF8 = false);

//  Any-Hex/XML10: each codepoint as &#, its value in decimal (without leading
//  zeroes) and ;
void XMLDecimalPipeline(kernel::PipelineBuilder & p, StreamSet * Basis, StreamSet * Out, bool UTF8 = false);

//
//  Given a 21-bit basis stream and a single stream marking spans of hex digits
//  that represent codepoints, calculate and produce the encoded 21-bit codepoint
//  value at the end of each such span stream.  Elsewhere, the basis is copied.
//  The spans hold only hex digits ([0-9A-Fa-f]) and are separated by other
//  positions (adjacent spans are taken as one).  Only the last 6 digits of a
//  span are used, of which the first contributes its low bit (the 21 bits of
//  the value): longer spans are accommodated if the digits before these are
//  leading zeros, and a value is at most 10FFFF.

class HexDecode final : public pablo::PabloKernel {
public:
    HexDecode(LLVMTypeSystemInterface & ts, StreamSet * sourceBasis, StreamSet * hexSpans,
                                            StreamSet * decoded);
protected:
    void generatePabloMethod() override;
};

//
//  As HexDecode, for spans of decimal digits ([0-9], at most 8 significant
//  ones): at the end of each span, its value, if at most 10FFFF, and otherwise
//  a mark in overflow (the basis copied there).
//
class DecimalDecode final : public pablo::PabloKernel {
public:
    DecimalDecode(LLVMTypeSystemInterface & ts, StreamSet * sourceBasis, StreamSet * decSpans,
                  StreamSet * decoded, StreamSet * overflow);
protected:
    void generatePabloMethod() override;
};

//
//  The forms of escaped codepoints decoded by the Hex-Any transforms (ICU's
//  variants): Java (\uXXXX), C (also \UXXXXXXXX), Perl (\x{X...}, 1 to 6
//  digits), Unicode (U+XXXX, 4 to 6), XML (&#xX...;, 1 to 6) and XML10 (&#D...;,
//  1 to 7 decimal digits).  Hex-Any itself decodes all of them.
//
enum HexEscapeForm : unsigned {
    HexEscapeJava = 1, HexEscapeC = 2, HexEscapePerl = 4, HexEscapeUnicode = 8, HexEscapeXML = 16, HexEscapeXML10 = 32,
    HexEscapeAll = 63
};

//
//  Decode the escaped codepoints of the given forms in U21 (within mask, if
//  not null: all the characters of an escape must be in it), as ICU 78:
//  the hex digits may be in either case, the prefixes are case-sensitive, and
//  a high surrogate decoded right before a low surrogate makes one codepoint
//  with it.  Bad input, an escape of a value beyond 10FFFF and a lone
//  surrogate, follows mode, as ill-formed UTF-8 does (where ICU deletes the
//  former and leaves the latter): U+FFFD (UseReplacementChar), deleted
//  (DropBadInput), or the text ends before it (Abort: the pipeline stops
//  there).  keeps receives the masks of the positions kept by each of the
//  deletions made (in order), to keep other streams in step.
//
void HexAnyPipeline(kernel::PipelineBuilder & p, unsigned forms, StreamSet * U21, StreamSet * mask, StreamSet * U21_out,
                    std::vector<StreamSet *> & keeps, codegen::UTF8ErrorMode mode);

//
//  Hex-Any/C (and /Java) in UTF-8 mode: the escapes \uXXXX and \UXXXXXXXX
//  (any 8 hexadecimal digits) decoded on the UTF-8 code units (basis: 8 streams).
//  u4End and U8End mark the last positions of the matches of the regular
//  expressions \\u[0-9A-Fa-f]{4} and \\U[0-9A-Fa-f]{8} (look-ahead of 5 and 9
//  positions give their starts, from which the kernel works forward only).
//  Without U8End (null), only \uXXXX escapes are decoded (Hex-Any/Java), and
//  nothing of the \U escapes is generated: no deletion of their first 6
//  positions, no 4-byte sequences, no test of values beyond 10FFFF (a \u escape
//  is at most FFFF).  Its only bad input is then the isolated surrogates.
//  With mask (not null), an escape counts only if all its positions are in it.
//
//  The last 4 positions of an escape receive the UTF-8 sequence of its value
//  (the sequence of 1 to 4 bytes at the end of them, the earlier positions
//  being deleted); the rest of the escape is deleted, as keep (1 for the
//  positions to keep) says: the kernel produces decoded, equal to basis
//  elsewhere, and keep, for FilterByMask.
//
//  An escape of a value beyond 10FFFF (a \U escape of which the first four
//  digits are above 0010) is bad input: with UseReplacementChar, its last
//  3 positions become the UTF-8 of U+FFFD; with DropBadInput, it is deleted.
//  This follows --utf8-errors as for ill-formed UTF-8 input, by design: ICU
//  deletes such an escape always (doc/ICU-uconv-CLDR-issues.md, "Planned
//  differences from ICU"), so xlit differs from ICU here on purpose.
//  (Abort is not supported: the caller stops the text at the escape.)
//  A value in D800..DFFF becomes the 3 bytes of its encoding (ED A0..BF xx), to
//  be combined or replaced afterwards, as the encoded surrogates of well-formed
//  text can come only from escapes.
//
class HexAnyUTF8Decode final : public pablo::PabloKernel {
public:
    HexAnyUTF8Decode(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * u4End, StreamSet * U8End,
                     StreamSet * mask, StreamSet * decoded, StreamSet * keep, codegen::UTF8ErrorMode mode);
protected:
    void generatePabloMethod() override;
private:
    const bool mHasMask;
    const bool mHasU8;
    const bool mReplace;
};

//
//  The surrogates of HexAnyUTF8Decode, in the text it has filtered (basis: 8
//  streams): the 3 bytes of a surrogate (ED A0..BF xx) can be there only as
//  decoded from an escape, as the text before was made well-formed.  A high
//  surrogate (ED A0..AF xx) immediately followed by a low one (ED B0..BF xx)
//  becomes the 4 bytes of their codepoint, in the last 4 of their 6 positions,
//  the first 2 of which keep deletes.  An isolated surrogate is bad input: with
//  UseReplacementChar, it becomes EF BF BD, and with DropBadInput, it is
//  deleted; with Abort (bad and errors given), it is marked at its first byte
//  in errors, as the positions of bad are (the kept last positions of bad
//  escapes, see HexAnyUTF8Pipeline), where the text ends.  decoded is equal to
//  basis elsewhere.
//  By design, as for values beyond 10FFFF: ICU leaves an isolated surrogate in
//  its UTF-16 text, and its output then depends on the converter to UTF-8;
//  xlit's output is well-formed UTF-8, as --utf8-errors says.  Used by both
//  Hex-Any/Java and Hex-Any/C.
//
class HexAnyUTF8Surrogates final : public pablo::PabloKernel {
public:
    HexAnyUTF8Surrogates(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * decoded, StreamSet * keep,
                         codegen::UTF8ErrorMode mode, StreamSet * bad = nullptr, StreamSet * errors = nullptr);
protected:
    void generatePabloMethod() override;
private:
    const bool mReplace;
    const bool mAbort;
};


//
//  Hex-Any in UTF-8 mode for any forms of escapes (HexEscapeForm): the escapes
//  of the UTF-8 text (Basis: 8 streams) recognized as HexAnyPipeline does (all
//  their positions within mask, if not null), each decoded to the UTF-8 form of
//  its value written over its last positions, the rest of it deleted; then a
//  high surrogate decoded right before a low one makes one character
//  (HexAnyUTF8Surrogates).  Escapes of values beyond 10FFFF and isolated
//  surrogates are bad input: U+FFFD (UseReplacementChar), deleted
//  (DropBadInput), or the text ends before the first (Abort: the pipeline
//  stops there).  keeps receives the masks of the
//  positions kept by each deletion (in order), as for HexAnyPipeline.
//
void HexAnyUTF8Pipeline(kernel::PipelineBuilder & P, unsigned forms, StreamSet * Basis, StreamSet * mask, StreamSet * Out,
                        std::vector<StreamSet *> & keeps, codegen::UTF8ErrorMode mode);

}
