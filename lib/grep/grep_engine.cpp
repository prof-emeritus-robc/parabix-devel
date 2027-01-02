/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <grep/grep_engine.h>

#include <atomic>
#include <cstring>
#include <errno.h>
#include <algorithm>
#include <fcntl.h>
#include <iostream>
#include <sched.h>
#include <filesystem>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <toolchain/fileutil.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/Debug.h>
#include <llvm/Support/Casting.h>
#include <re/unicode/regex_passes.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/core/idisa_target.h>
#include <kernel/core/streamset.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/io/source_kernel.h>
#include <kernel/core/callback.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/unicode/charclasses.h>
#include <kernel/unicode/UCD_property_kernel.h>
#include <kernel/unicode/boundary_kernels.h>
#include <kernel/unicode/utf8_support.h>
#include <re/unicode/resolve_properties.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/util/linebreak_kernel.h>
#include <kernel/streamutils/region_reversal.h>
#include <kernel/streamutils/streams_merge.h>
#include <kernel/streamutils/stream_select.h>
#include <kernel/streamutils/stream_shift.h>
#include <kernel/streamutils/string_insert.h>
#include <kernel/scan/scanmatchgen.h>
#include <kernel/streamutils/until_n.h>
#include <kernel/streamutils/reversed_stash.h>
#include <re/toolchain/toolchain.h>
#include <kernel/streamutils/sentinel.h>
#include <kernel/streamutils/run_index.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/io/stdout_kernel.h>
#include <pablo/pablo.h>
#include <re/adt/adt.h>
#include <re/adt/re_utility.h>
#include <re/adt/re_empty_set.h>
#include <re/printer/re_printer.h>
#include <re/alphabet/alphabet.h>
#include <re/analysis/re_analysis.h>
#include <re/analysis/re_name_gather.h>
#include <re/analysis/capture-ref.h>
#include <re/analysis/collect_ccs.h>
#include <re/cc/cc_kernel.h>
#include <re/alphabet/multiplex_CCs.h>
#include <re/transforms/re_transformer.h>
#include <re/transforms/remove_nullable.h>
#include <re/transforms/re_multiplex.h>
#include <re/transforms/expand_permutes.h>
#include <re/transforms/name_intro.h>
#include <re/transforms/name_lookaheads.h>
#include <re/transforms/reference_transform.h>
#include <re/transforms/variable_alt_promotion.h>
#include <re/unicode/casing.h>
#include <re/unicode/boundaries.h>
#include <re/unicode/re_name_resolve.h>
#include <ucd/data/PropertyObjectTable.h>
#include <sys/stat.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <grep/grep_toolchain.h>
#include <toolchain/toolchain.h>
#include <sys/mman.h>
#include <util/aligned_allocator.h>

using namespace llvm;
using namespace cc;
using namespace kernel;

namespace grep {

using UntilNMode = UntilNkernel::Mode;

static cl::opt<UntilNMode>
MaxLimitTerminationMode("maxlimit-termination-mode",
                  cl::init(UntilNMode::ZeroAfterN),
                  cl::desc("Method of pipeline termination when -m=maxlimit is reached (always zero where lines are written without colors or -match-coordinates, and with context)."),
                  cl::values(clEnumValN(UntilNMode::ReportAcceptedLengthAtAndBeforeN, "report", "halt pipeline after maxlimit using truncated streamset"),
                             clEnumValN(UntilNMode::TerminateAtN, "terminate", "halt pipeline after maxlimit using streamset copy"),
                             clEnumValN(UntilNMode::ZeroAfterN, "zero", "fully process the file")), cl::cat(codegen::RE_EngineOptions));


static cl::opt<bool> UseLayers("grep-phase-boundaries", cl::desc("A pipeline phase boundary before the matched lines are selected (with context or colors)"), cl::init(false), cl::cat(codegen::RE_EngineOptions));
static cl::alias UseLayersAlias("GrepUseLayers", cl::desc("Alias for --grep-phase-boundaries"), cl::aliasopt(UseLayers), cl::Hidden);

const auto ENCODING_BITS = 8;

void GrepCallBackObject::handle_signal(unsigned s) {
    if (static_cast<GrepSignal>(s) == GrepSignal::BinaryFile) {
        mBinaryFile = true;
    } else if (static_cast<GrepSignal>(s) == GrepSignal::RegionOverflow) {
        static_assert(static_cast<unsigned>(GrepSignal::RegionOverflow) == kernel::RegionOverflowSignal);
        mRegionOverflow = true;
    } else {
        llvm::report_fatal_error("Unknown GrepSignal");
    }
}

extern "C" void accumulate_match_wrapper(MatchAccumulator * accum_addr, const size_t lineNum, char * line_start, char * line_end) {
    assert ("passed a null accumulator" && accum_addr);
    // (The results are to be discarded.)
    if (accum_addr->regionOverflowSignalled()) return;
    accum_addr->accumulate_match(lineNum, line_start, line_end);
}

extern "C" void finalize_match_wrapper(MatchAccumulator * accum_addr, char * buffer_end) {
    assert ("passed a null accumulator" && accum_addr);
    accum_addr->finalize_match(buffer_end);
}

extern "C" size_t get_file_count_wrapper(MatchAccumulator * accum_addr) {
    assert ("passed a null accumulator" && accum_addr);
    return accum_addr->getFileCount();
}

extern "C" size_t get_file_start_pos_wrapper(MatchAccumulator *accum_addr, size_t fileNo) {
    assert ("passed a null accumulator" && accum_addr);
    return accum_addr->getFileStartPos(fileNo);
}

extern "C" void set_batch_line_number_wrapper(MatchAccumulator *accum_addr, size_t fileNo, size_t batchLine) {
    assert ("passed a null accumulator" && accum_addr);
    accum_addr->setBatchLineNumber(fileNo, batchLine);
}

// Grep Engine construction and initialization.

GrepEngine::GrepEngine(BaseDriver &driver) :
    mSuppressFileMessages(false),
    mBinaryFilesMode(argv::Text),
    mPreferMMap(false),
    mColoring(false),
    mShowFileNames(false),
    mStdinLabel("(stdin)"),
    mShowLineNumbers(false),
    mBeforeContext(0),
    mAfterContext(0),
    mInitialTab(false),
    mInvertMatches(false),
    mMaxCount(0),
    mNullMode(NullCharMode::Data),
    mGrepDriver(driver),
    mMainMethod(nullptr),
    mBatchSize(FileBatchSegments * codegen::SegmentSize),
    mBatchMethod(nullptr),
    mNextFileToGrep(0),
    mNextFileToPrint(0),
    grepMatchFound(false),
    mGrepRecordBreak(GrepRecordBreakKind::LF),
    mSource(nullptr),
    mMatchStarts(nullptr),
    mLineBreakStream(nullptr),
    mU8index(nullptr),
    mEngineThread(std::this_thread::get_id()) {

    }

GrepEngine::~GrepEngine() { }

QuietModeEngine::QuietModeEngine(BaseDriver &driver) : GrepEngine(driver) {
    mEngineKind = EngineKind::QuietMode;
    mMaxCount = 1;
    mColoring = false;
}

MatchOnlyEngine::MatchOnlyEngine(BaseDriver & driver, bool showFilesWithMatch, bool useNullSeparators) :
    GrepEngine(driver), mRequiredCount(showFilesWithMatch) {
    mEngineKind = EngineKind::MatchOnly;
    mFileSuffix = useNullSeparators ? std::string("\0", 1) : "\n";
    mMaxCount = 1;
    mShowFileNames = true;
    mColoring = false;
}

CountOnlyEngine::CountOnlyEngine(BaseDriver &driver, bool countall) : GrepEngine(driver) {
    mEngineKind = countall ? EngineKind::CountAll : EngineKind::CountOnly;
    mFileSuffix = ":";
    mColoring = false;
}

EmitMatchesEngine::EmitMatchesEngine(BaseDriver &driver)
: GrepEngine(driver) {
    mEngineKind = EngineKind::EmitMatches;
    mFileSuffix = mInitialTab ? "\t:" : ":";
    if (mInvertMatches) {
        mColoring = false;
    }
}

void GrepEngine::setRecordBreak(GrepRecordBreakKind b) {
    mGrepRecordBreak = b;
}

namespace fs = std::filesystem;

std::vector<std::vector<std::string>> formFileGroups(std::vector<fs::path> paths, size_t max_batch_size, bool skipEmptyFiles) {
    const unsigned maxFilesPerGroup = 32;
    std::vector<std::vector<std::string>> groups;
    // The total size of files in the current group, or 0 if the
    // the next file should start a new group.
    uintmax_t groupTotalSize = 0;
    for (auto p : paths) {
        std::error_code errc;
        // Standard input ("-") has no size known in advance: its own group.
        auto s = (p.string() == "-") ? 0 : fs::file_size(p, errc);
        if (skipEmptyFiles && !errc && (s == 0) && (p.string() != "-")) continue;
        if ((s > 0) && (s + 1 + groupTotalSize < max_batch_size)) {
            s += 1;  // +1 for an extra "\n"
            if (groupTotalSize == 0) {
                groups.push_back({p.string()});
                groupTotalSize = s;
            } else {
                groups.back().push_back(p.string());
                groupTotalSize += s;
                if (groups.back().size() == maxFilesPerGroup) {
                    // Signal to start a new group
                    groupTotalSize = 0;
                }
            }
        } else {
            // For large files, or in the case of non-regular file or other error,
            // the path is saved in its own group.
            groups.push_back({p.string()});
            // This group is done, signal to start a new group.
            groupTotalSize = 0;
        }
    }
    return groups;
}

void GrepEngine::initFileResult(const std::vector<std::filesystem::path> & paths) {
    const unsigned n = paths.size();
    mResultStrs.resize(n);
    mMessageStrs.resize(n);
    mFileStatus = std::vector<std::atomic<FileStatus>>(n);
    for (auto & status : mFileStatus) status = FileStatus::Pending;
    mInputPaths = paths;
    //  (With -m, each file in a group of its own: the count is per file, and a
    //  batch of files is one text to the pipeline.)
    mFileGroups = formFileGroups(paths, (mMaxCount > 0) ? 0 : mBatchSize, !reportsEmptyFiles());
    const unsigned numOfThreads = std::min(static_cast<unsigned>(codegen::TaskThreads),
                                           std::max(static_cast<unsigned>(mFileGroups.size()), 1u));
    codegen::setTaskThreads(numOfThreads);
}

//
// Moving matches to EOL.   Mathches need to be aligned at EOL if for
// scanning or counting processes (with a max count != 1).   If the REs
// are not all anchored, then we need to move the matches to EOL.
bool GrepEngine::matchesToEOLrequired () {
    if (mEngineKind == EngineKind::CountAll) return false;
    // Moving matches is required for UnicodeLines mode, because matches
    // may be on the CR of a CRLF.
    if (mGrepRecordBreak == GrepRecordBreakKind::Unicode) return true;
    // The marks may be anywhere in the matched lines, for an anchored RE too.
    if (mMarksAnywhereInLine) return (mEngineKind == EngineKind::EmitMatches) || (mMaxCount != 1) || mInvertMatches;
    // If all REs are anchored to EOL already, then we can avoid moving them.
    if (mPreparedRE.endAnchored() && (mPreparedRE.grepOffset() > 0)) return false;
    //
    // Not all REs are anchored.   We can avoid moving matches, if we are
    // in MatchOnly mode (or CountOnly with MaxCount = 1) and no invert match inversion.
    return (mEngineKind == EngineKind::EmitMatches) || (mMaxCount != 1) || mInvertMatches;
}

bool GrepEngine::needsOnlyMatchedLines() const {
    // The lines written, without the matches in them.
    if (mEngineKind == EngineKind::EmitMatches) {
        return !mReplacement && !mColoring && (!mOnlyMatching || mOnlyMatchingSilent);
    }
    // (With an error of UTF-8 ending the text, the matches that end before it count.)
    return ((mEngineKind == EngineKind::QuietMode) || (mEngineKind == EngineKind::MatchOnly) ||
            (mEngineKind == EngineKind::CountOnly)) && (codegen::UTF8Errors != codegen::UTF8ErrorMode::Abort);
}

void GrepEngine::initRE(re::RE * re) {
    // The regular expression engine prepares the RE (resolving modes and
    // Unicode properties, and simplifying it) and determines its mode
    // (byte / UTF8-indexed / full Unicode); grep_engine just supplies the
    // reasons specific to it, and uses the prepared RE for its own analysis.
    // Unicode record-break mode always forces full Unicode indexing.
    //  -o: the matched text is written, not the lines (colored with --colors);
    //  with -v, nothing is.
    if (mOnlyMatching) {
        mColorOnlyMatching = mColoring;
        mColoring = false;
        mOnlyMatchingSilent = mInvertMatches;
    }
    RE_ModeOptions opts;
    opts.forceUnicodeIndexing = (mGrepRecordBreak == GrepRecordBreakKind::Unicode);
    opts.unicodeIndexingOverride = UnicodeIndexing;
    //  (Coloring and -o compute spans: the engine keeps the UTF-8 indexed
    //  mode for them only where their spans are exact in it.)
    opts.unicodeBasisOverride = UnicodeBasisMode;
    opts.forcedMode = ForcedREMode;
    opts.byteCClimit = ByteCClimit;
    opts.modeByCost = true;
    // (Coloring accepts partial spans, where no span algorithm applies to the
    // RE: the shortest matches ending at each end are colored.)
    opts.partialSpans = mColoring;
    opts.spansComputed = mColoring || (mOnlyMatching && !mOnlyMatchingSilent);
    if (mReplacement) {
        // The engine replaces the matches; the lines are printed uncolored.
        mColoring = false;
        mPreparedSR = prepareSearchReplace(re, mReplacement, opts);
        const auto failures = checkPreconditions(mPreparedSR);
        if (!failures.empty()) {
            llvm::report_fatal_error(llvm::StringRef("--replace: the search and replace is not supported:\n") +
                                     preconditionReport(failures));
        }
        mPreparedRE = mPreparedSR.search;
        mRE = mPreparedRE.re;
        mMode = mPreparedRE.mode;
        return;
    }
    mPreparedRE = prepareRE(re, opts);
    mRE = mPreparedRE.re;
    mMode = mPreparedRE.mode;

    // Don't attempt colorization with a zero-width RE.
    if (mPreparedRE.lengthRange().second == 0) {
        mColoring = false;
        //  (-o: no nonempty match to write.)
        mOnlyMatchingSilent = true;
    }
    //  -o writes the spans of the matches: they must be exact.
    if (mOnlyMatching && !mOnlyMatchingSilent) {
        PreparedRE spans = mPreparedRE;
        spans.options.goal = re::RE_Goal::MatchSpans;
        spans.options.partialSpans = false;
        const auto failures = checkPreconditions(spans);
        if (!failures.empty()) {
            llvm::report_fatal_error(llvm::StringRef("-o: the matched text cannot be determined:\n") +
                                     preconditionReport(failures));
        }
        //  (With --colors too: the spans computed are exact.)
        mPreparedRE.options.partialSpans = false;
    }
}

void GrepEngine::grepPrologue(kernel::PipelineBuilder & P, StreamSet * ByteStream) {
    StreamSet * Source = ByteStream;
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        P.captureByteData("Source", ByteStream);
    }

    mLineBreakStream = nullptr;
    mU8index = nullptr;

    Scalar * const callbackObject = P.getInputScalar("callbackObject");
    if (mBinaryFilesMode == argv::Text) {
        mNullMode = NullCharMode::Data;
    } else if (mBinaryFilesMode == argv::WithoutMatch) {
        mNullMode = NullCharMode::Abort;
    } else {
        mNullMode = NullCharMode::Break;
    }
    mLineBreakStream = P.CreateStreamSet(1, 1);
    if (mGrepRecordBreak == GrepRecordBreakKind::Unicode) {
        // Unicode line-break detection needs bit-parallel basis streams; the
        // regex engine doesn't get a say here since this is purely about
        // finding line breaks, not about how the RE itself will be compiled.
        StreamSet * BasisBits = P.CreateStreamSet(ENCODING_BITS, 1);
        Selected_S2P(P, ByteStream, BasisBits);
        Source = BasisBits;
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBixNum("basis", BasisBits);
        }
        mU8index = P.CreateStreamSet(1, 1);
        UnicodeLinesLogic(P, Source, mLineBreakStream, mU8index, UnterminatedLineAtEOF::Add1, mNullMode, callbackObject);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("mU8index", mU8index);
        }
    }
    else {
        if (mGrepRecordBreak == GrepRecordBreakKind::LF) {
            Kernel * k = P.CreateKernelCall<UnixLinesKernelBuilder>(Source, mLineBreakStream, UnterminatedLineAtEOF::Add1, mNullMode, callbackObject);
            if (mNullMode == NullCharMode::Abort) {
                P.LinkFunction(k, "signal_dispatcher", signal_dispatcher);
            }
        } else { // if (mGrepRecordBreak == GrepRecordBreakKind::Null) {
            P.CreateKernelCall<NullDelimiterKernel>(Source, mLineBreakStream, UnterminatedLineAtEOF::Add1);
        }
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        P.captureBitstream("mLineBreakStream", mLineBreakStream);
    }

    mSource = Source;
    mMatchStarts = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<LineStartsKernel>(mLineBreakStream, mMatchStarts);
}

StreamSet * GrepEngine::initialMatches(RE_PipelineBuilder & RE_PB, StreamSet * InputStream) {
    kernel::PipelineBuilder & P = RE_PB.getPipelineBuilder();
    StreamSet * Matches = P.CreateStreamSet();
    if (needsOnlyMatchedLines()) {
        mMarksAnywhereInLine = RE_PB.matchRegionsPipeline(mPreparedRE, Matches);
    } else {
        RE_PB.matchSearchPipeline(mPreparedRE, Matches);
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        P.captureBitstream("initial matches", Matches);
    }
    return Matches;
}

StreamSet * GrepEngine::matchedLines(kernel::PipelineBuilder & P, StreamSet * initialMatches, StreamSet * lineBreaks) {
    StreamSet * MatchedLineEnds = nullptr;
    if (matchesToEOLrequired() || mColoring) {
        StreamSet * const MovedMatches = P.CreateStreamSet();
        P.CreateKernelCall<MatchedLinesKernel>(initialMatches, lineBreaks, MovedMatches);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("MovedMatches", MovedMatches);
        }
        MatchedLineEnds = MovedMatches;
    } else {
        MatchedLineEnds = initialMatches;
    }
    if (mInvertMatches) {
        StreamSet * const InvertedMatches = P.CreateStreamSet();
        P.CreateKernelCall<InvertMatchesKernel>(MatchedLineEnds, lineBreaks, InvertedMatches);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("InvertedMatches", InvertedMatches);
        }
        MatchedLineEnds = InvertedMatches;
    }
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        P.captureBitstream("MatchedLineEnds", MatchedLineEnds);
    }
    return MatchedLineEnds;
}

StreamSet * GrepEngine::applyMatchLimit(kernel::PipelineBuilder & P, StreamSet * MatchedLineEnds, bool zeroAfterN) {
    if (mMaxCount > 0) {
        StreamSet * MaxCountLines = nullptr;
        Scalar * const maxCount = P.getInputScalar("maxCount");
        //  (zeroAfterN: the matches after the limit zeroed, the text processed to its end, as
        //  is needed by context lines and by ScanBatchKernel, which is paced by the text, and
        //  would read past the end of a shorter stream of matches.)
        const UntilNMode mode = zeroAfterN ? UntilNMode::ZeroAfterN : (UntilNMode) MaxLimitTerminationMode;
        if (mode == UntilNMode::ReportAcceptedLengthAtAndBeforeN) {
            MaxCountLines = P.CreateTruncatedStreamSet(MatchedLineEnds);
        } else {
            MaxCountLines = P.CreateStreamSet();
        }
        P.CreateKernelCall<UntilNkernel>(maxCount, MatchedLineEnds, MaxCountLines, mode);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("MaxCountLines", MaxCountLines);
        }
        MatchedLineEnds = MaxCountLines;
        if (mode != UntilNMode::ZeroAfterN) {
            StreamSet * TruncatedLines = streamutils::Merge(P, {{MaxCountLines, {0}}, {mLineBreakStream, {0}}});
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                P.captureBitstream("TruncatedLines", TruncatedLines);
            }
            mLineBreakStream = TruncatedLines;
        }
    }
    return MatchedLineEnds;

}

StreamSet * GrepEngine::grepPipeline(kernel::PipelineBuilder & P, StreamSet * InputStream) {
    grepPrologue(P, InputStream);
    RE_PipelineBuilder RE_PB(P, sourceContext());
    setSourceHints(RE_PB);
    StreamSet * Matches = initialMatches(RE_PB, InputStream);
    mU8index = RE_PB.getU8Index();
    StreamSet * lbs = RE_PB.getMatchFollows();
    StreamSet * matches = matchedLines(P, Matches, lbs);
    return applyMatchLimit(P, matches);
}


// The QuietMode, MatchOnly and CountOnly engines share a common code generation main function,
// which returns a count of the matches found (possibly subject to a MaxCount).
//

//
// With codegen::UTF8ErrorMode::Abort, the input of each file is searched up
// to its first maximal ill-formed UTF-8 subpart (see kernel::UTF8_structure),
// which is reported.  The files of a batch are truncated there as they are
// loaded (EmitMatchesEngine); with one file per pipeline (GrepEngine), the
// matched lines are truncated there (UntilNkernel of the errors, N = 1), and
// the pipeline stops (UTF8_BeforeError).
//

// The offset of the first byte of the first maximal ill-formed subpart of
// UTF-8 text (Table 3-7 of the Unicode Standard), or its length.
static size_t UTF8_errorOffset(const char * text, size_t length) {
    const unsigned char * const s = reinterpret_cast<const unsigned char *>(text);
    size_t i = 0;
    while (i < length) {
        const unsigned c = s[i];
        unsigned n = 0;              // the suffixes that follow the lead
        unsigned lo = 0x80, hi = 0xBF;   // the range of the first suffix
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

static void reportUTF8Error(std::ostringstream & msgs, const std::string & fileName, size_t offset) {
    msgs << fileName << ": ill-formed UTF-8 at byte " << offset
                 << ": the input after it is not searched (--utf8-errors=abort-on-error)\n";
}

namespace {
// The marks, through the end of the errors truncated at the first error (see
// UntilNkernel), where the first error is not a mark: the marks before it.
class UTF8_BeforeError final : public pablo::PabloKernel {
public:
    UTF8_BeforeError(LLVMTypeSystemInterface & ts, StreamSet * Marks, StreamSet * Errors, StreamSet * Result)
    : PabloKernel(ts, "UTF8_BeforeError", {Binding{"Marks", Marks}, Binding{"Errors", Errors}},
                  {Binding{"Result", Result}}) {}
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        pablo::PabloAST * const marks = getInputStreamSet("Marks")[0];
        pablo::PabloAST * const errors = getInputStreamSet("Errors")[0];
        writeOutputStreamSet("Result", std::vector<pablo::PabloAST *>{pb.createAnd(marks, pb.createNot(errors))});
    }
};
}

void GrepEngine::setSourceHints(RE_PipelineBuilder & RE_PB) {
    // (A search and replace makes its own index, see selectMatches.)
    if (mU8index && !mReplacement) {
        RE_PB.setU8IndexHint(mU8index);
    } else {
        RE_PB.setLineBreakStream(mLineBreakStream);
    }
    if (mReadsReversalResults) {
        RE_PB.useReversalStages(*mReversalStages);
    } else if (mRegionFirst) {
        RE_PB.signalRegionOverflow(RE_PB.getPipelineBuilder().getInputScalar("callbackObject"));
    }
}

uint64_t GrepEngine::largestTextBytes() const {
    uint64_t largest = 0;
    for (const auto & group : mFileGroups) {
        uint64_t bytes = 0;
        for (const std::string & fileName : group) {
            struct stat st;
            const int rc = (fileName == "-") ? fstat(STDIN_FILENO, &st) : stat(fileName.c_str(), &st);
            if ((rc == 0) && S_ISREG(st.st_mode)) bytes += st.st_size;
        }
        largest = std::max(largest, bytes);
    }
    return largest;
}

bool GrepEngine::inputsRereadable() const {
    for (const auto & group : mFileGroups) {
        for (const std::string & fileName : group) {
            // (A file that cannot be read is reported when it is opened.)
            struct stat st;
            if ((fileName == "-") || ((stat(fileName.c_str(), &st) == 0) && !S_ISREG(st.st_mode))) return false;
        }
    }
    return true;
}

void GrepEngine::reversalCodeGen() {
    mRegionFirst = false;
    if (!ReversalStages::selected(mPreparedRE, largestTextBytes() * codegen::TaskThreads)) return;
    if ((re::ReversalMethod == re::ReversalMethodMode::Auto) && !mWholeTextNeeded && inputsRereadable()) {
        mRegionFirst = true;
        return;
    }
    mReversalStages = std::make_unique<ReversalStages>();
    auto P = CreatePipeline(mGrepDriver,
                            Input<const char *>{"buffer"}, Input<size_t>{"length"},
                            Input<GrepCallBackObject &>{"callbackObject"}, Input<StashBuffer &>{"stash"},
                            Input<StashBuffer &>{"windows"});
    StreamSet * const ByteStream = P.CreateStreamSet(1, ENCODING_BITS);
    P.CreateKernelCall<MemorySourceKernel>(P.getInputScalar("buffer"), P.getInputScalar("length"), ByteStream);
    // (The source is made as in the main pipeline: the positions are the same.)
    grepPrologue(P, ByteStream);
    RE_PipelineBuilder RE_PB(P, sourceContext());
    setSourceHints(RE_PB);
    StreamSet * windows = nullptr;
    const bool endsOnly = !mReplacement && !mColoring && (!mOnlyMatching || mOnlyMatchingSilent);
    StreamSet * const stash = RE_PB.reversalStash(mPreparedRE, *mReversalStages, windows, endsOnly);
    P.CreateKernelCall<StashSink>(P.getInputScalar("stash"), stash);
    if (windows) P.CreateKernelCall<StashSink>(P.getInputScalar("windows"), windows);
    mStashMethod = P.compile();
    mReversalStages->compile(mGrepDriver);
    mReadsReversalResults = true;
}

void GrepEngine::runReversalStages(const char * buffer, size_t length, ReversalResults & results) const {
    // (An empty text has no positions to reverse.)
    if (length == 0) return;
    // (The characters are at most the bytes, and one position after them.  The
    // size of a filtered stash is not known.)
    StashBuffer stash(ReversalStages::memoryLimit(), mReversalStages->filtered() ? 0 : length + 1);
    GrepCallBackObject handler;     // (the main pipeline reports a binary file)
    mStashMethod(buffer, length, handler, stash, results.windows);
    results.positions = mReversalStages->run(stash, results.lookaheads);
}

void GrepEngine::grepCodeGen() {

    reversalCodeGen();
    if (mReversalStages) {
        auto P = CreatePipeline(mGrepDriver,
                                Input<const char *>{"buffer"}, Input<size_t>{"length"},
                                Input<GrepCallBackObject &>{"callbackObject"}, Input<size_t>{"maxCount"},
                                Input<const uint8_t *>{"lookaheads"}, Input<size_t>{"positions"},
                                Input<const uint8_t *>{"windows"}, Input<size_t>{"windowPositions"},
                                Output<uint64_t>{"countResult"});
        StreamSet * const ByteStream = P.CreateStreamSet(1, ENCODING_BITS);
        P.CreateKernelCall<MemorySourceKernel>(P.getInputScalar("buffer"), P.getInputScalar("length"), ByteStream);
        countPipeline(P, ByteStream);
        mStagedMainMethod = P.compile();
        return;
    }
    auto P = CreatePipeline(mGrepDriver,
                            Input<uint32_t>{"useMMap"}, Input<uint32_t>{"fileDescriptor"},
                            Input<GrepCallBackObject &>{"callbackObject"}, Input<size_t>{"maxCount"},
                            Output<uint64_t>{"countResult"});

    Scalar * const useMMap = P.getInputScalar("useMMap");
    Scalar * const fileDescriptor = P.getInputScalar("fileDescriptor");
    StreamSet * const ByteStream = P.CreateStreamSet(1, ENCODING_BITS);
    P.CreateKernelCall<FDSourceKernel>(useMMap, fileDescriptor, ByteStream);
    countPipeline(P, ByteStream);
    mMainMethod = P.compile();
}

void GrepEngine::countPipeline(kernel::PipelineBuilder & P, StreamSet * ByteStream) {
    StreamSet * Matches = grepPipeline(P, ByteStream);
    if (codegen::UTF8Errors == codegen::UTF8ErrorMode::Abort) {
        StreamSet * const basis = P.CreateStreamSet(ENCODING_BITS, 1);
        Selected_S2P(P, ByteStream, basis);
        StreamSet * const errors = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<UTF8_ErrorMarks>(basis, errors);
        StreamSet * const firstError = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<UntilNkernel>(P.CreateConstant(P.getSize(1)), errors, firstError, UntilNMode::TerminateAtN);
        StreamSet * const before = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<UTF8_BeforeError>(Matches, firstError, before);
        Matches = before;
    }
    P.CreateKernelCall<PopcountKernel>(Matches, P.getOutputScalar("countResult"));
}

//
//  Default Report Match:  lines are emitted with whatever line terminators are found in the
//  input.  However, if the final line is not terminated, a new line is appended.
//
void EmitMatch::setFileLabel(std::string fileLabel) {
    mFileLabel = mShowFileNames ? fileLabel : "";
}

void EmitMatch::setStringStream(std::ostringstream * s) {
    mResultStr = s;
}

size_t EmitMatch::getFileCount() {
    mCurrentFile = 0;
    if (mFileNames.size() == 0) return 1;
    return mFileNames.size();
}

size_t EmitMatch::getFileStartPos(size_t fileNo) {
    if (mFileStartPositions.size() == 0) return 0;
    assert(fileNo < mFileStartPositions.size());
    //llvm::errs() << "getFileStartPos(" << fileNo << ") = ";
    //llvm::errs().write_hex(mFileStartPositions[fileNo]);
    //llvm::errs() << "  file = " << mFileNames[fileNo] << "\n";
    return mFileStartPositions[fileNo];
}

void EmitMatch::setBatchLineNumber(size_t fileNo, size_t batchLine) {
    //llvm::errs() << "setBatchLineNumber(" << fileNo << ", " << batchLine << ")  file = " << mFileNames[fileNo] << "\n";
    mFileStartLineNumbers[fileNo+1] = batchLine;
    terminateRecord();
}

// Whether the matched record [line_start, line_end] includes its own terminator.
bool EmitMatch::isTerminated(const char * line_start, const char * line_end) const {
    const unsigned last_byte = static_cast<unsigned char>(*line_end);
    switch (mRecordBreak) {
        case GrepRecordBreakKind::Null:
            return last_byte == 0;
        case GrepRecordBreakKind::LF:
            return last_byte == 0x0A;
        case GrepRecordBreakKind::Unicode:
            break;
    }
    if ((last_byte >= 0x0A) && (last_byte <= 0x0D)) {
        return true;
    }
    const auto bytes = line_end - line_start + 1;
    if (last_byte == 0x85) {  //  Possible NEL terminator.
        return (bytes >= 2) && (static_cast<unsigned char>(line_end[-1]) == 0xC2);
    }
    // Possible LS or PS terminators.
    return (bytes >= 3) && (static_cast<unsigned char>(line_end[-2]) == 0xE2)
                        && (static_cast<unsigned char>(line_end[-1]) == 0x80)
                        && ((last_byte == 0xA8) || (last_byte == 0xA9));
}

// Emit the record terminator after a final record that lacked one.
void EmitMatch::terminateRecord() {
    if (!mTerminated) {
        if (mRecordBreak == GrepRecordBreakKind::Null) {
            mResultStr->put('\0');
        } else {
            *mResultStr << "\n";
        }
    }
    mTerminated = true;
}

//  As in GNU grep: the file name and the line number of a matching line are
//  followed by ':', those of a line selected as context only (-A, -B, -C, its
//  number marked with kernel::ContextLineBit) by '-', and "--" separates the
//  groups of lines (not before the first; between files too).  The context of
//  a line does not cross into another file: in a batch of files (one text),
//  the lines selected around a match may be in the files before or after it,
//  so a context line is written only as the context after the last matched
//  line of its file (within mAfterContext lines), or before the next one
//  (within mBeforeContext lines: held until then).
void EmitMatch::accumulate_match (const size_t lineNumAndFlag, char * line_start, char * line_end) {
    const bool context = (lineNumAndFlag & kernel::ContextLineBit) != 0;
    const size_t lineNum = lineNumAndFlag & ~kernel::ContextLineBit;
    while ((mCurrentFile + 1 < mFileStartPositions.size()) && (mFileStartLineNumbers[mCurrentFile + 1] <= lineNum)) {
        mCurrentFile++;
        setFileLabel(mFileNames[mCurrentFile]);
    }
    if (mOnlyMatching) {
        if (mSilent) {
            mLineCount++;
        } else {
            accumulate_span(lineNum, context, line_start, line_end);
        }
        return;
    }
    if (!context) {
        for (const HeldLine & h : mHeld) {
            if ((h.file == mCurrentFile) && (lineNum - h.lineNum <= mBeforeContext)) {
                emitLine(h.lineNum, h.start, h.end, true);
            }
        }
        mHeld.clear();
        emitLine(lineNum, line_start, line_end, false);
        mMatchSeen = true;
        mLastMatchFile = mCurrentFile;
        mLastMatchLine = lineNum;
    } else if (mMatchSeen && (mLastMatchFile == mCurrentFile) && (lineNum - mLastMatchLine <= mAfterContext)) {
        emitLine(lineNum, line_start, line_end, true);
    } else if (mBeforeContext > 0) {
        mHeld.push_back(HeldLine{lineNum, mCurrentFile, line_start, line_end});
    }
}

//  -o: the first (unflagged) and the last (flagged) position of each span, in
//  order, a span of one position marked once (flagged).  The span is written
//  as GNU grep writes a match: the prefixes of its line (with -b, the offset
//  of the span), then its text and a record terminator.  With context (-A,
//  -B, -C), no context lines are written, but "--" separates the groups of
//  lines whose context would not join.
void EmitMatch::accumulate_span(const size_t lineNum, const bool last, char * line_start, char * line_end) {
    const size_t column = line_end - line_start;
    if (!last) {
        mSpanOpen = true;
        mSpanColumn = column;
        return;
    }
    const size_t first = mSpanOpen ? mSpanColumn : column;
    mSpanOpen = false;
    const bool newLine = (mLineCount == 0) || (mCurrentFile != mLastFile) || (lineNum != mLineNum);
    if (newLine) {
        if (mMaxLines > 0) {
            if ((mFileLines == 0) || (mCountedFile != mCurrentFile)) {
                mCountedFile = mCurrentFile;
                mFileLines = 0;
            }
            if (mFileLines == mMaxLines) return;
            mFileLines++;
        }
        if (mContextGroups && (mLineCount > 0) &&
            ((mCurrentFile != mLastFile) || (lineNum > mLineNum + mBeforeContext + mAfterContext + 1))) {
            *mResultStr << "--\n";
        }
        mLineCount++;
        mLineNum = lineNum;
        mLastFile = mCurrentFile;
    }
    const size_t relLineNum = mCurrentFile > 0 ? lineNum - mFileStartLineNumbers[mCurrentFile] : lineNum;
    if (mShowFileNames) {
        *mResultStr << mFileLabel;
        if (mInitialTab) *mResultStr << "\t";
        *mResultStr << ':';
    }
    if (mShowLineNumbers) {
        *mResultStr << relLineNum+1;
        if (mInitialTab) *mResultStr << "\t";
        *mResultStr << ':';
    }
    if (mShowByteOffsets) {
        *mResultStr << byteOffset(lineNum) + first;
        if (mInitialTab) *mResultStr << "\t";
        *mResultStr << ':';
    }
    if (mColorMatches) *mResultStr << "\x1B[01;31m\x1B[K";
    mResultStr->write(line_start + first, column - first + 1);
    if (mColorMatches) *mResultStr << "\x1B[m\x1B[K";
    if (mRecordBreak == GrepRecordBreakKind::Null) {
        mResultStr->put('\0');
    } else {
        mResultStr->put('\n');
    }
    mTerminated = true;
}

//  A line of the current file, with its prefixes.
void EmitMatch::emitLine(const size_t lineNum, char * line_start, char * line_end, const bool context) {
    size_t relLineNum = mCurrentFile > 0 ? lineNum - mFileStartLineNumbers[mCurrentFile] : lineNum;
    if (mContextGroups && (mLineCount > 0) && ((mCurrentFile != mLastFile) || (lineNum > mLineNum + 1))) {
        *mResultStr << "--\n";
    }
    const char separator = context ? '-' : ':';
    if (mShowFileNames) {
        *mResultStr << mFileLabel;
        if (mInitialTab) *mResultStr << "\t";
        *mResultStr << separator;
    }
    if (mShowLineNumbers) {
        // Internally line numbers are counted from 0.  For display, adjust
        // the line number so that lines are numbered from 1.
        *mResultStr << relLineNum+1;
        if (mInitialTab) *mResultStr << "\t";
        *mResultStr << separator;
    }
    if (mShowByteOffsets) {
        *mResultStr << byteOffset(lineNum);
        if (mInitialTab) *mResultStr << "\t";
        *mResultStr << separator;
    }
    const auto bytes = line_end - line_start + 1;
    mResultStr->write(line_start, bytes);
    mLineCount++;
    mLineNum = lineNum;
    mLastFile = mCurrentFile;
    mTerminated = isTerminated(line_start, line_end);
}

//  -b: the offset of a line from the start of its file, in bytes, by counting
//  the record breaks of the batch buffer up to it (the lines come in order).
//  (The lines given to accumulate_match are in the buffers of the pipeline,
//  or of the colorized text, not in the batch buffer.)
size_t EmitMatch::byteOffset(const size_t lineNum) {
    const size_t fileStart = mFileStartPositions.empty() ? 0 : mFileStartPositions[mCurrentFile];
    while (mScanLine < lineNum) {
        mScanPos = nextRecordStart(mScanPos);
        mScanLine++;
    }
    return mScanPos - fileStart;
}

//  The start of the record after the one containing pos, in the batch buffer:
//  after a LF, a NUL (-z), or a Unicode line break (LF, VT, FF, CR but in
//  CR LF, NEL, LS, PS) as the record breaks are.
size_t EmitMatch::nextRecordStart(size_t pos) const {
    const char * const text = mBatchBuffer;
    if (mRecordBreak != GrepRecordBreakKind::Unicode) {
        const char brk = (mRecordBreak == GrepRecordBreakKind::Null) ? '\0' : '\n';
        const void * const p = memchr(text + pos, brk, mBatchBytes - pos);
        return p ? static_cast<size_t>(static_cast<const char *>(p) - text) + 1 : mBatchBytes;
    }
    while (pos < mBatchBytes) {
        const unsigned char c = static_cast<unsigned char>(text[pos]);
        if ((c >= 0x0A) && (c <= 0x0C)) return pos + 1;
        if (c == 0x0D) {
            if ((pos + 1 < mBatchBytes) && (text[pos + 1] == '\n')) return pos + 2;
            return pos + 1;
        }
        if ((c == 0xC2) && (pos + 1 < mBatchBytes) && (static_cast<unsigned char>(text[pos + 1]) == 0x85)) return pos + 2;
        if ((c == 0xE2) && (pos + 2 < mBatchBytes) && (static_cast<unsigned char>(text[pos + 1]) == 0x80)) {
            const unsigned char d = static_cast<unsigned char>(text[pos + 2]);
            if ((d == 0xA8) || (d == 0xA9)) return pos + 3;
        }
        pos++;
    }
    return mBatchBytes;
}

void EmitMatch::finalize_match(char * buffer_end) {
    terminateRecord();
}

void GrepEngine::applyColorization(PipelineBuilder & P,
                                   StreamSet * SourceCoords,
                                   StreamSet * MatchSpans,
                                   StreamSet * Basis) {

    if (UsePhaseForColourization) {
        P.InsertPhaseBoundary();
    }

    Scalar * const callbackObject = P.getInputScalar("callbackObject");

    auto makeNestedColourizationPipeline = [&](PipelineBuilder & E) {

        std::string ESC = "\x1B";
        std::vector<std::string> colorEscapes = {ESC + "[01;31m" + ESC + "[K", ESC + "[m"};
        unsigned insertLengthBits = 4;
        std::vector<unsigned> insertAmts;
        for (auto & s : colorEscapes) {insertAmts.push_back(s.size());}

        StreamSet * const SpanMarks = E.CreateStreamSet(2, 1);
        E.CreateKernelCall<SpansToMarksKernel>(MatchSpans, SpanMarks);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            E.captureBixNum("SpanMarks", SpanMarks);
        }

        StreamSet * ColorizedBasis = E.CreateStreamSet(8);
        if (ColourizeByTemplate) {
            // As in csv2json: the escapes are inserted at the span starts and ends,
            // which strictly alternate (spans are maximal, nonempty and within
            // lines), so the inserted bytes are the bytes of the start and end
            // escapes in turn, taken in order from a repeating template.
            StreamSet * const InsertPoints = E.CreateStreamSet(1);
            E.CreateKernelCall<StreamSelect>(InsertPoints, Merge(SpanMarks, {0, 1}));
            std::vector<uint64_t> amts;
            std::vector<uint64_t> templateBytes;
            for (auto & s : colorEscapes) {
                amts.push_back(s.size());
                for (unsigned char ch : s) templateBytes.push_back(ch);
            }
            StreamSet * const Amounts = E.CreateRepeatingBixNum(insertLengthBits, amts, false);
            StreamSet * const InsertBixNum = E.CreateStreamSet(insertLengthBits, 1);
            SpreadByMask(E, InsertPoints, Amounts, InsertBixNum);
            StreamSet * const SpreadMask = E.CreateStreamSet(1, 1);
            InsertionSpreadMask(E, InsertBixNum, SpreadMask, kernel::InsertPosition::Before);
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                E.captureBitstream("SpreadMask", SpreadMask);
            }
            StreamSet * const Template = E.CreateRepeatingBixNum(8, templateBytes, false);
            MergeByMask(E, SpreadMask, Basis, Template, ColorizedBasis);
        } else {

        StreamSet * const InsertBixNum = E.CreateStreamSet(insertLengthBits, 1);
        E.CreateKernelCall<ZeroInsertBixNum>(insertAmts, SpanMarks, InsertBixNum);
        StreamSet * const SpreadMask = E.CreateStreamSet(1, 1);
        InsertionSpreadMask(E, InsertBixNum, SpreadMask, kernel::InsertPosition::Before);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            E.captureBitstream("SpreadMask", SpreadMask);
        }

        // For each run of 0s marking insert positions, create a parallel
        // bixnum sequentially numbering the string insert positions.
        StreamSet * const InsertIndex = E.CreateStreamSet(insertLengthBits);
        E.CreateKernelCall<RunIndex>(SpreadMask, InsertIndex, nullptr, RunIndex::Kind::RunOf0);
        // Basis bit streams expanded with 0 bits for each string to be inserted.
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            E.captureBixNum("InsertIndex", InsertIndex);
        }

        StreamSet * ExpandedBasis = E.CreateStreamSet(8);
        // The match start/end marks at their positions in the expanded basis.
        StreamSet * ExpandedMarks = E.CreateStreamSet(2);
        SpreadByMask(E, SpreadMask, {Basis, SpanMarks}, {ExpandedBasis, ExpandedMarks});
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            E.captureBixNum("ExpandedMarks", ExpandedMarks);
        }

        E.CreateKernelCall<StringReplaceKernel>(colorEscapes, ExpandedBasis, SpreadMask, ExpandedMarks, InsertIndex, ColorizedBasis, -1);
        }
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            E.captureBixNum("ColorizedBasis", ColorizedBasis);
        }
        StreamSet * const ColorizedBytes  = E.CreateStreamSet(1, 8);
        E.CreateKernelCall<P2SKernel>(ColorizedBasis, ColorizedBytes);

        //  The records of the colorized text, by the record breaks of the source
        //  (the escapes inserted have none).
        StreamSet * ColorizedBreaks = E.CreateStreamSet(1);
        if (mGrepRecordBreak == GrepRecordBreakKind::Null) {
            E.CreateKernelCall<NullDelimiterKernel>(ColorizedBasis, ColorizedBreaks, UnterminatedLineAtEOF::Add1);
        } else if (mGrepRecordBreak == GrepRecordBreakKind::Unicode) {
            StreamSet * const ColorizedU8index = E.CreateStreamSet(1, 1);
            UnicodeLinesLogic(E, ColorizedBasis, ColorizedBreaks, ColorizedU8index, UnterminatedLineAtEOF::Add1);
        } else {
            E.CreateKernelCall<UnixLinesKernelBuilder>(ColorizedBasis, ColorizedBreaks, UnterminatedLineAtEOF::Add1);
        }

        StreamSet * const ColorizedCoords = E.CreateStreamSet(3, sizeof(size_t) * 8);
        E.CreateKernelCall<MatchCoordinatesKernel>(ColorizedBreaks, ColorizedBreaks, ColorizedCoords, 1);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            E.captureBitstream("ColorizedBreaks", ColorizedBreaks);
        }

        // TODO: source coords >= colorized coords until the final stride?
        // E.AssertEqualLength(SourceCoords, ColorizedCoords);

        Kernel * const matchK = E.CreateKernelCall<ColorizedReporter>(ColorizedBytes, SourceCoords, ColorizedCoords, callbackObject);
        P.LinkFunction(matchK, "accumulate_match_wrapper", accumulate_match_wrapper);
        P.LinkFunction(matchK, "finalize_match_wrapper", finalize_match_wrapper);
    };


    if (UseNestedColourizationPipeline) {

        auto E = CreatePipeline(mGrepDriver,
                                Input<streamset_t>("SourceCoords", SourceCoords, GreedyRate(1), Deferred()),
                                Input<streamset_t>("MatchSpans", MatchSpans, GreedyRate(), Deferred()),
                                Input<streamset_t>("Basis", Basis, GreedyRate(), Deferred()),
                                Input<grep::GrepCallBackObject &>("callbackObject", callbackObject),
                                InternallySynchronized(),
                                MustExplicitlyTerminate(),
                                SideEffecting()
                                );

        makeNestedColourizationPipeline(E);

        P.AddKernelCall(E.makeKernel());

    } else {

        makeNestedColourizationPipeline(P);

    }

}

void EmitMatchesEngine::replacePipeline(kernel::PipelineBuilder & P, StreamSet * ByteStream) {
    grepPrologue(P, ByteStream);
    RE_PipelineBuilder RE_PB(P, sourceContext());
    setSourceHints(RE_PB);
    // The text with the matches replaced, its line breaks, and the breaks of
    // the lines in which matches were replaced (doGrep terminates the text).
    StreamSet * const Replaced = P.CreateStreamSet(1, 8);
    StreamSet * const Breaks = P.CreateStreamSet(1);
    StreamSet * ReplacedLines = P.CreateStreamSet(1);
    RE_PB.searchReplacePipeline(mPreparedSR, Replaced, Breaks, ReplacedLines);
    mLineBreakStream = Breaks;
    ReplacedLines = applyMatchLimit(P, ReplacedLines, true);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        P.captureByteData("Replaced", Replaced);
        P.captureBitstream("ReplacedLines", ReplacedLines);
    }
    Scalar * const callbackObject = P.getInputScalar("callbackObject");
    Kernel * const scanBatchK = P.CreateKernelCall<ScanBatchKernel>(ReplacedLines, mLineBreakStream, Replaced, callbackObject, ScanMatchBlocks);
    P.LinkFunction(scanBatchK, "get_file_count_wrapper", get_file_count_wrapper);
    P.LinkFunction(scanBatchK, "get_file_start_pos_wrapper", get_file_start_pos_wrapper);
    P.LinkFunction(scanBatchK, "set_batch_line_number_wrapper", set_batch_line_number_wrapper);
    P.LinkFunction(scanBatchK, "accumulate_match_wrapper", accumulate_match_wrapper);
    P.LinkFunction(scanBatchK, "finalize_match_wrapper", finalize_match_wrapper);
}

void EmitMatchesEngine::grepPipeline(kernel::PipelineBuilder & P, StreamSet * ByteStream) {
    if (mReplacement) {
        replacePipeline(P, ByteStream);
        return;
    }
    grepPrologue(P, ByteStream);
    // The line breaks are made with UnterminatedLineAtEOF::Add1: an
    // unterminated last line is followed by the position after the text, at
    // which the spans of the UTF-8 indexed mode may end (see
    // RE_PipelineBuilder::matchSpanPipeline).
    RE_context context = sourceContext();
    context.followsPastText = true;
    RE_PipelineBuilder RE_PB(P, context);
    setSourceHints(RE_PB);

    //  -o: the spans of the matches, reported by the line scan (see below).
    const bool onlyMatchingSpans = mOnlyMatching && !mOnlyMatchingSilent;
    StreamSet * Matches = P.CreateStreamSet(1);
    StreamSet * MatchSpans = nullptr;
    if (mColoring || onlyMatchingSpans) {
        MatchSpans = P.CreateStreamSet(1);
        RE_PB.matchSpanPipeline(mPreparedRE, Matches, MatchSpans);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("MatchSpans", MatchSpans);
            P.captureBitstream("Matches", Matches);
        }
    } else {
        assert (needsOnlyMatchedLines());
        mMarksAnywhereInLine = RE_PB.matchRegionsPipeline(mPreparedRE, Matches);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("Matches", Matches);
        }
    }
    mU8index = RE_PB.getU8Index();
    const bool usesUnicodeIndexing = RE_PB.usesUnicodeIndexing();

    StreamSet * lbs = RE_PB.getMatchFollows();
    StreamSet * MatchedLineEnds = matchedLines(P, Matches, lbs);

    //  (-o writes no context lines: EmitMatch writes the "--" between groups.)
    bool hasContext = !mOnlyMatching && ((mAfterContext != 0) || (mBeforeContext != 0));
    //  With context lines, -m counts the matched lines, before the context is
    //  added, and the text goes on to the context after the last (as GNU grep).
    if (hasContext) {
        MatchedLineEnds = applyMatchLimit(P, MatchedLineEnds, true);
    }
    StreamSet * MatchesByLine = nullptr;
    if (mColoring | hasContext) {
        if (UseLayers) {
            P.InsertPhaseBoundary();
        }
        MatchesByLine = P.CreateStreamSet(1, 1);
        FilterByMask(P, lbs, MatchedLineEnds, MatchesByLine);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("MatchesByLine", MatchesByLine);
        }
    }

    //  With context lines: the line ends of the lines selected as context only,
    //  whose numbers the reporting kernels mark (kernel::ContextLineBit).
    StreamSet * ContextLines = nullptr;
    if (hasContext) {
        StreamSet * ContextByLine = P.CreateStreamSet(1, 1);
        SelectContextLines(P, MatchesByLine, ContextByLine, mBeforeContext, mAfterContext);
        //  (The matched lines are among those selected.)
        StreamSet * ContextOnlyByLine = P.CreateStreamSet(1, 1);
        XorCombine(P, ContextByLine, MatchesByLine, ContextOnlyByLine);
        ContextLines = P.CreateStreamSet(1, 1);
        StreamSet * SelectedLines = P.CreateStreamSet(1, 1);
        // Note that the following spread will produce SelectedLines in u8 space.
        SpreadByMask(P, mLineBreakStream, {ContextOnlyByLine, ContextByLine}, {ContextLines, SelectedLines});
        MatchedLineEnds = SelectedLines;
        MatchesByLine = ContextByLine;
    } else if (usesUnicodeIndexing) {
        StreamSet * u8index1 = mU8index;
        if (mPreparedRE.grepOffset() > 0) {
            u8index1 = P.CreateStreamSet(1, 1);
            P.CreateKernelCall<AddSentinel>(mU8index, u8index1);
        }
        StreamSet * Results = P.CreateStreamSet(1, 1);
        SpreadByMask(P, u8index1, MatchedLineEnds, Results);
        MatchedLineEnds = Results;
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("u8 matches", MatchedLineEnds);
        }
    }

    if (!hasContext && !onlyMatchingSpans) {
        const bool scansText = !mColoring && (MatchCoordinateBlocks == 0);
        MatchedLineEnds = applyMatchLimit(P, MatchedLineEnds, scansText);
    }

    if ((mColoring || onlyMatchingSpans) && usesUnicodeIndexing) {
        StreamSet * spreadSpans = P.CreateStreamSet(1, 1);
        SpreadByMask(P, mU8index, MatchSpans, spreadSpans);
        StreamSet * ResultSpans = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<U8Spans>(spreadSpans, mU8index, ResultSpans);
        MatchSpans = ResultSpans;
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("u8 spreadSpans", ResultSpans);
        }
    }

    if (onlyMatchingSpans) {
        //  The first and the last positions of the spans, the last ones flagged
        //  (as context lines are, kernel::ContextLineBit): EmitMatch pairs them.
        //  (-m is applied by EmitMatch, to the lines of the spans.)
        StreamSet * const SpanMarks = P.CreateStreamSet(1, 1);
        StreamSet * const SpanLasts = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<SpanMarksKernel>(MatchSpans, SpanMarks, SpanLasts);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("SpanMarks", SpanMarks);
            P.captureBitstream("SpanLasts", SpanLasts);
        }
        Scalar * const callbackObject = P.getInputScalar("callbackObject");
        Kernel * const scanBatchK = P.CreateKernelCall<ScanBatchKernel>(SpanMarks, mLineBreakStream, ByteStream, callbackObject, ScanMatchBlocks, SpanLasts);
        P.LinkFunction(scanBatchK, "get_file_count_wrapper", get_file_count_wrapper);
        P.LinkFunction(scanBatchK, "get_file_start_pos_wrapper", get_file_start_pos_wrapper);
        P.LinkFunction(scanBatchK, "set_batch_line_number_wrapper", set_batch_line_number_wrapper);
        P.LinkFunction(scanBatchK, "accumulate_match_wrapper", accumulate_match_wrapper);
        P.LinkFunction(scanBatchK, "finalize_match_wrapper", finalize_match_wrapper);
    } else if (mColoring) {
        StreamSet * SourceCoords = P.CreateStreamSet(1, sizeof(size_t) * 8);
        Scalar * const callbackObject = P.getInputScalar("callbackObject");
        Kernel * const batchK = P.CreateKernelCall<BatchCoordinatesKernel>(MatchedLineEnds, mLineBreakStream, SourceCoords, callbackObject, 1, ContextLines);
        P.LinkFunction(batchK, "get_file_count_wrapper", get_file_count_wrapper);
        P.LinkFunction(batchK, "get_file_start_pos_wrapper", get_file_start_pos_wrapper);
        P.LinkFunction(batchK, "set_batch_line_number_wrapper", set_batch_line_number_wrapper);

        StreamSet * MatchedLineStarts = P.CreateStreamSet(1, 1);
        StreamSet * lineStarts = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<LineStartsKernel>(mLineBreakStream, lineStarts);
        SpreadByMask(P, lineStarts, MatchesByLine, MatchedLineStarts);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("MatchedLineStarts", MatchedLineStarts);
        }
        StreamSet * MatchedLineSpans = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<LineSpansKernel>(MatchedLineStarts, MatchedLineEnds, MatchedLineSpans);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("MatchedLineSpans", MatchedLineSpans);
        }

        StreamSet * Filtered = P.CreateStreamSet(1, 8);
        if (UseByteFilterByMask) {
            // Warning: a phantom null byte may be produced in the event
            // of input files with no final line break.
            FilterByMask(P, MatchedLineSpans, ByteStream, Filtered, 0, 64);
        } else {
            P.CreateKernelCall<MatchFilterKernel>(MatchedLineStarts, mLineBreakStream, ByteStream, Filtered);
        }
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureByteData("Filtered", Filtered);
        }

        StreamSet * FilteredMatchSpans = P.CreateStreamSet(1, 1);
        FilterByMask(P, MatchedLineSpans, MatchSpans, FilteredMatchSpans);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBitstream("FilteredMatchSpans", FilteredMatchSpans);
        }
        StreamSet * FilteredBasis = P.CreateStreamSet(8, 1);
        Selected_S2P(P, Filtered, FilteredBasis);
        if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
            P.captureBixNum("FilteredBasis", FilteredBasis);
        }

        applyColorization(P, SourceCoords, FilteredMatchSpans, FilteredBasis);

    } else { // Non colorized output
        if (MatchCoordinateBlocks > 0) {
            StreamSet * MatchCoords = P.CreateStreamSet(3, sizeof(size_t) * 8);
            P.CreateKernelCall<MatchCoordinatesKernel>(MatchedLineEnds, mLineBreakStream, MatchCoords, MatchCoordinateBlocks, ContextLines);
            Scalar * const callbackObject = P.getInputScalar("callbackObject");
            Kernel * const matchK = P.CreateKernelCall<MatchReporter>(ByteStream, MatchCoords, callbackObject);
            P.LinkFunction(matchK, "accumulate_match_wrapper", accumulate_match_wrapper);
            P.LinkFunction(matchK, "finalize_match_wrapper", finalize_match_wrapper);
        } else {
            Scalar * const callbackObject = P.getInputScalar("callbackObject");
            Kernel * const scanBatchK = P.CreateKernelCall<ScanBatchKernel>(MatchedLineEnds, mLineBreakStream, ByteStream, callbackObject, ScanMatchBlocks, ContextLines);
            P.LinkFunction(scanBatchK, "get_file_count_wrapper", get_file_count_wrapper);
            P.LinkFunction(scanBatchK, "get_file_start_pos_wrapper", get_file_start_pos_wrapper);
            P.LinkFunction(scanBatchK, "set_batch_line_number_wrapper", set_batch_line_number_wrapper);
            P.LinkFunction(scanBatchK, "accumulate_match_wrapper", accumulate_match_wrapper);
            P.LinkFunction(scanBatchK, "finalize_match_wrapper", finalize_match_wrapper);
        }
    }
}


void EmitMatchesEngine::grepCodeGen() {

    reversalCodeGen();
    if (mReversalStages) {
        auto P = CreatePipeline(mGrepDriver,
                                Input<const char*>{"buffer"}, Input<size_t>{"length"},
                                Input<EmitMatch &>{"callbackObject"}, Input<size_t>{"maxCount"},
                                Input<const uint8_t *>{"lookaheads"}, Input<size_t>{"positions"},
                                Input<const uint8_t *>{"windows"}, Input<size_t>{"windowPositions"},
                                Output<uint64_t>{"countResult"});
        StreamSet * const InternalBytes = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<MemorySourceKernel>(P.getInputScalar("buffer"), P.getInputScalar("length"), InternalBytes);
        grepPipeline(P, InternalBytes);
        P.setOutputScalar("countResult", P.CreateConstant(P.getInt64(0)));
        mStagedBatchMethod = P.compile();
        return;
    }
    auto P = CreatePipeline(mGrepDriver,
                            Input<const char*>{"buffer"}, Input<size_t>{"length"},
                            Input<EmitMatch &>{"callbackObject"}, Input<size_t>{"maxCount"},
                            Output<uint64_t>{"countResult"});

    Scalar * const buffer = P.getInputScalar("buffer");
    Scalar * const length = P.getInputScalar("length");
    StreamSet * const InternalBytes = P.CreateStreamSet(1, 8);

    P.CreateKernelCall<MemorySourceKernel>(buffer, length, InternalBytes);
    grepPipeline(P, InternalBytes);
    P.setOutputScalar("countResult", P.CreateConstant(P.getInt64(0)));
    mBatchMethod = P.compile();
}

// Set by doGrep, for the group of files it searches in this thread: a region
// was too long, and the results are incomplete.
static thread_local bool RegionOverflowed = false;

uint64_t GrepEngine::doGrep(const std::vector<std::string> & fileNames, std::ostringstream & strm, std::ostringstream & msgs) {
    auto f = mMainMethod;
    uint64_t resultTotal = 0;

    for (auto fileName : fileNames) {
        GrepCallBackObject handler;
        bool useMMap = mPreferMMap && canMMap(fileName) && (fileNames.size() == 1);
        int32_t fileDescriptor = openFile(fileName, msgs);
        if (fileDescriptor == -1) return 0;
        uint64_t grepResult = 0;
        if (mReversalStages) {
            // (The passes read the whole text, once loaded: the standard input
            // is read to its end.)
            AlignedFileBuffer text;
            if (text.load(fileDescriptor, useMMap)) {
                ReversalResults r;
                runReversalStages(text.getBuf(), text.getBufSize(), r);
                grepResult = mStagedMainMethod(text.getBuf(), text.getBufSize(), handler, mMaxCount,
                                               r.lookaheads.data(), r.positions,
                                               r.mask(), r.windows.positions());
            }
            text.release();
        } else {
            grepResult = f(useMMap, fileDescriptor, handler, mMaxCount);
        }
        if (fileDescriptor != STDIN_FILENO) close(fileDescriptor);
        if (handler.regionOverflowSignalled()) {
            RegionOverflowed = true;
            return 0;
        }
        if (codegen::UTF8Errors == codegen::UTF8ErrorMode::Abort) {
            AlignedFileBuffer buf;
            buf.load(fileName, canMMap(fileName));
            const size_t offset = UTF8_errorOffset(buf.getBuf(), buf.getBufSize());
            if (offset < buf.getBufSize()) reportUTF8Error(msgs, fileLabel(fileName), offset);
            buf.release();
        }
        if (handler.binaryFileSignalled()) {
            // --binary-files=without-match: the search stopped at a NUL byte, and
            // a binary file has no matches.
            grepResult = 0;
        }
        showResult(grepResult, fileName, strm);
        resultTotal += grepResult;
    }
    return resultTotal;
}

std::string GrepEngine::fileLabel(const std::string & fileName) const {
    return (fileName == "-") ? mStdinLabel : fileName;
}

std::string GrepEngine::linePrefix(std::string fileName) {
    if (!mShowFileNames) return "";
    return fileLabel(fileName) + mFileSuffix;
}

// Default: do not show anything
void GrepEngine::showResult(uint64_t grepResult, const std::string & fileName, std::ostringstream & strm) {

}

void CountOnlyEngine::showResult(uint64_t grepResult, const std::string & fileName, std::ostringstream & strm) {
    if (mShowFileNames) strm << linePrefix(fileName);
    strm << grepResult << "\n";
}

void MatchOnlyEngine::showResult(uint64_t grepResult, const std::string & fileName, std::ostringstream & strm) {
    if (grepResult == mRequiredCount) {
       strm << linePrefix(fileName);
    }
}

constexpr size_t batch_alignment = 64;

// A NUL byte marks a binary file, except with NUL record breaks (-z), where it is
// the record terminator.
bool EmitMatchesEngine::detectsBinaryByNull() const {
    return ((mBinaryFilesMode == argv::WithoutMatch) || (mBinaryFilesMode == argv::Binary))
        && (mGrepRecordBreak != GrepRecordBreakKind::Null);
}

uint64_t EmitMatchesEngine::doGrep(const std::vector<std::string> & fileNames, std::ostringstream & strm, std::ostringstream & msgs) {
    auto f = [this](const char * buffer, size_t length, EmitMatch & accum, size_t maxCount) {
        if (!mReversalStages) {
            const uint64_t result = mBatchMethod(buffer, length, accum, maxCount);
            if (accum.regionOverflowSignalled()) RegionOverflowed = true;
            return result;
        }
        ReversalResults r;
        runReversalStages(buffer, length, r);
        return mStagedBatchMethod(buffer, length, accum, maxCount, r.lookaheads.data(), r.positions,
                                  r.mask(), r.windows.positions());
    };
    // With a replacement, the positions of the result are not those of the
    // text: files are processed one at a time (not as a batch).
    if (mReplacement && (fileNames.size() > 1)) {
        uint64_t lines = 0;
        for (const std::string & fileName : fileNames) {
            lines += doGrep(std::vector<std::string>{fileName}, strm, msgs);
        }
        return lines;
    }
    EmitMatch accum(mShowFileNames, mShowLineNumbers, ((mBeforeContext > 0) || (mAfterContext > 0)), mInitialTab, mGrepRecordBreak);
    accum.setContextLines(mBeforeContext, mAfterContext);
    accum.showByteOffsets(mShowByteOffsets);
    if (mOnlyMatching) accum.setOnlyMatching(mOnlyMatchingSilent, mColorOnlyMatching, (mMaxCount > 0) ? mMaxCount : 0);
    accum.setStringStream(&strm);
    AlignedAllocator<char, batch_alignment> alloc;
    if (fileNames.size() == 1) {
        int32_t fd = openFile(fileNames[0], msgs);
        if (fd == -1) return 0;   // File error; skip.
        // Only try mmap for file groups consisting of a single file.
        bool useMMap = mPreferMMap && canMMap(fileNames[0]);
        // The whole file, or the standard input read to its end (the size of
        // a pipe is the data in it at the moment, or 0)
        AlignedFileBuffer buf;
        const bool loaded = buf.load(fd, useMMap);
        if (fd != STDIN_FILENO) close(fd);
        if (!loaded || (buf.getBufSize() == 0)) {
            buf.release();
            return 0;
        }
        accum.mFileNames.push_back(fileLabel(fileNames[0]));
        accum.mFileStartPositions.push_back(static_cast<size_t>(0));
        accum.setFileLabel(accum.mFileNames[0]);
        accum.mFileStartLineNumbers.push_back(~static_cast<size_t>(0));
        size_t bytes_read = buf.getBufSize();
        if (bytes_read <= 0) return 0;
        accum.mBatchBuffer = buf.getBuf();
        if (codegen::UTF8Errors == codegen::UTF8ErrorMode::Abort) {
            const size_t offset = UTF8_errorOffset(accum.mBatchBuffer, bytes_read);
            if (offset < bytes_read) {
                reportUTF8Error(msgs, fileLabel(fileNames[0]), offset);
                bytes_read = offset;
                if (bytes_read == 0) {
                    buf.release();
                    return 0;
                }
            }
        }
        // A file with a NUL byte is binary (as in GNU grep).  With --binary-files=without-match
        // it has no matches.  With --binary-files=binary, its lines are not printed: the
        // search runs to the first match with the output discarded, and a match is reported
        // by a message.
        const bool binary_file = detectsBinaryByNull() && (memchr(accum.mBatchBuffer, char (0), bytes_read) != nullptr);
        if (binary_file && (mBinaryFilesMode == argv::WithoutMatch)) {
            buf.release();
            return 0;
        }
        std::ostringstream discarded;
        EmitMatch probe(false, false, false, false, mGrepRecordBreak);
        if (binary_file) {
            probe.setStringStream(&discarded);
            probe.mFileNames.push_back(accum.mFileNames[0]);
            probe.mFileStartPositions.push_back(static_cast<size_t>(0));
            probe.setFileLabel(probe.mFileNames[0]);
            probe.mFileStartLineNumbers.push_back(~static_cast<size_t>(0));
            probe.mBatchBuffer = accum.mBatchBuffer;
            if (mOnlyMatching) probe.setOnlyMatching(mOnlyMatchingSilent, false, 1);
        }
        EmitMatch & target = binary_file ? probe : accum;
        const size_t maxCount = binary_file ? 1 : mMaxCount;
        const char terminator = (mGrepRecordBreak == GrepRecordBreakKind::Null) ? '\0' : '\n';
        if (mReplacement && (accum.mBatchBuffer[bytes_read - 1] != terminator)) {
            // The search and replace requires a text that ends with a line break.
            char * const terminated = alloc.allocate(bytes_read + 1, 0);
            memcpy(terminated, accum.mBatchBuffer, bytes_read);
            terminated[bytes_read] = terminator;
            accum.mBatchBytes = bytes_read;
            f(terminated, bytes_read + 1, target, maxCount);
            alloc.deallocate(terminated, 0);
        } else {
            accum.mBatchBytes = bytes_read;
            f(accum.mBatchBuffer, bytes_read, target, maxCount);
        }
        buf.release();
        if (RegionOverflowed) return 0;
        if (binary_file) {
            if (probe.mLineCount == 0) return 0;
            msgs << "icgrep: " << fileLabel(fileNames[0]) << ": binary file matches\n";
            grepMatchFound = true;
            return 1;
        }
        if (accum.mLineCount > 0) grepMatchFound = true;
        return accum.mLineCount;
    }
    std::vector<size_t> fileSize(fileNames.size(), 0);
    size_t cumulativeSize = 0;
    unsigned filesExamined = 0;
    accum.mFileNames.reserve(fileNames.size());
    accum.mFileStartPositions.reserve(fileNames.size());
    accum.mBatchBuffer = alloc.allocate(mBatchSize, 0);
    size_t current_start_position = 0;
    if (accum.mBatchBuffer == nullptr) {
        llvm::report_fatal_error(llvm::StringRef("Unable to allocate batch buffer of size: ") + std::to_string(mBatchSize));
    }
    char * current_base = accum.mBatchBuffer;
    uint64_t binaryFileMatches = 0;
    for (unsigned i = 0; i < fileNames.size(); i++) {
        int32_t fd = openFile(fileNames[i], msgs);
        filesExamined++;
        if (fd == -1) continue;  // File error; skip.
        struct stat st;
        if (fstat(fd, &st) != 0) {
            close(fd);
            continue;
        }
        fileSize[i] = st.st_size;
        if (cumulativeSize + fileSize[i] > mBatchSize) {
            close(fd);
            //llvm::errs() << "Exceeding mBatchSize: " << cumulativeSize << " + " << fileSize[i] << "\n";
            break;
        }
        ssize_t bytes_read = read(fd, current_base, fileSize[i]);
        close(fd);
        if (bytes_read <= 0) continue; // No data or error reading the file; skip.
        if (codegen::UTF8Errors == codegen::UTF8ErrorMode::Abort) {
            const size_t offset = UTF8_errorOffset(current_base, bytes_read);
            if (offset < static_cast<size_t>(bytes_read)) {
                reportUTF8Error(msgs, fileLabel(fileNames[i]), offset);
                bytes_read = offset;
                if (bytes_read == 0) continue;
            }
        }
        if (detectsBinaryByNull()) {
            auto null_byte_ptr = memchr(current_base, char (0), bytes_read);
            if (null_byte_ptr != nullptr) { // Binary file;
                // Silently skip in the WithoutMatch mode; otherwise search it on
                // its own, to report whether it matches.
                if (mBinaryFilesMode != argv::WithoutMatch) {
                    binaryFileMatches += doGrep(std::vector<std::string>{fileNames[i]}, strm, msgs);
                }
                continue;
            }
        }
        accum.mFileNames.push_back(fileLabel(fileNames[i]));
        accum.mFileStartPositions.push_back(current_start_position);
        current_base += bytes_read;
        current_start_position += bytes_read;
        // Terminate each file's final record so that records never span files.
        const char terminator = (mGrepRecordBreak == GrepRecordBreakKind::Null) ? '\0' : '\n';
        if (*(current_base - 1) != terminator) {
            *current_base = terminator;
            current_base++;
            current_start_position++;
        }
        cumulativeSize = current_start_position;
    }
    if (accum.mFileNames.size() > 0) {
        accum.setFileLabel(accum.mFileNames[0]);
        accum.mFileStartLineNumbers.resize(accum.mFileNames.size());
        // Initialize to the maximum integer value so that tests
        // will not rule that we are past a given file until the
        // actual limit is computed.
        for (unsigned i = 0; i < accum.mFileStartLineNumbers.size(); i++) {
            accum.mFileStartLineNumbers[i] = ~static_cast<size_t>(0);
        }
        accum.mBatchBytes = cumulativeSize;
        f(accum.mBatchBuffer, cumulativeSize, accum, mMaxCount);
    }
    alloc.deallocate(accum.mBatchBuffer, 0);
    if (RegionOverflowed) return 0;
    if (filesExamined < fileNames.size()) {
        //llvm::errs() << "filesExamined " << filesExamined << "\n";
        std::vector<std::string> remainingFileNames(fileNames.size() - filesExamined);
        for (unsigned i = 0; i < remainingFileNames.size(); i++) {
            remainingFileNames[i] = fileNames[i + filesExamined];
            //llvm::errs() << "remainingFileNames[i]: " << remainingFileNames[i] << "\n";
        }
        accum.mLineCount += doGrep(remainingFileNames, strm, msgs);
    }
    accum.mLineCount += binaryFileMatches;
    if (accum.mLineCount > 0) grepMatchFound = true;
    return accum.mLineCount;
}

// Open a file and return its file desciptor.
int32_t GrepEngine::openFile(const std::string & fileName, std::ostringstream & msgstrm) {
    if (fileName == "-") {
        return STDIN_FILENO;
    }
    else {
        struct stat sb;
        int flags = O_RDONLY;
        #ifdef __linux__
        if (NoOSFileCaching) {
            flags |= O_DIRECT;
        }
        #endif
        int32_t fileDescriptor = open(fileName.c_str(), flags);
        if (LLVM_UNLIKELY(fileDescriptor == -1)) {
            mFileErrorFound = true;
            if (!mSuppressFileMessages) {
                msgstrm << "icgrep: " << fileName << ": ";
                if (errno == EACCES) {
                    msgstrm << "Permission denied.\n";
                }
                else if (errno == ENOENT) {
                    msgstrm << "No such file.\n";
                }
                else {
                    msgstrm << "Failed; errno = " << errno << ".\n";
                }
            }
            return fileDescriptor;
        }
        if (stat(fileName.c_str(), &sb) == 0 && S_ISDIR(sb.st_mode)) {
            mFileErrorFound = true;
            if (!mSuppressFileMessages) {
                msgstrm << "icgrep: " << fileName << ": Is a directory.\n";
            }
            close(fileDescriptor);
            return -1;
        }
        #ifdef __APPLE__
        if (NoOSFileCaching) {
            fcntl(fileDescriptor, F_NOCACHE, 1);
            fcntl(fileDescriptor, F_RDAHEAD, 0);
        }
        #endif
        if (TraceFiles) {
            llvm::errs() << "Opened " << fileName << ".\n";
        }
        return fileDescriptor;
    }
}

// The process of searching a group of files may use a sequential or a task
// parallel approach.

bool GrepEngine::searchAllFiles() {
    searchFileGroups();
    if (mWholeTextNeeded && !((mEngineKind == EngineKind::QuietMode) && grepMatchFound)) {
        // Region reversal was tried first, and a region was too long.  The
        // groups deferred are searched with whole-text reversal, compiled now
        // that no other thread runs.
        grepCodeGen();
        for (auto & status : mFileStatus) {
            if (status == FileStatus::Deferred) status = FileStatus::Pending;
        }
        mNextFileToGrep = 0;
        searchFileGroups();
    }
    return grepMatchFound;
}

void GrepEngine::searchFileGroups() {
    std::vector<std::thread> threads;
    threads.reserve(codegen::TaskThreads - 1);

    for(unsigned long i = 1; i < codegen::TaskThreads; ++i) {
        threads.emplace_back([this]() { this->DoGrepThreadMethod(); });
    }
    // Main thread also does the work;
    DoGrepThreadMethod();
    for (auto & t : threads) {
        t.join();
    }
}

void GrepEngine::printFileGroup(unsigned i) {
    const auto messages = mMessageStrs[i].str();
    if (!messages.empty()) {
        // After the results before them (when both go to a terminal)
        toolio::out().flush();
        llvm::errs() << messages;
    }
    const auto output = mResultStrs[i].str();
    if (!output.empty()) {
        //  "--" between the groups of lines of two file groups, as within one (EmitMatch).
        const bool contextGroups = (mEngineKind == EngineKind::EmitMatches) && ((mBeforeContext != 0) || (mAfterContext != 0));
        if (contextGroups && mOutputPrinted) toolio::out() << "--\n";
        toolio::out() << output;
        mOutputPrinted = true;
    }
    mFileStatus[i] = FileStatus::PrintComplete;
}

// DoGrep thread function.
void GrepEngine::DoGrepThreadMethod() {

    unsigned fileIdx = mNextFileToGrep++;
    while (fileIdx < mFileGroups.size()) {

        const bool searched = (mFileStatus[fileIdx] == FileStatus::GrepComplete) || (mFileStatus[fileIdx] == FileStatus::PrintComplete);
        if (mRegionFirst && mWholeTextNeeded) {
            // (Others of the files are likely to have such regions too.)
            mFileStatus[fileIdx] = FileStatus::Deferred;
        } else if (!searched) {
            RegionOverflowed = false;
            const auto grepResult = doGrep(mFileGroups[fileIdx], mResultStrs[fileIdx], mMessageStrs[fileIdx]);
            if (RegionOverflowed) {
                mResultStrs[fileIdx].str("");
                mMessageStrs[fileIdx].str("");
                mWholeTextNeeded = true;
                mFileStatus[fileIdx] = FileStatus::Deferred;
            } else {
                mFileStatus[fileIdx] = FileStatus::GrepComplete;
                if (grepResult > 0) {
                    grepMatchFound = true;
                }
            }
        }
        if ((mEngineKind == EngineKind::QuietMode) && grepMatchFound) {
            return;
        }
        fileIdx = mNextFileToGrep++;
        if (std::this_thread::get_id() == mEngineThread) {
            while ((mNextFileToPrint < mFileGroups.size()) && (mFileStatus[mNextFileToPrint] == FileStatus::GrepComplete)) {
                printFileGroup(mNextFileToPrint++);
            }
        }
    }
    if (std::this_thread::get_id() != mEngineThread) {
        return;
    }
    while (mNextFileToPrint < mFileGroups.size()) {
        const bool readyToPrint = (mFileStatus[mNextFileToPrint] == FileStatus::GrepComplete);
        if (readyToPrint) {
            printFileGroup(mNextFileToPrint++);
        } else if (mFileStatus[mNextFileToPrint] == FileStatus::Deferred) {
            return;
        } else {
            sched_yield();
        }
    }
}


}
