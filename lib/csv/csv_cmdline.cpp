/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */


#include <cstdio>
#include <vector>
#include <fstream>
#include <sstream>
#include <map>
#include <csv/csv_cmdline.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/Signals.h>
#include <llvm/Support/raw_ostream.h>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <kernel/unicode/utf8_wellformed.h>
#include <cerrno>
#include <cstring>
#include <unistd.h>
#include <boost/algorithm/string.hpp>
#include <boost/algorithm/string/split.hpp>
#include <boost/locale/encoding_utf.hpp>

using namespace llvm;

//  These declarations are for command line processing.
//  See the LLVM CommandLine Library Manual https://llvm.org/docs/CommandLine.html

namespace csv {

codegen::OptionCategory CSV_Options("CSV Processing Options", "These options control the parsing and field selection of CSV input.",
    codegen::OptionCategory::Tier::User, codegen::OptionCategory::CSVRank);

std::string inputFile;
bool HeaderSpecNamesFile;
std::string HeaderSpec;
char32_t FieldDelimiter;
char32_t QuoteChar;
bool ZeroIndexing;

namespace {

// The CSV options, created by InitializeCommandLineInterface, so that only
// the CSV tools have them (see RegisterFileSelectOptions in fileselect).
struct CSVOptions {

cl::opt<std::string, true> inputFileOption{cl::location(inputFile), cl::Positional, cl::desc("<input file>"), cl::cat(csv::CSV_Options)};

// Although CSV files normally have column headers as the first line,
// we can provide them directly or from a file.
cl::opt<bool, true> HeaderSpecNamesFileOption{"headers-from-file", cl::location(HeaderSpecNamesFile), cl::desc("Interpret headers parameter as file name with header line"), cl::init(false), cl::cat(CSV_Options)};
cl::opt<std::string, true> HeaderSpecOption{"headers", cl::location(HeaderSpec), cl::desc("CSV column headers (explicit string or filename)"), cl::init(""), cl::cat(CSV_Options)};

cl::opt<std::string> FieldDelimiterOption{"delimiter",
	cl::desc("Delimiter to separate fields (default comma)"), cl::init(","),
    cl::value_desc("Unicode character"), cl::cat(CSV_Options)};
cl::alias DelimterA{"d", cl::desc("Alias for --delimiter"), cl::aliasopt(FieldDelimiterOption), cl::NotHidden};
cl::opt<bool> TabDelimiter{"tabs",
	cl::desc("Use tabs as delimiter (overrides --delimiter)"), cl::init(false), cl::cat(CSV_Options)};
cl::alias TabsA{"t", cl::desc("Alias for --tabs"), cl::aliasopt(TabDelimiter), cl::NotHidden};

cl::opt<std::string> QuoteCharOption{"quotechar",
	cl::desc("Quote character (default double quote)"), cl::init("\""),
    cl::value_desc("Unicode character"), cl::cat(CSV_Options)};
cl::alias QuoteA{"q", cl::desc("Alias for --quotechar"), cl::aliasopt(QuoteCharOption), cl::NotHidden};

};

// The column selection options, of the tools that select columns (not csv2json).
struct ColumnOptions {

// (A CSV record: split by getColumnArgs, so that a quoted name may contain commas.)
cl::list<std::string> Columns{"columns",
                              cl::desc("A comma-separated list of column names or indices"),
                              cl::cat(csv::CSV_Options)};
cl::opt<bool, true> ZeroIndexingOption{"zero", cl::location(ZeroIndexing),
	cl::desc("Use 0-based rather than 1-based indices for column numbers"), cl::init(false), cl::cat(csv::CSV_Options)};

};

CSVOptions * Registered = nullptr;
ColumnOptions * RegisteredColumns = nullptr;

CSVOptions & registeredOptions() {
    if (LLVM_UNLIKELY(Registered == nullptr)) {
        report_fatal_error("CSV options used before csv::InitializeCommandLineInterface");
    }
    return *Registered;
}

ColumnOptions & registeredColumnOptions() {
    if (LLVM_UNLIKELY(RegisteredColumns == nullptr)) {
        report_fatal_error("CSV column options used by a tool that does not select columns");
    }
    return *RegisteredColumns;
}

} // anonymous namespace

//  The fields of a CSV record (without its line end), by the rules of RFC 4180
//  with the given delimiter and quote (UTF-8 strings): a field is trimmed of
//  surrounding whitespace, and a field then wholly quoted has its quotes removed
//  and each doubled quote within them made a single quote (its contents are
//  otherwise kept as they are: whitespace, delimiters and line breaks).  A field
//  not wholly quoted (such as a"b, or an unterminated "ab) is taken as it is.
static std::vector<std::string> splitCSVRecord(const std::string & record, const std::string & delimiter, const std::string & quote) {
    std::vector<std::string> fields;
    size_t fieldStart = 0;
    bool inQuotes = false;
    auto addField = [&](size_t fieldEnd) {
        std::string raw = boost::algorithm::trim_copy(record.substr(fieldStart, fieldEnd - fieldStart));
        const size_t q = quote.size();
        if (raw.size() >= 2 * q && raw.compare(0, q, quote) == 0 && raw.compare(raw.size() - q, q, quote) == 0) {
            const std::string inner = raw.substr(q, raw.size() - 2 * q);
            std::string field;
            bool wellFormed = true;
            for (size_t i = 0; i < inner.size(); ) {
                if (inner.compare(i, q, quote) == 0) {
                    if (inner.compare(i + q, q, quote) != 0) {
                        wellFormed = false;
                        break;
                    }
                    field += quote;
                    i += 2 * q;
                } else {
                    field += inner[i++];
                }
            }
            if (wellFormed) {
                fields.push_back(field);
                return;
            }
        }
        fields.push_back(raw);
    };
    for (size_t i = 0; i < record.size(); ) {
        if (record.compare(i, quote.size(), quote) == 0) {
            inQuotes = !inQuotes;
            i += quote.size();
        } else if (!inQuotes && record.compare(i, delimiter.size(), delimiter) == 0) {
            addField(i);
            i += delimiter.size();
            fieldStart = i;
        } else {
            i++;
        }
    }
    addField(record.size());
    return fields;
}

static std::string delimiterUTF8() {
    return boost::locale::conv::utf_to_utf<char>(std::u32string(1, FieldDelimiter));
}

static std::string quoteUTF8() {
    return boost::locale::conv::utf_to_utf<char>(std::u32string(1, QuoteChar));
}

//  A --headers string: a CSV record with commas and double quotes.
//  (The names of --headers, given by the user, are made well-formed with U+FFFD;
//  those of the input as --input-errors says: see read_CSV_headers.)
static std::vector<std::string> parse_CSV_headers(const std::string & headerString) {
    return splitCSVRecord(kernel::RepairUTF8(headerString, codegen::UTF8ErrorMode::UseReplacementChar), ",", "\"");
}

//  The first record of a CSV text read in chunks by read (returning the
//  number of bytes read, 0 at the end): up to the first LF outside quotes
//  (a quoted field may contain line ends).
template <typename ReadFn>
static std::string readFirstRecord(ReadFn read, const std::string & quote) {
    std::string text;
    char buffer[4096];
    size_t scanned = 0;
    bool inQuotes = false;
    bool atEnd = false;
    while (!atEnd) {
        const ssize_t n = read(buffer, sizeof(buffer));
        if (n <= 0) {
            atEnd = true;
        } else {
            text.append(buffer, static_cast<size_t>(n));
        }
        //  A quote split between chunks is scanned once its last byte is read.
        const size_t limit = atEnd ? text.size() : text.size() + 1 - std::min(text.size() + 1, quote.size());
        while (scanned < limit) {
            if (text.compare(scanned, quote.size(), quote) == 0) {
                inQuotes = !inQuotes;
                scanned += quote.size();
            } else if (!inQuotes && text[scanned] == '\n') {
                text.resize(scanned);
                return text;
            } else {
                scanned++;
            }
        }
    }
    return text;
}

static std::vector<std::string> read_CSV_headers(const std::string & filename) {
    std::ifstream headerFile(filename.c_str(), std::ios::binary);
    if (!headerFile.is_open()) {
        llvm::report_fatal_error(llvm::StringRef("Cannot open ") + filename);
    }
    const std::string quote = quoteUTF8();
    const std::string record = readFirstRecord([&](char * buf, size_t size) -> ssize_t {
        headerFile.read(buf, static_cast<std::streamsize>(size));
        return static_cast<ssize_t>(headerFile.gcount());
    }, quote);
    return splitCSVRecord(kernel::RepairUTF8(record, codegen::UTF8ErrorMode::UseReplacementChar), delimiterUTF8(), quote);
}

// The first record of an input, read from in.start (without moving its position).
static std::vector<std::string> read_CSV_headers(const toolio::Input & in) {
    off_t offset = static_cast<off_t>(in.start);
    const std::string quote = quoteUTF8();
    const std::string record = readFirstRecord([&](char * buf, size_t size) -> ssize_t {
        for (;;) {
            const ssize_t n = pread(in.fd, buf, size, offset);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n > 0) {
                offset += n;
            }
            return n;
        }
    }, quote);
    //  The names as the pipeline sees them: repaired as --input-errors says
    //  (with abort, the record cut at its first error, if it has one).
    return splitCSVRecord(kernel::RepairUTF8(record, codegen::UTF8Errors), delimiterUTF8(), quote);
}

bool hasDataRecords(const toolio::Input & in) {
    off_t offset = static_cast<off_t>(in.start);
    auto readAt = [&](char * buf, size_t size) -> ssize_t {
        for (;;) {
            const ssize_t n = pread(in.fd, buf, size, offset);
            if (n < 0 && errno == EINTR) {
                continue;
            }
            if (n > 0) {
                offset += n;
            }
            return n;
        }
    };
    if (codegen::UTF8Errors != codegen::UTF8ErrorMode::UseReplacementChar) {
        //  The text as the pipeline sees it: a record may be all dropped
        //  subparts, or after the first error (abort).  (With replace, each
        //  subpart is a character of the record.)
        std::string text;
        char chunk[65536];
        for (;;) {
            const ssize_t n = readAt(chunk, sizeof(chunk));
            if (n <= 0) break;
            text.append(chunk, static_cast<size_t>(n));
        }
        text = kernel::RepairUTF8(text, codegen::UTF8Errors);
        size_t pos = 0;
        if (csv::HeaderSpec == "") {
            size_t read = 0;
            const std::string record = readFirstRecord([&](char * buf, size_t size) -> ssize_t {
                const size_t n = std::min(size, text.size() - read);
                std::memcpy(buf, text.data() + read, n);
                read += n;
                return static_cast<ssize_t>(n);
            }, quoteUTF8());
            pos = record.size() + 1;
        }
        return pos < text.size() && text.find_first_not_of("\r\n", pos) != std::string::npos;
    }
    if (csv::HeaderSpec == "") {
        //  Past the header record and its line feed.
        const std::string record = readFirstRecord(readAt, quoteUTF8());
        offset = static_cast<off_t>(in.start + record.size() + 1);
    }
    char buffer[4096];
    for (;;) {
        const ssize_t n = readAt(buffer, sizeof(buffer));
        if (n <= 0) {
            return false;
        }
        for (ssize_t i = 0; i < n; i++) {
            if (buffer[i] != '\n' && buffer[i] != '\r') {
                return true;
            }
        }
    }
}

std::vector<std::string> get_CSV_headers(const toolio::Input & in) {
    if (csv::HeaderSpec == "") {
        return csv::read_CSV_headers(in);
    } else if (csv::HeaderSpecNamesFile) {
        return csv::read_CSV_headers(csv::HeaderSpec);
    } else {
        return csv::parse_CSV_headers(csv::HeaderSpec);
    }
}

std::string headerSpecLine() {
    const std::vector<std::string> headers = HeaderSpecNamesFile ? read_CSV_headers(HeaderSpec) : parse_CSV_headers(HeaderSpec);
    const std::string delimiter = delimiterUTF8();
    const std::string quote = quoteUTF8();
    std::string line;
    for (unsigned i = 0; i < headers.size(); i++) {
        const std::string & h = headers[i];
        if (i > 0) {
            line += delimiter;
        }
        if (h.find(delimiter) == std::string::npos && h.find(quote) == std::string::npos
                && h.find_first_of("\r\n") == std::string::npos && h == boost::algorithm::trim_copy(h)) {
            line += h;
        } else {
            line += quote;
            for (size_t pos = 0; pos < h.size(); ) {
                if (h.compare(pos, quote.size(), quote) == 0) {
                    line += quote + quote;
                    pos += quote.size();
                } else {
                    line += h[pos++];
                }
            }
            line += quote;
        }
    }
    return line + "\n";
}

unsigned getColumn(std::string & columnSpec, std::map<std::string, unsigned> & headerMap) {
    auto f = headerMap.find(columnSpec);
    if (f != headerMap.end()) {
        return f->second;
    }
    // Not a column name - must be a column number.
    std::stringstream ss(columnSpec);
    unsigned colNo;
    ss >> colNo;
    if (ss.eof()) {
        if (ZeroIndexing) {
            return colNo;
        } else if (colNo > 0) {
            return colNo - 1;
        }
    }
    llvm::report_fatal_error(llvm::StringRef("Invalid column spec:" + columnSpec));
}

//  A column name, a column number, or a range of two of them separated by a
//  hyphen outside quotes (either end may be quoted: "Last, First"-City).
std::pair<unsigned, unsigned> getColumnRange(std::string & columnSpec, std::map<std::string, unsigned> & headerMap) {
    // We may have a column name.
    auto f = headerMap.find(columnSpec);
    if (f != headerMap.end()) {
        return std::pair<unsigned, unsigned>(f->second, f->second);
    }
    // We may have a hyphen-separated range.
    size_t pos = std::string::npos;
    bool inQuotes = false;
    for (size_t i = 0; i < columnSpec.size(); i++) {
        if (columnSpec[i] == '"') {
            inQuotes = !inQuotes;
        } else if (columnSpec[i] == '-' && !inQuotes) {
            pos = i;
            break;
        }
    }
    if (pos != std::string::npos) {
        auto range_lo = splitCSVRecord(columnSpec.substr(0, pos), ",", "\"")[0];
        auto range_hi = splitCSVRecord(columnSpec.substr(pos+1), ",", "\"")[0];
        const unsigned lo = getColumn(range_lo, headerMap);
        const unsigned hi = getColumn(range_hi, headerMap);
        if (lo > hi) {
            llvm::report_fatal_error("Bad column range");
        }
        return std::pair<unsigned, unsigned>(lo, hi);
    } else {
        auto colNo = getColumn(columnSpec, headerMap);
        return std::pair<unsigned, unsigned>(colNo, colNo);
    }
}

std::vector<unsigned> getColumnArgs(std::vector<std::string> & headers, bool anyOrder) {
    std::map<std::string, unsigned> headerMap;
    for (unsigned i = 0; i < headers.size(); i++) {
        headerMap.emplace(headers[i], i);
    }
    // The --columns specifications: each occurrence a CSV record (commas, double quotes).
    std::vector<std::string> specs;
    for (const std::string & occurrence : registeredColumnOptions().Columns) {
        for (std::string & spec : splitCSVRecord(occurrence, ",", "\"")) {
            specs.push_back(std::move(spec));
        }
    }
	std::vector<unsigned> colNos;
    if (specs.empty()) {
        for (unsigned i = 0; i < headers.size(); i++) {
            colNos.push_back(i);
        }
    } else {
        for (unsigned i = 0; i < specs.size(); i++) {
            auto rg = getColumnRange(specs[i], headerMap);
            if (rg.second >= headers.size()) {
                llvm::report_fatal_error("Column number too large");
            }
            if (!anyOrder && (i > 0) && (rg.first < colNos.back())) {
                llvm::report_fatal_error("Column numbers must be specified in strictly increasing order");
            }
            for (auto colNo = rg.first; colNo <= rg.second; colNo++) {
                colNos.push_back(colNo);
            }
        }
    }
    return colNos;
}


//
// Handler for errors reported through llvm::report_fatal_error.  Report
// and signal error the InternalFailure exit code.
//
static void csv_error_handler(void *UserData,
							  const char * Message,
							  bool GenCrashDiag) {
    // Modified from LLVM's internal report_fatal_error logic.
    SmallVector<char, 64> Buffer;
    raw_svector_ostream OS(Buffer);
    OS << "Parabix csv error: " << Message << "\n";
    const auto MessageStr = OS.str();
    ssize_t written = ::write(2, MessageStr.data(), MessageStr.size());
    (void)written; // If something went wrong, we deliberately just give up.
    // Run the interrupt handlers to make sure any special cleanups get done, in
    // particular that we remove files registered with RemoveFileOnSignal.
    llvm::sys::RunInterruptHandlers();
    exit(InternalFailureCode);
}

const char32_t TAB = U'\t';

void InitializeCommandLineInterface(int argc, char *argv[], bool columnSelection, bool inputErrors) {
    llvm::install_fatal_error_handler(&csv_error_handler);
    static CSVOptions opts;
    Registered = &opts;
    if (columnSelection) {
        static ColumnOptions columnOpts;
        RegisteredColumns = &columnOpts;
    }
    // (Registered here, not by static objects: the single library has this
    // code in every tool.)
    static toolio::RegisterInputOptions InputOptions;
    static toolio::RegisterOutputOptions OutputOptions;
    if (inputErrors) {
        static kernel::RegisterInputCheckOptions InputCheckOptions;
        codegen::ParseCommandLineOptions(argc, argv, {&CSV_Options, &toolio::InputOutputOptions, &codegen::InputErrorOptions, &codegen::JIT_InfoOptions, &codegen::InstrumentationOptions});
    } else {
        codegen::ParseCommandLineOptions(argc, argv, {&CSV_Options, &toolio::InputOutputOptions, &codegen::JIT_InfoOptions, &codegen::InstrumentationOptions});
    }

    // Set the delimiter and quote characters.
    if (registeredOptions().TabDelimiter) {
        // --tabs or -t overrides field delimiter
        FieldDelimiter = TAB;
    } else {
        std::u32string delimArg = boost::locale::conv::utf_to_utf<char32_t>(registeredOptions().FieldDelimiterOption);
        if (delimArg.size() != 1) {
            report_fatal_error("Field Delimiter must be a single Unicode character");
        }
        FieldDelimiter = delimArg[0];
    }
    std::u32string quoteArg = boost::locale::conv::utf_to_utf<char32_t>(registeredOptions().QuoteCharOption);
    if (quoteArg.size() != 1) {
        report_fatal_error("Quote Character must be a single Unicode character");
    }
    QuoteChar = quoteArg[0];
}

}
