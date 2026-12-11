/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <cstddef>
#include <string>
#include <toolchain/toolchain.h>

namespace kernel { class StreamSet; class PipelineBuilder; }
namespace toolio { struct Input; }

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

//
//  The input-errors standard of the tools that read UTF-8 text
//  (doc/command-line-options.md §2.4):
//    - the input is made well-formed at the entry, as --input-errors says
//      (WellFormedUTF8 in a pipeline, RepairUTF8 in C++), so the output is
//      well-formed;
//    - with --input-errors=abort, the text before the first maximal ill-formed
//      subpart is processed, the offset of the subpart is reported on the
//      standard error, and the exit status is InputErrorsExitCode;
//    - --report-input-errors reports the count of the subparts and the offset of
//      the first on the standard error, after the run (any mode);
//    - <tool> --check-input [<input file>] reports them on the standard output,
//      without processing the input (exit status 0, or InputErrorsExitCode).
//  A tool registers the two options (RegisterInputCheckOptions, shown with
//  codegen::InputErrorOptions), opens its input with toolio::openSeekableInput
//  if InputMustBeSeekable() (the reports read it again), answers --check-input
//  by CheckInput, and calls ReportInputErrors after its run.
//
constexpr int InputErrorsExitCode = 4;
struct RegisterInputCheckOptions {
    RegisterInputCheckOptions();
};
bool CheckInputRequested();
//  With --input-errors=abort or --report-input-errors.
bool InputMustBeSeekable();
//  --check-input: the report of the input (a file, or the standard input) on the
//  standard output; the exit status: 0 if it is well-formed, InputErrorsExitCode if
//  not, 1 if it cannot be read.
int CheckInput(const std::string & inputFile);
//  After the run: the report of --input-errors=abort (if the input had an error)
//  and of --report-input-errors.  Returns whether the run was cut off by an error
//  (with abort): the tool exits with InputErrorsExitCode.
bool ReportInputErrors(const toolio::Input & in);
//  The same, for a tool that has the errors of its input (named name) already.
bool ReportInputErrors(const std::string & name, const UTF8RepairReport & r);
//  The errors of an input (from in.start), as UTF8_FileErrors.
bool UTF8_InputErrors(const toolio::Input & in, UTF8RepairReport & report);
//  "well-formed UTF-8 (N bytes)", or "K maximal ill-formed UTF-8 subpart(s), the
//  first at byte X (N bytes)".
std::string InputErrorsSummary(const UTF8RepairReport & r);

}
