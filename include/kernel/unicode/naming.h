/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>
#include <kernel/scan/base.h>
#include <pablo/toolchain/pablo_toolchain.h>

namespace kernel {

/*  HangulNameWriter writes the names of precomposed Hangul syllables into a byte stream
    in the form \N{HANGUL SYLLABLE GAG}.

    Streams:
    - Scan (1 x i1): marks the positions of precomposed Hangul syllables
      (U+AC00..U+D7A3).
    - Basis: either the 21 bit streams of a Unicode basis, with one position per
      character, or the 8 bit streams of a UTF-8 basis.  With a UTF-8 basis, the mode
      says which byte of the 3-byte sequence Scan marks: LookAhead, the first;
      Advance, the last.
    - OutputEnd (1 x i64): for each position, the position in the output byte stream
      where the output of that item ends (a cumulative length).  It is indexed 1-to-1
      with Scan and Basis.
    - BytesIn / BytesOut (1 x i8): the output byte stream, updated in place (InOut).
      Both are bound with the rate PartialSum("outputEnd"), so that for the items of
      each call, the pipeline provides exactly the bytes up to the output end of the
      last item (e.g. a zero-filled stream made by ExtendLength from OutputEnd).  The
      name of the Hangul syllable at position i fills the bytes
      [OutputEnd[i] - len, OutputEnd[i]), where len is the length of the name.

    The name is "\N{", then NamePrefix(Hangul) ("HANGUL SYLLABLE "), then the L, V
    and T suffixes of the syllable (Hangul_L/V/T_suffix of ucd/algo/name_algorithms),
    and then "}".  The kernel has built-in tables of the suffixes; "}" is appended to
    each T suffix.
*/
class HangulNameWriter final : public TwoLevelScanKernel {
public:
    HangulNameWriter(LLVMTypeSystemInterface & ts,
                     StreamSet * Scan, StreamSet * Basis, StreamSet * OutputEnd,
                     StreamSet * BytesIn, StreamSet * BytesOut,
                     pablo::BitMovementMode mode = pablo::BitMovementMode::LookAhead);
    static const unsigned ScanWordWidth = 64;
protected:
    void initialize(KernelBuilder & b) override;
    void wordPrologueLogic(KernelBuilder & b, llvm::Value * absWordPos,
                           std::vector<llvm::Value *> indexWord,
                           std::vector<llvm::Value *> & loopVars) override;
    void generateProcessingLogic(KernelBuilder & b, llvm::Value * absItemPos,
                                 std::vector<llvm::Value *> & loopVars) override;
    void finalize(KernelBuilder & b, std::vector<llvm::Value *> & loopVarFinalValues) override;
private:
    llvm::Value * readBit(KernelBuilder & b, unsigned k, llvm::Value * pos);
    llvm::Value * codepointAt(KernelBuilder & b, llvm::Value * pos);
    const bool mUnicodeBasis;
    const pablo::BitMovementMode mMode;
    // per-call values, set by initialize
    llvm::Value * mBasisBaseBlock = nullptr;  // the block of the processed position of the basis
    llvm::Value * mPrefix = nullptr;          // "\N{HANGUL SYLLABLE "
    llvm::Value * mLTable = nullptr;          // suffixes, right-aligned in 4-byte entries
    llvm::Value * mVTable = nullptr;
    llvm::Value * mTTable = nullptr;
    llvm::Value * mLLength = nullptr;         // suffix lengths (i8)
    llvm::Value * mVLength = nullptr;
    llvm::Value * mTLength = nullptr;
};

}
