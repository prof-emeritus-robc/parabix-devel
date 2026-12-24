/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <cstdio>
#include <fcntl.h>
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
#include <re/adt/re_re.h>
#include <re/parse/parser.h>
#include <re/unicode/regex_passes.h>
#include <grep/grep_engine.h>
#include <grep/grep_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/streamutils/deletion.h>
#include <kernel/streamutils/pdep_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/unicode/utf8_decoder.h>
#include <re/cc/cc_kernel.h>
#include <re/cc/cc_compiler.h>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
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

re::RE * csvRE(re::RE * re) {
    re::RE * xfrmedRE = resolveModesAndExternalSymbols(re, matchingLineNumbers);
    xfrmedRE = csv::DoubleQuoteEscape(csv::QuoteChar).transformRE(xfrmedRE);
    if (FieldMatch) {
        xfrmedRE = re::makeSeq({re::makeStart(), xfrmedRE, re::makeEnd()});
    }
    return xfrmedRE;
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

//  headerInInput: the first line of the input is the header line.
CSVFunctionType generatePipeline(CPUDriver & driver, const std::vector<unsigned> & colNos, bool headerInInput) {

    // A Parabix program is build as a set of kernel calls called a pipeline.
    // A pipeline is construction using a Parabix driver object.
    auto P = CreatePipeline(driver, Input<uint32_t>{"useMMap"}, Input<uint32_t>{"inputFileDecriptor"}, Input<uint32_t>{"outputFD"});
    //  The program will use a file descriptor as an input.
    Scalar * fileDescriptor = P.getInputScalar("inputFileDecriptor");
    // File data from mmap
    StreamSet * ByteStream = P.CreateStreamSet(1, 8);
    //  FDSourceKernel is a Parabix Kernel that produces a stream of bytes
    //  from a file descriptor, mapping the file into memory or reading it.
    P.CreateKernelCall<FDSourceKernel>(P.getInputScalar("useMMap"), fileDescriptor, ByteStream);

    //  The Parabix basis bits representation is created by the Parabix S2P kernel.
    //  S2P stands for serial-to-parallel.
    StreamSet * BasisBits = P.CreateStreamSet(8);
    Selected_S2P(P, ByteStream, BasisBits);
    SHOW_BYTES(ByteStream);
    SHOW_BIXNUM(BasisBits);

    UTF_Encoder u8_encoder(8);

    re::RE * searchRE = csvRE(re::RE_Parser::parse(Regex));

    StreamSet * u8index = nullptr;

    unsigned DQ_u8bytes = u8_encoder.encoded_length(csv::QuoteChar);
    unsigned Delim_u8bytes = u8_encoder.encoded_length(csv::FieldDelimiter);

    // CSV-specific reasons to require the full 21-bit Unicode basis: a
    // multi-byte delimiter/quote character structurally needs codepoint
    // granularity for the CSV parser itself, and -u21 is an explicit user
    // override. Whether the RE itself needs more than plain byte mode is
    // the regex engine's own call, not grepcsv's.
    const cc::Alphabet * sourceEncoding = &cc::UTF8;
    if ((DQ_u8bytes > 1) || (Delim_u8bytes > 1) || U21) {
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

    StreamSet * Matches = P.CreateStreamSet(1);
    RE_context context{sourceEncoding, BasisBits, regionStarts, regionFollows};
    context.separateRegions = true;
    RE_PipelineBuilder RE_PB(P, context);
    RE_PB.matchSearchPipeline(searchRE, Matches);

    StreamSet * MatchedLineEnds = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<MatchedLinesKernel>(Matches, recordSeparators, MatchedLineEnds);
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
    SpreadByMask(P, lineStarts, MatchesByLine, MatchedLineStarts);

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
    StreamSet * Filtered = P.CreateStreamSet(1, 8);
    FilterByMask(P, MatchedLineSpans, ByteStream, Filtered, 0, 64);

    SHOW_BYTES(Filtered);
    //  The StdOut kernel writes a byte stream to standard output.
    P.CreateKernelCall<FDSinkKernel>(P.getInputScalar("outputFD"), Filtered);
    return P.compile();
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
    CSVFunctionType fn = generatePipeline(driver, colNos, headerInInput);
    //  The compiled function "fn" can now be used.  It takes whether to map
    //  the input, and the input and output file descriptors.
    if (KeepHeader && !headerInInput) {
        //  Written before the pipeline writes.
        toolio::out() << csv::headerSpecLine();
        toolio::out().flush();
    }
    fn(in.useMMap, in.fd, toolio::outputFD());
    toolio::closeInput(in);
    return toolio::finishOutput() ? csv::SuccessExitCode : csv::InternalFailureCode;
}
