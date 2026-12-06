/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <llvm/Support/CommandLine.h>
#include <initializer_list>
#include <vector>

// The categories of the command-line options of the Parabix tools
// (doc/command-line-options.md §2).
//
// Every Parabix option belongs to a codegen::OptionCategory; options in no
// such category are LLVM's own, which only --help-llvm shows.  A category is
//  - of a tool (Scope::Tool: the options of one tool) or shared (Scope::Shared:
//    options defined in a library, accepted by every tool linking it), and
//  - for users (Tier::User) or for developers of Parabix (Tier::Developer).
//
// --help shows the user categories that the tool names to ParseCommandLineOptions
// (all user categories if it names none), the shared ones shown by every tool
// (Execution and Object Cache Options) and LLVM's Generic Options; --help-hidden
// shows every Parabix category, hidden options included.  Categories are shown
// in the order: user (tool, then shared), developer (tool, then shared); within
// those, by rank and then in the order the tool names them.

namespace codegen {

class OptionCategory : public llvm::cl::OptionCategory {
public:
    enum class Tier { User, Developer };
    enum class Scope { Tool, Shared };

    // The ranks of the shared categories, in the order shown.
    enum Rank : int {
        ToolRank = 0,
        RegularExpressionRank = 10,
        CSVRank = 15,
        FileSelectionRank = 30,
        InputOutputRank = 40,
        InputErrorRank = 45,
        ExecutionRank = 50,
        ObjectCacheRank = 60,
        TestingRank = 70,
        DiagnosticRank = 100,
        InstrumentationRank = 110,
        DebuggingRank = 120,
        PipelineRank = 130,
        CodeGenerationRank = 140,
        PabloRank = 150,
        RegularExpressionEngineRank = 160,
        CharacterClassRank = 170,
        StreamKernelRank = 180,
        NormalizationRank = 190,
        FocusedTransformRank = 200
    };

    // A category of a tool's own options.
    OptionCategory(llvm::StringRef name, llvm::StringRef description = "", Tier tier = Tier::User);

    // A shared category (alwaysShown: in --help of every tool).
    OptionCategory(llvm::StringRef name, llvm::StringRef description, Tier tier, Rank rank, bool alwaysShown = false);

    Tier tier() const { return mTier; }
    Scope scope() const { return mScope; }
    int rank() const { return mRank; }
    bool alwaysShown() const { return mAlwaysShown; }

    // The categories constructed so far, in order of construction.
    static const std::vector<const OptionCategory *> & all();

private:
    const Tier mTier;
    const Scope mScope;
    const int mRank;
    const bool mAlwaysShown;
};

// Shared categories of lib/toolchain.
extern OptionCategory InputErrorOptions;       // ill-formed input
extern OptionCategory ExecutionOptions;        // threads, segment size
extern OptionCategory ObjectCacheOptions;      // the JIT object cache
extern OptionCategory JIT_InfoOptions;         // Diagnostic Output Options
extern OptionCategory InstrumentationOptions;
extern OptionCategory DebuggingOptions;        // checks and debugging aids
extern OptionCategory PipelineOptions;         // pipeline construction and threading
extern OptionCategory CodeGenOptions;          // JIT code generation
extern OptionCategory PabloOptions;            // the Pablo compiler
extern OptionCategory RE_EngineOptions;        // regular expression compilation strategies
extern OptionCategory CharClassOptions;        // character class and UTF compilers
extern OptionCategory StreamKernelOptions;     // stream utility kernels

// A tool that compiles no kernels declares one (static), so that its --help
// leaves out the options shown by every other tool (Execution, Object Cache).
struct ToolWithoutJIT {
    ToolWithoutJIT();
};

// The forms of help: --help, --help-hidden, --help-markdown, --help-markdown-shared.
enum class HelpForm { User, Hidden, MarkdownTool, MarkdownShared };
void PrintParabixHelp(HelpForm form);

// Installs the Parabix help options in place of LLVM's (ParseCommandLineOptions
// does, before parsing).
void InstallParabixHelp(std::initializer_list<const OptionCategory *> categories, llvm::StringRef overview);

// With --print-options, writes the options of the command line (TEST_FLAGS
// included) to stderr, each with its category (ParseCommandLineOptions does,
// after parsing).
void PrintGivenOptions(const std::vector<const char *> & argv);

}
