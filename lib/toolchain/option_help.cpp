/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

// The option categories of the Parabix tools and their help (--help,
// --help-hidden, --help-llvm, --help-markdown); doc/command-line-options.md.

#include <toolchain/option_category.h>
#include <toolchain/toolchain.h>
#include <llvm/ADT/SmallPtrSet.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Process.h>
#include <llvm/Support/raw_ostream.h>
#include <algorithm>
#include <cstdlib>
#include <deque>
#include <string>

using namespace llvm;

namespace codegen {

static std::vector<const OptionCategory *> & categoryRegistry() {
    static std::vector<const OptionCategory *> categories;
    return categories;
}

OptionCategory::OptionCategory(StringRef name, StringRef description, Tier tier)
: cl::OptionCategory(name, description)
, mTier(tier), mScope(Scope::Tool), mRank(ToolRank), mAlwaysShown(false) {
    categoryRegistry().push_back(this);
}

OptionCategory::OptionCategory(StringRef name, StringRef description, Tier tier, Rank rank, bool alwaysShown)
: cl::OptionCategory(name, description)
, mTier(tier), mScope(Scope::Shared), mRank(rank), mAlwaysShown(alwaysShown) {
    categoryRegistry().push_back(this);
}

const std::vector<const OptionCategory *> & OptionCategory::all() {
    return categoryRegistry();
}

// Shared categories (their order is that of option_category.h's ranks).
using Tier = OptionCategory::Tier;

OptionCategory InputErrorOptions("Input Error Options",
    "These options control the treatment of ill-formed input.",
    Tier::User, OptionCategory::InputErrorRank);
OptionCategory ExecutionOptions("Execution Options",
    "These options control the parallel execution of the tool's pipeline.",
    Tier::User, OptionCategory::ExecutionRank, true);
OptionCategory ObjectCacheOptions("Object Cache Options",
    "These options control the cache of compiled kernels (by default ~/.parabix/objcache).",
    Tier::User, OptionCategory::ObjectCacheRank, true);
OptionCategory JIT_InfoOptions("Diagnostic Output Options",
    "These options write the code generated at each stage of JIT compilation, and other reports of it, to stderr or files.",
    Tier::Developer, OptionCategory::DiagnosticRank);
OptionCategory InstrumentationOptions("Instrumentation Options",
    "These options instrument the generated code to trace or count what it does when executed.",
    Tier::Developer, OptionCategory::InstrumentationRank);
OptionCategory DebuggingOptions("Checking and Debugging Options",
    "These options add checks to the generated code, or change it to help find errors.",
    Tier::Developer, OptionCategory::DebuggingRank);
OptionCategory PipelineOptions("Pipeline and Threading Options",
    "These options control how pipelines are built, buffered and scheduled.",
    Tier::Developer, OptionCategory::PipelineRank);
OptionCategory CodeGenOptions("Code Generation Options",
    "These options control how kernel code is generated and compiled.",
    Tier::Developer, OptionCategory::CodeGenerationRank);
OptionCategory PabloOptions("Pablo Compiler Options",
    "These options control the compilation of Pablo kernels.",
    Tier::Developer, OptionCategory::PabloRank);
OptionCategory RE_EngineOptions("Regular Expression Engine Options",
    "These options choose among strategies for compiling regular expressions (doc/re-modes.md).",
    Tier::Developer, OptionCategory::RegularExpressionEngineRank);
OptionCategory CharClassOptions("Character Class and UTF Compiler Options",
    "These options control the compilation of character classes to bit stream logic.",
    Tier::Developer, OptionCategory::CharacterClassRank);
OptionCategory StreamKernelOptions("Stream Kernel Options",
    "These options choose among implementations of the stream utility kernels.",
    Tier::Developer, OptionCategory::StreamKernelRank);

namespace {

std::vector<const OptionCategory *> ToolCategories;   // as named to ParseCommandLineOptions
std::string Overview;
std::deque<std::string> WrappedDescriptions;         // kept for the options' HelpStr
bool PrintOptionsFlag = false;                       // --print-options
bool WithoutJIT = false;                             // ToolWithoutJIT

// LLVM's "Generic Options" (--help, --version, ...).
cl::OptionCategory * genericCategory() {
    auto & map = cl::getRegisteredOptions();
    auto f = map.find("version");
    if (f == map.end() || f->second->Categories.empty()) return nullptr;
    return f->second->Categories[0];
}

const OptionCategory * parabixCategory(const cl::OptionCategory * c) {
    for (const OptionCategory * p : OptionCategory::all()) {
        if (p == c) return p;
    }
    return nullptr;
}

bool belongsTo(const cl::Option * O, const cl::OptionCategory * c) {
    return std::find(O->Categories.begin(), O->Categories.end(), c) != O->Categories.end();
}

std::vector<cl::Option *> registeredOptions() {
    std::vector<cl::Option *> options;
    SmallPtrSet<cl::Option *, 32> seen;
    for (auto & entry : cl::getRegisteredOptions()) {
        cl::Option * const O = entry.second;
        if (seen.insert(O).second) options.push_back(O);
    }
    return options;
}

// The width to wrap descriptions in: the terminal's, else $COLUMNS, else none.
size_t helpColumns(bool markdown) {
    if (markdown) return 100;
    if (const unsigned c = sys::Process::StandardOutColumns()) return c;
    if (const char * env = std::getenv("COLUMNS")) {
        const long c = std::atol(env);
        if (c > 0) return static_cast<size_t>(c);
    }
    return 0;
}

// Word-wraps the description of O, as LLVM prints it: each line at column
// width (the first after the padding and " - ", the next after a newline).
void wrapDescription(cl::Option * O, size_t width, size_t columns) {
    if (columns == 0 || !O->hasArgStr() || O->HelpStr.contains('\n')) return;
    // LLVM pads "-name[=<value>]" (an optional value) as if it were "-name=<value>".
    const bool optionalValue = (O->getValueExpectedFlag() == cl::ValueOptional) && !O->ValueStr.empty();
    const size_t start = width + (optionalValue ? 2 : 0);
    if (columns < start + 30) return;
    const size_t room = columns - start;
    if (O->HelpStr.size() <= room) return;
    std::string wrapped;
    size_t lineLength = 0;
    StringRef rest = O->HelpStr;
    while (!rest.empty()) {
        rest = rest.ltrim(' ');
        if (rest.empty()) break;
        const StringRef word = rest.take_until([](char c) { return c == ' '; });
        rest = rest.drop_front(word.size());
        if (lineLength > 0 && lineLength + 1 + word.size() > room) {
            wrapped += optionalValue ? "\n  " : "\n";
            lineLength = 0;
        } else if (lineLength > 0) {
            wrapped += ' ';
            lineLength++;
        }
        wrapped += word.str();
        lineLength += word.size();
    }
    WrappedDescriptions.push_back(std::move(wrapped));
    O->setDescription(WrappedDescriptions.back());
}

std::string usageLine() {
    std::string usage = "USAGE: ";
    usage += sys::path::filename(ProgramName ? ProgramName : "").str();
    usage += " [options]";
    auto & top = cl::SubCommand::getTopLevel();
    for (cl::Option * O : top.PositionalOpts) {
        if (O->hasArgStr()) usage += (" --" + O->ArgStr).str();
        usage += (" " + O->HelpStr).str();
    }
    if (top.ConsumeAfterOpt) {
        usage += (" " + top.ConsumeAfterOpt->HelpStr).str();
    }
    return usage;
}

struct ShownCategory {
    const cl::OptionCategory * category;
    const OptionCategory * parabix;     // null for LLVM's Generic Options
};

// The categories of a form of help, in the order shown: the user categories
// the tool names, in its order; the other user categories (of the tool, then
// shared, by rank); the developer categories (of the tool, then shared, by rank).
std::vector<ShownCategory> shownCategories(HelpForm form) {
    struct Key { int tier; int group; int order; size_t index; };
    std::vector<std::pair<Key, ShownCategory>> shown;
    const auto & all = OptionCategory::all();
    for (size_t i = 0; i < all.size(); i++) {
        const OptionCategory * c = all[i];
        const auto named = std::find(ToolCategories.begin(), ToolCategories.end(), c);
        // (The shared reference shows the shared categories in their own order.)
        const bool isNamed = (named != ToolCategories.end()) && (form != HelpForm::MarkdownShared);
        bool show = false;
        switch (form) {
        case HelpForm::User:
            show = c->tier() == Tier::User && (ToolCategories.empty() || isNamed || (c->alwaysShown() && !WithoutJIT));
            break;
        case HelpForm::Hidden:
            show = true;
            break;
        case HelpForm::MarkdownTool:
            show = c->scope() == OptionCategory::Scope::Tool;
            break;
        case HelpForm::MarkdownShared:
            show = c->scope() == OptionCategory::Scope::Shared;
            break;
        }
        if (!show) continue;
        const int scope = static_cast<int>(c->scope());
        Key k{static_cast<int>(c->tier()), 0, 0, i};
        if (c->tier() == Tier::User && isNamed) {
            k.order = static_cast<int>(named - ToolCategories.begin());
        } else {
            k.group = 1 + scope;
            k.order = c->rank();
        }
        shown.emplace_back(k, ShownCategory{c, c});
    }
    if (form != HelpForm::MarkdownTool) {
        if (cl::OptionCategory * generic = genericCategory()) {
            Key k{static_cast<int>(Tier::User), 1 + static_cast<int>(OptionCategory::Scope::Shared), 90, 0};
            shown.emplace_back(k, ShownCategory{generic, nullptr});
        }
    }
    std::stable_sort(shown.begin(), shown.end(), [](const auto & a, const auto & b) {
        const Key & x = a.first; const Key & y = b.first;
        return std::tie(x.tier, x.group, x.order, x.index) < std::tie(y.tier, y.group, y.order, y.index);
    });
    std::vector<ShownCategory> result;
    for (auto & s : shown) result.push_back(s.second);
    return result;
}

bool lessByName(const cl::Option * a, const cl::Option * b) {
    // Options named by their values (-E, -F, ...) first, by their headings.
    if (a->hasArgStr() != b->hasArgStr()) return !a->hasArgStr();
    const StringRef x = a->hasArgStr() ? a->ArgStr : a->HelpStr;
    const StringRef y = b->hasArgStr() ? b->ArgStr : b->HelpStr;
    const int c = x.compare_insensitive(y);
    return c != 0 ? c < 0 : x < y;
}

} // anonymous namespace

void PrintParabixHelp(HelpForm form) {
    const bool markdown = (form == HelpForm::MarkdownTool) || (form == HelpForm::MarkdownShared);
    const bool showHidden = (form != HelpForm::User);
    const size_t columns = helpColumns(markdown);
    raw_ostream & out = outs();
    const StringRef program = sys::path::filename(ProgramName ? ProgramName : "");

    if (form == HelpForm::MarkdownTool) {
        out << "## `" << program << "`\n\n";
        if (!Overview.empty()) out << Overview << "\n\n";
        out << "```text\n" << usageLine() << "\n```\n\n";
    } else if (form != HelpForm::MarkdownShared) {
        if (!Overview.empty()) out << "OVERVIEW: " << Overview << "\n\n";
        out << usageLine() << "\n\n";
    }

    const auto options = registeredOptions();
    auto membersOf = [&](const cl::OptionCategory * category, bool withHidden) {
        std::vector<cl::Option *> members;
        for (cl::Option * O : options) {
            const auto hidden = O->getOptionHiddenFlag();
            if (hidden == cl::ReallyHidden || (hidden == cl::Hidden && !withHidden)) continue;
            if (belongsTo(O, category)) members.push_back(O);
        }
        return members;
    };
    for (const ShownCategory & s : shownCategories(form)) {
        std::vector<cl::Option *> members = membersOf(s.category, showHidden);
        if (members.empty()) continue;
        std::sort(members.begin(), members.end(), lessByName);
        size_t width = 0;
        for (cl::Option * O : members) width = std::max(width, O->getOptionWidth());
        const bool developer = s.parabix && s.parabix->tier() == Tier::Developer;
        if (markdown) {
            out << "### " << s.category->getName() << (developer ? " (developer)" : "") << "\n\n";
            if (!s.category->getDescription().empty()) out << s.category->getDescription() << "\n\n";
            out << "```text\n";
        } else {
            out << s.category->getName() << ":\n";
            if (!s.category->getDescription().empty()) out << s.category->getDescription() << "\n";
            out << "\n";
        }
        for (cl::Option * O : members) {
            wrapDescription(O, width, columns);
            O->printOptionInfo(width);
        }
        out << (markdown ? "```\n\n" : "\n");
    }

    if (form == HelpForm::MarkdownTool) {
        std::string shared;
        for (const ShownCategory & s : shownCategories(HelpForm::User)) {
            if (s.parabix && s.parabix->scope() == OptionCategory::Scope::Shared && !membersOf(s.category, false).empty()) {
                if (!shared.empty()) shared += ", ";
                shared += s.category->getName().str();
            }
        }
        if (!shared.empty()) out << "Shared options shown by `--help`: " << shared << ".\n\n";
    } else if (form == HelpForm::User) {
        out << "Use --help-hidden for all options of " << program << ", those for developers included,\n"
               "and --help-llvm for LLVM's own options as well.\n";
    }
    out.flush();
}

ToolWithoutJIT::ToolWithoutJIT() {
    WithoutJIT = true;
}

void PrintGivenOptions(const std::vector<const char *> & argv) {
    if (!PrintOptionsFlag) return;
    auto & map = cl::getRegisteredOptions();
    raw_ostream & out = errs();
    out << sys::path::filename(ProgramName ? ProgramName : "") << " options:\n";
    for (size_t i = 1; i < argv.size(); i++) {
        StringRef arg(argv[i]);
        if (arg == "--") break;
        if (arg.size() < 2 || arg[0] != '-') continue;
        StringRef name = arg.drop_front(arg[1] == '-' ? 2 : 1);
        const bool hasValue = name.contains('=');
        name = name.take_until([](char c) { return c == '='; });
        auto f = map.find(name);
        std::string text = arg.str();
        std::string category = "grouped letters";
        if (f != map.end()) {
            cl::Option * const O = f->second;
            if (!hasValue && O->getValueExpectedFlag() == cl::ValueRequired && O->hasArgStr() && i + 1 < argv.size()) {
                text += " ";
                text += argv[++i];
            }
            category = O->Categories.empty() ? "" : O->Categories[0]->getName().str();
            if (O->Categories.empty() || parabixCategory(O->Categories[0]) == nullptr) {
                if (O->Categories.empty() || O->Categories[0] != genericCategory()) category = "LLVM: " + category;
            }
        }
        out << "  " << text;
        out.indent(text.size() < 38 ? 38 - text.size() : 1) << "[" << category << "]\n";
    }
}

// Replaces LLVM's --help and --help-hidden by the Parabix forms, keeping LLVM's
// own help (of all options, LLVM's included) as --help-llvm.  Called before
// the command line is parsed.
void InstallParabixHelp(std::initializer_list<const OptionCategory *> categories, StringRef overview) {
    static bool installed = false;
    if (installed) return;
    installed = true;
    ToolCategories.assign(categories.begin(), categories.end());
    Overview = overview.str();
    auto & map = cl::getRegisteredOptions();
    auto lookup = [&](StringRef name) -> cl::Option * {
        auto f = map.find(name);
        return (f == map.end()) ? nullptr : f->second;
    };
    cl::OptionCategory * const generic = genericCategory();
    if (generic == nullptr) return;
    cl::Option * const llvmHelp = lookup("help");
    cl::Option * const llvmHelpHidden = lookup("help-hidden");
    if (llvmHelp == nullptr || llvmHelpHidden == nullptr) return;
    llvmHelp->setArgStr("help-llvm-visible");
    llvmHelp->setHiddenFlag(cl::ReallyHidden);
    llvmHelpHidden->setArgStr("help-llvm");
    llvmHelpHidden->setDescription("Display all options, LLVM's own included (in LLVM's form)");
    for (StringRef name : {"help-list", "help-list-hidden"}) {
        if (cl::Option * O = lookup(name)) O->setHiddenFlag(cl::ReallyHidden);
    }
    // LLVM's --print-options and --print-all-options work only where a tool calls
    // cl::PrintOptionValues, and then list most of LLVM's options as non-default:
    // --print-options is the Parabix one (PrintGivenOptions).
    if (cl::Option * O = lookup("print-options")) {
        O->setArgStr("print-llvm-options");
        O->setHiddenFlag(cl::ReallyHidden);
    }
    if (cl::Option * O = lookup("print-all-options")) O->setHiddenFlag(cl::ReallyHidden);
    static cl::opt<bool, true> PrintOptions("print-options", cl::location(PrintOptionsFlag),
                                      cl::desc("Write the options given (TEST_FLAGS included) to stderr, each with its category"),
                                      cl::cat(*generic), cl::Hidden);
    static cl::opt<bool> Help("help", cl::desc("Display the options of the tool (--help-hidden for more)"),
                              cl::ValueDisallowed, cl::cat(*generic),
                              cl::callback([](const bool &) { PrintParabixHelp(HelpForm::User); std::exit(0); }));
    static cl::opt<bool> HelpHidden("help-hidden", cl::desc("Display all the options of the tool, those for developers included"),
                                    cl::ValueDisallowed, cl::cat(*generic),
                                    cl::callback([](const bool &) { PrintParabixHelp(HelpForm::Hidden); std::exit(0); }));
    static cl::opt<bool> HelpMarkdown("help-markdown", cl::desc("Write the options of the tool's own categories in Markdown "
                                                                "(for doc/command-line-reference.md)"),
                                      cl::ValueDisallowed, cl::cat(*generic), cl::Hidden,
                                      cl::callback([](const bool &) { PrintParabixHelp(HelpForm::MarkdownTool); std::exit(0); }));
    static cl::opt<bool> HelpMarkdownShared("help-markdown-shared", cl::desc("Write the options of the shared categories in Markdown "
                                                                            "(for doc/command-line-reference.md)"),
                                            cl::ValueDisallowed, cl::cat(*generic), cl::Hidden,
                                            cl::callback([](const bool &) { PrintParabixHelp(HelpForm::MarkdownShared); std::exit(0); }));
    if (lookup("h") == nullptr) {
        static cl::alias HelpAlias("h", cl::desc("Alias for --help"), cl::aliasopt(Help));
    }
}

}
