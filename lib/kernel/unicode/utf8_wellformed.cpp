/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/unicode/utf8_wellformed.h>

#include <kernel/bitwise/bixlogic.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/scan/span_replace.h>
#include <kernel/pipeline/pipeline_builder.h>
#include <kernel/streamutils/deletion.h>
#include <kernel/streamutils/pdep_kernel.h>
#include <kernel/streamutils/stream_select.h>
#include <kernel/streamutils/until_n.h>
#include <kernel/unicode/utf8_support.h>
#include <pablo/pablo.h>
#include <toolchain/fileutil.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <unistd.h>

using namespace pablo;

namespace kernel {

namespace {


//  The maximal ill-formed subparts (of at most 3 bytes, from their first bytes
//  to their last, see UTF8_structure): Keep, the positions kept (all but the
//  bytes of each subpart after the first, and the first too if dropped); with
//  replacement characters, Repaired, the basis with the first byte of each
//  subpart set to EF, and Inserts, the numbers of positions to insert after
//  each position (2, after the first byte of a subpart: zero, then the first
//  bytes; the second stream, the first bytes, also marks where BF BD go).
class UTF8_RepairMarks final : public PabloKernel {
public:
    UTF8_RepairMarks(LLVMTypeSystemInterface & ts, StreamSet * Basis, bool replace,
                     StreamSet * Keep, StreamSet * Repaired, StreamSet * Inserts)
    : PabloKernel(ts, std::string("UTF8_RepairMarks") + (replace ? "_r" : "_d"),
                  {Binding{"basis", Basis, FixedRate(1), LookAhead(3)}},
                  [&] {
                      Bindings out{Binding{"keep", Keep}};
                      if (replace) {
                          out.emplace_back("repaired", Repaired);
                          out.emplace_back("inserts", Inserts);
                      }
                      return out;
                  }()),
      mReplace(replace) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> basis = getInputStreamSet("basis");
        const UTF8_Structure u = UTF8_structure(pb, basis, true);
        PabloAST * const second = pb.createAdvance(pb.createAnd(u.errorInitial, pb.createNot(u.errorFinal)), 1);
        PabloAST * const third = pb.createAdvance(pb.createAnd(second, pb.createNot(u.errorFinal)), 1);
        PabloAST * deleted = pb.createOr(second, third);
        if (mReplace) {
            for (unsigned b = 0; b < 8; b++) {
                basis[b] = ((0xEF >> b) & 1) ? pb.createOr(basis[b], u.errorInitial)
                                             : pb.createAnd(basis[b], pb.createNot(u.errorInitial));
            }
            writeOutputStreamSet("repaired", basis);
            writeOutputStreamSet("inserts", std::vector<PabloAST *>{pb.createZeroes(), u.errorInitial});
        } else {
            deleted = pb.createOr(deleted, u.errorInitial);
        }
        writeOutputStreamSet("keep", std::vector<PabloAST *>{pb.createInFile(pb.createNot(deleted))});
    }
private:
    const bool mReplace;
};

//  The maximal ill-formed subparts as spans of bytes, for ScanSpanReplaceKernel:
//  their first bytes (Starts) and their last bytes (Ends).
class UTF8_ErrorSpans final : public PabloKernel {
public:
    UTF8_ErrorSpans(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * Starts, StreamSet * Ends)
    : PabloKernel(ts, "UTF8_ErrorSpans", {Binding{"basis", Basis, FixedRate(1), LookAhead(3)}},
                  {Binding{"starts", Starts}, Binding{"ends", Ends}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const UTF8_Structure u = UTF8_structure(pb, getInputStreamSet("basis"), true);
        writeOutputStreamSet("starts", std::vector<PabloAST *>{u.errorInitial});
        writeOutputStreamSet("ends", std::vector<PabloAST *>{u.errorFinal});
    }
};

//  BF BD written at the two positions inserted (zeroes) after each first byte
//  of an ill-formed subpart, set to EF (Firsts).
class UTF8_RepairFill final : public PabloKernel {
public:
    UTF8_RepairFill(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * Firsts, StreamSet * Result)
    : PabloKernel(ts, "UTF8_RepairFill", {Binding{"basis", Basis}, Binding{"firsts", Firsts}}, {Binding{"result", Result}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> result = getInputStreamSet("basis");
        PabloAST * const first = getInputStreamSet("firsts")[0];
        PabloAST * const at1 = pb.createAdvance(first, 1);
        PabloAST * const at2 = pb.createAdvance(first, 2);
        for (unsigned b = 0; b < 8; b++) {
            if ((0xBF >> b) & 1) result[b] = pb.createOr(result[b], at1);
            if ((0xBD >> b) & 1) result[b] = pb.createOr(result[b], at2);
        }
        writeOutputStreamSet("result", result);
    }
};

}

StreamSet * WellFormedUTF8(PipelineBuilder & P, StreamSet * Basis, codegen::UTF8ErrorMode mode) {
    StreamSet * const Result = P.CreateStreamSet(8);
    WellFormedUTF8(P, Basis, Result, mode);
    return Result;
}

void WellFormedUTF8(PipelineBuilder & P, StreamSet * Basis, StreamSet * Result, codegen::UTF8ErrorMode mode) {
    if (mode == codegen::UTF8ErrorMode::Abort) {
        // The text before the first error: the errors truncated at the first
        // (the pipeline then stops), and the bytes before it kept.
        StreamSet * const errors = P.CreateStreamSet(1);
        P.CreateKernelCall<UTF8_ErrorMarks>(Basis, errors);
        StreamSet * const first = P.CreateTruncatedStreamSet(errors);
        P.CreateKernelCall<UntilNkernel>(P.CreateConstant(P.getSize(1)), errors, first,
                                         UntilNkernel::Mode::ReportAcceptedLengthAtAndBeforeN);
        StreamSet * const keep = P.CreateStreamSet(1);
        Invert(P, first, keep);
        FilterByMask(P, keep, Basis, Result);
        return;
    }
    const bool replace = (mode == codegen::UTF8ErrorMode::UseReplacementChar);
    StreamSet * const Keep = P.CreateStreamSet(1);
    StreamSet * const Repaired = replace ? P.CreateStreamSet(8) : nullptr;
    StreamSet * const Inserts = replace ? P.CreateStreamSet(2) : nullptr;
    P.CreateKernelCall<UTF8_RepairMarks>(Basis, replace, Keep, Repaired, Inserts);
    if (!replace) {
        FilterByMask(P, Keep, Basis, Result);
        return;
    }
    StreamSet * const Kept = P.CreateStreamSet(8);
    FilterByMask(P, Keep, Repaired, Kept);
    StreamSet * const KeptInserts = P.CreateStreamSet(2);
    FilterByMask(P, Keep, Inserts, KeptInserts);
    StreamSet * const SpreadMask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, KeptInserts, SpreadMask, InsertPosition::After);
    StreamSet * const Spread = P.CreateStreamSet(8);
    SpreadByMask(P, SpreadMask, Kept, Spread);
    StreamSet * const Firsts = P.CreateStreamSet(1);
    SpreadByMask(P, SpreadMask, KeptInserts, Firsts, 1);
    P.CreateKernelCall<UTF8_RepairFill>(Spread, Firsts, Result);
}

static StreamSet * ScanRepair(PipelineBuilder & P, StreamSet * Text, StreamSet * Basis, StreamSet * Result,
                              codegen::UTF8ErrorMode mode) {
    StreamSet * const Starts = P.CreateStreamSet(1);
    StreamSet * const Ends = P.CreateStreamSet(1);
    P.CreateKernelCall<UTF8_ErrorSpans>(Basis, Starts, Ends);
    const std::vector<uint8_t> replacement = (mode == codegen::UTF8ErrorMode::UseReplacementChar)
        ? std::vector<uint8_t>{0xEF, 0xBF, 0xBD} : std::vector<uint8_t>{};
    P.CreateKernelCall<ScanSpanReplaceKernel>(Starts, Ends, Text, Result, replacement);
    return Result;
}

StreamSet * WellFormedUTF8Bytes(PipelineBuilder & P, StreamSet * Bytes, StreamSet * Basis, codegen::UTF8ErrorMode mode) {
    if (mode == codegen::UTF8ErrorMode::Abort) {
        llvm::report_fatal_error("WellFormedUTF8Bytes: not for the abort mode (see WellFormedUTF8)");
    }
    return ScanRepair(P, Bytes, Basis, P.CreateStreamSet(1, 8), mode);
}

//  (For comparison: the drop mode by ScanSpanReplaceKernel in basis bits mode, rather than by the
//  fused filter.)
static llvm::cl::opt<bool> DropByScanKernel("utf8-drop-by-scan-kernel", llvm::cl::Hidden, llvm::cl::init(false),
    llvm::cl::desc("Delete ill-formed UTF-8 (--input-errors=drop) in WellFormedUTF8Scan by ScanSpanReplaceKernel "
                   "rather than by the fused filter (StreamCompressKernel)"));

StreamSet * WellFormedUTF8Scan(PipelineBuilder & P, StreamSet * Basis, codegen::UTF8ErrorMode mode) {
    if (mode == codegen::UTF8ErrorMode::Abort) {
        llvm::report_fatal_error("WellFormedUTF8Scan: not for the abort mode (see WellFormedUTF8)");
    }
    if (mode == codegen::UTF8ErrorMode::DropBadInput && !DropByScanKernel) {
        //  The text is copied as it is, a stride at a time, until the first ill-formed subpart;
        //  from then on it is filtered, in the one kernel.
        StreamSet * const Keep = P.CreateStreamSet(1);
        P.CreateKernelCall<UTF8_RepairMarks>(Basis, false, Keep, nullptr, nullptr);
        StreamSet * const Result = P.CreateStreamSet(8);
        FilterByMaskFused(P, Keep, Basis, Result);
        return Result;
    }
    return ScanRepair(P, Basis, Basis, P.CreateStreamSet(8), mode);
}

// The offset of the first byte of the first maximal ill-formed subpart of
// UTF-8 text (Table 3-7 of the Unicode Standard), or its length.
size_t UTF8_ErrorOffset(const char * text, size_t length) {
    const unsigned char * const s = reinterpret_cast<const unsigned char *>(text);
    size_t i = 0;
    while (i < length) {
        const unsigned c = s[i];
        unsigned n = 0;                 // the suffixes that follow the lead
        unsigned lo = 0x80, hi = 0xBF;  // the range of the first suffix
        if (c < 0x80) { i++; continue; }
        else if ((c >= 0xC2) && (c <= 0xDF)) n = 1;
        else if (c == 0xE0) { n = 2; lo = 0xA0; }
        else if (c == 0xED) { n = 2; hi = 0x9F; }
        else if ((c >= 0xE1) && (c <= 0xEF)) n = 2;
        else if (c == 0xF0) { n = 3; lo = 0x90; }
        else if (c == 0xF4) { n = 3; hi = 0x8F; }
        else if ((c >= 0xF1) && (c <= 0xF3)) n = 3;
        else return i;
        if (i + n >= length) return i;
        if ((s[i + 1] < lo) || (s[i + 1] > hi)) return i;
        for (unsigned k = 2; k <= n; k++) {
            if ((s[i + k] < 0x80) || (s[i + k] > 0xBF)) return i;
        }
        i += n + 1;
    }
    return length;
}

bool UTF8_FileError(int fd, bool useMMap, size_t & offset) {
    if (lseek(fd, 0, SEEK_SET) != 0) return false;
    AlignedFileBuffer buf;
    if (!buf.load(fd, useMMap)) return false;
    offset = UTF8_ErrorOffset(buf.getBuf(), buf.getBufSize());
    const bool error = offset < buf.getBufSize();
    buf.release();
    return error;
}

}
