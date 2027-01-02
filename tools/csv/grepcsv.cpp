/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <cstdio>
#include <fcntl.h>
#include <sys/stat.h>
#include <iostream>
#include <string>
#include <vector>
#include <csv/csv_cmdline.h>
#include <csv/csv_parser.h>
#include <csv/csv_support.h>
#include <ucd/utf/utf_encoder.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/ManagedStatic.h>
#include <ucd/core/unicode_set.h>
#include <re/adt/adt.h>
#include <re/analysis/re_inspector.h>
#include <re/adt/re_re.h>
#include <re/parse/parser.h>
#include <re/unicode/regex_passes.h>
#include <grep/grep_engine.h>
#include <grep/grep_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/streamutils/reversed_stash.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/unicode/utf8_decoder.h>
#include <re/cc/cc_kernel.h>
#include <re/cc/cc_compiler.h>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <toolchain/fileutil.h>
#include <re/toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <re/analysis/re_analysis.h>
#include <re/unicode/regex_passes.h>
using namespace kernel;
using namespace llvm;
using namespace pablo;

//  These declarations are for command line processing.
//  See the LLVM CommandLine Library Manual https://llvm.org/docs/CommandLine.html

static codegen::OptionCategory csvgrepImplOptions("grepcsv Implementation Options", "", codegen::OptionCategory::Tier::Developer);
static cl::opt<std::string> Regex("regex", cl::desc("Regular expression to search the selected columns for"), cl::cat(csv::CSV_Options));
static cl::alias RegexA("r", cl::desc("Alias for --regex"), cl::aliasopt(Regex), cl::cat(csv::CSV_Options), cl::NotHidden);
static cl::opt<bool> U21("u21", cl::desc("Match on the 21-bit Unicode basis"), cl::cat(csvgrepImplOptions));
static cl::opt<bool> FieldMatch("field-match", cl::desc("Require that the entire field be matched"), cl::init(false), cl::cat(csv::CSV_Options));
static cl::alias FieldMatchA("x", cl::desc("Alias for --field-match"), cl::aliasopt(FieldMatch), cl::cat(csv::CSV_Options), cl::NotHidden);
static cl::opt<bool> KeepHeader("keep-header", cl::desc("Write the header line first (the names of --headers if given)"), cl::init(false), cl::cat(csv::CSV_Options));

//  Whether an RE has a boundary property, such as \b{g} (so any in grapheme mode), \X or \b{w}.
struct BoundaryFinder final : public re::RE_Inspector {
    BoundaryFinder() : re::RE_Inspector(re::NameProcessingMode::ProcessDefinition) {}
    void inspectPropertyExpression(re::PropertyExpression * pe) override {
        mFound |= pe->getKind() == re::PropertyExpression::Kind::Boundary;
    }
    bool mFound = false;
};

//  Whether the RE over characters is matched in the text without the first quote of each doubled quote.
static bool boundariesInRE = false;

//  The RE for the text of the fields, once its modes are resolved.  It matches each doubled quote as
//  one, unless it is matched in a text that has one quote for each (see parseCSV): over grapheme
//  clusters, as a quote can be in a cluster with other characters, and with boundaries, which
//  are those of the field without the doubling.
re::RE * csvRE(re::RE * re, const cc::Alphabet * characters) {
    re::RE * xfrmedRE = re;
    if (characters == &cc::Unicode) {
        BoundaryFinder boundaries;
        boundaries.inspectRE(re);
        boundariesInRE = boundaries.mFound;
        if (!boundariesInRE) xfrmedRE = csv::DoubleQuoteEscape(csv::QuoteChar).transformRE(re);
    }
    if (FieldMatch) {
        xfrmedRE = re::makeSeq({re::makeStart(), xfrmedRE, re::makeEnd()});
    }
    return xfrmedRE;
}

static bool unescapedText(const PreparedRE & searchRE) {
    return (searchRE.clusters != nullptr) || boundariesInRE;
}

//  Whether the CSV parser needs the codepoints of the input: a multi-byte delimiter or
//  quote character, or -u21.
static bool codepointSource() {
    UTF_Encoder u8_encoder(8);
    return U21 || (u8_encoder.encoded_length(csv::QuoteChar) > 1) || (u8_encoder.encoded_length(csv::FieldDelimiter) > 1);
}

//  The regions searched: the data of the selected fields, without the quotes
//  of a quoted field or the spaces outside them (outerSpaces).  A quoted field
//  ends at its closing quote (fieldCloses) when only spaces follow it.
class RegexRegions : public PabloKernel {
public:
    RegexRegions(LLVMTypeSystemInterface & ts, StreamSet * csvMarks, StreamSet * fieldStarts, StreamSet * fieldFollows, StreamSet * selected,
                 StreamSet * outerSpaces, StreamSet * fieldCloses,
                 StreamSet * regionStarts, StreamSet * regionFollows)
    : PabloKernel(ts, "RegexRegions",
                      {Binding{"csvMarks", csvMarks},
                       Binding{"fieldStarts", fieldStarts},
                       Binding{"fieldFollows", fieldFollows},
                       Binding{"selected", selected},
                       Binding{"outerSpaces", outerSpaces},
                       Binding{"fieldCloses", fieldCloses}},
                      {Binding{"regionStarts", regionStarts}, Binding{"regionFollows", regionFollows}}) {}
protected:
    void generatePabloMethod() override;
};

void RegexRegions::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> csvMarks = getInputStreamSet("csvMarks");
    PabloAST * fieldStarts = getInputStreamSet("fieldStarts")[0];
    PabloAST * fieldFollows = getInputStreamSet("fieldFollows")[0];
    PabloAST * selectedFields = getInputStreamSet("selected")[0];
    PabloAST * outerSpaces = getInputStreamSet("outerSpaces")[0];
    PabloAST * fieldCloses = pb.createAnd(getInputStreamSet("fieldCloses")[0], selectedFields);
    //  Past the leading outer spaces, and past an opening quote.
    PabloAST * dataStarts = pb.createScanThru(pb.createAnd(fieldStarts, selectedFields), outerSpaces);
    PabloAST * fieldStartQuote = pb.createAnd(dataStarts, csvMarks[csv::markDQ]);
    PabloAST * regionStarts = pb.createOr(pb.createXor(dataStarts, fieldStartQuote), pb.createAdvance(fieldStartQuote, 1));
    //  At the closing quote of a quoted field, otherwise at the field follow.
    PabloAST * closedFollows = pb.createScanThru(pb.createAdvance(fieldCloses, 1), outerSpaces);
    PabloAST * regionFollows = pb.createAnd(fieldFollows, selectedFields);
    regionFollows = pb.createOr(fieldCloses, pb.createAnd(regionFollows, pb.createNot(closedFollows)));
    writeOutputStreamSet("regionStarts", std::vector<PabloAST *>{regionStarts});
    writeOutputStreamSet("regionFollows", std::vector<PabloAST *>{regionFollows});
}

//  The matches within the regions: an empty match of a boundary or the like can be found
//  between them.  (A match ends within its region, or is marked at its follow.)
class MatchesInRegions : public PabloKernel {
public:
    MatchesInRegions(LLVMTypeSystemInterface & ts, StreamSet * matches, StreamSet * starts, StreamSet * follows, StreamSet * within)
    : PabloKernel(ts, "MatchesInRegions", {Binding{"matches", matches, FixedRate(), Principal()}, Binding{"starts", starts},
                                           Binding{"follows", follows}},
                      {Binding{"within", within}}) {}
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        PabloAST * span = pb.createIntrinsicCall(pablo::Intrinsic::InclusiveSpan,
                                                 {getInputStreamSet("starts")[0], getInputStreamSet("follows")[0]});
        writeOutputStreamSet("within", std::vector<PabloAST *>{pb.createAnd(getInputStreamSet("matches")[0], span)});
    }
};

//  The header line, when the headers are the first line of the input: never a
//  matched record, but always written if keep.
class CSVHeaderLine : public PabloKernel {
public:
    CSVHeaderLine(LLVMTypeSystemInterface & ts, StreamSet * matchedLineEnds, StreamSet * recordSeparators,
                  StreamSet * selectedLineEnds, bool keep)
    : PabloKernel(ts, std::string("CSVHeaderLine") + (keep ? "Keep" : "Drop"),
                      {Binding{"matchedLineEnds", matchedLineEnds},
                       Binding{"recordSeparators", recordSeparators}},
                      {Binding{"selectedLineEnds", selectedLineEnds}})
    , mKeep(keep) {}
protected:
    void generatePabloMethod() override;
    const bool mKeep;
};

void CSVHeaderLine::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    PabloAST * matched = getInputStreamSet("matchedLineEnds")[0];
    PabloAST * recordSeparators = getInputStreamSet("recordSeparators")[0];
    PabloAST * afterHeader = pb.createMatchStar(pb.createAdvance(recordSeparators, 1), pb.createOnes());
    PabloAST * headerEnd = pb.createAnd(recordSeparators, pb.createNot(afterHeader));
    PabloAST * selected = mKeep ? pb.createOr(matched, headerEnd) : pb.createAnd(matched, pb.createNot(headerEnd));
    writeOutputStreamSet("selectedLineEnds", std::vector<PabloAST *>{selected});
}

#define SHOW_STREAM(name) if (codegen::EnableIllustrator) P.captureBitstream(#name, name)
#define SHOW_BIXNUM(name) if (codegen::EnableIllustrator) P.captureBixNum(#name, name)
#define SHOW_BYTES(name) if (codegen::EnableIllustrator) P.captureByteData(#name, name)

typedef void (*CSVFunctionType)(uint32_t useMMap, uint32_t fd, uint32_t outputFD);

//  With whole-text reversal (--reversal=auto or whole, see ReversalStages): the forward
//  pass, and the main pipeline, over the input in memory.
typedef void (*CSVStashFunctionType)(const char * buffer, size_t length, StashBuffer & stash, StashBuffer & windows);
typedef void (*CSVStagedFunctionType)(const char * buffer, size_t length, uint32_t outputFD, const uint8_t * lookaheads,
                                      size_t positions, const uint8_t * windows, size_t windowPositions);

//  The input parsed, and the regions (of the fields selected) to search.
struct CSVSource {
    const cc::Alphabet * sourceEncoding = &cc::UTF8;
    StreamSet * basis = nullptr;
    StreamSet * u8index = nullptr;      // of a source decoded
    StreamSet * finalLF = nullptr;      // the position after the input (AddFinalLineFeed)
    StreamSet * recordSeparators = nullptr;
    StreamSet * regionStarts = nullptr;
    StreamSet * regionFollows = nullptr;
    StreamSet * searchedSeparators = nullptr;   // the record separators in the text searched
    RE_context context() const {
        RE_context c{sourceEncoding, basis, regionStarts, regionFollows};
        c.separateRegions = true;
        return c;
    }
};

//  The text without the first quote of each doubled quote, and the region starts at these
//  moved to the second.
class UnescapedText : public PabloKernel {
public:
    UnescapedText(LLVMTypeSystemInterface & ts, StreamSet * quotedData, StreamSet * regionStarts,
                  StreamSet * keep, StreamSet * keptStarts)
    : PabloKernel(ts, "UnescapedText", {Binding{"quotedData", quotedData}, Binding{"regionStarts", regionStarts}},
                      {Binding{"keep", keep}, Binding{"keptStarts", keptStarts}}) {}
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        PabloAST * escapes = getInputStreamSet("quotedData")[1];
        PabloAST * starts = getInputStreamSet("regionStarts")[0];
        PabloAST * keep = pb.createNot(escapes);
        writeOutputStreamSet("keep", std::vector<PabloAST *>{pb.createInFile(keep)});
        writeOutputStreamSet("keptStarts", std::vector<PabloAST *>{
            pb.createOr(pb.createAnd(starts, keep), pb.createAdvance(pb.createAnd(starts, escapes), 1))});
    }
};

//  unescape: whether the text searched has one quote for each doubled quote.
static CSVSource parseCSV(PipelineBuilder & P, StreamSet * ByteStream, const std::vector<unsigned> & colNos, bool unescape) {
    //  The Parabix basis bits representation is created by the Parabix S2P kernel.
    //  S2P stands for serial-to-parallel.
    StreamSet * BasisBits = P.CreateStreamSet(8);
    StreamSet * InputBasis = P.CreateStreamSet(8);
    Selected_S2P(P, ByteStream, InputBasis);
    //  A last record without a line end is searched as one with it.
    StreamSet * finalLF = P.CreateStreamSet(1);
    csv::AddFinalLineFeed(P, InputBasis, BasisBits, finalLF);
    SHOW_BYTES(ByteStream);
    SHOW_BIXNUM(BasisBits);

    StreamSet * u8index = nullptr;

    // CSV-specific reasons to require the full 21-bit Unicode basis: a
    // multi-byte delimiter/quote character structurally needs codepoint
    // granularity for the CSV parser itself, and -u21 is an explicit user
    // override. Whether the RE itself needs more than plain byte mode is
    // the regex engine's own call, not grepcsv's.
    const cc::Alphabet * sourceEncoding = &cc::UTF8;
    if (codepointSource()) {
        u8index = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<UTF8_index>(BasisBits, u8index);
        SHOW_STREAM(u8index);

        // UTF-8 to U21 Conversion Pipeline
        // Creating U21 codepoint stream from UTF-8 basis bits (U21 Codepoint Generation)
        StreamSet * U21_u8indexed = P.CreateStreamSet(21, 1);
        P.CreateKernelCall<UTF8_Decoder>(BasisBits, U21_u8indexed);

        SHOW_BIXNUM(U21_u8indexed);

        StreamSet * U21codepoints = P.CreateStreamSet(21, 1);
        FilterByMask(P, u8index, U21_u8indexed, U21codepoints);
        SHOW_BIXNUM(U21codepoints);

        BasisBits = U21codepoints;
        sourceEncoding = &cc::Unicode;
    }

    csv::CSV_Parser parser(P, csv::QuoteChar, csv::FieldDelimiter);

    parser.setSource(BasisBits);

    StreamSet * csvCCs = parser.getCsvCCs();
    StreamSet * fieldStarts = parser.getFieldStarts();
    StreamSet * fieldFollows = parser.getFieldFollows();
    StreamSet * recordSeparators = parser.getLineEnds();

    StreamSet * Selected = P.CreateStreamSet(1);
    csv::ColumnSelectionMask(P, recordSeparators, fieldStarts, fieldFollows, Selected, colNos);
    SHOW_STREAM(Selected);

    StreamSet * regionStarts = P.CreateStreamSet(1);
    StreamSet * regionFollows = P.CreateStreamSet(1);
    P.CreateKernelCall<RegexRegions>(csvCCs, fieldStarts, fieldFollows, Selected, parser.getOuterSpaces(), parser.getFieldCloses(),
                                     regionStarts, regionFollows);

    StreamSet * searchedSeparators = recordSeparators;
    if (unescape) {
        StreamSet * const keep = P.CreateStreamSet(1);
        StreamSet * const keptStarts = P.CreateStreamSet(1);
        P.CreateKernelCall<UnescapedText>(parser.getQuotedData(), regionStarts, keep, keptStarts);
        const std::vector<StreamSet *> text{BasisBits, keptStarts, regionFollows, recordSeparators};
        std::vector<StreamSet *> searched;
        for (StreamSet * s : text) searched.push_back(P.CreateStreamSet(s->getNumElements()));
        FilterByMask(P, keep, text, searched);
        BasisBits = searched[0];
        regionStarts = searched[1];
        regionFollows = searched[2];
        searchedSeparators = searched[3];
    }
    return CSVSource{sourceEncoding, BasisBits, u8index, finalLF, recordSeparators, regionStarts, regionFollows,
                     searchedSeparators};
}

//  The search, and the output of the records selected.
//  headerInInput: the first line of the input is the header line.
//  stages: whole-text reversal, whose results the pipeline reads, or null.
static void searchPipeline(PipelineBuilder & P, StreamSet * ByteStream, const std::vector<unsigned> & colNos,
                           const PreparedRE & searchRE, bool headerInInput, const ReversalStages * stages) {
    const CSVSource source = parseCSV(P, ByteStream, colNos, unescapedText(searchRE));
    StreamSet * const recordSeparators = source.recordSeparators;
    StreamSet * const u8index = source.u8index;
    StreamSet * Matches = P.CreateStreamSet(1);
    RE_PipelineBuilder RE_PB(P, source.context());
    if (stages) RE_PB.useReversalStages(*stages);
    RE_PB.matchSearchPipeline(searchRE, Matches);
    StreamSet * const MatchesWithin = P.CreateStreamSet(1);
    P.CreateKernelCall<MatchesInRegions>(Matches, RE_PB.getMatchStarts(), RE_PB.getMatchFollows(), MatchesWithin);
    Matches = MatchesWithin;
    if (RE_PB.usesUnicodeIndexing() && (source.sourceEncoding == &cc::UTF8)) {
        //  The engine decoded the source for this RE: its marks are at the
        //  characters, and the records are found at the bytes.
        StreamSet * const atBytes = P.CreateStreamSet(1);
        SpreadByMask(P, RE_PB.getU8Index(), Matches, atBytes);
        Matches = atBytes;
    }

    StreamSet * MatchedLineEnds = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<MatchedLinesKernel>(Matches, source.searchedSeparators, MatchedLineEnds);
    if (source.searchedSeparators != recordSeparators) {
        //  From the text searched to the input, by record.
        StreamSet * const byRecord = P.CreateStreamSet(1);
        FilterByMask(P, source.searchedSeparators, MatchedLineEnds, byRecord);
        MatchedLineEnds = P.CreateStreamSet(1);
        SpreadByMask(P, recordSeparators, byRecord, MatchedLineEnds);
    }
    if (headerInInput) {
        StreamSet * SelectedLineEnds = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<CSVHeaderLine>(MatchedLineEnds, recordSeparators, SelectedLineEnds, KeepHeader);
        MatchedLineEnds = SelectedLineEnds;
    }
    
    StreamSet * MatchesByLine = P.CreateStreamSet(1, 1);
    FilterByMask(P, recordSeparators, MatchedLineEnds, MatchesByLine);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        P.captureBitstream("MatchesByLine", MatchesByLine);
    }

    StreamSet * MatchedLineStarts = P.CreateStreamSet(1, 1);
    StreamSet * lineStarts = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<LineStartsKernel>(recordSeparators, lineStarts);
    SpreadByMask(P, lineStarts, MatchesByLine, MatchedLineStarts, 0, true);

    StreamSet * MatchedLineSpans = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<LineSpansKernel>(MatchedLineStarts, MatchedLineEnds, MatchedLineSpans);
    if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
        P.captureBitstream("MatchedLineSpans", MatchedLineSpans);
    }

    if (u8index != nullptr) {
        StreamSet * SpreadSpans = P.CreateStreamSet(1, 1);
        SpreadByMask(P, u8index, MatchedLineSpans, SpreadSpans);

        StreamSet * ResultSpans = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<U8Spans>(SpreadSpans, u8index, ResultSpans);
        MatchedLineSpans = ResultSpans;
    }
    //  The line feed added is not in the input: nothing is written for it.
    MatchedLineSpans = csv::ClearPositions(P, MatchedLineSpans, source.finalLF);
    StreamSet * Filtered = P.CreateStreamSet(1, 8);
    FilterByMask(P, MatchedLineSpans, ByteStream, Filtered, 0, 64);

    SHOW_BYTES(Filtered);
    //  The StdOut kernel writes a byte stream to standard output.
    P.CreateKernelCall<FDSinkKernel>(P.getInputScalar("outputFD"), Filtered);
}

CSVFunctionType generatePipeline(CPUDriver & driver, const std::vector<unsigned> & colNos, const PreparedRE & searchRE,
                                 bool headerInInput) {
    // A Parabix program is build as a set of kernel calls called a pipeline.
    // A pipeline is construction using a Parabix driver object.
    auto P = CreatePipeline(driver, Input<uint32_t>{"useMMap"}, Input<uint32_t>{"inputFileDecriptor"}, Input<uint32_t>{"outputFD"});
    // File data from mmap
    StreamSet * ByteStream = P.CreateStreamSet(1, 8);
    //  FDSourceKernel is a Parabix Kernel that produces a stream of bytes
    //  from a file descriptor, mapping the file into memory or reading it.
    P.CreateKernelCall<FDSourceKernel>(P.getInputScalar("useMMap"), P.getInputScalar("inputFileDecriptor"), ByteStream);
    searchPipeline(P, ByteStream, colNos, searchRE, headerInInput, nullptr);
    return P.compile();
}

//  The search with whole-text reversal: the input is loaded, and the passes of
//  the reversal are run over it before the main pipeline.
static bool stagedSearch(CPUDriver & driver, const toolio::Input & in, const std::vector<unsigned> & colNos,
                         const PreparedRE & searchRE, bool headerInInput) {
    ReversalStages stages;
    CSVStashFunctionType stashFn = nullptr;
    {
        auto P = CreatePipeline(driver, Input<const char *>{"buffer"}, Input<size_t>{"length"},
                                Input<StashBuffer &>{"stash"}, Input<StashBuffer &>{"windowMask"});
        StreamSet * const ByteStream = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<MemorySourceKernel>(P.getInputScalar("buffer"), P.getInputScalar("length"), ByteStream);
        RE_PipelineBuilder RE_PB(P, parseCSV(P, ByteStream, colNos, unescapedText(searchRE)).context());
        StreamSet * windows = nullptr;
        StreamSet * const stash = RE_PB.reversalStash(searchRE, stages, windows, true);
        P.CreateKernelCall<StashSink>(P.getInputScalar("stash"), stash);
        if (windows) P.CreateKernelCall<StashSink>(P.getInputScalar("windowMask"), windows);
        stashFn = P.compile();
    }
    stages.compile(driver);
    auto P = CreatePipeline(driver, Input<const char *>{"buffer"}, Input<size_t>{"length"}, Input<uint32_t>{"outputFD"},
                            Input<const uint8_t *>{"lookaheads"}, Input<size_t>{"positions"},
                            Input<const uint8_t *>{"windows"}, Input<size_t>{"windowPositions"});
    StreamSet * const ByteStream = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<MemorySourceKernel>(P.getInputScalar("buffer"), P.getInputScalar("length"), ByteStream);
    searchPipeline(P, ByteStream, colNos, searchRE, headerInInput, &stages);
    const CSVStagedFunctionType fn = P.compile();

    AlignedFileBuffer text;
    if (!text.load(in.fd, in.useMMap)) {
        llvm::errs() << "grepcsv: the input cannot be read\n";
        return false;
    }
    if (text.getBufSize() > 0) {
        ReversalResults results;
        StashBuffer stash(ReversalStages::memoryLimit());
        stashFn(text.getBuf(), text.getBufSize(), stash, results.windows);
        results.positions = stages.run(stash, results.lookaheads);
        fn(text.getBuf(), text.getBufSize(), toolio::outputFD(), results.lookaheads.data(), results.positions,
           results.mask(), results.windows.positions());
    }
    text.release();
    return true;
}

//  The size of the input, or 0 if it is not a file.
static uint64_t inputBytes(const int fd) {
    struct stat st;
    return ((fstat(fd, &st) == 0) && S_ISREG(st.st_mode)) ? st.st_size : 0;
}

int main(int argc, char *argv[]) {
    llvm_shutdown_obj shutdown;
    csv::InitializeCommandLineInterface(argc, argv);

    //  The input is read twice (its first line for the headers), so the
    //  standard input is copied to a temporary file if it is a pipe.
    toolio::Input in;
    if (!toolio::openSeekableInput(csv::inputFile, in) || !toolio::openOutput()) {
        return csv::InternalFailureCode;
    }
    std::vector<std::string> headers = csv::get_CSV_headers(in);

    std::vector<unsigned> colNos = csv::getColumnArgs(headers);

    CPUDriver driver("csv_function");
    //  Build and compile the Parabix pipeline by calling the Pipeline function above.
    const bool headerInInput = csv::HeaderSpec.empty();
    RE_ModeOptions opts;
    opts.transformResolved = csvRE;
    opts.clusterIndexing = true;
    opts.clusterUnitsOnly = codepointSource();
    const PreparedRE searchRE = prepareRE(re::RE_Parser::parse(Regex), opts);
    const bool staged = ReversalStages::selected(searchRE, inputBytes(in.fd));
    CSVFunctionType fn = staged ? nullptr : generatePipeline(driver, colNos, searchRE, headerInInput);
    //  The compiled function "fn" can now be used.  It takes whether to map
    //  the input, and the input and output file descriptors.
    if (KeepHeader && !headerInInput) {
        //  Written before the pipeline writes.
        toolio::out() << csv::headerSpecLine();
        toolio::out().flush();
    }
    bool searched = true;
    if (staged) {
        searched = stagedSearch(driver, in, colNos, searchRE, headerInInput);
    } else {
        fn(in.useMMap, in.fd, toolio::outputFD());
    }
    toolio::closeInput(in);
    return (toolio::finishOutput() && searched) ? csv::SuccessExitCode : csv::InternalFailureCode;
}
