/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */


#include <algorithm>
#include <cstdio>
#include <map>
#include <vector>
#include <csv/csv_cmdline.h>
#include <csv/csv_parser.h>
#include <json/json_support.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/ManagedStatic.h>
#include <llvm/IR/Module.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/pdep_kernel.h>
#include <kernel/streamutils/run_index.h>
#include <kernel/streamutils/sentinel.h>
#include <kernel/streamutils/stream_select.h>
#include <kernel/streamutils/stream_shift.h>
#include <kernel/streamutils/string_insert.h>
#include <kernel/util/linebreak_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/bitwise/bixnum_kernel.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/scan/scanmatchgen.h>
#include <re/cc/cc_kernel.h>
#include <kernel/unicode/utf8_wellformed.h>
#include <re/cc/cc_compiler.h>
#include <re/cc/cc_compiler_target.h>
#include <re/adt/adt.h>
#include <re/adt/re_re.h>
#include <re/parse/parser.h>
#include <re/unicode/regex_passes.h>
#include <grep/grep_engine.h>
#include <grep/grep_kernel.h>
#include <set>
#include <string>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <pablo/pablo.h>
#include <fcntl.h>
#include <iostream>
#include <kernel/pipeline/driver/cpudriver.h>
#ifdef ENABLE_PAPI
#include <util/papi_helper.hpp>
#endif
#include <util/bit_math.h>
#include <util/utf_convert.h>

using util::ceil_log2;

#define SHOW_STREAM(name) if (codegen::EnableIllustrator) P.captureBitstream(#name, name)
#define SHOW_BIXNUM(name) if (codegen::EnableIllustrator) P.captureBixNum(#name, name)
#define SHOW_BYTES(name) if (codegen::EnableIllustrator) P.captureByteData(#name, name)

using namespace kernel;
using namespace llvm;
using namespace pablo;

static cl::opt<bool> TestDynamicRepeatingFile("dyn", cl::desc("Test Dynamic Repeating StreamSet"), cl::init(true), cl::cat(csv::CSV_Options), cl::Hidden);

static codegen::OptionCategory csv2jsonOptions("csv2json Options", "These options control the JSON output.");
static cl::opt<unsigned> FieldNameMaxLength("field-name-max-length",
    cl::desc("Maximum length in characters of JSON field names (default 15): longer names are truncated, and repeated names end in digits"),
    cl::init(15), cl::cat(csv2jsonOptions));

typedef void (*CSVFunctionType)(uint32_t useMMap, uint32_t fd, uint32_t outputFD);

//  The JSON field names for the given headers: distinct names of at most
//  maxLength (Unicode) characters.  A longer header is truncated.  A name equal
//  to another field's is followed by the first of the numbers 1, 2, 3, ... that
//  makes it distinct, which replaces its final character or characters if there
//  is no room for it within maxLength.  The first of the fields with a given
//  header of at most maxLength characters always keeps it, even if a truncated
//  header before it has the same characters.
static std::vector<std::string> JSONfieldNames(const std::vector<std::string> & headers, const size_t maxLength) {
    std::vector<std::u32string> names;
    std::vector<bool> settled;
    std::set<std::u32string> used;
    for (const std::string & header : headers) {
        std::u32string name = util::utf8ToUTF32(header);
        const bool fits = name.size() <= maxLength;
        if (!fits) name.resize(maxLength);
        settled.push_back(fits && used.insert(name).second);
        names.push_back(std::move(name));
    }
    std::map<std::u32string, unsigned> lastNumber;
    std::vector<std::string> fieldNames;
    for (size_t i = 0; i < names.size(); i++) {
        std::u32string name = names[i];
        if (!settled[i] && !used.insert(name).second) {
            unsigned & number = lastNumber[names[i]];
            do {
                const std::string digits = std::to_string(++number);
                if (digits.size() > maxLength) {
                    report_fatal_error("--field-name-max-length is too small for distinct field names");
                }
                name = names[i].substr(0, std::min(names[i].size(), maxLength - digits.size()));
                name.append(digits.begin(), digits.end());
            } while (!used.insert(name).second);
        }
        fieldNames.push_back(util::utf32ToUTF8(name));
    }
    return fieldNames;
}

//  A field name as a JSON string: '"' and '\\' escaped, and the control
//  characters (a quoted CSV header may contain line ends) as escapes.
static std::string JSONstring(const std::string & name) {
    std::string str = "\"";
    for (const char c : name) {
        switch (c) {
            case '"': str += "\\\""; break;
            case '\\': str += "\\\\"; break;
            case '\b': str += "\\b"; break;
            case '\f': str += "\\f"; break;
            case '\n': str += "\\n"; break;
            case '\r': str += "\\r"; break;
            case '\t': str += "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 0x20) {
                    char escape[7];
                    snprintf(escape, sizeof(escape), "\\u%04x", static_cast<unsigned>(c));
                    str += escape;
                } else {
                    str += c;
                }
        }
    }
    return str + "\"";
}

std::vector<std::string> JSONfieldPrefixes(std::vector<std::string> fieldNames) {
    std::vector<std::string> tmp;
    if (fieldNames.size() == 0) return tmp;
    for (unsigned i = 0; i < fieldNames.size(); i++) {
        tmp.push_back(JSONstring(fieldNames[i]) + ":");
    }
    tmp[0] = "{" + tmp[0];
    return tmp;
}

//
//  JSON_Expansion_Candidates
//
//  Certain characters must be expanded into escape sequences if they
//  are to be included in JSON data strings.   JSON_Expansion_Candidates
//  returns a mask identifying all CSV characters that potentially need
//  such expansion by excluding certain reserved CSV characters:
//  (a) CR and LF outside of CSV quoted strings
//  (b) quote marks (including paired quote marks within strings)
//  Paired quote marks within CSV data do not expand, but just
//  require the translation of the first quote mark to a backslash escape.
//

class JSON_ExpansionCandidates : public PabloKernel {
public:
    JSON_ExpansionCandidates(LLVMTypeSystemInterface & ts, StreamSet * csvCCs, StreamSet * quotedData,
        StreamSet * candidates)
        : PabloKernel(ts, "JSON_ExpansionCandidates",
                      {Binding{"csvCCs", csvCCs},
                       Binding{"quotedData", quotedData}},
                      {Binding{"candidates", candidates}}) {}
protected:
    void generatePabloMethod() override;
};

void JSON_ExpansionCandidates::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> csvCCs = getInputStreamSet("csvCCs");
    std::vector<PabloAST *> quotedData = getInputStreamSet("quotedData");
    PabloAST * outsideOfQuotes =  pb.createNot(quotedData[0]);
    PabloAST * CSV_reserved = pb.createAnd(pb.createOr(csvCCs[csv::markCR], csvCCs[csv::markLF]), outsideOfQuotes);
    CSV_reserved = pb.createOr(CSV_reserved, csvCCs[csv::markDQ]);
    PabloAST * candidates = pb.createInFile(pb.createNot(CSV_reserved));
    pb.createAssign(pb.createExtract(getOutputStreamVar("candidates"), pb.getInteger(0)), candidates);
}

class CSVdataFieldMask : public PabloKernel {
public:
    CSVdataFieldMask(LLVMTypeSystemInterface & ts, StreamSet * csvMarks, StreamSet * recordSeparators,
        StreamSet * toKeep, bool deleteHeader = true)
        : PabloKernel(ts, "CSVdataFieldMask" + std::to_string(deleteHeader),
                      {Binding{"csvMarks", csvMarks, FixedRate(), LookAhead(1)},
                       Binding{"recordSeparators", recordSeparators}},
                      {Binding{"toKeep", toKeep}})
    , mDeleteHeader(deleteHeader) {}
protected:
    void generatePabloMethod() override;
    bool mDeleteHeader;
};

void CSVdataFieldMask::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> csvMarks = getInputStreamSet("csvMarks");
    PabloAST * recordMarks = pb.createExtract(getInputStreamVar("recordSeparators"), pb.getInteger(0));
    PabloAST * CRbeforeLF = pb.createAnd(csvMarks[csv::markCR], pb.createLookahead(csvMarks[csv::markLF], 1));
    PabloAST * toDelete = CRbeforeLF;
    if (mDeleteHeader) {
        PabloAST * afterHeader = pb.createMatchStar(pb.createAdvance(recordMarks, 1), pb.createOnes());
        toDelete = pb.createOr(toDelete, pb.createNot(afterHeader));
    }
    PabloAST * toKeep = pb.createInFile(pb.createNot(toDelete));
    pb.createAssign(pb.createExtract(getOutputStreamVar("toKeep"), pb.getInteger(0)), toKeep);
}

class QuoteEscape2Backslash : public PabloKernel {
public:
    QuoteEscape2Backslash(LLVMTypeSystemInterface & ts, StreamSet * quotedData, StreamSet * basis,
                         StreamSet * translatedBasis)
        : PabloKernel(ts, std::string("QuoteEscape2Backslash") + (codegen::DebugOptionIsSet(codegen::DisableInOutAttributes) ? "-InOut" : ""),
                      {Binding{"quotedData", quotedData}, Binding{"basis", basis}},
                      {}) {
    mUseInOut = !codegen::DebugOptionIsSet(codegen::DisableInOutAttributes);
    if (mUseInOut) {
        mOutputStreamSets.push_back(Binding{"translatedBasis", translatedBasis, FixedRate(), InOut("basis")});
    } else {
        mOutputStreamSets.push_back(Binding{"translatedBasis", translatedBasis});
    }
}
protected:
    void generatePabloMethod() override;
private:
    bool mUseInOut;
};

void QuoteEscape2Backslash::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * quoteEscape = getInputStreamSet("quotedData")[1];
    auto nested = pb.createScope();
    std::vector<PabloAST *> basis = getInputStreamSet("basis");
    Var * outputVar = getOutputStreamVar("translatedBasis");
    pb.createIf(quoteEscape, nested);
    //
    // Replace the quote escape character with \ = 0x5C
    std::vector<PabloAST *> translated_basis(8, nullptr);
    PabloAST * notQuoteEscape = nested.createNot(quoteEscape);
    // Low 2 bits zeroed out whenever we have quoteEscape
    translated_basis[0] = nested.createAnd(basis[0], notQuoteEscape);
    translated_basis[1] = nested.createAnd(basis[1], notQuoteEscape);
    // Next 2 bits set whenever we have quoteEscape
    translated_basis[2] = nested.createOr(basis[2], quoteEscape);
    translated_basis[3] = nested.createOr(basis[3], quoteEscape);

    translated_basis[4] = nested.createOr(basis[4], quoteEscape);
    translated_basis[5] = nested.createAnd(basis[5], notQuoteEscape);
    translated_basis[6] = nested.createOr(basis[6], quoteEscape);
    translated_basis[7] = nested.createAnd(basis[7], notQuoteEscape);
    if (mUseInOut) {
        for (unsigned i = 0; i < 8; i++) {
            nested.createAssign(nested.createExtract(outputVar, nested.getInteger(i)), translated_basis[i]);
        } 
    } else {
        for (unsigned i = 0; i < 8; i++) {
            pb.createAssign(pb.createExtract(outputVar, pb.getInteger(i)), translated_basis[i]);
        } 
    }
}

class FinalCommaToRBracket : public PabloKernel {
public:
    FinalCommaToRBracket(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * EOFmark,
                         StreamSet * translatedBasis)
        : PabloKernel(ts, std::string("FinalCommaToRBracket") + (codegen::DebugOptionIsSet(codegen::DisableInOutAttributes) ? "-InOut" : ""),
                      {Binding{"basis", basis}, Binding{"EOFmark", EOFmark, FixedRate(), LookAhead(2)}},
                      {}) {
    mUseInOut = !codegen::DebugOptionIsSet(codegen::DisableInOutAttributes);
    if (mUseInOut) {
        mOutputStreamSets.push_back(Binding{"translatedBasis", translatedBasis, FixedRate(), InOut("basis")});
    } else {
        mOutputStreamSets.push_back(Binding{"translatedBasis", translatedBasis});
    }
}
protected:
    void generatePabloMethod() override;
    void translationLogic(PabloBuilder & pb, PabloAST * FinalCommaPos, std::vector<PabloAST *> & basis);
private:
    bool mUseInOut;
};

void FinalCommaToRBracket::translationLogic(PabloBuilder & pb, PabloAST * FinalCommaPos, std::vector<PabloAST *> & basis) {
    std::vector<PabloAST *> translated_basis(basis.size());
    Var * outputVar = getOutputStreamVar("translatedBasis");
    // Replace the comma (0x2C) character with ] = 0x5D
    pb.createAssign(pb.createExtract(outputVar, pb.getInteger(0)), pb.createOr(FinalCommaPos, basis[0]));
    for (unsigned i = 1; i < 4; i++) {
        pb.createAssign(pb.createExtract(outputVar, pb.getInteger(i)), basis[i]);
    }
    for (unsigned i = 4; i < 7; i++) {
        translated_basis[i] = pb.createXor(basis[i], FinalCommaPos, "xlated" + std::to_string(i));
        pb.createAssign(pb.createExtract(outputVar, pb.getInteger(i)), translated_basis[i]);
    }
    for (unsigned i = 7; i < basis.size(); i++) {
        pb.createAssign(pb.createExtract(outputVar, pb.getInteger(i)), basis[i]);
    }
}

void FinalCommaToRBracket::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * EOFmark = getInputStreamSet("EOFmark")[0];
    PabloAST * FinalCommaPos = pb.createLookahead(EOFmark, 2);

    std::vector<PabloAST *> basis = getInputStreamSet("basis");
    if (mUseInOut) {
        auto nested = pb.createScope();
        pb.createIf(FinalCommaPos, nested);
        translationLogic(nested, FinalCommaPos, basis);
    } else {
        translationLogic(pb, FinalCommaPos, basis);
    }
}

class CalcQuoteBixNum : public PabloKernel {
public:
    CalcQuoteBixNum(LLVMTypeSystemInterface & ts, StreamSet * stringStarts, StreamSet * stringFollows,
                         StreamSet * quoteBixNum)
        : PabloKernel(ts, std::string("CalcQuoteBixNum"),
                      {Binding{"stringStarts", stringStarts}, Binding{"stringFollows", stringFollows}},
                      {Binding{"quoteBixNum", quoteBixNum}}) {}
protected:
    void generatePabloMethod() override;
};

void CalcQuoteBixNum::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * stringStarts = getInputStreamSet("stringStarts")[0];
    PabloAST * stringFollows = getInputStreamSet("stringFollows")[0];

    std::vector<PabloAST *> insertBixNum(2);
    insertBixNum[0] = pb.createXor(stringStarts, stringFollows);
    insertBixNum[1] = pb.createAnd(stringStarts, stringFollows);
    writeOutputStreamSet("quoteBixNum", insertBixNum);
}

class EnQuote : public PabloKernel {
public:
    EnQuote(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * spreadMask,
                         StreamSet * quotedBasis)
        : PabloKernel(ts, std::string("EnQuote") + basis->shapeString(),
                      {Binding{"basis", basis}, Binding{"spreadMask", spreadMask}},
                      {Binding{"quotedBasis", quotedBasis}}) {}
protected:
    void generatePabloMethod() override;
};

void EnQuote::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> basis = getInputStreamSet("basis");
    PabloAST * spreadMask = getInputStreamSet("spreadMask")[0];
    PabloAST * quotePos = pb.createNot(spreadMask);
    //
    // Convert the nulls at quotePos to 0x22 (double quote)
    // This requires only setting bits 1 and 5
    basis[1] = pb.createOr(basis[1], quotePos);
    basis[5] = pb.createOr(basis[5], quotePos);
    writeOutputStreamSet("quotedBasis", basis);
}

class EnQuoteValues : public PabloKernel {
public:
    EnQuoteValues(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * spreadMask, StreamSet * fieldStarts, StreamSet * fieldFollows,
                         StreamSet * quotedBasis, StreamSet * remainingMask)
        : PabloKernel(ts, std::string("EnQuote") + basis->shapeString(),
                      {Binding{"basis", basis}, Binding{"spreadMask", spreadMask},
                       Binding{"fieldStarts", fieldStarts},
                       Binding{"fieldFollows", fieldFollows, FixedRate(), LookAhead(1)}},
                      {Binding{"quotedBasis", quotedBasis}, Binding{"remainingMask", remainingMask}}) {}
protected:
    void generatePabloMethod() override;
};

void EnQuoteValues::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> basis = getInputStreamSet("basis");
    PabloAST * spreadMask = getInputStreamSet("spreadMask")[0];
    PabloAST * fieldStarts = getInputStreamSet("fieldStarts")[0];
    PabloAST * fieldFollows = getInputStreamSet("fieldFollows")[0];
    PabloAST * insertedZeroes = pb.createNot(spreadMask);
    PabloAST * quotePos = pb.createAnd(pb.createOr(fieldStarts, pb.createLookahead(fieldFollows, 1)), insertedZeroes);
    //
    // Convert the nulls at quotePos to 0x22 (double quote)
    // This requires only setting bits 1 and 5
    basis[1] = pb.createOr(basis[1], quotePos);
    basis[5] = pb.createOr(basis[5], quotePos);
    PabloAST * remainingMask = pb.createOr(spreadMask, quotePos);
    writeOutputStreamSet("quotedBasis", basis);
    writeOutputStreamSet("remainingMask", std::vector<PabloAST *>{remainingMask});
}

//  The fieldFollows of the fields that begin with a quote mark: the CSV quoted
//  fields, when the quotes are given by marks (syntaxMarks[0]) rather than '"'.
class QuotedFieldFollows : public PabloKernel {
public:
    QuotedFieldFollows(LLVMTypeSystemInterface & ts, StreamSet * fieldStarts, StreamSet * fieldFollows,
                       StreamSet * syntaxMarks, StreamSet * quotedFollows)
        : PabloKernel(ts, "QuotedFieldFollows",
                      {Binding{"fieldStarts", fieldStarts}, Binding{"fieldFollows", fieldFollows},
                       Binding{"syntaxMarks", syntaxMarks}},
                      {Binding{"quotedFollows", quotedFollows}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * fieldStarts = getInputStreamSet("fieldStarts")[0];
        PabloAST * fieldFollows = getInputStreamSet("fieldFollows")[0];
        PabloAST * quoteMarks = getInputStreamSet("syntaxMarks")[0];
        PabloAST * quotedStarts = pb.createAnd(fieldStarts, quoteMarks);
        writeOutputStreamSet("quotedFollows", std::vector<PabloAST *>{pb.createScanTo(quotedStarts, fieldFollows)});
    }
};

//  The input extended by one position, a line feed (sentinel marks it), so
//  that the final record ends with a line end even if the input does not.
class AddFinalLF : public PabloKernel {
public:
    AddFinalLF(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * extended, StreamSet * sentinel)
        : PabloKernel(ts, "AddFinalLF",
                      {Binding{"basis", basis}},
                      {Binding{"extended", extended, FixedRate(), Add1()},
                       Binding{"sentinel", sentinel, FixedRate(), Add1()}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * atEOF = pb.createAtEOF(pb.createAdvance(pb.createOnes(), 1));
        std::vector<PabloAST *> basis = getInputStreamSet("basis");
        //  LF is 0x0A: bits 1 and 3.
        basis[1] = pb.createOr(basis[1], atEOF);
        basis[3] = pb.createOr(basis[3], atEOF);
        writeOutputStreamSet("extended", basis);
        writeOutputStreamSet("sentinel", std::vector<PabloAST *>{atEOF});
    }
};

//  The line feeds of blank lines (outside quotes): those at the start of the
//  data or after a line feed or a CRLF.  The sentinel line feed (AddFinalLF)
//  is one if the input ends with a line feed.
class BlankLines : public PabloKernel {
public:
    BlankLines(LLVMTypeSystemInterface & ts, StreamSet * csvCCs, StreamSet * quotedData, StreamSet * blankLFs)
        : PabloKernel(ts, "BlankLines",
                      {Binding{"csvCCs", csvCCs}, Binding{"quotedData", quotedData}},
                      {Binding{"blankLFs", blankLFs}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> csvCCs = getInputStreamSet("csvCCs");
        PabloAST * LF = csvCCs[csv::markLF];
        PabloAST * CR = csvCCs[csv::markCR];
        PabloAST * dataStart = pb.createNot(pb.createAdvance(pb.createOnes(), 1));
        PabloAST * afterLineEnd = pb.createOr3(dataStart, pb.createAdvance(LF, 1),
                                               pb.createAnd(pb.createAdvance(CR, 1), pb.createAdvance(LF, 2)));
        PabloAST * unquoted = pb.createNot(getInputStreamSet("quotedData")[0]);
        PabloAST * blank = pb.createAnd3(LF, unquoted, afterLineEnd);
        writeOutputStreamSet("blankLFs", std::vector<PabloAST *>{pb.createInFile(blank)});
    }
};

//  The first kept position of each marked field (its field start after the
//  deletions of toKeep).
class FirstKeptPositions : public PabloKernel {
public:
    FirstKeptPositions(LLVMTypeSystemInterface & ts, StreamSet * starts, StreamSet * toKeep, StreamSet * firstKept)
        : PabloKernel(ts, "FirstKeptPositions",
                      {Binding{"starts", starts}, Binding{"toKeep", toKeep}},
                      {Binding{"firstKept", firstKept}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * toKeep = getInputStreamSet("toKeep")[0];
        PabloAST * firstKept = pb.createScanThru(getInputStreamSet("starts")[0], pb.createNot(toKeep));
        writeOutputStreamSet("firstKept", std::vector<PabloAST *>{pb.createAnd(firstKept, toKeep)});
    }
};

//  The literal follows, but not those of the fields starting at stringStarts.
class ExcludeStringFields : public PabloKernel {
public:
    ExcludeStringFields(LLVMTypeSystemInterface & ts, StreamSet * literalFollows, StreamSet * stringStarts,
                        StreamSet * fieldFollows, StreamSet * remaining)
        : PabloKernel(ts, "ExcludeStringFields",
                      {Binding{"literalFollows", literalFollows}, Binding{"stringStarts", stringStarts},
                       Binding{"fieldFollows", fieldFollows}},
                      {Binding{"remaining", remaining}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * stringFollows = pb.createScanTo(getInputStreamSet("stringStarts")[0], getInputStreamSet("fieldFollows")[0]);
        PabloAST * remaining = pb.createAnd(getInputStreamSet("literalFollows")[0], pb.createNot(stringFollows));
        writeOutputStreamSet("remaining", std::vector<PabloAST *>{remaining});
    }
};

//  With syntaxMarks, the fields already quoted are those beginning with a quote
//  mark; a '"' in the data (a field such as "abc" with another quote character)
//  is escaped, and its field quoted.
//  The fields starting at stringFieldStarts (if given) are strings, whatever their data.
StreamSet * QuoteInsertionBixNum(PipelineBuilder & P, StreamSet * BasisBits, StreamSet * fieldStarts, StreamSet * fieldFollows,
                                 StreamSet * syntaxMarks = nullptr, StreamSet * stringFieldStarts = nullptr) {
    StreamSet * literalMatches = P.CreateStreamSet(1);
    json::JSON_ValueKind no_quotes_needed_set =
        static_cast<json::JSON_ValueKind>(json::NullLiteral|
                                          json::NumericLiteral|
                                          json::TrueLiteral|
                                          json::FalseLiteral|
                                          (syntaxMarks ? 0u : unsigned(json::QuotedString)));

    JSON_Value_Matching(P, no_quotes_needed_set, BasisBits, fieldStarts, fieldFollows, literalMatches);
    if (syntaxMarks) {
        StreamSet * quotedFollows = P.CreateStreamSet(1);
        P.CreateKernelCall<QuotedFieldFollows>(fieldStarts, fieldFollows, syntaxMarks, quotedFollows);
        StreamSet * allMatches = P.CreateStreamSet(1);
        OrCombine(P, literalMatches, quotedFollows, allMatches);
        literalMatches = allMatches;
    }

    StreamSet * literalFollows = P.CreateStreamSet(1);
    P.CreateKernelCall<MatchedLinesKernel>(literalMatches, fieldFollows, literalFollows);
    if (stringFieldStarts) {
        StreamSet * remaining = P.CreateStreamSet(1);
        P.CreateKernelCall<ExcludeStringFields>(literalFollows, stringFieldStarts, fieldFollows, remaining);
        literalFollows = remaining;
    }
    SHOW_STREAM(literalFollows);

    StreamSet * stringFollows = P.CreateStreamSet(1);
    XorCombine(P, literalFollows, fieldFollows, stringFollows);
    SHOW_STREAM(stringFollows);

    StreamSet * stringsByField = P.CreateStreamSet(1);
    FilterByMask(P, fieldFollows, stringFollows, stringsByField);
    SHOW_STREAM(stringsByField);

    StreamSet * const stringStarts = P.CreateStreamSet(1);
    SpreadByMask(P, fieldStarts, stringsByField, stringStarts);
    SHOW_STREAM(stringStarts);

    StreamSet * const quoteInsertBixNum = P.CreateStreamSet(2);
    P.CreateKernelCall<CalcQuoteBixNum>(stringStarts, stringFollows, quoteInsertBixNum);
    SHOW_BIXNUM(quoteInsertBixNum);
    return quoteInsertBixNum;
}

void JSON_Value_Quoting(PipelineBuilder & P, StreamSet * BasisBits, StreamSet * fieldStarts, StreamSet * fieldFollows, StreamSet * QuotedBasis) {
    StreamSet * const quoteInsertBixNum = QuoteInsertionBixNum(P, BasisBits, fieldStarts, fieldFollows);

    StreamSet * const BasisSpreadMask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, quoteInsertBixNum, BasisSpreadMask, kernel::InsertPosition::Before);
    SHOW_STREAM(BasisSpreadMask);

    StreamSet * ExpandedBasis = P.CreateStreamSet(BasisBits->getNumElements());
    SpreadByMask(P, BasisSpreadMask, BasisBits, ExpandedBasis);

    P.CreateKernelCall<EnQuote>(ExpandedBasis, BasisSpreadMask, QuotedBasis);
    SHOW_BIXNUM(QuotedBasis);
}

CSVFunctionType generatePipeline(CPUDriver & driver, const std::vector<std::string> & templateStrs) {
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
    SHOW_BYTES(ByteStream);

    //  The Parabix basis bits representation is created by the Parabix S2P kernel.
    //  S2P stands for serial-to-parallel.
    StreamSet * InputBasis = P.CreateStreamSet(8);
    Selected_S2P(P, ByteStream, InputBasis);
    //  The input made well-formed UTF-8, as --input-errors says.
    StreamSet * const WellFormedBasis = WellFormedUTF8(P, InputBasis);
    //  A final line feed, deleted below (toKeep) if the input has one.
    StreamSet * BasisBits = P.CreateStreamSet(8);
    StreamSet * sentinel = P.CreateStreamSet(1);
    P.CreateKernelCall<AddFinalLF>(WellFormedBasis, BasisBits, sentinel);
    SHOW_BIXNUM(BasisBits);

    csv::CSV_Parser parser(P, csv::QuoteChar, csv::FieldDelimiter);

    parser.setSource(BasisBits);

    StreamSet * toKeep = P.CreateStreamSet(1);
    P.CreateKernelCall<CSVdataFieldMask>(parser.getCsvCCs(), parser.getLineEnds(), toKeep, csv::HeaderSpec == "");
    //  The spaces outside the quotes of quoted fields are deleted, and the
    //  quotes of malformed fields (such as "a" x), whose data become strings.
    toKeep = csv::ClearPositions(P, toKeep, parser.getOuterSpaces());
    toKeep = csv::ClearPositions(P, toKeep, parser.getMalformedQuotes());
    //  Blank lines are not records (nor is the sentinel after a final line feed).
    StreamSet * blankLFs = P.CreateStreamSet(1);
    P.CreateKernelCall<BlankLines>(parser.getCsvCCs(), parser.getQuotedData(), blankLFs);
    toKeep = csv::ClearPositions(P, toKeep, blankLFs);
    SHOW_STREAM(toKeep);

    //  The quote character and delimiter become the JSON '"' and ',' (if they
    //  are not), and the quotes and fields are thereafter parsed at the marks
    //  of the original quotes and delimiters: the delimiters within the quotes
    //  of a malformed field remain data when its quotes are deleted.
    StreamSet * syntaxMarks = nullptr;
    StreamSet * unfilteredMarks = nullptr;
    {
        StreamSet * translatedBasis = P.CreateStreamSet(8);
        StreamSet * allSyntaxMarks = P.CreateStreamSet(2);
        StreamSet * keepMask = P.CreateStreamSet(1);
        csv::StandardSyntax(P, BasisBits, parser.getQuotedData(), toKeep, csv::QuoteChar, csv::FieldDelimiter,
                            translatedBasis, allSyntaxMarks, keepMask);
        SHOW_BIXNUM(allSyntaxMarks);
        BasisBits = translatedBasis;
        toKeep = keepMask;
        syntaxMarks = P.CreateStreamSet(2);
        unfilteredMarks = allSyntaxMarks;
    }
    //  The malformed fields are strings (a field such as "1"2 is not a number).
    StreamSet * malformedKept = P.CreateStreamSet(1);
    P.CreateKernelCall<FirstKeptPositions>(parser.getMalformedStarts(), toKeep, malformedKept);
    StreamSet * malformedStarts = P.CreateStreamSet(1);
    StreamSet * filteredBasis = P.CreateStreamSet(8);
    FilterByMask(P, toKeep, {unfilteredMarks, malformedKept, BasisBits}, {syntaxMarks, malformedStarts, filteredBasis});
    SHOW_BIXNUM(filteredBasis);

    BasisBits = filteredBasis;
    parser.setSource(BasisBits, syntaxMarks);
    StreamSet * fieldStarts = parser.getFieldStarts();
    StreamSet * fieldFollows = parser.getFieldFollows();

    StreamSet * const quoteInsertBixNum = QuoteInsertionBixNum(P, BasisBits, fieldStarts, fieldFollows, syntaxMarks, malformedStarts);
    StreamSet * expansionCandidates = P.CreateStreamSet(1);
    P.CreateKernelCall<JSON_ExpansionCandidates>(parser.getCsvCCs(), parser.getQuotedData(), expansionCandidates);
    StreamSet * escapeInsertBixNum = json::EscapeSequenceExpansionBixNum(P, BasisBits, expansionCandidates);

    StreamSet * combinedInsertBixNum = P.CreateStreamSet(3); // Three significant bits suffice.
    P.CreateKernelCall<bixnum::Add>(quoteInsertBixNum, escapeInsertBixNum, combinedInsertBixNum);

    StreamSet * const spreadMask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, combinedInsertBixNum, spreadMask, kernel::InsertPosition::Before);
    SHOW_STREAM(spreadMask);

    StreamSet * ExpandedBasis = P.CreateStreamSet(BasisBits->getNumElements());
    SpreadByMask(P, spreadMask, BasisBits, ExpandedBasis);

    // Parse the expanded stream
    StreamSet * expandedSyntaxMarks = nullptr;
    if (syntaxMarks) {
        expandedSyntaxMarks = P.CreateStreamSet(2);
        SpreadByMask(P, spreadMask, syntaxMarks, expandedSyntaxMarks);
    }
    parser.setSource(ExpandedBasis, expandedSyntaxMarks);

    fieldStarts = parser.getFieldStarts();
    fieldFollows = parser.getFieldFollows();

    StreamSet * QuotedBasis = P.CreateStreamSet(filteredBasis->getNumElements());
    StreamSet * remainingSpreadMask = P.CreateStreamSet(1);
    P.CreateKernelCall<EnQuoteValues>(ExpandedBasis, spreadMask, fieldStarts, fieldFollows, QuotedBasis, remainingSpreadMask);

    StreamSet * translatedBasis = P.CreateStreamSet(8);
    P.CreateKernelCall<QuoteEscape2Backslash>(parser.getQuotedData(), QuotedBasis, translatedBasis);
    SHOW_BIXNUM(translatedBasis);
    BasisBits = translatedBasis;

    StreamSet * EscapedBasis = P.CreateStreamSet(BasisBits->getNumElements());
    json::EscapeStringTranslation(P, BasisBits, remainingSpreadMask, EscapedBasis);
    SHOW_BIXNUM(EscapedBasis);
    BasisBits = EscapedBasis;

    std::vector<uint64_t> insertionAmts;
    unsigned maxInsertAmt = 0;
    for (auto & s : templateStrs) {
        unsigned insertAmt = s.size();
        insertionAmts.push_back(insertAmt);
        if (insertAmt > maxInsertAmt) maxInsertAmt = insertAmt;
    }
    const unsigned insertLengthBits = ceil_log2(maxInsertAmt+1);

    StreamSet * PrefixLgths = P.CreateRepeatingBixNum(insertLengthBits, insertionAmts, TestDynamicRepeatingFile);

    StreamSet * PrefixInsertBixNum = P.CreateStreamSet(insertLengthBits);
    SpreadByMask(P, fieldStarts, PrefixLgths, PrefixInsertBixNum);
    SHOW_BIXNUM(PrefixInsertBixNum);

    std::vector<uint64_t> fieldSuffixLgths;
    for (unsigned i = 0; i < templateStrs.size() - 1; i++) {
        fieldSuffixLgths.push_back(0);
    }
    // Insertion of |},| to terminate each record
    fieldSuffixLgths.push_back(2);

    const unsigned suffixLgthBits = 2;  // insert 1-3 characters.
    StreamSet * RepeatingSuffixLgths = P.CreateRepeatingBixNum(suffixLgthBits, fieldSuffixLgths, TestDynamicRepeatingFile);

    StreamSet * SuffixInsertBixNum = P.CreateStreamSet(suffixLgthBits);
    SpreadByMask(P, fieldFollows, RepeatingSuffixLgths, SuffixInsertBixNum);
    SHOW_BIXNUM(SuffixInsertBixNum);

    StreamSet * InsertBixNum = P.CreateStreamSet(ceil_log2(maxInsertAmt+suffixLgthBits+1));
    P.CreateKernelCall<bixnum::Add>(PrefixInsertBixNum, SuffixInsertBixNum, InsertBixNum);
    SHOW_BIXNUM(InsertBixNum);

    StreamSet * const BasisSpreadMask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, InsertBixNum, BasisSpreadMask, kernel::InsertPosition::Before);
    SHOW_STREAM(BasisSpreadMask);
    
    std::vector<uint64_t> templateBytes;
    for (unsigned i = 0; i < templateStrs.size(); i++) {
        for (auto ch : templateStrs[i]) {
            templateBytes.push_back(static_cast<uint64_t>(ch));
        }
        if (i == templateStrs.size() - 1) {
            templateBytes.push_back(static_cast<uint64_t>('}'));
            templateBytes.push_back(static_cast<uint64_t>(','));
        }
    }
    StreamSet * TemplateBasis = P.CreateRepeatingBixNum(8, templateBytes, TestDynamicRepeatingFile);

    StreamSet * MergedBasis = P.CreateStreamSet(8);
    MergeByMask(P, BasisSpreadMask, BasisBits, TemplateBasis, MergedBasis);
    SHOW_BIXNUM(MergedBasis);

    StreamSet * EOFmark = P.CreateStreamSet(1);
    P.CreateKernelCall<EOFbit>(MergedBasis, EOFmark);
    StreamSet * FinalBasis = P.CreateStreamSet(8);
    P.CreateKernelCall<FinalCommaToRBracket>(MergedBasis, EOFmark, FinalBasis);

    StreamSet * Instantiated = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(FinalBasis, Instantiated);
    P.CreateKernelCall<FDSinkKernel>(P.getInputScalar("outputFD"), Instantiated);
    return P.compile();
}

int main(int argc, char *argv[]) {
    llvm_shutdown_obj shutdown;
    csv::InitializeCommandLineInterface(argc, argv, /*columnSelection=*/false, /*inputErrors=*/true, &csv2jsonOptions);
    if (kernel::CheckInputRequested()) {
        return kernel::CheckInput(csv::inputFile);
    }
    if (FieldNameMaxLength == 0) {
        report_fatal_error("--field-name-max-length must be at least 1");
    }

    //  The input is read twice (its first line for the headers), so the
    //  standard input is copied to a temporary file if it is a pipe.
    toolio::Input in;
    if (!toolio::openSeekableInput(csv::inputFile, in) || !toolio::openOutput()) {
        return csv::InternalFailureCode;
    }
    std::vector<std::string> headers = csv::get_CSV_headers(in);
    if (!csv::hasDataRecords(in)) {
        //  No records: an empty array (the pipeline places the closing ']'
        //  after the last record).
        toolio::out() << "[]\n";
        const bool aborted = kernel::ReportInputErrors(in);
        toolio::closeInput(in);
        if (!toolio::finishOutput()) return csv::InternalFailureCode;
        return aborted ? kernel::InputErrorsExitCode : csv::SuccessExitCode;
    }

    const auto templateStrs = JSONfieldPrefixes(JSONfieldNames(headers, FieldNameMaxLength));
    std::string templatePrologue = "[\n";
    //  A CPU driver is capable of compiling and running Parabix programs on the CPU.
    CPUDriver driver("csv_function");
    //  Build and compile the Parabix pipeline by calling the Pipeline function above.
    CSVFunctionType fn = generatePipeline(driver, templateStrs);
    //  The compiled function "fn" can now be used.  It takes whether to map
    //  the input, and the input and output file descriptors.
    #ifdef REPORT_PAPI_TESTS
    papi::PapiCounter<4> jitExecution{{PAPI_L3_TCM, PAPI_L3_TCA, PAPI_TOT_INS, PAPI_TOT_CYC}};
    // papi::PapiCounter<3> jitExecution{{PAPI_FUL_ICY, PAPI_STL_CCY, PAPI_RES_STL}};
    jitExecution.start();
    #endif
    //  Run the pipeline, after the prologue (written before the pipeline writes)
    toolio::out() << templatePrologue;
    toolio::out().flush();
    fn(in.useMMap, in.fd, toolio::outputFD());
    const bool aborted = kernel::ReportInputErrors(in);
    toolio::closeInput(in);
    #ifdef REPORT_PAPI_TESTS
    jitExecution.stop();
    jitExecution.write(std::cerr);
    #endif
    if (!toolio::finishOutput()) return csv::InternalFailureCode;
    return aborted ? kernel::InputErrorsExitCode : csv::SuccessExitCode;
}
