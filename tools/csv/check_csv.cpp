/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 *
 *  check_csv: checks the syntax of a CSV file, the number of fields of each of
 *  its records, and the values of its columns against the regular expressions
 *  of a pattern file (see README-csv.md).
 */

#include <algorithm>
#include <cstring>
#include <cstdio>
#include <fstream>
#include <iostream>
#include <map>
#include <sstream>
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
#include <re/adt/adt.h>
#include <re/adt/re_re.h>
#include <re/parse/parser.h>
#include <re/unicode/regex_passes.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/io/source_kernel.h>
#include <kernel/scan/index_generator.h>
#include <kernel/scan/line_number_generator.h>
#include <kernel/scan/reader.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/unicode/utf8_decoder.h>
#include <pablo/pablo.h>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <toolchain/fileutil.h>
#include <re/toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <util/utf_convert.h>

using namespace kernel;
using namespace llvm;
using namespace pablo;

static codegen::OptionCategory CheckOptions("check_csv Options", "These options control the checks of check_csv.");
static cl::opt<std::string> PatternFile("patterns", cl::desc("Pattern CSV file: FieldName or FieldName_RE, and Value_RE"),
                                        cl::cat(CheckOptions));
static cl::alias PatternFileA("p", cl::desc("Alias for --patterns"), cl::aliasopt(PatternFile), cl::cat(CheckOptions), cl::NotHidden);
static cl::opt<unsigned> MaxErrors("max-errors", cl::desc("The most errors to report (0: all)"), cl::init(100), cl::cat(CheckOptions));

//  The exit code of a check that found errors.
constexpr int ErrorsFoundCode = 1;

//  The kinds of errors, as the pipeline codes them (the low 3 bits of a code;
//  the bits above are a column number, or a count of fields).
enum ErrorKind : unsigned {ValueError = 1, MalformedField = 2, TooFewFields = 3, TooManyFields = 4, UnclosedQuote = 5};
constexpr unsigned KindBits = 3;
//  The bits of a code (P2S21Kernel).
constexpr unsigned CodeBits = 21;

static unsigned bitsFor(unsigned n) {
    unsigned k = 1;
    while ((n >> k) != 0) k++;
    return k;
}

//
//  The pattern file.  It is read as RFC 4180 CSV (comma, double quote; spaces
//  around a quoted field are ignored, as in the header line of the tools).
//
struct PatternRow {
    unsigned line;          // of the pattern file
    std::string field;      // the FieldName, or the FieldName_RE
    std::string valueRE;
};

[[noreturn]] static void patternFailure(const std::string & msg) {
    llvm::errs() << "check_csv: " << PatternFile << ": " << msg << "\n";
    exit(csv::UsageErrorCode);
}

static std::string trimSpaces(const std::string & s) {
    size_t b = 0, e = s.size();
    while (b < e && (s[b] == ' ' || s[b] == '\t')) b++;
    while (e > b && (s[e - 1] == ' ' || s[e - 1] == '\t')) e--;
    return s.substr(b, e - b);
}

//  The records of a CSV text, each with the line on which it starts.
static std::vector<std::pair<unsigned, std::vector<std::string>>> parsePatternCSV(const std::string & text) {
    std::vector<std::pair<unsigned, std::vector<std::string>>> records;
    size_t i = 0;
    unsigned line = 1;
    const size_t n = text.size();
    while (i < n) {
        const unsigned recordLine = line;
        std::vector<std::string> fields;
        for (;;) {
            //  One field.
            std::string field;
            size_t j = i;
            while (j < n && (text[j] == ' ' || text[j] == '\t')) j++;
            if (j < n && text[j] == '"') {
                j++;
                for (;;) {
                    if (j >= n) patternFailure("line " + std::to_string(recordLine) + ": a quoted field is not closed");
                    if (text[j] == '"') {
                        if (j + 1 < n && text[j + 1] == '"') {
                            field += '"';
                            j += 2;
                        } else {
                            j++;
                            break;
                        }
                    } else {
                        if (text[j] == '\n') line++;
                        field += text[j++];
                    }
                }
                while (j < n && (text[j] == ' ' || text[j] == '\t')) j++;
                if (j < n && text[j] != ',' && text[j] != '\n' && text[j] != '\r') {
                    patternFailure("line " + std::to_string(line) + ": text after the closing quote of a field");
                }
            } else {
                while (j < n && text[j] != ',' && text[j] != '\n' && text[j] != '\r') {
                    if (text[j] == '"') patternFailure("line " + std::to_string(line) + ": a quote within an unquoted field");
                    j++;
                }
                field = trimSpaces(text.substr(i, j - i));
            }
            fields.push_back(field);
            i = j;
            if (i < n && text[i] == ',') {
                i++;
                continue;
            }
            if (i < n && text[i] == '\r') i++;
            if (i < n && text[i] == '\n') {
                i++;
                line++;
            }
            break;
        }
        //  Blank lines are ignored.
        if (!(fields.size() == 1 && fields[0].empty())) {
            records.emplace_back(recordLine, std::move(fields));
        }
    }
    return records;
}

static std::vector<PatternRow> readPatterns(bool & byRE) {
    std::ifstream f(PatternFile.c_str(), std::ios::binary);
    if (!f.is_open()) {
        llvm::errs() << "check_csv: cannot open the pattern file " << PatternFile << "\n";
        exit(csv::UsageErrorCode);
    }
    std::stringstream ss;
    ss << f.rdbuf();
    std::string text = ss.str();
    if (text.compare(0, 3, "\xEF\xBB\xBF") == 0) text.erase(0, 3);   // a byte order mark
    const auto records = parsePatternCSV(text);
    if (records.empty()) patternFailure("no header line");
    const auto & header = records[0].second;
    if (header.size() != 2 || (header[0] != "FieldName" && header[0] != "FieldName_RE") || header[1] != "Value_RE") {
        patternFailure("the header line must be FieldName,Value_RE or FieldName_RE,Value_RE");
    }
    byRE = (header[0] == "FieldName_RE");
    std::vector<PatternRow> rows;
    for (size_t r = 1; r < records.size(); r++) {
        if (records[r].second.size() != 2) {
            patternFailure("line " + std::to_string(records[r].first) + ": " + std::to_string(records[r].second.size()) +
                           " fields, expected 2");
        }
        rows.push_back(PatternRow{records[r].first, records[r].second[0], records[r].second[1]});
    }
    return rows;
}

//  A Value_RE for the fields of a CSV: matched to the whole of the data of a
//  field (without the quotes of a quoted field and the spaces outside them),
//  with each quote character of the RE matching the pair of quotes that stands
//  for it within quotes (as grepcsv --field-match).
static re::RE * fieldRE(re::RE * re) {
    re::RE * xfrmedRE = resolveModesAndExternalSymbols(re, matchingLineNumbers);
    xfrmedRE = csv::DoubleQuoteEscape(csv::QuoteChar).transformRE(xfrmedRE);
    return re::makeSeq({re::makeStart(), xfrmedRE, re::makeEnd()});
}

//  Whether a column name has a line break (it is then matched by no FieldName_RE:
//  the names are matched as the lines of a buffer).
static bool hasLineBreak(const std::string & name) {
    return name.find_first_of("\r\n") != std::string::npos;
}

//  The fatal errors of an RE of the pattern file (parsing, or a feature that
//  the engine does not support) are reported with its line and column.
static void patternREContext(unsigned line, const char * column) {
    static std::string prefix;
    prefix = "check_csv: " + PatternFile + ":" + std::to_string(line) + ": " + column + ": ";
    codegen::SetFatalErrorReporting(prefix.c_str(), csv::UsageErrorCode);
}

static void endPatternREContext() {
    codegen::SetFatalErrorReporting("Parabix csv error: ", csv::InternalFailureCode);
}

//
//  The columns: for each column of the input, the Value_RE group that checks
//  it (the first pattern row whose FieldName is its name, or whose FieldName_RE
//  matches the whole of its name), or -1.
//
struct ColumnChecks {
    std::vector<int> groupOf;               // per column
    std::vector<std::string> groupRE;       // per group: the Value_RE
    std::vector<unsigned> groupLine;        // per group: the line of the pattern file
};

static ColumnChecks assignColumns(const std::vector<std::string> & headers, const std::vector<PatternRow> & rows, bool byRE) {
    ColumnChecks checks;
    checks.groupOf.assign(headers.size(), -1);
    std::map<std::string, int> groupByRE;
    //  The names, one per line, for matching by FieldName_RE.
    std::string names;
    if (byRE) {
        for (const auto & h : headers) names += (hasLineBreak(h) ? std::string() : h) + "\n";
    }
    std::vector<char, AlignedAllocator<char, 64>> buffer(names.begin(), names.end());
    for (const auto & row : rows) {
        std::vector<unsigned> cols;
        if (byRE) {
            patternREContext(row.line, "FieldName_RE");
            re::RE * nameRE = re::RE_Parser::parse(row.field);
            nameRE = resolveModesAndExternalSymbols(nameRE, matchingLineNumbers);
            nameRE = re::makeSeq({re::makeStart(), nameRE, re::makeEnd()});
            for (const uint64_t l : matchingLineNumbers(nameRE, buffer.data(), buffer.size())) {
                if (l < headers.size() && !hasLineBreak(headers[l])) cols.push_back(static_cast<unsigned>(l));
            }
            endPatternREContext();
        } else {
            for (unsigned c = 0; c < headers.size(); c++) {
                if (headers[c] == row.field) cols.push_back(c);
            }
        }
        if (cols.empty()) {
            llvm::errs() << "check_csv: " << PatternFile << ":" << row.line << ": warning: no column " <<
                            (byRE ? "name matches " : "is named ") << row.field << "\n";
        }
        for (const unsigned c : cols) {
            if (checks.groupOf[c] >= 0) continue;   // the first row that applies
            auto f = groupByRE.find(row.valueRE);
            int g;
            if (f == groupByRE.end()) {
                g = static_cast<int>(checks.groupRE.size());
                groupByRE.emplace(row.valueRE, g);
                checks.groupRE.push_back(row.valueRE);
                checks.groupLine.push_back(row.line);
            } else {
                g = f->second;
            }
            checks.groupOf[c] = g;
        }
    }
    return checks;
}

//
//  The columns of the records.  Each record is followed through its first N
//  fields, a field at a time: colNums marks the field starts of those fields
//  with their column numbers (1 to N); a record that ends before its Nth field
//  has its line end marked in shortEnds, with its number of fields in
//  shortCounts; a record with more than N fields has the start of its field
//  N+1 marked in longStarts.  groupStarts[g] marks the field starts of the
//  columns checked by the Value_RE of group g, in the records after the header
//  line if it is in the input, and allGroupStarts those of all the groups.
//  The record at the sentinel (the empty record after a final line end) is not
//  a record.
//
class CheckCSV_Columns : public PabloKernel {
public:
    CheckCSV_Columns(LLVMTypeSystemInterface & ts, StreamSet * csvCCs, StreamSet * quotedData,
                     StreamSet * fieldStarts, StreamSet * recordSeparators, StreamSet * sentinel,
                     StreamSet * colNums, StreamSet * shortEnds, StreamSet * shortCounts, StreamSet * longStarts,
                     const std::vector<StreamSet *> & groupStarts, StreamSet * allGroupStarts,
                     const std::vector<int> & groupOf, bool headerInInput)
    : PabloKernel(ts, makeName(groupOf, headerInInput),
                  {Binding{"csvCCs", csvCCs}, Binding{"quotedData", quotedData},
                   Binding{"fieldStarts", fieldStarts}, Binding{"recordSeparators", recordSeparators},
                   Binding{"sentinel", sentinel}},
                  makeOutputs(colNums, shortEnds, shortCounts, longStarts, groupStarts, allGroupStarts))
    , mGroupOf(groupOf), mGroups(groupStarts.size()), mHeaderInInput(headerInInput) {}
protected:
    void generatePabloMethod() override;
private:
    static std::string makeName(const std::vector<int> & groupOf, bool headerInInput) {
        //  The groups of the columns, as runs: g*k (k columns of group g, -1 for none).
        std::string name = "CheckCSV_Columns_" + std::to_string(groupOf.size()) + (headerInInput ? "h" : "d");
        for (size_t i = 0; i < groupOf.size(); ) {
            size_t j = i;
            while (j < groupOf.size() && groupOf[j] == groupOf[i]) j++;
            name += "_" + std::to_string(groupOf[i]);
            if (j - i > 1) name += "x" + std::to_string(j - i);
            i = j;
        }
        return name;
    }
    static Bindings makeOutputs(StreamSet * colNums, StreamSet * shortEnds, StreamSet * shortCounts, StreamSet * longStarts,
                                const std::vector<StreamSet *> & groupStarts, StreamSet * allGroupStarts) {
        Bindings b{Binding{"colNums", colNums}, Binding{"shortEnds", shortEnds},
                   Binding{"shortCounts", shortCounts}, Binding{"longStarts", longStarts},
                   Binding{"allGroupStarts", allGroupStarts}};
        for (unsigned g = 0; g < groupStarts.size(); g++) {
            b.push_back(Binding{"group" + std::to_string(g), groupStarts[g]});
        }
        return b;
    }
    const std::vector<int> mGroupOf;
    const unsigned mGroups;
    const bool mHeaderInInput;
};

void CheckCSV_Columns::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> csvMarks = getInputStreamSet("csvCCs");
    PabloAST * quoted = getInputStreamSet("quotedData")[0];
    PabloAST * fieldStarts = getInputStreamSet("fieldStarts")[0];
    PabloAST * recordSeparators = getInputStreamSet("recordSeparators")[0];
    PabloAST * sentinel = getInputStreamSet("sentinel")[0];
    PabloAST * delimiters = pb.createAnd(csvMarks[csv::markComma], pb.createNot(quoted));
    PabloAST * fieldFinals = pb.createOr(delimiters, recordSeparators);
    PabloAST * recordStarts = pb.createNot(pb.createAdvance(pb.createNot(recordSeparators), 1));
    recordStarts = pb.createInFile(pb.createAnd(recordStarts, pb.createNot(sentinel)));
    //  (Field starts are the positions after field finals: a record start is one.)
    recordStarts = pb.createAnd(recordStarts, fieldStarts);
    //  The positions after the header line.
    PabloAST * dataMask = mHeaderInInput ? pb.createMatchStar(pb.createAdvance(recordSeparators, 1), pb.createOnes())
                                         : pb.createOnes();
    const unsigned N = mGroupOf.size();
    const unsigned K = bitsFor(N);
    std::vector<PabloAST *> colNums(K, pb.createZeroes());
    std::vector<PabloAST *> shortCounts(K, pb.createZeroes());
    std::vector<PabloAST *> groups(mGroups, pb.createZeroes());
    PabloAST * shortEnds = pb.createZeroes();
    PabloAST * longStarts = pb.createZeroes();
    PabloAST * m = recordStarts;
    for (unsigned c = 0; c < N; c++) {
        const unsigned colNo = c + 1;
        for (unsigned j = 0; j < K; j++) {
            if ((colNo >> j) & 1) colNums[j] = pb.createOr(colNums[j], m);
        }
        if (mGroupOf[c] >= 0) {
            groups[mGroupOf[c]] = pb.createOr(groups[mGroupOf[c]], pb.createAnd(m, dataMask));
        }
        PabloAST * const f = pb.createScanTo(m, fieldFinals);
        PabloAST * const atDelimiter = pb.createAnd(f, delimiters);
        if (c + 1 < N) {
            PabloAST * const ended = pb.createAnd(f, recordSeparators);
            shortEnds = pb.createOr(shortEnds, ended);
            for (unsigned j = 0; j < K; j++) {
                if ((colNo >> j) & 1) shortCounts[j] = pb.createOr(shortCounts[j], ended);
            }
            m = pb.createAdvance(atDelimiter, 1);
        } else {
            longStarts = pb.createAdvance(atDelimiter, 1);
        }
    }
    writeOutputStreamSet("colNums", colNums);
    writeOutputStreamSet("shortEnds", std::vector<PabloAST *>{shortEnds});
    writeOutputStreamSet("shortCounts", shortCounts);
    writeOutputStreamSet("longStarts", std::vector<PabloAST *>{longStarts});
    PabloAST * all = pb.createZeroes();
    for (unsigned g = 0; g < mGroups; g++) {
        writeOutputStreamSet("group" + std::to_string(g), std::vector<PabloAST *>{groups[g]});
        all = pb.createOr(all, groups[g]);
    }
    writeOutputStreamSet("allGroupStarts", std::vector<PabloAST *>{all});
}

//  The regions of the fields of a group (their field starts given): the data
//  of each field, without the quotes of a quoted field or the spaces outside
//  them (outerSpaces), as the regions of grepcsv.  A quoted field ends at its
//  closing quote (fieldCloses) when only spaces follow it.
class CheckCSV_Regions : public PabloKernel {
public:
    CheckCSV_Regions(LLVMTypeSystemInterface & ts, StreamSet * csvCCs, StreamSet * starts, StreamSet * fieldFollows,
                     StreamSet * outerSpaces, StreamSet * fieldCloses,
                     StreamSet * regionStarts, StreamSet * regionFollows)
    : PabloKernel(ts, "CheckCSV_Regions",
                  {Binding{"csvCCs", csvCCs}, Binding{"starts", starts}, Binding{"fieldFollows", fieldFollows},
                   Binding{"outerSpaces", outerSpaces}, Binding{"fieldCloses", fieldCloses}},
                  {Binding{"regionStarts", regionStarts}, Binding{"regionFollows", regionFollows}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> csvMarks = getInputStreamSet("csvCCs");
        PabloAST * starts = getInputStreamSet("starts")[0];
        PabloAST * fieldFollows = getInputStreamSet("fieldFollows")[0];
        PabloAST * outerSpaces = getInputStreamSet("outerSpaces")[0];
        PabloAST * follows = pb.createScanTo(starts, fieldFollows);
        PabloAST * fields = pb.createIntrinsicCall(pablo::Intrinsic::SpanUpTo, {starts, follows});
        PabloAST * fieldCloses = pb.createAnd(getInputStreamSet("fieldCloses")[0], fields);
        //  Past the leading outer spaces, and past an opening quote.
        PabloAST * dataStarts = pb.createScanThru(starts, outerSpaces);
        PabloAST * startQuote = pb.createAnd(dataStarts, csvMarks[csv::markDQ]);
        PabloAST * regionStarts = pb.createOr(pb.createXor(dataStarts, startQuote), pb.createAdvance(startQuote, 1));
        //  At the closing quote of a quoted field, otherwise at the field follow.
        PabloAST * closedFollows = pb.createScanThru(pb.createAdvance(fieldCloses, 1), outerSpaces);
        PabloAST * regionFollows = pb.createOr(fieldCloses, pb.createAnd(follows, pb.createNot(closedFollows)));
        writeOutputStreamSet("regionStarts", std::vector<PabloAST *>{regionStarts});
        writeOutputStreamSet("regionFollows", std::vector<PabloAST *>{regionFollows});
    }
};

//  The region follows of all the groups, and those of the regions without a
//  match of their group's RE (the matches of each marked in its region, or at
//  its follow: RE_PipelineBuilder::matchRegionsPipeline).
class CheckCSV_Unmatched : public PabloKernel {
public:
    CheckCSV_Unmatched(LLVMTypeSystemInterface & ts, const std::vector<StreamSet *> & follows, const std::vector<StreamSet *> & matches,
                       StreamSet * allFollows, StreamSet * unmatched)
    : PabloKernel(ts, "CheckCSV_Unmatched_" + std::to_string(follows.size()), makeInputs(follows, matches),
                  {Binding{"allFollows", allFollows}, Binding{"unmatched", unmatched}})
    , mGroups(follows.size()) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * all = pb.createZeroes();
        PabloAST * unmatched = pb.createZeroes();
        for (unsigned g = 0; g < mGroups; g++) {
            PabloAST * follows = getInputStreamSet("follows" + std::to_string(g))[0];
            PabloAST * matches = getInputStreamSet("matches" + std::to_string(g))[0];
            PabloAST * matched = pb.createAnd(pb.createMatchStar(matches, pb.createNot(follows)), follows);
            all = pb.createOr(all, follows);
            unmatched = pb.createOr(unmatched, pb.createAnd(follows, pb.createNot(matched)));
        }
        writeOutputStreamSet("allFollows", std::vector<PabloAST *>{all});
        writeOutputStreamSet("unmatched", std::vector<PabloAST *>{unmatched});
    }
private:
    static Bindings makeInputs(const std::vector<StreamSet *> & follows, const std::vector<StreamSet *> & matches) {
        Bindings b;
        for (unsigned g = 0; g < follows.size(); g++) {
            b.push_back(Binding{"follows" + std::to_string(g), follows[g]});
            b.push_back(Binding{"matches" + std::to_string(g), matches[g]});
        }
        return b;
    }
    const unsigned mGroups;
};

//  The errors, one at a position, with their codes: the kind, and the column
//  number (1 to N) of a field or the number of fields of a record with too
//  few.  At a position, a record error is preferred to a field error, and a
//  malformed field to a value (a malformed field is not checked).
class CheckCSV_Errors : public PabloKernel {
public:
    //  valueErrors may be null (no values are checked).  An unclosed quoted
    //  field is marked at the sentinel (the end of the input), which quotedData
    //  then covers: its opening quote is found by the client.
    CheckCSV_Errors(LLVMTypeSystemInterface & ts, StreamSet * csvCCs, StreamSet * quotedData, StreamSet * sentinel,
                    StreamSet * colNums, StreamSet * shortEnds,
                    StreamSet * shortCounts, StreamSet * longStarts, StreamSet * malformedStarts, StreamSet * valueErrors,
                    StreamSet * errors, StreamSet * codes, StreamSet * lineBreaks)
    : PabloKernel(ts, "CheckCSV_Errors_" + std::to_string(colNums->getNumElements()) + (valueErrors ? "v" : ""),
                  makeInputs(csvCCs, quotedData, sentinel, colNums, shortEnds, shortCounts, longStarts, malformedStarts,
                             valueErrors),
                  {Binding{"errors", errors}, Binding{"codes", codes}, Binding{"lineBreaks", lineBreaks}})
    , mValues(valueErrors != nullptr) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> colNums = getInputStreamSet("colNums");
        std::vector<PabloAST *> shortCounts = getInputStreamSet("shortCounts");
        PabloAST * tooFew = getInputStreamSet("shortEnds")[0];
        PabloAST * tooMany = pb.createAnd(getInputStreamSet("longStarts")[0], pb.createNot(tooFew));
        PabloAST * records = pb.createOr(tooFew, tooMany);
        PabloAST * malformed = getInputStreamSet("malformedStarts")[0];
        PabloAST * values = mValues ? getInputStreamSet("valueErrors")[0] : pb.createZeroes();
        values = pb.createAnd(values, pb.createNot(pb.createOr(records, malformed)));
        malformed = pb.createAnd(malformed, pb.createNot(records));
        PabloAST * unclosed = pb.createAnd(getInputStreamSet("quotedData")[0], getInputStreamSet("sentinel")[0]);
        unclosed = pb.createAnd(unclosed, pb.createNot(pb.createOr3(records, malformed, values)));
        PabloAST * fields = pb.createOr(malformed, values);
        std::vector<PabloAST *> codes(CodeBits, pb.createZeroes());
        //  The kind: ValueError 1, MalformedField 2, TooFewFields 3, TooManyFields 4, UnclosedQuote 5.
        codes[0] = pb.createOr3(values, tooFew, unclosed);
        codes[1] = pb.createOr(malformed, tooFew);
        codes[2] = pb.createOr(tooMany, unclosed);
        for (unsigned j = 0; j < colNums.size(); j++) {
            codes[KindBits + j] = pb.createOr(pb.createAnd(colNums[j], fields), pb.createAnd(shortCounts[j], tooFew));
        }
        writeOutputStreamSet("errors", std::vector<PabloAST *>{pb.createOr3(fields, records, unclosed)});
        writeOutputStreamSet("codes", codes);
        writeOutputStreamSet("lineBreaks", std::vector<PabloAST *>{getInputStreamSet("csvCCs")[csv::markLF]});
    }
private:
    static Bindings makeInputs(StreamSet * csvCCs, StreamSet * quotedData, StreamSet * sentinel, StreamSet * colNums,
                               StreamSet * shortEnds, StreamSet * shortCounts,
                               StreamSet * longStarts, StreamSet * malformedStarts, StreamSet * valueErrors) {
        Bindings b{Binding{"csvCCs", csvCCs}, Binding{"quotedData", quotedData}, Binding{"sentinel", sentinel},
                   Binding{"colNums", colNums}, Binding{"shortEnds", shortEnds},
                   Binding{"shortCounts", shortCounts}, Binding{"longStarts", longStarts},
                   Binding{"malformedStarts", malformedStarts}};
        if (valueErrors) b.push_back(Binding{"valueErrors", valueErrors});
        return b;
    }
    const bool mValues;
};

//
//  The errors found, reported by the pipeline in the order of the input.
//
struct CheckError {
    uint64_t offset;        // of the field, record end or quote, in the input
    uint64_t line;          // 1-based
    uint64_t record;        // 0-based
    unsigned kind;
    unsigned number;        // column number, or number of fields
};

static std::vector<CheckError> Pending;     // the errors of the current record
static std::vector<CheckError> Reported;    // the errors to report, within MaxErrors
static uint64_t ErrorCount = 0;
static bool PendingRecordBad = false;
static uint64_t PendingRecord = 0;

//  The errors of a record, in the order of the input: its values are not
//  checked if its fields are not in place (too few or too many, or an
//  unclosed quoted field).
static void flushPending() {
    std::stable_sort(Pending.begin(), Pending.end(), [](const CheckError & a, const CheckError & b) {return a.offset < b.offset;});
    for (const auto & e : Pending) {
        if (PendingRecordBad && e.kind == ValueError) continue;
        ErrorCount++;
        if (MaxErrors == 0 || Reported.size() < MaxErrors) Reported.push_back(e);
    }
    Pending.clear();
    PendingRecordBad = false;
}

extern "C" void check_csv_error(const uint8_t * /* ptr */, uint64_t offset, uint64_t line, uint64_t record, uint32_t code) {
    const CheckError e{offset, line + 1, record, code & ((1u << KindBits) - 1), code >> KindBits};
    if (record != PendingRecord) {
        flushPending();
        PendingRecord = record;
    }
    if (e.kind == TooFewFields || e.kind == TooManyFields || e.kind == UnclosedQuote) PendingRecordBad = true;
    Pending.push_back(e);
}

#define SHOW_STREAM(name) if (codegen::EnableIllustrator) P.captureBitstream(#name, name)
#define SHOW_BIXNUM(name) if (codegen::EnableIllustrator) P.captureBixNum(#name, name)
#define SHOW_BYTES(name) if (codegen::EnableIllustrator) P.captureByteData(#name, name)

typedef void (*CheckFunctionType)(const char * buffer, size_t length);

static CheckFunctionType generatePipeline(CPUDriver & driver, const std::vector<int> & groupOf,
                                          const std::vector<PreparedRE> & groupREs, bool headerInInput) {
    auto P = CreatePipeline(driver, Input<const char *>{"buffer"}, Input<size_t>{"length"});
    StreamSet * const ByteStream = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<MemorySourceKernel>(P.getInputScalar("buffer"), P.getInputScalar("length"), ByteStream);
    StreamSet * InputBasis = P.CreateStreamSet(8);
    Selected_S2P(P, ByteStream, InputBasis);
    //  A last record without a line end is checked as one with it.
    StreamSet * BasisBits = P.CreateStreamSet(8);
    StreamSet * finalLF = P.CreateStreamSet(1);
    csv::AddFinalLineFeed(P, InputBasis, BasisBits, finalLF);
    SHOW_BYTES(ByteStream);

    //  A multibyte delimiter or quote character: the CSV is parsed in codepoints (as by grepcsv).
    UTF_Encoder u8_encoder(8);
    const cc::Alphabet * sourceEncoding = &cc::UTF8;
    StreamSet * u8index = nullptr;
    StreamSet * sentinel = finalLF;
    if ((u8_encoder.encoded_length(csv::QuoteChar) > 1) || (u8_encoder.encoded_length(csv::FieldDelimiter) > 1)) {
        u8index = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<UTF8_index>(BasisBits, u8index);
        StreamSet * U21_u8indexed = P.CreateStreamSet(21, 1);
        P.CreateKernelCall<UTF8_Decoder>(BasisBits, U21_u8indexed);
        StreamSet * U21codepoints = P.CreateStreamSet(21, 1);
        FilterByMask(P, u8index, U21_u8indexed, U21codepoints);
        StreamSet * cpSentinel = P.CreateStreamSet(1);
        FilterByMask(P, u8index, finalLF, cpSentinel);
        BasisBits = U21codepoints;
        sentinel = cpSentinel;
        sourceEncoding = &cc::Unicode;
    }

    csv::CSV_Parser parser(P, csv::QuoteChar, csv::FieldDelimiter);
    parser.setSource(BasisBits);
    StreamSet * csvCCs = parser.getCsvCCs();
    StreamSet * quotedData = parser.getQuotedData();
    StreamSet * fieldStarts = parser.getFieldStarts();
    StreamSet * fieldFollows = parser.getFieldFollows();
    StreamSet * recordSeparators = parser.getLineEnds();
    StreamSet * outerSpaces = parser.getOuterSpaces();
    StreamSet * fieldCloses = parser.getFieldCloses();
    StreamSet * malformedStarts = parser.getMalformedStarts();

    const unsigned N = groupOf.size();
    const unsigned K = bitsFor(N);
    const unsigned G = groupREs.size();
    StreamSet * colNums = P.CreateStreamSet(K);
    StreamSet * shortEnds = P.CreateStreamSet(1);
    StreamSet * shortCounts = P.CreateStreamSet(K);
    StreamSet * longStarts = P.CreateStreamSet(1);
    std::vector<StreamSet *> groupStarts;
    for (unsigned g = 0; g < G; g++) groupStarts.push_back(P.CreateStreamSet(1));
    StreamSet * allGroupStarts = P.CreateStreamSet(1);
    P.CreateKernelCall<CheckCSV_Columns>(csvCCs, quotedData, fieldStarts, recordSeparators, sentinel,
                                         colNums, shortEnds, shortCounts, longStarts, groupStarts, allGroupStarts,
                                         groupOf, headerInInput);
    SHOW_BIXNUM(colNums);
    SHOW_STREAM(shortEnds);
    SHOW_STREAM(longStarts);

    //  The values: the field starts of the fields whose data no match of their RE covers.
    StreamSet * valueErrors = nullptr;
    if (G > 0) {
        std::vector<StreamSet *> follows, matches;
        for (unsigned g = 0; g < G; g++) {
            StreamSet * regionStarts = P.CreateStreamSet(1);
            StreamSet * regionFollows = P.CreateStreamSet(1);
            P.CreateKernelCall<CheckCSV_Regions>(csvCCs, groupStarts[g], fieldFollows, outerSpaces, fieldCloses,
                                                 regionStarts, regionFollows);
            RE_context context{sourceEncoding, BasisBits, regionStarts, regionFollows};
            context.separateRegions = true;
            RE_PipelineBuilder RE_PB(P, context);
            StreamSet * results = P.CreateStreamSet(1);
            RE_PB.matchRegionsPipeline(groupREs[g], results);
            if (RE_PB.usesUnicodeIndexing() && (sourceEncoding == &cc::UTF8)) {
                //  The engine decoded the source for this RE: its marks are at the characters.
                StreamSet * const atBytes = P.CreateStreamSet(1);
                SpreadByMask(P, RE_PB.getU8Index(), results, atBytes);
                results = atBytes;
            }
            follows.push_back(regionFollows);
            matches.push_back(results);
        }
        StreamSet * allFollows = P.CreateStreamSet(1);
        StreamSet * unmatched = P.CreateStreamSet(1);
        P.CreateKernelCall<CheckCSV_Unmatched>(follows, matches, allFollows, unmatched);
        SHOW_STREAM(unmatched);
        //  From the region follows to the field starts (the fields of the groups
        //  are distinct, each with one start and one follow): one bit per field, spread.
        StreamSet * byField = P.CreateStreamSet(1);
        FilterByMask(P, allFollows, unmatched, byField);
        valueErrors = P.CreateStreamSet(1);
        SpreadByMask(P, allGroupStarts, byField, valueErrors, 0, true);
        SHOW_STREAM(valueErrors);
    }

    StreamSet * errors = P.CreateStreamSet(1);
    StreamSet * codes = P.CreateStreamSet(CodeBits);
    StreamSet * lineBreaks = P.CreateStreamSet(1);
    P.CreateKernelCall<CheckCSV_Errors>(csvCCs, quotedData, sentinel, colNums, shortEnds, shortCounts, longStarts,
                                        malformedStarts, valueErrors, errors, codes, lineBreaks);
    SHOW_STREAM(errors);

    //  The reports: the offset, line, record and code of each error.
    StreamSet * const lineNums = scan::LineNumbers(P, errors, lineBreaks);
    StreamSet * const recordNums = scan::LineNumbers(P, errors, recordSeparators);
    StreamSet * const filteredCodes = P.CreateStreamSet(CodeBits);
    FilterByMask(P, errors, codes, filteredCodes);
    StreamSet * const codeValues = P.CreateStreamSet(1, 32);
    P.CreateKernelCall<P2S21Kernel>(filteredCodes, codeValues);
    StreamSet * errorsAtBytes = errors;
    if (u8index) {
        errorsAtBytes = P.CreateStreamSet(1);
        SpreadByMask(P, u8index, errors, errorsAtBytes);
    }
    StreamSet * const offsets = P.CreateStreamSet(1, 64);
    P.CreateKernelCall<ScanIndexGenerator>(errorsAtBytes, offsets);
    Kernel * const reader = P.CreateKernelCall<ScanReader>(ByteStream, offsets, std::string("check_csv_error"),
                                                           std::initializer_list<StreamSet *>{offsets, lineNums, recordNums, codeValues});
    P.LinkFunction(reader, "check_csv_error", check_csv_error);
    return P.compile();
}

//
//  The text of the errors.
//
struct FieldText {
    std::string raw;        // the field as written, without the spaces around it
    size_t end;             // the offset of its follow (delimiter or line end)
};

//  The field starting at offset (its start, or a code unit of its first
//  character), as written: up to the first delimiter or line end outside quotes.
static FieldText fieldAt(const char * buf, size_t size, size_t offset, const std::string & quote, const std::string & delim) {
    while (offset > 0 && offset < size && (static_cast<unsigned char>(buf[offset]) & 0xC0) == 0x80) offset--;
    size_t i = offset;
    bool inQuotes = false;
    while (i < size) {
        if (quote.size() <= size - i && memcmp(buf + i, quote.data(), quote.size()) == 0) {
            inQuotes = !inQuotes;
            i += quote.size();
        } else if (!inQuotes && (buf[i] == '\n' || buf[i] == '\r' ||
                                 (delim.size() <= size - i && memcmp(buf + i, delim.data(), delim.size()) == 0))) {
            break;
        } else {
            i++;
        }
    }
    return FieldText{trimSpaces(std::string(buf + offset, i - offset)), i};
}

static std::string shown(const std::string & s) {
    constexpr size_t limit = 60;
    std::string t;
    for (const char c : s) {
        if (c == '\n') t += "\\n"; else if (c == '\r') t += "\\r"; else t += c;
    }
    if (t.size() > limit) {
        size_t cut = limit;
        while (cut > 0 && (static_cast<unsigned char>(t[cut]) & 0xC0) == 0x80) cut--;
        t = t.substr(0, cut) + "...";
    }
    return t;
}

//  The offset after the opening quote of the quoted field that the input ends
//  in (with the escape pairs of quotes within quotes, as CSV_Parser).
static size_t unclosedQuote(const char * buf, size_t size, const std::string & quote) {
    const size_t q = quote.size();
    bool inQuotes = false;
    size_t openAt = size;
    for (size_t i = 0; i < size; ) {
        if (q <= size - i && memcmp(buf + i, quote.data(), q) == 0) {
            if (!inQuotes) {
                inQuotes = true;
                openAt = i + q;
            } else if (2 * q <= size - i && memcmp(buf + i + q, quote.data(), q) == 0) {
                i += q;     // an escape pair
            } else {
                inQuotes = false;
            }
            i += q;
        } else {
            i++;
        }
    }
    return openAt;
}

//  The number of fields of a record, from the start of one of its fields
//  (its field k, 1-based) to its end.
static unsigned fieldsFrom(const char * buf, size_t size, size_t offset, unsigned k, const std::string & quote, const std::string & delim) {
    for (;;) {
        const FieldText f = fieldAt(buf, size, offset, quote, delim);
        if (f.end >= size || buf[f.end] == '\n' || buf[f.end] == '\r') return k;
        offset = f.end + delim.size();
        k++;
    }
}

int main(int argc, char *argv[]) {
    llvm_shutdown_obj shutdown;
    csv::InitializeCommandLineInterface(argc, argv, /* columnSelection = */ false, /* inputErrors = */ false, &CheckOptions);
    if (PatternFile.empty()) {
        llvm::errs() << "check_csv: a pattern file is required (--patterns=<file>)\n";
        return csv::UsageErrorCode;
    }
    bool byRE = false;
    const std::vector<PatternRow> rows = readPatterns(byRE);

    //  The input is read twice (its first line for the headers), so the
    //  standard input is copied to a temporary file if it is a pipe.
    toolio::Input in;
    if (!toolio::openSeekableInput(csv::inputFile, in) || !toolio::openOutput()) {
        return csv::InternalFailureCode;
    }
    const std::string inputName = (csv::inputFile.empty() || csv::inputFile == "-") ? std::string("<stdin>") : csv::inputFile;
    const bool headerInInput = csv::HeaderSpec.empty();
    AlignedFileBuffer text;
    if (!text.load(in.fd, in.useMMap)) {
        llvm::errs() << "check_csv: the input cannot be read\n";
        return csv::InternalFailureCode;
    }
    const char * const buf = text.getBuf();
    const size_t size = text.getBufSize();
    if (headerInInput && size == 0) {
        toolio::out() << inputName << ": no header line\n";
        toolio::closeInput(in);
        return toolio::finishOutput() ? ErrorsFoundCode : csv::InternalFailureCode;
    }
    const std::vector<std::string> headers = csv::get_CSV_headers(in);
    const unsigned N = headers.size();
    if (bitsFor(N) + KindBits > CodeBits) {
        llvm::errs() << "check_csv: too many columns (" << N << ")\n";
        return csv::UsageErrorCode;
    }

    const ColumnChecks checks = assignColumns(headers, rows, byRE);
    std::vector<PreparedRE> groupREs;
    for (unsigned g = 0; g < checks.groupRE.size(); g++) {
        patternREContext(checks.groupLine[g], "Value_RE");
        groupREs.push_back(prepareRE(fieldRE(re::RE_Parser::parse(checks.groupRE[g]))));
    }
    endPatternREContext();

    CPUDriver driver("check_csv");
    CheckFunctionType fn = generatePipeline(driver, checks.groupOf, groupREs, headerInInput);
    if (size > 0) fn(buf, size);
    flushPending();

    //  The column of each group, for the messages.
    std::vector<std::string> columnRE(N), columnLine(N);
    const std::string quote = util::utf32ToUTF8(std::u32string(1, csv::QuoteChar));
    const std::string delim = util::utf32ToUTF8(std::u32string(1, csv::FieldDelimiter));
    auto & out = toolio::out();
    for (CheckError & e : Reported) {
        if (e.kind == UnclosedQuote) {
            const size_t open = unclosedQuote(buf, size, quote);
            e.line = 1 + std::count(buf, buf + std::min(open, size), '\n');
        }
        out << inputName << ":" << e.line << ": ";
        const bool hasColumn = (e.number >= 1) && (e.number <= N);
        switch (e.kind) {
            case ValueError: {
                const int g = checks.groupOf[e.number - 1];
                out << "field " << e.number << " (" << shown(headers[e.number - 1]) << "): " <<
                       shown(fieldAt(buf, size, e.offset, quote, delim).raw) <<
                       " does not match Value_RE " << checks.groupRE[g] << " (" << PatternFile << ":" << checks.groupLine[g] << ")";
                break;
            }
            case MalformedField:
                if (hasColumn) out << "field " << e.number << " (" << shown(headers[e.number - 1]) << "): ";
                out << "text outside the quotes of a quoted field: " << shown(fieldAt(buf, size, e.offset, quote, delim).raw);
                break;
            case TooFewFields:
                out << e.number << (e.number == 1 ? " field" : " fields") << ", expected " << N;
                break;
            case TooManyFields:
                out << fieldsFrom(buf, size, e.offset, N + 1, quote, delim) << " fields, expected " << N;
                break;
            case UnclosedQuote:
                //  (Reported at the end of the input: the field begins at its opening quote.)
                out << "a quoted field is not closed";
                break;
            default:
                out << "error " << e.kind;
        }
        out << "\n";
    }
    if (ErrorCount > Reported.size()) {
        out << inputName << ": " << (ErrorCount - Reported.size()) << " more errors (--max-errors=" << MaxErrors << ")\n";
    }
    text.release();
    toolio::closeInput(in);
    if (!toolio::finishOutput()) return csv::InternalFailureCode;
    return (ErrorCount > 0) ? ErrorsFoundCode : csv::SuccessExitCode;
}
