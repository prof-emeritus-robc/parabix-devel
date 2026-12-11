/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <cstddef>
#include <string>
#include <toolchain/toolchain.h>

namespace kernel { class StreamSet; class PipelineBuilder; }

namespace kernel {

//
//  Well-formed UTF-8 from UTF-8 input, for tools that process the code units
//  of a text (its 8 basis bit streams) and need well-formed text: the maximal
//  ill-formed subparts of the input (the Unicode Standard, section 3.9, see
//  UTF8_structure) are treated as the --utf8-errors option says
//  (codegen::UTF8Errors):
//    - UseReplacementChar: each replaced by U+FFFD (EF BF BD);
//    - DropBadInput: each deleted;
//    - Abort: the text up to the first of them (the rest is not processed;
//      the tool reports the error, e.g. at the offset UTF8_ErrorOffset gives).
//  This is the text that decoding UTF-8 gives (see UTF8_Decoder), as UTF-8.
//
//  The repair is a few kernels: one finding the subparts (and setting the
//  first byte of each to EF, with replacement characters), then the deletion
//  of the rest of their bytes (FilterByMask) and, with replacement characters,
//  the insertion of two positions after each first byte (InsertionSpreadMask,
//  SpreadByMask) and the writing of BF BD there.  On well-formed text, nothing
//  is deleted or inserted: the fast paths of these kernels copy their strides.
//
StreamSet * WellFormedUTF8(PipelineBuilder & P, StreamSet * Basis,
                           codegen::UTF8ErrorMode mode = codegen::UTF8Errors);
//  The same, written to Result (8 streams; e.g. an output of a pipeline).
void WellFormedUTF8(PipelineBuilder & P, StreamSet * Basis, StreamSet * Result,
                    codegen::UTF8ErrorMode mode = codegen::UTF8Errors);

//  The same for the drop and replace modes, by scanning rather than by
//  filtering.  A kernel (UTF8_ErrorSpans) marks the first and last byte of each
//  maximal ill-formed subpart, and kernel::ScanSpanReplaceKernel copies the text
//  between subparts and, for each subpart, writes nothing (DropBadInput) or
//  EF BF BD (UseReplacementChar).  On well-formed text it copies each segment in
//  one piece (a memcpy).  Not for the Abort mode, which stops the pipeline at the
//  first error (UntilNkernel, N = 1: see WellFormedUTF8).
//  WellFormedUTF8Scan does the drop mode as WellFormedUTF8 does, by its filter
//  (cheaper than the scan from about 1% ill-formed bytes on; with the hidden option
//  -utf8-drop-by-scan-kernel, by the scan).
//  WellFormedUTF8Scan takes and gives the basis bit streams (as WellFormedUTF8
//  does), copying their blocks and, once the text has been shortened or lengthened,
//  their words, shifted;
StreamSet * WellFormedUTF8Scan(PipelineBuilder & P, StreamSet * Basis,
                               codegen::UTF8ErrorMode mode = codegen::UTF8Errors);
//  WellFormedUTF8Bytes takes the text as a byte stream (<1 x i8>), as well as its
//  basis bit streams (for finding the errors), and gives a byte stream (to be
//  transposed again if basis bit streams are needed, as by S2P).
StreamSet * WellFormedUTF8Bytes(PipelineBuilder & P, StreamSet * Bytes, StreamSet * Basis,
                                codegen::UTF8ErrorMode mode = codegen::UTF8Errors);

//  The offset of the first maximal ill-formed subpart of UTF-8 text (length if
//  none): for a tool to report the error of the Abort mode.
size_t UTF8_ErrorOffset(const char * text, size_t length);

//  A text made well-formed in C++, as WellFormedUTF8 does in a pipeline: each
//  maximal ill-formed subpart replaced by U+FFFD (UseReplacementChar) or removed
//  (DropBadInput), or the text cut off before the first (Abort).  The count of
//  the subparts, and the offset of the first in the text, in report.
struct UTF8RepairReport {
    size_t subparts = 0;
    size_t firstOffset = 0;     // (the length of the text, if none)
    size_t length = 0;          // of the text
};
std::string RepairUTF8(const std::string & text, codegen::UTF8ErrorMode mode, UTF8RepairReport * report = nullptr);

//  The maximal ill-formed subparts of UTF-8 text: their count and the offset of
//  the first; of the text of a file (from its start; false if it cannot be read).
UTF8RepairReport UTF8_Errors(const char * text, size_t length);
bool UTF8_FileErrors(int fd, bool useMMap, UTF8RepairReport & report);
//  Whether the input of a file descriptor, read again from its start (a
//  regular file), has ill-formed UTF-8, and the offset of the first error
//  (false if it cannot be read again).
bool UTF8_FileError(int fd, bool useMMap, size_t & offset);

}
