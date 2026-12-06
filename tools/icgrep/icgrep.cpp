/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <cstdio>
#include <vector>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/PrettyStackTrace.h>
#include <llvm/Support/Signals.h>
#include <llvm/Support/ManagedStatic.h>
#include <llvm/Support/raw_ostream.h>
#include <re/adt/re_alt.h>
#include <re/adt/re_seq.h>
#include <re/adt/re_start.h>
#include <re/adt/re_end.h>
#include <re/adt/re_utility.h>
#include <re/parse/parser.h>
#include <re/parse/replacement_parser.h>
#include <re/analysis/replacement_analysis.h>
#include <re/toolchain/toolchain.h>
#include <grep/grep_engine.h>
#include "grep_interface.h"
#include <fstream>
#include <string>
#include <toolchain/toolchain.h>
#include <boost/filesystem.hpp>
#include <fileselect/file_select.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <llvm/ADT/STLExtras.h> // for make_unique
#include <kernel/pipeline/driver/cpudriver.h>
#include <toolchain/toolio.h>
#ifdef ENABLE_PAPI
#include <util/papi_helper.hpp>
#endif

using namespace llvm;

// The regex (unless given by -e or -f) and the input files; with no input
// files, the standard input is searched (toolio conventions).
static cl::list<std::string> inputFiles(cl::Positional, cl::desc("<regex> <input file ...>"), cl::ZeroOrMore);

static cl::opt<bool> ByteMode("enable-byte-mode", cl::desc("Process regular expressions in byte mode"), cl::cat(codegen::RE_EngineOptions));

static cl::opt<int> REsPerGroup("re-num", cl::desc("Number of regular expressions processed by each kernel."), cl::init(0), cl::cat(codegen::RE_EngineOptions));

static re::ModeFlagSet globalFlags = re::MULTILINE_MODE_FLAG;

re::RE * readRE() {

    if (argv::FileFlag != "") {
        std::ifstream regexFile(argv::FileFlag.c_str());
        std::string r;
        if (regexFile.is_open()) {
            while (std::getline(regexFile, r)) {
                argv::RegexpVector.push_back(r);
            }
            regexFile.close();
        }
    }

    // if there are no regexes specified through -e or -f, the first positional argument
    // must be a regex, not an input file.

    if (argv::RegexpVector.size() == 0) {
        if (inputFiles.empty()) {
            llvm::errs() << "Usage: " << toolio::programName() << " [OPTION]... PATTERNS [FILE]...\n"
                         << "Try '" << toolio::programName() << " --help' for more information.\n";
            exit(argv::UsageErrorCode);
        }
        argv::RegexpVector.push_back(inputFiles[0]);
        inputFiles.erase(inputFiles.begin());
    }

    std::vector<re::RE *> REs;
    for (unsigned i = 0; i < argv::RegexpVector.size(); i++) {
        re::RE * re_ast = re::RE_Parser::parse(argv::RegexpVector[i], globalFlags, argv::RegexpSyntax, ByteMode);
        REs.push_back(re_ast);
    }
    re::RE * fullRE = makeAlt(REs.begin(), REs.end());

    if (argv::WordRegexpFlag) {
        fullRE = re::makeSeq({re::makeWordBoundary(), fullRE, re::makeWordBoundary()});
    }
    if (argv::LineRegexpFlag) {
        fullRE = re::makeSeq({re::makeStart(), fullRE, re::makeEnd()});
    }

    return fullRE;
}

namespace fs = boost::filesystem;

int main(int argc, char *argv[]) {
    llvm_shutdown_obj shutdown;
    argv::InitializeCommandLineInterface(argc, argv);
    // The output: the standard output, or the file of --output
    if (!toolio::openOutput()) {
        return argv::FileErrorExitCode;
    }
    CPUDriver driver("icgrep");

    auto RE = readRE();

    // Standard input is searched in its place among the files, as "-".
    argv::FileSelectConfig config;
    config.stdinAsPath = true;
    const argv::FileSelection allFiles(driver, inputFiles, config);
    // Read while compiling: the standard input, from a pipe or a terminal (not
    // with -q, which may stop before reading it: the data read ahead would be
    // taken from its writer for nothing), and the files.
    if (allFiles.stdinSelected() && (argv::Mode != argv::QuietMode)) {
        toolio::startReadAhead(STDIN_FILENO);
    }
    std::vector<std::string> fileNames;
    fileNames.reserve(allFiles.size());
    for (const auto & path : allFiles.paths()) {
        if (path.string() != "-") fileNames.push_back(path.string());
    }
    toolio::prefetchFiles(std::move(fileNames));
    if (allFiles.showFileNames() && !argv::NoFilenameFlag) {
        argv::WithFilenameFlag = true;
    }

    std::unique_ptr<grep::GrepEngine> grep;
    switch (argv::Mode) {
        case argv::NormalMode:
            grep = std::make_unique<grep::EmitMatchesEngine>(driver);
            if (argv::MaxCountFlag) grep->setMaxCount(argv::MaxCountFlag);
            if (argv::WithFilenameFlag) grep->showFileNames();
            if (argv::LineNumberFlag) grep->showLineNumbers();
            if (argv::ByteOffsetFlag) grep->showByteOffsets();
            if (argv::OnlyMatchingFlag) grep->setOnlyMatching();
            if (argv::InitialTabFlag) grep->setInitialTab();
            // (auto: when the output is a terminal)
            if (toolio::useColor(argv::ColorFlag == argv::alwaysColor ? toolio::ColorMode::Always
                                 : argv::ColorFlag == argv::neverColor ? toolio::ColorMode::Never
                                 : toolio::ColorMode::Auto, toolio::outputFD())) {
                grep->setColoring();
            }
           break;
        case argv::CountOnly:
        case argv::CountAll:
            grep = std::make_unique<grep::CountOnlyEngine>(driver, argv::Mode == argv::CountAll);
            if (argv::WithFilenameFlag) grep->showFileNames();
            if (argv::MaxCountFlag) grep->setMaxCount(argv::MaxCountFlag);
           break;
        case argv::FilesWithMatch:
        case argv::FilesWithoutMatch:
            grep = std::make_unique<grep::MatchOnlyEngine>(driver, argv::Mode == argv::FilesWithMatch, argv::NullFlag);
            break;
        case argv::QuietMode:
           grep = std::make_unique<grep::QuietModeEngine>(driver);
            break;
        default: llvm_unreachable("Invalid grep mode!");
    }
    if (argv::InvertMatchFlag) grep->setInvertMatches();
    if (argv::UnicodeLinesFlag) {
        grep->setRecordBreak(grep::GrepRecordBreakKind::Unicode);
    } else if (argv::NullDataFlag) {
        grep->setRecordBreak(grep::GrepRecordBreakKind::Null);
    } else {
        grep->setRecordBreak(grep::GrepRecordBreakKind::LF);
    }
    grep->setContextLines(argv::BeforeContext, argv::AfterContext);

    grep->setStdinLabel(argv::LabelFlag);
    if (argv::NoMessagesFlag) grep->suppressFileMessages();
    if (toolio::mmapRequested()) grep->setPreferMMap();
    grep->setBinaryFilesOption(argv::BinaryFilesFlag);
    grep->initFileResult(allFiles.paths()); // unnecessary copy!
    if (argv::ReplaceFlagSet) {
        std::string error;
        re::RE * const replacement = re::parseReplacement(argv::ReplaceFlag, RE, error);
        if (replacement == nullptr) {
            llvm::report_fatal_error(llvm::StringRef("--replace: ") + error);
        }
        // The lines of the result must be those of the text.
        std::vector<re::ReplacementItem> items;
        re::foldReplacement(replacement, RE, items);
        const char32_t recordBreak = argv::NullDataFlag ? U'\0' : U'\n';
        for (const re::ReplacementItem & item : items) {
            if (item.literal.find(recordBreak) != std::u32string::npos) {
                llvm::report_fatal_error("--replace: the replacement may not contain a line break");
            }
        }
        grep->setReplacement(replacement);
    }
    grep->initRE(RE);
    grep->grepCodeGen();
    #ifdef REPORT_PAPI_TESTS
    papi::PapiCounter<4> jitExecution{{PAPI_L3_TCM, PAPI_L3_TCA, PAPI_TOT_INS, PAPI_TOT_CYC}};
    jitExecution.start();
    #endif
    const bool matchFound = grep->searchAllFiles();
    #ifdef REPORT_PAPI_TESTS
    jitExecution.stop();
    jitExecution.write(std::cerr);
    #endif
    if (!toolio::finishOutput()) {
        return argv::FileErrorExitCode;
    }
    // As in GNU grep, a file error takes precedence over the match result,
    // except for a match found with -q.
    if (grep->fileErrorFound() && !(matchFound && (argv::Mode == argv::QuietMode))) {
        return argv::FileErrorExitCode;
    }
    return matchFound ? argv::MatchFoundExitCode : argv::MatchNotFoundExitCode;
}
