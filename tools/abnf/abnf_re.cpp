/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  abnf_re: ABNF grammars (RFC 5234, RFC 7405) as named regular expressions
//  (re/abnf/abnf_grammar.h; doc/abnf-grammars.md §4).
//
//  abnf_re [--grammar-id=ID] [--octets] [--rule=NAME] [--inline] file|ID
//  abnf_re [--inline] --rule=ID:NAME [ID]
//      Parse the ABNF of the file, or the grammar ID of the grammar directory
//      (re/abnf/abnf_registry.h; a grammar's manifest is read only then), and
//      print each rule (or the rule NAME): its
//      regular expression, in the syntax of icgrep, with the rules it uses as
//      (?&ID:rule) (with --inline, their definitions in their place), or the
//      reason it is unavailable.  A rule solved from left- or right-linear
//      recursion is marked so.  The ID is by default the file name up to its
//      first dot, in upper case (rfc3986.abnf: RFC3986).  With --octets, the
//      terminal values are bytes, not codepoints.  A rule named as in a
//      pattern, ID:NAME (RFC3986:host, (?&RFC3986:host)), names its grammar
//      too: the grammar argument may be left out, and if given must be ID.
//  abnf_re --core
//      Print the core rules (RFC 5234 Appendix B.1).
//  abnf_re --grammars
//      List the grammars of the grammar directory.
//  abnf_re --self-test
//      Run the built-in test cases.

#include <re/abnf/abnf_grammar.h>
#include <re/abnf/abnf_registry.h>
#include <re/adt/adt.h>
#include <re/analysis/validation.h>
#include <set>
#include <re/parse/parser.h>
#include <re/printer/re_syntax_printer.h>
#include <re/transforms/inline_grammar_rules.h>
#include <re/unicode/casing.h>
#include <toolchain/toolio.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>
#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <sstream>
#include <vector>

using namespace re;
using namespace re::abnf;

static codegen::OptionCategory ABNF_Options("abnf_re Options",
    "The grammar is an ABNF file or the ID of a grammar of the grammar directory (RFC3986; see --grammars). "
    "A rule named with its grammar ID (--rule=RFC3986:host) needs no grammar argument.");
static llvm::cl::opt<std::string> GrammarID("grammar-id", llvm::cl::value_desc("ID"),
    llvm::cl::desc("The ID of the grammar of an ABNF file, the namespace of its rules (default: the file name up to "
                   "its first dot, in upper case: rfc3986.abnf is RFC3986)"),
    llvm::cl::cat(ABNF_Options));
static llvm::cl::opt<bool> Octets("octets", llvm::cl::desc("The terminal values of an ABNF file are bytes (default: codepoints)"),
    llvm::cl::cat(ABNF_Options));
static llvm::cl::opt<std::string> RuleName("rule", llvm::cl::value_desc("[ID:]rule"),
    llvm::cl::desc("Print only this rule: a rule of the grammar (host), or a rule with its grammar ID, as in a pattern "
                   "(RFC3986:host, for (?&RFC3986:host)), with or without the grammar argument"),
    llvm::cl::cat(ABNF_Options));
static llvm::cl::opt<bool> Inline("inline", llvm::cl::desc("Print the definitions of the rules used in place of their names"),
    llvm::cl::cat(ABNF_Options));
static llvm::cl::opt<bool> Core("core", llvm::cl::desc("Print the core rules of RFC 5234 Appendix B.1 (ID RFC5234), with no grammar argument"),
    llvm::cl::cat(ABNF_Options));
static llvm::cl::opt<bool> ListGrammars("grammars", llvm::cl::desc("List the grammar IDs of the grammar directory"), llvm::cl::cat(ABNF_Options));
static llvm::cl::opt<bool> SelfTest("self-test", llvm::cl::desc("Run the built-in test cases"), llvm::cl::cat(ABNF_Options));
static llvm::cl::list<std::string> Files(llvm::cl::Positional, llvm::cl::desc("<ABNF file | grammar ID>"), llvm::cl::ZeroOrMore,
    llvm::cl::cat(ABNF_Options));
static toolio::RegisterOutputOptions OutputOptions;
static codegen::ToolWithoutJIT WithoutJIT;

// The rule's regular expression, or "unavailable: reason".
static std::string ruleText(const Rule & r, bool inlineRules) {
    if (r.status == Rule::Status::Unavailable) return "unavailable: " + r.reason;
    SyntaxPrinterOptions options;
    options.inlineGrammarRules = inlineRules;
    return printRegexSyntax(r.name->getDefinition(), options);
}

static std::string ruleLine(const Rule & r, bool inlineRules) {
    std::string line = r.spelling;
    if (r.status == Rule::Status::Unavailable) {
        line += ": " + ruleText(r, inlineRules);
    } else {
        line += " = " + ruleText(r, inlineRules);
        if (r.status == Rule::Status::RightLinear) line += "    ; right-linear recursion, solved";
        if (r.status == Rule::Status::LeftLinear) line += "    ; left-linear recursion, solved";
    }
    return line;
}

static std::string upperCase(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {return std::toupper(c);});
    return s;
}

// The rule of --rule=ID:NAME is printed only from the grammar ID (any case).
static int printGrammar(const Grammar & g, const std::string & ruleGrammarID, const std::string & ruleName, bool inlineRules) {
    std::ostream & out = toolio::stream();
    if (!ruleGrammarID.empty() && (upperCase(ruleGrammarID) != upperCase(g.id()))) {
        std::cerr << toolio::programName() << ": --rule=" << ruleGrammarID << ":" << ruleName << " names a rule of "
                  << ruleGrammarID << ", but the grammar is " << g.id() << "\n";
        return 2;
    }
    if (!ruleName.empty()) {
        const Rule * r = g.lookup(ruleName);
        if (r == nullptr) {
            std::cerr << toolio::programName() << ": no rule " << ruleName << " in " << g.id() << "\n";
            return 1;
        }
        out << ruleLine(*r, inlineRules) << "\n";
        return 0;
    }
    unsigned unavailable = 0;
    for (const auto & r : g.rules()) {
        out << ruleLine(*r, inlineRules) << "\n";
        if (r->status == Rule::Status::Unavailable) ++unavailable;
    }
    out << "# " << g.id() << ": " << g.rules().size() << " rules, " << unavailable << " unavailable\n";
    return 0;
}

// The test cases: a grammar (ID T, codepoints unless octets), a rule and its
// text (ruleText), or the first parse error ("line N: message").
struct TestCase {
    const char * grammar;
    const char * rule;
    const char * expected;
    bool octets;
    bool inlineRules;
};

static const TestCase testCases[] = {
    // Terminals
    {"a = \"x\" / %x30-39", "a", "[Xx]|[0-9]", false, false},
    {"a = %s\"Ab\" \"-\" %x41.42", "a", "Ab-AB", false, false},
    {"a = %i\"Ab\" \"1a\"", "a", "[Aa][Bb]1[Aa]", false, false},
    {"a = %d65 %b1000010 %X43", "a", "ABC", false, false},
    {"a = \"\" \"x\"", "a", "[Xx]", false, false},
    {"a = %x20 \"(\" %x7F", "a", "\\x{20}\\(\\x{7F}", false, false},
    {"a = %x2D / %x5D / %x41", "a", "-|\\]|A", false, false},
    {"a = %x2D-2E / %x5B-5E", "a", "[\\-.]|[\\[-\\^]", false, false},
    // Octets
    {"a = %xC2-DF %x80-BF", "a", "[\\x{C2}-\\x{DF}][\\x{80}-\\x{BF}]", true, false},
    {"a = %xC2.A9", "a", "\\x{C2}\\x{A9}", true, false},
    // Repetitions, options, groups
    {"a = 2*3\"x\" *DIGIT 1*\"y\" [ \"z\" ] 4\"w\"", "a", "[Xx]{2,3}(?&RFC5234:DIGIT)*[Yy]+[Zz]?[Ww]{4}", false, false},
    {"a = *2( \"x\" / \"y\" ) 3*\"z\"", "a", "(?:[Xx]|[Yy]){0,2}[Zz]{3,}", false, false},
    {"a = 2( \"xy\" )", "a", "(?:[Xx][Yy]){2}", false, false},
    {"a = 0<anything>", "a", "(?:)", false, false},
    // References, case-insensitive names, core rules, =/
    {"a = b B\nb = \"x\"", "A", "(?&T:b)(?&T:b)", false, false},
    {"a = b B\nb = \"x\"", "a", "[Xx][Xx]", false, true},
    {"a = ALPHA / digit", "a", "(?&RFC5234:ALPHA)|(?&RFC5234:DIGIT)", false, false},
    {"a = HEXDIG", "a", "[0-9]|[Aa]|[Bb]|[Cc]|[Dd]|[Ee]|[Ff]", false, true},
    {"a = \"x\"\na =/ \"y\" / \"z\"", "a", "[Xx]|[Yy]|[Zz]", false, false},
    {"a =/ \"y\"\na = \"x\"", "a", "[Xx]|[Yy]", false, false},
    {"a = \"x\" ; a comment \"\n    / \"y\" ; another\n\n  b = \"z\"", "a", "[Xx]|[Yy]", false, false},
    {"a = <prose; with a semicolon> / \"y\"", "a", "unavailable: defined in prose: <prose; with a semicolon>", false, false},
    // Recursion
    {"list = \"a\" list / \"b\"", "list", "[Aa]*[Bb]", false, false},
    {"list = list \",\" item / item\nitem = DIGIT", "list", "(?&T:item)(?:,(?&T:item))*", false, false},
    {"a = \"x\" [a]", "a", "[Xx]*[Xx]", false, false},
    {"Abc = \"x\" / \"y\" aBC", "abc", "[Yy]*[Xx]", false, false},
    {"a = \"x\" b / \"y\"\nb = \"z\" a", "b", "(?:[Zz][Xx])*[Zz][Yy]", false, false},
    {"a = \"x\" b / \"y\"\nb = \"z\" a", "a", "[Yy]|[Xx](?&T:b)", false, false},
    {"a = a", "a", "[^\\x{0}-\\x{10FFFF}]", false, false},
    {"p = \"(\" p \")\" / \"x\"", "p", "unavailable: recursion p → p is neither left- nor right-linear", false, false},
    {"p = \"x\" p / p \"y\" / \"z\"", "p", "unavailable: recursion p → p is neither left- nor right-linear", false, false},
    {"q = p \"!\"\np = \"(\" p \")\" / \"x\"", "q",
     "unavailable: depends on T:p: recursion p → p is neither left- nor right-linear", false, false},
    {"r = q\nq = p \"!\"\np = \"(\" c \")\" / \"x\"\nc = p / \"y\"", "r",
     "unavailable: depends on T:q, unavailable through T:p: recursion p → c → p is neither left- nor right-linear", false, false},
    {"p = \"(\" c \")\" / \"x\"\nc = p / \"y\"", "c",
     "unavailable: depends on T:p: recursion p → c → p is neither left- nor right-linear", false, false},
    {"a = b", "a", "unavailable: uses the undefined rule b", false, false},
    {"a = b / \"x\" a\nc = a", "c", "unavailable: depends on T:a: uses the undefined rule b", false, false},
    // Parse errors
    {"a = \"x\"\na = \"y\"", "a", "line 2: rule a defined again (first on line 1); use =/ to add alternatives", false, false},
    {"a = \"x", "a", "line 1: a: quoted string without its closing quote", false, false},
    {"a = 3*2\"x\"", "a", "line 1: a: repetition 3*2: the minimum exceeds the maximum", false, false},
    {"a = %x41-30", "a", "line 1: a: range with its end before its start", false, false},
    {"a = %x100", "a", "line 1: a: value above the grammar's alphabet (octets)", true, false},
    {"  junk\na = \"x\"", "a", "line 1: text before the first rule: junk", false, false},
    {"a = \"x\"\n\n  / ( \"y\"", "a", "line 3: a: missing )", false, false},
    {"a = \"x\" /", "a", "line 1: a: an element is missing", false, false},
    {"a = 2 \"x\"", "a", "line 1: a: whitespace between a repetition count and its element", false, false},
    {"a = \"x\" # \"y\"", "a", "line 1: a: unexpected character #", false, false},
};

// The registry test cases: grammars (ID, ABNF, manifest) added to a registry
// without a directory, then a rule (ID:rule) and its text, or the error.
struct RegistryTestCase {
    std::vector<std::vector<const char *>> grammars;
    const char * id;
    const char * rule;
    const char * expected;
};

static const std::vector<RegistryTestCase> registryTestCases = {
    {{{"A", "x = \"a\"", ""}, {"B", "y = x X", "import A x  # a comment"}}, "B", "y", "(?&A:x)(?&A:x)"},
    {{{"A", "x = \"a\"", ""}, {"B", "y = x / \"b\" y", "import a X"}}, "B", "y", "[Bb]*(?&A:x)"},
    {{{"A", "p = \"(\" p \")\"", ""}, {"B", "y = p \"!\"", "import A p"}}, "B", "y",
     "unavailable: depends on A:p: recursion p → p is neither left- nor right-linear"},
    {{{"A", "x = \"a\"", ""}, {"B", "y = z", "import A z"}}, "B", "y", "error: B: imports z, not a rule of A"},
    {{{"A", "x = y", "import B y"}, {"B", "y = x", "import A x"}}, "A", "x", "error: A: its imports lead back to it"},
    {{{"B", "y = x", "import A x"}}, "B", "y", "error: B: imports from A, which is not available"},
    {{{"A", "x = %x41", "alphabet octets"}, {"B", "y = x", "import A x"}}, "B", "y", "error: B: imports from A, whose alphabet differs"},
    {{{"A", "x = \"a\"", "alphabet bytes"}}, "A", "x", "error: A manifest, line 1: the alphabet is codepoints or octets"},
    {{{"A", "x = \"a\"", "\nexport x"}}, "A", "x", "error: A manifest, line 2: unknown directive export"},
    {{{"A", "x = \"a\nx = \"b\"", ""}}, "A", "x",
     "error: A: line 1: x: quoted string without its closing quote; line 2: rule x defined again (first on line 1); use =/ to add alternatives"},
    {{{"A", "x = \"a\"", ""}}, "C", "x", "no grammar C"},
    {{{"rfc1", "x = \"a\"", ""}}, "Rfc1", "X", "[Aa]"},
    // A rule defined by a prose reference and imported is the rule imported
    // (RFC 9110); local=remote imports remote by the name local.
    {{{"A", "x = \"a\"", ""}, {"B", "x = <x, see [A]>\ny = x \"!\"", "import A x"}}, "B", "x", "(?&A:x)"},
    {{{"A", "x = \"a\"", ""}, {"B", "x = <x, see [A]>\ny = x \"!\"", "import A x"}}, "B", "y", "(?&B:x)!"},
    {{{"A", "h = \"a\"", ""}, {"B", "host = <h, see [A]>\ny = host", "import A host=h"}}, "B", "host", "(?&A:h)"},
    {{{"A", "h = \"a\"", ""}, {"B", "y = host", "import A host=h"}}, "B", "y", "(?&A:h)"},
    {{{"A", "p = \"(\" p \")\"", ""}, {"B", "p = <p, see [A]>\ny = p", "import A p"}}, "B", "y",
     "unavailable: depends on B:p: depends on A:p: recursion p → p is neither left- nor right-linear"},
    {{{"A", "x = \"a\"", ""}, {"B", "x = \"b\"", "import A x"}}, "B", "x",
     "error: B: line 1: rule x is imported (from A), but defined here other than by a prose value"},
    {{{"A", "x = \"a\"", ""}, {"B", "x = <x>", "import A x=y"}}, "B", "x", "error: B: imports y, not a rule of A"},
    {{{"A", "x = \"a\"", ""}, {"B", "w = <w, see [C]>", "import A x"}}, "B", "w", "unavailable: defined in prose: <w, see [C]>"},
};

static unsigned runRegistryTests() {
    unsigned failures = 0;
    for (const RegistryTestCase & t : registryTestCases) {
        GrammarRegistry registry("");
        for (const auto & g : t.grammars) registry.addGrammar(g[0], g[1], g[2]);
        std::string actual;
        try {
            const Grammar * g = registry.grammar(t.id);
            if (g == nullptr) {
                actual = std::string("no grammar ") + t.id;
            } else {
                const Rule * r = g->lookup(t.rule);
                actual = r ? ruleText(*r, false) : std::string("no rule ") + t.rule;
            }
        } catch (const GrammarError & e) {
            actual = std::string("error: ") + e.what();
        }
        if (actual != t.expected) {
            ++failures;
            std::cerr << "FAIL: registry case " << t.id << ":" << t.rule << "\n  expected: " << t.expected
                      << "\n  actual:   " << actual << "\n";
        }
    }
    return failures;
}

// The pattern test cases: regular expressions using the grammars TEST and
// OCTETS (a grammar of octets; added to the registry of the process), after
// inlineGrammarRules and resolveCaseInsensitiveMode.  Case-insensitive mode
// folds a grammar rule by ASCII case only (U+212A KELVIN SIGN is a case
// partner of k by Unicode folding, not by ASCII).  The octets of a grammar of
// octets become CCs of UTF-8 code units: the alphabets of the CCs other than
// Unicode follow the printed RE, as " {alphabet ...}".
static const char * const PatternTestGrammar =
    "a = %s\"Ab\"\n"
    "b = \"ab\"\n"
    "c = %x41-43\n"
    "d = %s\"k\" / \"s\"\n"
    "e = a b\n";

static const char * const PatternTestOctets =
    "eacute = %xC3.A9\n"
    "x = %s\"x\" / %x80-BF\n";

static const std::vector<std::pair<const char *, const char *>> patternTestCases = {
    {"(?&TEST:a)", "Ab"},
    {"(?i)(?&TEST:a)", "[Aa][Bb]"},
    {"(?&TEST:c)", "[A-C]"},
    {"(?i)(?&TEST:c)", "[A-Ca-c]"},
    {"(?i:(?&TEST:d))", "[KSks]"},
    {"(?i:k(?&TEST:d))", "[Kk\\x{212A}][KSks]"},
    {"(?i)(?&TEST:e)", "[Aa][Bb][Aa][Bb]"},
    {"(?&TEST:e)", "Ab[Aa][Bb]"},
    {"(?i)(?-i:(?&TEST:a))", "Ab"},
    {"(?i:(?&test:A))x(?&TEST:a)", "[Aa][Bb]xAb"},
    {"(?&OCTETS:eacute)", "\\x{C3}\\x{A9} {alphabet UTF8}"},
    {"(?&OCTETS:x)", "[x\\x{80}-\\x{BF}] {alphabet UTF8}"},
    {"(?i)(?&OCTETS:x)", "[Xx\\x{80}-\\x{BF}] {alphabet UTF8}"},
    {"a(?&OCTETS:x)", "a[x\\x{80}-\\x{BF}] {alphabet UTF8}"},
};

namespace {
// The alphabets of the CCs of an RE, other than Unicode.
struct AlphabetCollector : public re::RE_Validator {
    AlphabetCollector() : re::RE_Validator("AlphabetCollector") {}
    bool validateCC(const re::CC * cc) override {
        if (cc->getAlphabet() != &cc::Unicode) names.insert(cc->getAlphabet()->getName());
        return true;
    }
    std::set<std::string> names;
};
}

static unsigned runPatternTests() {
    unsigned failures = 0;
    GrammarRegistry::global().addGrammar("TEST", PatternTestGrammar);
    GrammarRegistry::global().addGrammar("OCTETS", PatternTestOctets, "alphabet octets\n");
    for (const auto & t : patternTestCases) {
        RE * r = RE_Parser::parse(t.first);
        r = inlineGrammarRules(r);
        r = resolveCaseInsensitiveMode(r);
        std::string actual = printRegexSyntax(r);
        AlphabetCollector alphabets;
        alphabets.validateRE(r);
        for (const std::string & a : alphabets.names) actual += " {alphabet " + a + "}";
        if (actual != t.second) {
            ++failures;
            std::cerr << "FAIL: pattern " << t.first << "\n  expected: " << t.second << "\n  actual:   " << actual << "\n";
        }
    }
    return failures;
}

static int runSelfTest() {
    unsigned failures = 0;
    for (const TestCase & t : testCases) {
        std::string actual;
        try {
            const auto g = Grammar::parse("T", t.grammar, t.octets ? TerminalAlphabet::Octets : TerminalAlphabet::Codepoints);
            const Rule * r = g->lookup(t.rule);
            actual = r ? ruleText(*r, t.inlineRules) : std::string("no rule ") + t.rule;
        } catch (const ParseErrors & e) {
            actual = "line " + std::to_string(e.errors().front().line) + ": " + e.errors().front().message;
        }
        if (actual != t.expected) {
            ++failures;
            std::cerr << "FAIL: " << t.grammar << "\n  rule " << t.rule << "\n  expected: " << t.expected
                      << "\n  actual:   " << actual << "\n";
        }
    }
    failures += runRegistryTests();
    failures += runPatternTests();
    const size_t n = sizeof(testCases) / sizeof(testCases[0]) + registryTestCases.size() + patternTestCases.size();
    toolio::stream() << (n - failures) << " of " << n << " test cases passed\n";
    return failures ? 1 : 0;
}

static std::string defaultID(const std::string & path) {
    std::string base = path.substr(path.find_last_of('/') + 1);
    return upperCase(base.substr(0, base.find('.')));
}

// A grammar of the grammar directory (or the core rules, RFC5234), printed.
static int printRegistryGrammar(GrammarRegistry & registry, const std::string & id, const std::string & ruleGrammarID,
                                const std::string & ruleName, bool inlineRules, bool orFile) {
    try {
        const Grammar * g = registry.grammar(id);
        if ((g == nullptr) && (upperCase(id) == Grammar::CoreID)) {
            g = &Grammar::coreRules(TerminalAlphabet::Codepoints);
        }
        if (g == nullptr) {
            std::cerr << toolio::programName() << ": " << id << (orFile ? " is neither a file nor a grammar of " : " is not a grammar of ")
                      << (registry.directory().empty() ? std::string("(no grammar directory)") : registry.directory())
                      << " (see --grammars)\n";
            return 2;
        }
        return printGrammar(*g, ruleGrammarID, ruleName, inlineRules);
    } catch (const GrammarError & e) {
        std::cerr << toolio::programName() << ": " << e.what() << "\n";
        return 1;
    }
}

static int run() {
    if (SelfTest) return runSelfTest();
    const TerminalAlphabet alphabet = Octets ? TerminalAlphabet::Octets : TerminalAlphabet::Codepoints;
    //  --rule=ID:NAME, as the rule is named in a pattern ((?&ID:NAME)).
    std::string ruleGrammarID;
    std::string ruleName = RuleName;
    const auto colon = ruleName.find(':');
    if (colon != std::string::npos) {
        ruleGrammarID = ruleName.substr(0, colon);
        ruleName = ruleName.substr(colon + 1);
        if (ruleGrammarID.empty() || ruleName.empty()) {
            std::cerr << toolio::programName() << ": --rule=" << RuleName << ": a rule (host) or ID:rule (RFC3986:host) expected\n";
            return 2;
        }
    }
    if (Core) {
        if (!Files.empty()) {
            std::cerr << toolio::programName() << ": --core takes no grammar argument\n";
            return 2;
        }
        return printGrammar(Grammar::coreRules(alphabet), ruleGrammarID, ruleName, Inline);
    }
    GrammarRegistry & registry = GrammarRegistry::global();
    if (ListGrammars) {
        toolio::stream() << "# " << (registry.directory().empty() ? std::string("(no grammar directory)") : registry.directory()) << "\n";
        for (const std::string & id : registry.ids()) toolio::stream() << id << "\n";
        return 0;
    }
    if (Files.empty() && !ruleGrammarID.empty()) {
        return printRegistryGrammar(registry, ruleGrammarID, ruleGrammarID, ruleName, Inline, false);
    }
    if (Files.size() != 1) {
        std::cerr << toolio::programName() << ": " << (Files.empty() ? "a grammar expected" : "one grammar expected")
                  << ": an ABNF file or a grammar ID (RFC3986; see --grammars), or --rule=ID:rule (see --help)\n";
        return 2;
    }
    const std::string path = Files.front();
    std::ifstream in(path);
    if (!in) {
        //  A grammar of the grammar directory.
        return printRegistryGrammar(registry, path, ruleGrammarID, ruleName, Inline, true);
    }
    std::stringstream text;
    text << in.rdbuf();
    const std::string id = GrammarID.empty() ? defaultID(path) : std::string(GrammarID);
    try {
        const auto g = Grammar::parse(id, text.str(), alphabet);
        return printGrammar(*g, ruleGrammarID, ruleName, Inline);
    } catch (const ParseErrors & e) {
        for (const ParseError & err : e.errors()) {
            std::cerr << path << ":" << err.line << ": " << err.message << "\n";
        }
        return 1;
    }
}

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&ABNF_Options, &toolio::InputOutputOptions},
                                     "Translate the rules of an ABNF grammar (RFC 5234, RFC 7405) to regular expressions in the syntax of icgrep, "
                                     "the rules they use as (?&ID:rule): every rule of the grammar, or the one --rule names.", 2);
    if (!toolio::openOutput()) return 2;
    const int status = run();
    return toolio::finishOutput() ? status : 2;
}
