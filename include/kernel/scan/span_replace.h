/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <cstdint>
#include <vector>
#include <kernel/core/kernel.h>

namespace kernel {

//  ScanSpanReplaceKernel: a copy of a text in which marked spans of positions
//  (at most MaxSpan long) are deleted or replaced by a fixed string.
//
//  The text is either a byte stream (<1 x i8>, bytes mode) or the 8 basis bit
//  streams of its bytes (<8 x i1>, basis bits mode), as is the output.  A span
//  begins at each 1 bit of the starts stream and ends at the first 1 bit of the
//  ends stream at or after it (its length is at most MaxSpan; starts do not fall
//  within spans).  The kernel scans the starts stream in two levels, as the other
//  scan kernels do (a mask of the words that have any bit, then the bits of each
//  such word).  The text before each span is copied; then, for each span,
//  nothing is written (an empty replacement) or the replacement string (bytes) is,
//  and the scan continues after the span.  Where a stride has no starts, no
//  scanning is done, and the text of a segment between two spans is copied in one
//  piece, whatever the number of strides.
//
//  In bytes mode the copies are memcpy's.  In basis bits mode the copy of a
//  run is by memcpy of whole blocks (the 8 streams of a block are contiguous)
//  while the output is aligned within its blocks as the input is (as before the
//  first span that changes the length of the text); otherwise it is by 64-bit
//  words of each stream, shifted to the output position, the word in progress
//  being kept in kernel state ("pending0" to "pending7") between invocations.
//
//  The data input is Deferred: the kernel's progress through the text is
//  where the copying has reached, which, with a span that begins in the last
//  positions of a segment, is past it.  The output has BoundedRate(0, n) for a
//  replacement of n > 1 bytes, as every span is replaced; else BoundedRate(0, 1).
//
//  (With ill-formed UTF-8, the starts and ends are those of the maximal
//  ill-formed subparts, with the replacement EF BF BD (U+FFFD), or none: see
//  kernel::WellFormedUTF8Scan and kernel::WellFormedUTF8Bytes.)
//
class ScanSpanReplaceKernel final : public MultiBlockKernel {
public:
    static constexpr unsigned MaxSpan = 3;
    ScanSpanReplaceKernel(LLVMTypeSystemInterface & ts,
                          StreamSet * Starts, StreamSet * Ends, StreamSet * Bytes, StreamSet * Output,
                          const std::vector<uint8_t> & replacement, unsigned strideBlocks = 8);
private:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
    const std::vector<uint8_t> mReplacement;
    const bool mBasisBits;
};

}
