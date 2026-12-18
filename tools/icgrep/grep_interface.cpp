/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include "grep_interface.h"

#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/Signals.h>
#include <llvm/Support/raw_ostream.h>
#include <fileselect/file_select.h>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <re/parse/parser.h>
#include <re/adt/re_alt.h>
#include <re/toolchain/toolchain.h>
#include <fstream>
#include <string>

using namespace llvm;

namespace argv {

/*
 *  A.  Regular expression syntax, interpretation and processing.
 */

// Regular expression syntax: (default PXRE, doc/pxre.md). A single enum cl::opt can't
// use cl::Grouping (it has no one-character ArgStr of its own), so each
// one-character spelling is its own cl::opt with a callback that sets
// RegexpSyntax, and the longer spellings are plain (non-Grouping) aliases
// or options of their own.
re::RE_Syntax RegexpSyntax = re::RE_Syntax::PXRE;

static cl::opt<bool> ExtendedRegexpOption("E", cl::desc("Posix extended regular expression (ERE) syntax"),
    cl::cat(re::RE_Options), cl::Grouping,
    cl::callback([](const bool &) { RegexpSyntax = re::RE_Syntax::ERE; }));
static cl::alias ExtendedRegexpAlias("extended-regexp", cl::desc("Alias for -E"), cl::aliasopt(ExtendedRegexpOption));

static cl::opt<bool> FixedStringsOption("F", cl::desc("Fixed strings, separated by newlines"),
    cl::cat(re::RE_Options), cl::Grouping,
    cl::callback([](const bool &) { RegexpSyntax = re::RE_Syntax::FixedStrings; }));
static cl::alias FixedStringsAlias("fixed-strings", cl::desc("Alias for -F"), cl::aliasopt(FixedStringsOption));

static cl::opt<bool> BasicRegexpOption("G", cl::desc("Posix basic regular expression (BRE) syntax"),
    cl::cat(re::RE_Options), cl::Grouping,
    cl::callback([](const bool &) { RegexpSyntax = re::RE_Syntax::BRE; }));
static cl::alias BasicRegexpAlias("basic-regexp", cl::desc("Alias for -G"), cl::aliasopt(BasicRegexpOption));

// -P and --perl-regexp, the spellings of GNU grep, select PXRE, the Parabix
// syntax in the Perl style; --PXRE names it directly.
static cl::opt<bool> PerlRegexpOption("P", cl::desc("PXRE syntax, the Parabix regular expressions in the Perl style (the default)"),
    cl::cat(re::RE_Options), cl::Grouping,
    cl::callback([](const bool &) { RegexpSyntax = re::RE_Syntax::PXRE; }));
static cl::alias PerlRegexpAlias("perl-regexp", cl::desc("Alias for -P"), cl::aliasopt(PerlRegexpOption));
static cl::alias PXRESyntaxAlias("PXRE", cl::desc("Alias for -P"), cl::aliasopt(PerlRegexpOption));

static cl::opt<bool> GlobSyntaxOption("GLOB", cl::desc("Posix GLOB syntax for file name patterns"), cl::cat(re::RE_Options),
    cl::callback([](const bool &) { RegexpSyntax = re::RE_Syntax::FileGLOB; }));

static cl::opt<bool> PrositeSyntaxOption("PROSITE", cl::desc("PROSITE protein patterns syntax"), cl::cat(re::RE_Options),
    cl::callback([](const bool &) { RegexpSyntax = re::RE_Syntax::PROSITE; }));

bool InvertMatchFlag;
static cl::opt<bool, true> InvertMatchOption("v", cl::location(InvertMatchFlag), cl::desc("Invert match results: select non-matching lines."), cl::cat(re::RE_Options), cl::Grouping);
static cl::alias InvertMatchAlias("invert-match", cl::desc("Alias for -v"), cl::aliasopt(InvertMatchOption));

bool LineRegexpFlag;
static cl::opt<bool, true> LineRegexpOption("x", cl::location(LineRegexpFlag), cl::desc("Require that entire lines be matched."), cl::cat(re::RE_Options), cl::Grouping);
static cl::alias LineRegexpAlias("line-regexp", cl::desc("Alias for -x"), cl::aliasopt(LineRegexpOption));

bool WordRegexpFlag;
static cl::opt<bool, true> WordRegexpOption("w", cl::location(WordRegexpFlag), cl::desc("Require that whole words be matched."), cl::cat(re::RE_Options), cl::Grouping);
static cl::alias WordRegexpAlias("word-regexp", cl::desc("Alias for -w"), cl::aliasopt(WordRegexpOption));

std::vector<std::string> RegexpVector;
static cl::list<std::string, std::vector<std::string>> RegexpOption("e", cl::location(RegexpVector), cl::desc("Regular expression"), cl::ZeroOrMore, cl::cat(re::RE_Options));
static cl::alias RegexpAlias("regexp", cl::desc("Alias for -e"), cl::aliasopt(RegexpOption));

std::string FileFlag;
static cl::opt<std::string, true> FileOption("f", cl::location(FileFlag), cl::desc("Take regular expressions (one per line) from a file."), cl::cat(re::RE_Options));
static cl::alias FileAlias("file", cl::desc("Alias for -f"), cl::aliasopt(FileOption));
    
/*
 *  B.  Grep input sources and interpretation.
 */
    
static codegen::OptionCategory Input_Options("Input Options", "These options control the input.");
static argv::RegisterFileSelectOptions FileSelectOptions;

bool TextFlag;
static cl::opt<bool, true> TextOption("a", cl::location(TextFlag), cl::desc("Treat each input file as text, even if it is a binary file."), cl::cat(Input_Options), cl::Grouping);
static cl::alias TextAlias("text", cl::desc("Alias for -a"), cl::aliasopt(TextOption));

bool BinaryNonMatchingFlag;
static cl::opt<bool, true> BinaryNonMatchingOption("I", cl::location(BinaryNonMatchingFlag), cl::desc("Treat binary files as non-matching."), cl::cat(Input_Options), cl::Grouping);
static cl::alias BinaryNonMatchingAlias("binary-non-matching", cl::desc("Alias for -I"), cl::aliasopt(BinaryNonMatchingOption));

bool BinaryFlag;
static cl::opt<bool, true> BinaryOption("U", cl::location(BinaryFlag), cl::desc("Treat each input file as a binary file, without CRLF normalization."), cl::cat(Input_Options), cl::Grouping);
static cl::alias BinaryAlias("binary", cl::desc("Alias for -U"), cl::aliasopt(BinaryOption));

bool NullDataFlag;
static cl::opt<bool, true> NullDataOption("z", cl::location(NullDataFlag), cl::desc("Use the NUL character (codepoint 00) as the line-break character for input."), cl::cat(Input_Options), cl::Grouping);
static cl::alias NullDataAlias("null-data", cl::desc("Alias for -z"), cl::aliasopt(NullDataOption));

bool UnicodeLinesFlag;
static cl::opt<bool, true> UnicodeLinesOption("unicode-lines", cl::location(UnicodeLinesFlag), cl::desc("Enable Unicode line breaks (LF/VT/FF/CR/NEL/LS/PS/CRLF)"), cl::cat(Input_Options));
static cl::alias UnicodeLinesOptionAlias("Unicode-lines", cl::desc("Alias for --unicode-lines"), cl::aliasopt(UnicodeLinesOption), cl::Hidden);

BinaryFilesMode BinaryFilesFlag;
static cl::opt<BinaryFilesMode, true> BinaryFilesOption("binary-files", cl::desc("Processing mode for binary files:"),
                                                     cl::values(clEnumValN(Binary, "binary", "Report a match by a message, without printing matched lines (default)."),
                                                                clEnumValN(WithoutMatch, "without-match", "Always report as non-matching."),
                                                                clEnumValN(Text, "text", "Treat binary files as text.")), cl::cat(Input_Options), cl::location(BinaryFilesFlag), cl::init(Binary));


    
/*
 *  C.  Grep output modes and options.
 */
    
    
static codegen::OptionCategory Output_Options("Output Options", "These options control the output.");
    
// Abbreviated output mode options. As above, split into one cl::opt per
// one-character spelling (so cl::Grouping applies) plus plain aliases/
// options for the longer spellings.
GrepModeType Mode = NormalMode;

static cl::opt<bool> CountOnlyOption("c", cl::desc("Display only the count of matching lines per file."),
    cl::cat(Output_Options), cl::Grouping,
    cl::callback([](const bool &) { Mode = CountOnly; }));
static cl::alias CountOnlyAlias("count", cl::desc("Alias for -c"), cl::aliasopt(CountOnlyOption));

static cl::opt<bool> FilesWithMatchOption("l", cl::desc("Display only the names of files that have at least one match to the pattern."),
    cl::cat(Output_Options), cl::Grouping,
    cl::callback([](const bool &) { Mode = FilesWithMatch; }));
static cl::alias FilesWithMatchAlias("files-with-match", cl::desc("Alias for -l"), cl::aliasopt(FilesWithMatchOption));

static cl::opt<bool> FilesWithoutMatchOption("L", cl::desc("Display only the names of files that do not match the pattern."),
    cl::cat(Output_Options), cl::Grouping,
    cl::callback([](const bool &) { Mode = FilesWithoutMatch; }));
static cl::alias FilesWithoutMatchAlias("files-without-match", cl::desc("Alias for -L"), cl::aliasopt(FilesWithoutMatchOption));

static cl::opt<bool> QuietModeOption("q", cl::desc("Do not generate any output and ignore errors; set the return to zero status if a match is found."),
    cl::cat(Output_Options), cl::Grouping,
    cl::callback([](const bool &) { Mode = QuietMode; }));
static cl::alias QuietModeAlias("quiet", cl::desc("Alias for -q"), cl::aliasopt(QuietModeOption));
static cl::alias SilentModeAlias("silent", cl::desc("Alias for -q"), cl::aliasopt(QuietModeOption));

static cl::opt<bool> CountAllOption("countall", cl::desc("Count and display the total number matched positions of files that have at least one match."),
    cl::cat(Output_Options),
    cl::callback([](const bool &) { Mode = CountAll; }));

bool WithFilenameFlag;
static cl::opt<bool, true> WithFilenameOption("H", cl::location(WithFilenameFlag), cl::desc("Show the file name with each matching line."), cl::cat(Output_Options), cl::Grouping);
static cl::alias WithFilenameAlias("with-filename", cl::desc("Alias for -H"), cl::aliasopt(WithFilenameOption));

bool NoFilenameFlag;
static cl::opt<bool, true> NoFilenameOption("h", cl::location(NoFilenameFlag), cl::desc("Do not show filenames with matches."), cl::cat(Output_Options), cl::Grouping);
static cl::alias NoFilenameAlias("no-filename", cl::desc("Alias for -h"), cl::aliasopt(NoFilenameOption));

bool NullFlag;
static cl::opt<bool, true> NullOption("Z", cl::location(NullFlag), cl::desc("Write NUL characters after filenames generated to output."), cl::cat(Output_Options), cl::Grouping);
static cl::alias NullAlias("null", cl::desc("Alias for -Z"), cl::aliasopt(NullOption));

bool LineNumberFlag;
static cl::opt<bool, true> LineNumberOption("n", cl::location(LineNumberFlag), cl::desc("Show the line number with each matching line."), cl::cat(Output_Options), cl::Grouping);
static cl::alias LineNumberAlias("line-number", cl::desc("Alias for -n"), cl::aliasopt(LineNumberOption));

bool ByteOffsetFlag;
static cl::opt<bool, true> ByteOffsetOption("b", cl::location(ByteOffsetFlag), cl::desc("Show the byte offset within the file for each matching line."), cl::cat(Output_Options), cl::Grouping);
static cl::alias ByteOffsetAlias("byte-offset", cl::desc("Alias for -b"), cl::aliasopt(ByteOffsetOption));

bool InitialTabFlag;
static cl::opt<bool, true> InitialTabOption("T", cl::location(InitialTabFlag), cl::desc("Line up matched line content using an initial tab character."), cl::cat(Output_Options), cl::Grouping);
static cl::alias InitialTabAlias("initial-tab", cl::desc("Alias for -T"), cl::aliasopt(InitialTabOption));

bool OnlyMatchingFlag;
static cl::opt<bool, true> OnlyMatchingOption("o", cl::location(OnlyMatchingFlag), cl::desc("Display only the matched text: each maximal span of nonempty matches, one per output line (with -b, its offset)."), cl::cat(Output_Options), cl::Grouping);
static cl::alias OnlyMatchingAlias("only-matching", cl::desc("Alias for -o"), cl::aliasopt(OnlyMatchingOption));

std::string ReplaceFlag;
bool ReplaceFlagSet;
static cl::opt<std::string, true> ReplaceOption("replace", cl::location(ReplaceFlag), cl::value_desc("replacement"),
    cl::desc("Print each matching line with its matches replaced: $n, ${n} or \\n for capture n "
             "(so far, captures of one string only), $$ for $, \\\\ for \\, \\t, \\x{HH...}."),
    cl::cat(Output_Options));

std::string LabelFlag;
    static cl::opt<std::string, true> LabelOption("label", cl::location(LabelFlag), cl::init("(standard input)"),
                                              cl::desc("Set a label for input lines matched from stdin."), cl::cat(Output_Options));

bool LineBufferedFlag;
static cl::opt<bool, true> LineBufferedOption("line-buffered", cl::location(LineBufferedFlag), cl::desc("Buffer lines to output."), cl::cat(Output_Options));

int AfterContext;
    static cl::opt<int, true> AfterContextOption("A", cl::location(AfterContext), cl::desc("Print <num> lines of context after each matching line."), cl::cat(Output_Options), cl::Prefix, cl::init(0));
static cl::alias AfterContextAlias("after-context", cl::desc("Alias for -A"), cl::aliasopt(AfterContextOption));

int BeforeContext;
static cl::opt<int, true> BeforeContextOption("B", cl::location(BeforeContext), cl::desc("Print <num> lines of context before each matching line."), cl::cat(Output_Options), cl::Prefix, cl::init(0));
static cl::alias BeforeContextAlias("before-context", cl::desc("Alias for -B"), cl::aliasopt(BeforeContextOption));

static cl::opt<int> Context("C", cl::desc("Print <num> lines of context before and after each matching line."), cl::cat(Output_Options), cl::Prefix, cl::init(0));
static cl::alias ContextAlias("context", cl::desc("Alias for -C"), cl::aliasopt(Context));

int MaxCountFlag;
static cl::opt<int, true> MaxCountOption("m", cl::location(MaxCountFlag),
                                         cl::desc("Process only the first <num> matches per file."),
                                         cl::cat(Output_Options), cl::Prefix);
static cl::alias MaxCountAlias("max-count", cl::desc("Alias for -m"), cl::aliasopt(MaxCountOption));

ColoringType ColorFlag;

static cl::opt<ColoringType, true> Color("colors", cl::desc("Set colorization of the output"), cl::location(ColorFlag), cl::cat(Output_Options), cl::init(autoColor),
                                 cl::values(clEnumValN(alwaysColor, "always", "Enable colorization"),
                                            clEnumValN(autoColor,   "auto", "Colorize output to a terminal (not with NO_COLOR or TERM=dumb)"),
                                            clEnumValN(neverColor,  "never", "Disable colorization")));
static cl::alias ColorAlias("colours", cl::desc("Alias for -color"), cl::aliasopt(Color));

//
// Handler for errors reported through llvm::report_fatal_error.  Report
// and signal error the InternalFailure exit code.
//
static void icgrep_error_handler(void *UserData, const char * Message, bool GenCrashDiag) {
    // Modified from LLVM's internal report_fatal_error logic.
    SmallVector<char, 64> Buffer;
    raw_svector_ostream OS(Buffer);
    OS << "icgrep ERROR: " << Message << "\n";
    const auto MessageStr = OS.str();
    ssize_t written = ::write(2, MessageStr.data(), MessageStr.size());
    (void)written; // If something went wrong, we deliberately just give up.
    // Run the interrupt handlers to make sure any special cleanups get done, in
    // particular that we remove files registered with RemoveFileOnSignal.
    llvm::sys::RunInterruptHandlers();
    exit(InternalFailureCode);
}

// --mmap and --output (toolchain/toolio.h)
static toolio::RegisterInputOptions InputOutputInputOptions;
static toolio::RegisterOutputOptions InputOutputOutputOptions;

void InitializeCommandLineInterface(int argc, char *argv[]) {
    llvm::install_fatal_error_handler(&icgrep_error_handler);
    codegen::ParseCommandLineOptions(argc, argv, {&re::RE_Options, &Input_Options, &Output_Options, &argv::File_Select_Options, &toolio::InputOutputOptions, &codegen::InputErrorOptions}, "", UsageErrorCode);
    
    // As in GNU grep, -a is --binary-files=text and -I is --binary-files=without-match,
    // and the last of these options given decides the mode.  (LLVM gives an option
    // within a group other than the last one position 0, so in "-I -an", -I wins.)
    auto position = [](const cl::Option & opt) {
        return opt.getNumOccurrences() ? static_cast<int>(opt.getPosition()) : -1;
    };
    int binaryModePosition = position(BinaryFilesOption);
    if (TextFlag && (position(TextOption) >= binaryModePosition)) {
        BinaryFilesFlag = Text;
        binaryModePosition = position(TextOption);
    }
    if (BinaryNonMatchingFlag && (position(BinaryNonMatchingOption) >= binaryModePosition)) {
        BinaryFilesFlag = WithoutMatch;
    }
    if (BinaryFlag) {
        llvm::report_fatal_error("Sorry, -U is not yet supported.\n");
    }
    if (LineBufferedFlag) {
        llvm::report_fatal_error("Sorry, -line-buffered is not yet supported.\n");
    }
    ReplaceFlagSet = ReplaceOption.getNumOccurrences() > 0;
    if (ReplaceFlagSet) {
        if (Mode != NormalMode) {
            llvm::report_fatal_error("--replace cannot be used with -c, -l, -L or -q.\n");
        }
        if (OnlyMatchingFlag) {
            llvm::report_fatal_error("--replace cannot be used with -o.\n");
        }
        if (InvertMatchFlag) {
            llvm::report_fatal_error("--replace cannot be used with -v.\n");
        }
        if ((Context != 0) || (AfterContext != 0) || (BeforeContext != 0)) {
            llvm::report_fatal_error("--replace cannot be used with context lines (-A, -B, -C).\n");
        }
        if (UnicodeLinesFlag) {
            llvm::report_fatal_error("--replace cannot be used with -Unicode-lines.\n");
        }
    }
    if (Context != 0) {
        if (AfterContext == 0) AfterContext = Context;
        if (BeforeContext == 0) BeforeContext = Context;
    }
    if ((Mode == QuietMode) | (Mode == FilesWithMatch) | (Mode == FilesWithoutMatch)) {
        MaxCountFlag = 1;
    }
}
}
