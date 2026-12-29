/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  ldml_trules: parse LDML transform rules and print them in canonical form.
//
//  ldml_trules [--xml] [--quiet] [--forward | --backward]
//              [--disable-capture-simplification] file ...
//      Parse the rules of each file (plain rule text, or with --xml, the
//      <tRule> elements of an LDML transform file), print the canonical
//      form of the rules and check that the canonical form reparses to
//      the same canonical form.  With --forward or --backward, the rules
//      extracted for that direction (as forward rules) are printed.
//      Unless --disable-capture-simplification, unreferenced capture removal
//      and trivial and nullable capture elimination are applied to the
//      (forward) rules before printing.  With --mutually-exclusive, the
//      rules are then expressed in terms of the mutually exclusive
//      character classes of each group.  With --disambiguate-order, the
//      order dependencies of the rules are then resolved where possible.
//  ldml_trules [--xml] [--quiet] --overlaps file ...
//      Report the pairs of rules of the same group that may match at the
//      same position, in the forward and backward rules (listing the pairs
//      unless --quiet).
//  ldml_trules [--xml] [--quiet] --partition file ...
//      Partition the characters of the rules into mutually exclusive
//      classes: print the classes and the variables partitioned into
//      them (unless --quiet), and verify the partition.
//  ldml_trules [--xml] --count-trivial-captures file ...
//      Report the rules transformed and not transformed by trivial capture
//      elimination in the forward and backward rules.
//  ldml_trules [--xml] --count-nullable-captures file ...
//      Report the nullable captures in the source sides of conversion rules.
//  ldml_trules [--xml] --classify-after-contexts file ...
//      Classify the after contexts of the conversion rules (forward and
//      backward, after DisambiguateOrder) by their support in the regular
//      expression engine as lookaheads: supported (+), unsupported with a
//      known limitation (b) or unsupported otherwise (c).  Report the rule
//      counts and the distinct after contexts of each class.  With the
//      SHOW_BODIES environment variable set, the prepared lookahead bodies of
//      unsupported after contexts are printed to stderr.
//  ldml_trules [--xml] [--quiet] --classify-rules file ...
//      Classify the conversion rules (forward and backward, as extracted
//      forward rules) by the length of the text to replace (0, 1, 2,
//      fixed > 2, variable), the number of captures, the order of the
//      references to the captures in the result, and the revisiting status
//      of the result (cursor).  Report the counts for each, and the combined
//      classes with an example of each (listing each rule unless --quiet).
//      Also report the simple insertion rules (a captured text, replaced by
//      fixed text, the reference to the capture and fixed text), by the kind
//      of insertion and the length of the captured text.
//  ldml_trules [--xml] [--quiet] --nfd-preserving file ...
//      Report whether each conversion group (forward and backward, as
//      extracted forward rules) preserves NFD (see Is_NFD_Preserving): for
//      each group that may not, the first rule that fails and the reason
//      (unless --quiet), and the counts of each file and in total.
//  ldml_trules [--xml] [--quiet] --normalization-steps file ...
//      For each :: NFD ; and :: NFC ; of the forward and backward rules (as
//      extracted forward rules; with --xml, of the directions the file
//      defines), the characters it must normalize for the rules after it (see
//      AnalyzeNormalizationSteps): its consumers, D, the unreachable
//      characters of the rules, whether the order of marks matters, and each
//      set of a context with the characters it affects (passing the check if
//      none).  The transforms invoked are
//      followed through the registry of the default transform directory.
//      With --quiet, one line per step.  Then the totals.
//  ldml_trules [--xml] [--quiet] --drop-nfd file ...
//      For each :: NFD ; whose consumers end at a later normalization step
//      (see AnalyzeNormalizationSteps; the directions the file defines, with
//      --xml), what the rules after it would need if it were dropped: (b),
//      with the canonical ordering of the marks of its scope kept, the
//      decompositions E: D, and, if the order of marks matters, every
//      character of the scope whose NFD has a mark (the mark is ordered
//      among those after it); (a), without the ordering, also the rules
//      ordering the marks, one per combining class of the scope after the
//      lowest, if the order matters.  Compared with the decompositions of the
//      scope.  With --quiet, only the totals.
//  ldml_trules [--xml] [--quiet] --unreachable-rules file ...
//      The conversion rules after each :: NFD ; and :: NFC ; that cannot match
//      (see RemoveUnreachableRules), of the directions the file defines (with
//      --xml): each rule with its step and the characters it needs; with
//      --quiet, the counts of each direction.  Then the totals.
//  ldml_trules [--xml] [--quiet] --components file ...
//      The independent components of each conversion group of the forward
//      and backward rules (IndependentComponents): the number of its rules,
//      of its components and the size of the largest; with --quiet, only the
//      groups of 100 rules or more.
//  ldml_trules --nfd-status [transform ...]
//      Report the NFD status of each named transform (see ldml/nfd_status.h),
//      of the registry of the default transform directory, or of all its
//      transforms if none are named: Always, Preserving or NotGuaranteed,
//      whether it is filter safe, the numbers of its Any-NFC steps whose input
//      is always in NFD and in NFD if the transform's input is (of all its
//      Any-NFC steps: NFC a+p/n), and the reason.
//  ldml_trules --self-test
//      Run the built-in test cases.
//  With --output=<file>, the reports are written to the file (- for the
//  standard output); the messages go to the standard error.

#include <ldml/transform_rules.h>
#include <ldml/nfd_status.h>
#include <ldml/transform_registry.h>
#include <toolchain/toolio.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>
#include <ldml/transform_rules_parser.h>
#include <ldml/transform_rules_printer.h>
#include <re/adt/adt.h>
#include <re/analysis/re_analysis.h>
#include <re/transforms/re_transformer.h>
#include <re/unicode/regex_passes.h>
#include <re/printer/re_printer.h>
#include <ucd/algo/normalization.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <llvm/Support/Casting.h>
#include <algorithm>
#include <climits>
#include <cstdio>
#include <cstring>
#include <map>
#include <regex>
#include <fstream>
#include <iostream>
#include <sstream>
#include <tuple>

using namespace ldml;

static std::string readFile(const std::string & path) {
    std::ifstream in(path, std::ios::binary);
    if (!in) throw std::runtime_error("Cannot open " + path);
    std::stringstream buf;
    buf << in.rdbuf();
    return buf.str();
}

// The printed rules reparse to themselves (exact), or at least reparse to a
// canonical form that is stable (as when classes are kept as distinct
// members of sets, which parsing merges).
static bool reparses(const std::string & printed, bool exact, std::string & reprinted) {
    try {
        reprinted = printRules(parseTransformRules({printed}));
        if (exact) return reprinted == printed;
        return printRules(parseTransformRules({reprinted})) == reprinted;
    } catch (const TransformRuleParseError & e) {
        reprinted = std::string("reparse failed: ") + e.what() + "\n";
        return false;
    }
}

// Each error of the file on its own line, prefixed by the file name.
static void reportErrors(const std::string & label, const TransformRuleParseErrors & e) {
    for (const TransformRuleParseError & err : e.getErrors()) {
        std::cerr << label << ": " << err.what() << "\n";
    }
}

enum class Extract {All, Forward, Backward};

// The command line (the header comment above describes each analysis).
static codegen::OptionCategory TRulesOptions("ldml_trules Options", "");
enum class Mode {Print, Overlaps, Partition, CountTrivialCaptures, CountNullableCaptures, ClassifyAfterContexts,
                 ClassifyRules, NFD_Preserving, NormalizationSteps, DropNFD, UnreachableRules, Components,
                 NFD_Status, SelfTest};
static llvm::cl::opt<Mode> ModeOption(llvm::cl::desc("Analysis (by default, print the rules in canonical form and check that they reparse):"),
    llvm::cl::values(
        clEnumValN(Mode::Overlaps, "overlaps", "the pairs of rules of a group that may match at the same position"),
        clEnumValN(Mode::Partition, "partition", "the mutually exclusive classes of the characters of the rules"),
        clEnumValN(Mode::CountTrivialCaptures, "count-trivial-captures", "the rules changed and kept by trivial capture elimination"),
        clEnumValN(Mode::CountNullableCaptures, "count-nullable-captures", "the nullable captures of the conversion rules"),
        clEnumValN(Mode::ClassifyAfterContexts, "classify-after-contexts", "the after contexts, by their support as lookaheads"),
        clEnumValN(Mode::ClassifyRules, "classify-rules", "the conversion rules, by text length, captures and revisiting"),
        clEnumValN(Mode::NFD_Preserving, "nfd-preserving", "whether each conversion group preserves NFD"),
        clEnumValN(Mode::NormalizationSteps, "normalization-steps", "what each NFD and NFC step must normalize for the rules after it"),
        clEnumValN(Mode::DropNFD, "drop-nfd", "what the rules after an NFD step would need without it"),
        clEnumValN(Mode::UnreachableRules, "unreachable-rules", "the conversion rules that cannot match after a normalization step"),
        clEnumValN(Mode::Components, "components", "the independent components of each conversion group"),
        clEnumValN(Mode::NFD_Status, "nfd-status", "the NFD status of the transforms named (in place of files), or of all"),
        clEnumValN(Mode::SelfTest, "self-test", "run the built-in test cases")),
    llvm::cl::init(Mode::Print), llvm::cl::cat(TRulesOptions));
static llvm::cl::opt<bool> XML("xml", llvm::cl::desc("Each file is an LDML transform file: take the rules of its <tRule> elements"),
    llvm::cl::cat(TRulesOptions));
static llvm::cl::opt<std::string> NameFallbackMode("name-fallback",
    llvm::cl::desc("How the name of an invoked transform that is not known as written falls back: spec (UTS #35 "
                   "Inheritance, the default), icu (ICU 79.1's order) or off"),
    llvm::cl::init("spec"), llvm::cl::cat(TRulesOptions));

//  The registry of the transform directory, with the fallback of --name-fallback.
static bool loadRegistry(TransformRegistry & registry, std::vector<std::string> & warnings) {
    NameFallback mode = NameFallback::Spec;
    if (!parseNameFallback(NameFallbackMode, mode)) {
        std::cerr << "--name-fallback=" << NameFallbackMode << ": expected spec, icu or off; spec used\n";
    }
    registry.setNameFallback(mode);
    return registry.loadDirectory(defaultTransformDirectory(), warnings);
}

static llvm::cl::opt<bool> Quiet("quiet", llvm::cl::desc("Report less: counts and totals, not each rule"), llvm::cl::cat(TRulesOptions));
static llvm::cl::opt<Extract> DirectionOption(llvm::cl::desc("Print the rules of one direction, extracted as forward rules:"),
    llvm::cl::values(clEnumValN(Extract::Forward, "forward", "the forward rules"),
                     clEnumValN(Extract::Backward, "backward", "the backward rules")),
    llvm::cl::init(Extract::All), llvm::cl::cat(TRulesOptions));
static llvm::cl::opt<bool> DisableCaptureSimplification("disable-capture-simplification",
    llvm::cl::desc("Print the rules without unreferenced capture removal and trivial and nullable capture elimination"),
    llvm::cl::cat(TRulesOptions));
static llvm::cl::opt<bool> MutuallyExclusive("mutually-exclusive",
    llvm::cl::desc("Print the rules in terms of the mutually exclusive character classes of each group"), llvm::cl::cat(TRulesOptions));
static llvm::cl::opt<bool> DisambiguateOrderOption("disambiguate-order",
    llvm::cl::desc("Print the rules with their order dependencies resolved where possible"), llvm::cl::cat(TRulesOptions));
static llvm::cl::list<std::string> Files(llvm::cl::Positional, llvm::cl::desc("<file ...>"), llvm::cl::ZeroOrMore, llvm::cl::cat(TRulesOptions));
static toolio::RegisterOutputOptions OutputOptions;
static codegen::ToolWithoutJIT WithoutJIT;

static std::vector<Rule *> extract(const std::vector<Rule *> & rules, const Extract e) {
    switch (e) {
        case Extract::Forward: return ExtractForwardRules(rules);
        case Extract::Backward: return ExtractReverseBackwardRules(rules);
        default: return rules;
    }
}

// Parse, print, and check that the printed form reparses to the same form.
static bool processRules(const std::vector<std::string> & tRules, const std::string & label, bool quiet, const Extract e,
                         bool simplifyCaptures, bool exclusive, bool disambiguate) {
    try {
        std::vector<Rule *> rules = extract(parseTransformRules(tRules), e);
        if (simplifyCaptures) {
            rules = RemoveUnreferencedCaptures(rules);
            rules = TrivialCaptureElimination(rules);
            rules = NullableCaptureElimination(rules);
        }
        MutuallyExclusiveStats stats;
        if (exclusive) {
            rules = MutuallyExclusivePartitioning(rules, &stats);
            if (stats.mismatches) {
                std::cerr << label << ": " << stats.mismatches << " sets replaced by classes with different characters\n";
                return false;
            }
        }
        DisambiguationStats dstats;
        if (disambiguate) {
            rules = DisambiguateOrder(rules, &dstats);
            if (dstats.verificationFailures) {
                std::cerr << label << ": " << dstats.verificationFailures << " replacement rules overlap resolved rules\n";
                for (const auto & f : dstats.failedPairs) {
                    std::cerr << "    " << printRule(f.first) << "   |   " << printRule(f.second) << "\n";
                }
                return false;
            }
        }
        const std::string printed = printRules(rules);
        if (!quiet) toolio::stream() << printed;
        std::string reprinted;
        if (!reparses(printed, !exclusive, reprinted)) {
            std::cerr << label << ": round trip mismatch\n--- printed\n" << printed << "--- reprinted\n" << reprinted;
            return false;
        }
        if (quiet) {
            toolio::stream() << label << ": " << rules.size() << " rules OK";
            if (exclusive) {
                toolio::stream() << " (" << stats.groups << " groups, " << stats.setsRewritten << " sets rewritten, "
                          << stats.classDefinitions << " class variables, " << stats.variableCopies << " variable copies)";
            }
            if (disambiguate) {
                toolio::stream() << " (overlaps " << dstats.overlapsBefore << " -> " << dstats.overlapsAfter << ", "
                          << dstats.rulesSplit << " rules split into " << dstats.splitRules << ", "
                          << dstats.pairsResolved << " pairs resolved, " << dstats.pairsUnresolved << " unresolved, "
                          << dstats.rulesReplaced << " rules replaced by " << dstats.rulesAdded;
                if (dstats.deletionClosures) toolio::stream() << ", " << dstats.deletionClosures << " deletion closures";
                toolio::stream() << ")";
                for (const auto & r : dstats.unresolvedReasons) {
                    toolio::stream() << "\n    unresolved: " << r.second << " " << r.first;
                }
            }
            toolio::stream() << "\n";
        }
        return true;
    } catch (const TransformRuleParseErrors & e) {
        reportErrors(label, e);
        return false;
    } catch (const std::exception & e) {
        std::cerr << label << ": " << e.what() << "\n";
        return false;
    }
}

struct TestCase {
    const char * input;
    const char * expected;    // canonical output, or nullptr if a parse error is expected
};

static const TestCase testCases[] = {
    // Conversion rules
    {"xy → z ;", "xy → z ;\n"},
    {"sch > sh ; ss > z ;", "sch → sh ;\nss → z ;\n"},
    {"\\← → arrow\\ sign ;", "\\← → arrow\\u0020sign ;\n"},
    {"'←' → 'arrow sign' ;", "\\← → arrow\\u0020sign ;\n"},
    {"'←' → arrow' 'sign ;", "\\← → arrow\\u0020sign ;\n"},
    {"x → ks ; # change every x into ks", "x → ks ;\n"},
    {"\\u03C0 → p ; \\x{3C0} → p ;", "π → p ;\nπ → p ;\n"},
    // Octal only with the 0 prefix (\0 and up to 3 more octal digits), as
    // icgrep; another digit after a backslash stands for itself.  ICU differs
    // (\103 is C, \0101 is U+0008 and 1).  (Parser tests only: octal escapes
    // are not to be written elsewhere.)
    {"\\0101 → x ;", "A → x ;\n"},
    {"\\01018 → x ;", "A8 → x ;\n"},
    {"\\0a3c → x ;", "\\u0000a3c → x ;\n"},
    {"[\\012] → x ;", "\\u000A → x ;\n"},
    {"\\103 → x ;", "103 → x ;\n"},
    {"[\\103] → x ;", "[013] → x ;\n"},
    // Surrogates escaped: a high one then a low one is the supplementary
    // character (as ICU reads them, \uD83D\uDE00 is U+1F600); otherwise an
    // error (xlit's marks are surrogates, ldml::StringRuleKept).
    {"\\uD83D\\uDE00 → x ;", "\U0001F600 → x ;\n"},
    {"a → \\x{D83D DE00 62} ;", "a → \U0001F600b ;\n"},
    {"[\\uD83D\\uDE00] → x ;", "\U0001F600 → x ;\n"},
    {"a → \\uD801 ;", nullptr},
    {"a → \\uDE00 ;", nullptr},
    {"a → \\uD83D b ;", nullptr},
    {"[\\uD800-\\uDBFF] → x ;", nullptr},
    {"$pi = \\u03C0 ; $pi → p ; $pi ← p ; $pi ↔ p ; {$pi} ↔ {p} ;",
     "$pi = π ;\n$pi → p ;\n$pi ← p ;\n$pi ↔ p ;\n$pi ↔ p ;\n"},
    {"$pi = \\u03C0 ; $pi < p ; $pi <> p ;", "$pi = π ;\n$pi ← p ;\n$pi ↔ p ;\n"},
    {"[:Lowercase:] { '-' → ;", "[:lowercase:] { \\- → ;\n"},
    {"[:Lowercase:] { '-' } [:Uppercase:] → ;", "[:lowercase:] { \\- } [:uppercase:] → ;\n"},
    // Properties of strings (UTS #18 RL2.7): Names defined by their sets with
    // strings, printed as properties.
    {"[:RGI_Emoji:] → E ;", "[:rgiemoji:] → E ;\n"},
    {"\\p{RGI_Emoji_Flag_Sequence} { x → ;", "[:rgiemojiflagsequence:] { x → ;\n"},
    {"[[:Basic_Emoji:]-[:Emoji_Presentation:]] → x ;", "[[:basicemoji:]-[:emojipresentation:]] → x ;\n"},
    {"$e = [:Emoji_Keycap_Sequence:] ; $e → k ;", "$e = [:emojikeycapsequence:] ;\n$e → k ;\n"},
    {"[[:Lowercase:]$] {'-' → ;", "[[:lowercase:]$] { \\- → ;\n"},
    // A negated property includes the text boundary, as [^...] does (ICU's sets
    // include U+FFFF for the boundary): [^[:X:]] is printed as [:^X:], and the
    // complement excluding the boundary as [^[:X:]$].
    {"[^[:Lowercase:]] {'-' → ;", "[:^lowercase:] { \\- → ;\n"},
    {"[^[:Lowercase:]$] {'-' → ;", "[^[:lowercase:]$] { \\- → ;\n"},
    {"x → y | z ; z a → w ;", "x → y | z ;\nza → w ;\n"},
    {"[a-z]{x > |@ab ; ab > J; ca > M;", "[a-z] { x → |@ ab ;\nab → J ;\nca → M ;\n"},
    {"a → Ab@|;", "a → Ab @| ;\n"},
    {"a → Ab@@|;", "a → Ab @@| ;\n"},
    {"a { b | c } d ↔ e { f | g } h ;", "a { b | c } d ↔ e { f | g } h ;\n"},
    {"[a-c] → ;", "[a-c] → ;\n"},
    {"$single = \\' ; $space = ' ' ; $double = \\\" ; $back = \\` ;",
     "$single = \\' ;\n$space = \\u0020 ;\n$double = \\\" ;\n$back = \\` ;\n"},
    {"$double = \\\" ; ^ { $double → “ ;", "$double = \\\" ;\n^ { $double → “ ;\n"},
    {"$makeRight = [[:separator:][:start punctuation:][:initial punctuation:]] ;",
     "$makeRight = [[:separator:][:startpunctuation:][:initialpunctuation:]] ;\n"},
    {"'--' ↔ — ;", "\\-\\- ↔ — ;\n"},
    {"a?b → c ; a+b → c ; a*b → c ;", "a? b → c ;\na+ b → c ;\na* b → c ;\n"},
    {"'ab'+ → c ;", "'ab'+ → c ;\n"},
    {"([a-b]) > &hex($1);", "([ab]) → &hex($1) ;\n"},
    {"([a-b]) > &Any-Hex/Unicode($1);", "([ab]) → &Any-Hex/Unicode($1) ;\n"},
    {"$1 ← (x) ;", "$1 ← (x) ;\n"},
    {"(a)(b) ↔ $2 $1 ;", "(a) (b) ↔ $2 $1 ;\n"},
    {"a } $ → b ;", "a } $ → b ;\n"},
    // A set matches the text boundary in the text only as its last item (as in ICU).
    {"[$] b → c ;", "[] b → c ;\n"},
    {"[^a] → y ; a [^a] → z ;", "[^a$] → y ;\na [^a] → z ;\n"},
    {"[\\p{L}-[a-z]] → x ;", "[[:l:]-[a-z]] → x ;\n"},
    {"[[:L:]&[:Latin:]] → x ;", "[[:l:]&[:latin:]] → x ;\n"},
    {"[{ch}a-c] → x ;", "[{ch}a-c] → x ;\n"},
    // (Within a text, the text boundary of a negated set is dropped.)
    {"\\p{Script=Greek} → x ; [:^gc=Lu:] → y ;", "[:script=Greek:] → x ;\n[^[:gc=Lu:]$] → y ;\n"},
    {"$v = [aeiou] ; [$v y] → V ;", "$v = [aeiou] ;\n[$v y] → V ;\n"},
    // A variable of one character is a character in a set, as in ICU: [$u-$v]
    // is a range (Latin-InterIndic's [$ka-$ha]), not a difference.
    {"$u = b ; $v = \\u0064 ; [$u-$v] → x ;", "$u = b ;\n$v = d ;\n[b-d] → x ;\n"},
    {"$u = b ; [a-$u] → x ;", "$u = b ;\n[ab] → x ;\n"},
    {"$u = b ; [$u-d] → x ;", "$u = b ;\n[b-d] → x ;\n"},
    {"$u = [b] ; $v = [d] ; [$u-$v] → x ;", "$u = [b] ;\n$v = [d] ;\n[$u-$v] → x ;\n"},
    {"$u = b ; [^$u] → x ; [$u c] → y ;", "$u = b ;\n[^$u$] → x ;\n[$u c] → y ;\n"},
    {"$u = d ; $v = b ; [$u-$v] → x ;", nullptr},
    {"[a\\-z] → x ;", "[\\-az] → x ;\n"},
    {"$mac = M [aA] [cC] ;", "$mac = M [Aa] [Cc] ;\n"},
    {"$space = [:Separator:]* ; high $space school → 'H.S.' ;",
     "$space = [:separator:]* ;\nhigh $space school → H\\.S\\. ;\n"},
    {"(.) → &Any-Lower($1) ;", "(.) → &Any-Lower($1) ;\n"},
    {"[:Greek:] [^[:ccc=Not_Reordered:][:ccc=Above:]]*? { \\u0345 → ;",
     "[:greek:] [^[:ccc=Not_Reordered:][:ccc=Above:]]* { \u0345 → ;\n"},
    {"s [’'] { h → x ;", "s [\\'’] { h → x ;\n"},
    {"\\x{61 62} → [\\x{63 64}] ;", "ab → [cd] ;\n"},
    {"[{\\x{ 061 62 0063}}] → x ;", "abc → x ;\n"},
    // Transform rules
    {":: NFD ; :: und_Latn-und_Greek ; :: Latin-Greek;",
     ":: NFD ;\n:: und_Latn-und_Greek ;\n:: Latin-Greek ;\n"},
    {":: lower () ; :: (lower) ; :: lower ;", ":: lower () ;\n:: (lower) ;\n:: lower ;\n"},
    {"::NFD (NFC) ;", ":: NFD (NFC) ;\n"},
    {":: [:Latin:] Upper ([:Latin:] Lower) ;", ":: [:latin:] Upper ([:latin:] Lower) ;\n"},
    // Filter rules
    {":: [:^Katakana:] ; :: Hiragana-Katakana; :: Katakana-Latin; :: ([:^Katakana:]) ;",
     ":: [:^katakana:] ;\n:: Hiragana-Katakana ;\n:: Katakana-Latin ;\n:: ([:^katakana:]) ;\n"},
    // Final ";" may be omitted
    {"a → b", "a → b ;\n"},
    // Errors
    {"a → b ; :: [a] ;", nullptr},          // filter rule not first
    {":: ([a]) ; a → b ;", nullptr},        // inverse filter rule not last
    {"a b ;", nullptr},                     // no operator
    {"$x → y ;", nullptr},                  // undefined variable
    {"$x = a ; $x = b ;", nullptr},         // redefined variable
    {"a - b → c ;", nullptr},               // unquoted reserved character
    {"a → b @ c | d ;", nullptr},           // misplaced @
    {"a → @b ;", nullptr},                  // @ without cursor
    {"a → b | c | d ;", nullptr},           // two cursors
    {"(a) → $2 ;", nullptr},                // undefined segment
    {"* a → b ;", nullptr},                 // quantifier without operand
    {"a { b { c → d ;", nullptr},           // misplaced {
    {"[a-z → b ;", nullptr},                // unterminated set
    {"'abc → d ;", nullptr},                // unterminated quote
    {"a $ b → c ;", nullptr},               // misplaced $ anchor
    {"$x = (a) ;", nullptr},                // segment in variable definition
    {"\\u12 → a ;", nullptr},               // short hex escape
    {":: ;", nullptr},                      // empty transform rule
    {"[z-a] → b ;", nullptr},               // invalid range
    {"[:separator:]* → ' ' ;", nullptr},    // matches the empty text without contexts
    {"$e = ; $e → x ;", nullptr},
    {"x ← (a?) ;", nullptr},
    {"(a*) ↔ b ;", nullptr},
    {"a ([bc])+ → $1 ;", nullptr},           // a segment within a repetition referenced
    {"x $1 ← ([bc])* y ;", nullptr},
    {"a ([bc])+ → x ;", "a ([bc])+ → x ;\n"},
    {"[a^] → b ;", nullptr},                // unescaped ^ in set
    {"[a-\\x{62 63}] → b ;", nullptr},      // range end is not a single codepoint
};

struct NullableCounts {
    unsigned captures = 0;      // nullable captures not within repetitions
    unsigned repeated = 0;      // nullable captures within repetitions
    unsigned rules = 0;         // rule directions with eliminable captures
    unsigned forwardAdded = 0;  // rules added by elimination
    unsigned backwardAdded = 0;
    unsigned files = 0;
};

static void countNullableCaptures(const std::vector<std::string> & tRules, const std::string & label, NullableCounts & total) {
    const std::vector<Rule *> rules = parseTransformRules(tRules);
    NullableCounts n;
    for (const Rule * r : rules) {
        if (const ConversionRule * c = llvm::dyn_cast<ConversionRule>(r)) {
            for (const Direction d : {Direction::Forward, Direction::Backward}) {
                if (d == Direction::Forward ? !appliesForward(c->getDirection()) : !appliesBackward(c->getDirection())) continue;
                const RuleSide * source = c->getSourceSide(d);
                const auto eliminable = findNullableCaptures(source).size();
                n.captures += eliminable;
                n.repeated += findNullableCaptures(source, true).size() - eliminable;
                n.rules += eliminable > 0;
            }
        }
    }
    const std::vector<Rule *> fwd = ExtractForwardRules(rules);
    const std::vector<Rule *> bwd = ExtractReverseBackwardRules(rules);
    n.forwardAdded = NullableCaptureElimination(fwd).size() - fwd.size();
    n.backwardAdded = NullableCaptureElimination(bwd).size() - bwd.size();
    if (n.captures + n.repeated > 0) {
        toolio::stream() << label << ": " << n.captures << " nullable captures in " << n.rules << " rules"
                  << " (+" << n.forwardAdded << " forward rules, +" << n.backwardAdded << " backward rules)";
        if (n.repeated) toolio::stream() << ", " << n.repeated << " within repetitions";
        toolio::stream() << "\n";
        total.files++;
    }
    total.captures += n.captures;
    total.repeated += n.repeated;
    total.rules += n.rules;
    total.forwardAdded += n.forwardAdded;
    total.backwardAdded += n.backwardAdded;
}

// A character class as an element of a set: the character or the variable.
static std::string classElement(const CharacterClass & c) {
    if (c.literal) return printPattern(c.chars);
    if (c.inlineSet) return c.text;
    return "$" + c.name;
}

// The partition as variable definitions: the classes, then the variables
// that are divided into several classes, with the literal characters and the
// inline sets in comments.
static std::string printPartition(const CharacterClassPartition & p) {
    std::string defs;
    std::string literals;
    for (const CharacterClass & c : p.classes) {
        if (c.literal) {
            literals += " " + printPattern(c.chars);
        } else if (!c.inlineSet) {
            const re::CC * cc = c.chars;
            const bool single = cc->size() == 1 && re::lo_codepoint(cc->front()) == re::hi_codepoint(cc->front());
            defs += "$" + c.name + " = " + (single ? printPattern(cc) : printUnicodeSet(cc)) + " ;\n";
        }
    }
    for (const auto & v : p.variables) {
        if (v.classes.size() == 1 && p.classes[v.classes[0]].name == v.name) continue;
        defs += "$" + v.name + " = [";
        for (size_t i = 0; i < v.classes.size(); i++) {
            defs += (i ? " " : "") + classElement(p.classes[v.classes[i]]);
        }
        defs += "] ;\n";
    }
    for (const auto & s : p.inlineSets) {
        if (s.classes.size() == 1 && p.classes[s.classes[0]].inlineSet) continue;   // remains as written
        defs += "# " + s.text + " = [";
        for (size_t i = 0; i < s.classes.size(); i++) {
            defs += (i ? " " : "") + classElement(p.classes[s.classes[i]]);
        }
        defs += "]\n";
    }
    return (literals.empty() ? "" : "# literal characters:" + literals + "\n") + defs;
}

// Verify that the classes are disjoint, each variable is the union of its
// classes and the literal classes are single characters.  Returns an error
// message or the empty string.
static std::string verifyPartition(const CharacterClassPartition & p) {
    UCD::UnicodeSet all;
    for (const CharacterClass & c : p.classes) {
        if (c.chars->intersects(all)) return "classes intersect: " + classElement(c);
        all = all + *c.chars;
        if (c.literal && !(c.chars->size() == 1 && re::lo_codepoint(c.chars->front()) == re::hi_codepoint(c.chars->front()))) {
            return "literal class of more than one character";
        }
        if (!c.literal && !c.inlineSet && c.name.empty()) return "unnamed class";
    }
    for (const auto & v : p.variables) {
        UCD::UnicodeSet u;
        for (size_t i : v.classes) u = u + *p.classes[i].chars;
        if (!(u == *v.chars)) {
            return "variable $" + v.name + " is not the union of its classes: missing "
                + printUnicodeSet(re::makeCC(*v.chars - u)) + ", extra " + printUnicodeSet(re::makeCC(u - *v.chars));
        }
    }
    for (const auto & s : p.inlineSets) {
        UCD::UnicodeSet u;
        for (size_t i : s.classes) u = u + *p.classes[i].chars;
        if (!(u == *s.chars)) return "inline set " + s.text + " is not the union of its classes";
    }
    return "";
}

struct PartitionCounts {
    size_t groups = 0;
    size_t variables = 0;      // set variables (in each group)
    size_t divided = 0;        // set variables divided into several classes
    size_t inlineSets = 0;     // distinct inline sets
    size_t inlineDivided = 0;  // inline sets divided into several classes
    size_t classes = 0;
    size_t literals = 0;
    size_t generated = 0;      // classes with new variable names
    size_t inlineClasses = 0;  // classes denoted by inline sets as written
};

// The partitions of all groups, each preceded by a comment giving its rules
// (numbered from 1).
static std::string printPartitions(const std::vector<CharacterClassPartition> & partitions) {
    std::string s;
    for (size_t g = 0; g < partitions.size(); g++) {
        s += "# group " + std::to_string(g + 1) + ": rules " + std::to_string(partitions[g].firstRule + 1)
            + "-" + std::to_string(partitions[g].lastRule + 1) + "\n" + printPartition(partitions[g]);
    }
    return s;
}

static std::string verifyPartitions(const std::vector<CharacterClassPartition> & partitions) {
    for (size_t g = 0; g < partitions.size(); g++) {
        const std::string error = verifyPartition(partitions[g]);
        if (!error.empty()) return "group " + std::to_string(g + 1) + ": " + error;
    }
    return "";
}

static bool reportPartition(const std::vector<std::string> & tRules, const std::string & label, bool quiet, PartitionCounts & total) {
    const std::vector<CharacterClassPartition> partitions = partitionCharacterClasses(parseTransformRules(tRules));
    PartitionCounts n;
    for (const CharacterClassPartition & p : partitions) {
        n.variables += p.variables.size();
        n.classes += p.classes.size();
        for (const CharacterClass & c : p.classes) {
            n.literals += c.literal;
            n.inlineClasses += c.inlineSet;
            n.generated += !c.literal && !c.existing && !c.inlineSet;
        }
        for (const auto & v : p.variables) n.divided += v.classes.size() > 1;
        n.inlineSets += p.inlineSets.size();
        for (const auto & s : p.inlineSets) n.inlineDivided += s.classes.size() > 1;
    }
    const std::string error = verifyPartitions(partitions);
    toolio::stream() << label << ": " << partitions.size() << " groups, " << n.variables << " set variables (" << n.divided << " divided), "
              << n.inlineSets << " inline sets (" << n.inlineDivided << " divided), " << n.classes << " classes: "
              << n.literals << " literal characters, " << (n.classes - n.literals - n.generated - n.inlineClasses) << " existing variables, "
              << n.inlineClasses << " inline sets, " << n.generated << " new variables" << (error.empty() ? "" : "; ERROR: " + error) << "\n";
    total.groups += partitions.size();
    if (!quiet) toolio::stream() << printPartitions(partitions);
    total.variables += n.variables;
    total.divided += n.divided;
    total.inlineSets += n.inlineSets;
    total.inlineDivided += n.inlineDivided;
    total.classes += n.classes;
    total.literals += n.literals;
    total.inlineClasses += n.inlineClasses;
    total.generated += n.generated;
    return error.empty();
}

struct OverlapCounts {
    size_t rules = 0;
    size_t pairs = 0;
    size_t overlaps = 0;
};

static int reportNFD_Status(const std::vector<std::string> & names) {
    TransformRegistry registry;
    std::vector<std::string> warnings;
    if (!loadRegistry(registry, warnings)) {
        std::cerr << "cannot read " << defaultTransformDirectory() << "\n";
        return 2;
    }
    NFD_StatusAnalyzer analyzer(registry);
    std::vector<std::string> all = names;
    if (all.empty()) for (const TransformEntry & e : registry.entries()) all.push_back(e.canonicalName);
    std::map<std::string, unsigned> counts;
    int status = 0;
    for (const std::string & n : all) {
        if (registry.lookup(n) == nullptr) {
            std::cerr << n << ": unknown transform\n";
            status = 1;
            continue;
        }
        const NFD_StatusReport r = analyzer.Determine_NFD_Status(n);
        counts[NFD_StatusName(r.status)]++;
        //  The Any-NFC steps of the transform, and those with an input in NFD
        //  (Always before them).
        unsigned nfc = 0, nfdInput = 0, nfdIfInput = 0;
        const TransformEntry * const entry = registry.lookup(n);
        if (!entry->isBuiltIn()) {
            try {
                const std::vector<Rule *> parsed = parseTransformRules(extractTRules(readFile(entry->file)));
                const std::vector<Rule *> rules = entry->direction == TransformDirection::Forward ? ExtractForwardRules(parsed)
                                                                                                  : ExtractReverseBackwardRules(parsed);
                const std::vector<NFD_Status> before = analyzer.StatusBeforeTransformRules(rules);
                size_t k = 0;
                for (const Rule * rule : rules) {
                    const TransformRule * const t = llvm::dyn_cast<TransformRule>(rule);
                    if (t == nullptr) continue;
                    const TransformEntry * const e = registry.lookup(t->getForwardID().getText());
                    if (e && e->canonicalName == "Any-NFC") {
                        nfc++;
                        nfdInput += before[k] == NFD_Status::Always;
                        nfdIfInput += before[k] == NFD_Status::Preserving;
                    }
                    k++;
                }
            } catch (const std::exception &) {}
        }
        counts["NFC steps"] += nfc;
        counts["NFC steps with NFD input"] += nfdInput;
        counts["NFC steps with NFD input if the transform's is"] += nfdIfInput;
        toolio::stream() << n << "\t" << NFD_StatusName(r.status) << (r.filterSafe ? "\tfilter-safe" : "\t-")
                         << "\tNFC " << nfdInput << "+" << nfdIfInput << "/" << nfc << (r.reason.empty() ? "" : "\t" + r.reason) << "\n";
    }
    if (names.empty()) {
        for (const auto & c : counts) toolio::stream() << "Total " << c.first << ": " << c.second << "\n";
    }
    return status;
}

struct NFD_Counts {
    unsigned groups = 0;
    unsigned preserving = 0;
};

static void reportNFD_Preservation(const std::vector<std::string> & tRules, const std::string & label, bool quiet, NFD_Counts & total) {
    const std::vector<Rule *> parsed = parseTransformRules(tRules);
    for (const Extract e : {Extract::Forward, Extract::Backward}) {
        const std::vector<std::vector<Rule *>> groups = ConversionGroups(extract(parsed, e));
        if (groups.empty()) continue;
        NFD_Counts n;
        std::string failures;
        for (size_t g = 0; g < groups.size(); g++) {
            NFD_PreservationFailure failure;
            n.groups++;
            if (Is_NFD_Preserving(groups[g], &failure)) {
                n.preserving++;
            } else if (!quiet) {
                failures += "    group " + std::to_string(g + 1) + " (" + std::to_string(groups[g].size()) + " rules): " +
                            failure.reason + ": " + printRule(failure.rule) + "\n";
            }
        }
        toolio::stream() << label << (e == Extract::Forward ? " forward: " : " backward: ") << n.preserving << " of "
                         << n.groups << " groups NFD-preserving\n" << failures;
        total.groups += n.groups;
        total.preserving += n.preserving;
    }
}

struct NormalizationCounts {
    std::map<std::string, unsigned> steps, noConsumers, stopped, emptyD, contextPass, unreachable, orderSensitive;
};

static std::string join(const std::vector<std::string> & v) {
    std::string s;
    for (const std::string & x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
}

static std::string utf8(UCD::codepoint_t cp) {
    std::string s;
    if (cp < 0x80) s += char(cp);
    else if (cp < 0x800) { s += char(0xC0 | (cp >> 6)); s += char(0x80 | (cp & 0x3F)); }
    else if (cp < 0x10000) { s += char(0xE0 | (cp >> 12)); s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F)); }
    else { s += char(0xF0 | (cp >> 18)); s += char(0x80 | ((cp >> 12) & 0x3F)); s += char(0x80 | ((cp >> 6) & 0x3F)); s += char(0x80 | (cp & 0x3F)); }
    return s;
}

//  The number of characters of a set, and the first few, each as the
//  character (dotted circle before a mark) and its code point.
static std::string briefSet(const UCD::UnicodeSet & s, unsigned limit = 8) {
    std::string out = std::to_string(s.count());
    unsigned n = 0;
    for (const auto & range : s) {
        for (UCD::codepoint_t cp = range.first; cp <= range.second && n < limit; cp++, n++) {
            char hex[16];
            snprintf(hex, sizeof(hex), "U+%04X", cp);
            out += (n == 0 ? " (" : ", ") + utf8(cp) + " " + hex;
        }
        if (n >= limit) break;
    }
    if (n > 0) out += s.count() > n ? ", ...)" : ")";
    return out;
}

//  The directions of the transform of a CLDR file (its <transform direction=...>,
//  both by default): {forward, backward}.
static std::pair<bool, bool> definedDirections(const std::string & xml) {
    static const std::regex tag("<transform\\s[^>]*>");
    static const std::regex direction("\\sdirection\\s*=\\s*[\"']([a-z]+)[\"']");
    std::smatch t, d;
    if (!std::regex_search(xml, t, tag)) return {true, true};
    const std::string element = t.str();
    if (!std::regex_search(element, d, direction)) return {true, true};
    return {d[1] != "backward", d[1] != "forward"};
}

//  (directions: those the transform defines; with --xml, a file's direction
//  attribute, so that the rules of an undefined direction, which may invoke
//  transforms that do not exist, are not reported.)
static void reportNormalizationSteps(const std::vector<std::string> & tRules, const std::string & label, bool quiet,
                                     NormalizationStepAnalyzer & analyzer, NormalizationCounts & total,
                                     std::pair<bool, bool> directions) {
    const std::vector<Rule *> parsed = parseTransformRules(tRules);
    for (const Extract e : {Extract::Forward, Extract::Backward}) {
        if (!(e == Extract::Forward ? directions.first : directions.second)) continue;
        const std::vector<NormalizationInteraction> steps = analyzer.Analyze(extract(parsed, e));
        unsigned k = 0;
        for (const NormalizationInteraction & r : steps) {
            k++;
            unsigned contextSets = 0, contextPass = 0;
            for (const NormalizationSetCheck & c : r.sets) {
                if (!c.context) continue;
                contextSets++;
                contextPass += c.affected.empty();
            }
            total.steps[r.form]++;
            toolio::stream() << label << (e == Extract::Forward ? " forward " : " backward ") << k << ": " << printRule(r.step);
            if (r.noConsumers) {
                total.noConsumers[r.form]++;
                toolio::stream() << " no consumers (normalizes the output)\n";
                continue;
            }
            total.stopped[r.form] += !r.stoppedAt.empty();
            total.emptyD[r.form] += r.D.empty() && r.stoppedAt.empty();
            total.contextPass[r.form] += contextPass == contextSets;
            total.unreachable[r.form] += !r.unreachable.empty();
            total.orderSensitive[r.form] += r.markOrderSensitive;
            toolio::stream() << " " << r.groups << " groups, " << r.rules << " rules"
                             << (r.filteredTransforms.empty() ? "" : ", " + std::to_string(r.filteredTransforms.size()) + " filtered transforms")
                             << (r.invoked.empty() ? "" : " (with " + join(r.invoked) + ")")
                             << "; D " << briefSet(r.D, quiet ? 4 : 8)
                             << "; context sets " << contextPass << "/" << contextSets << " pass"
                             << "; unreachable " << briefSet(r.unreachable, 4)
                             << (r.markOrderSensitive ? "; mark order matters" : "")
                             << (r.stoppedAt.empty() ? "" : "; stops at " + r.stoppedAt) << "\n";
            if (quiet) continue;
            for (const std::string & f : r.filteredTransforms) toolio::stream() << "    consumes " << f << "\n";
            for (const NormalizationSetCheck & c : r.sets) {
                if (!c.context) continue;
                toolio::stream() << "    context " << c.set << ": "
                                 << (c.affected.empty() ? std::string("pass") : "affects " + briefSet(c.affected, 4)) << "\n";
            }
        }
    }
}

struct DropCounts {
    unsigned steps = 0, orderSensitive = 0, noneA = 0, noneB = 0, small = 0, medium = 0, large = 0, all = 0;
    size_t decompositions = 0, scopeDecompositions = 0, withMarks = 0, orderingRules = 0;
};

//  (See --drop-nfd.)
static void reportDropNFD(const std::vector<std::string> & tRules, const std::string & label, bool quiet,
                          NormalizationStepAnalyzer & analyzer, DropCounts & total, std::pair<bool, bool> directions) {
    static const auto * nfdQC = llvm::cast<UCD::EnumeratedPropertyObject>(UCD::getPropertyObject(UCD::NFD_QC));
    static const auto * cccObj = llvm::cast<UCD::EnumeratedPropertyObject>(UCD::getPropertyObject(UCD::ccc));
    static const UCD::UnicodeSet decomposable = nfdQC->GetCodepointSet(UCD::NFD_QC_ns::N);
    //  The decomposables whose NFD has a mark, and the marks by combining class.
    static std::vector<std::pair<unsigned, UCD::UnicodeSet>> classes;
    static const UCD::UnicodeSet withMark = [] {
        UCD::UnicodeSet marks;
        for (unsigned v = 0; v < std::size(UCD::CCC_ns::enum_val); v++) {
            if (UCD::CCC_ns::enum_val[v] == 0) continue;
            const UCD::UnicodeSet s = cccObj->GetCodepointSet(v);
            if (!s.empty()) classes.emplace_back(UCD::CCC_ns::enum_val[v], s);
            marks = marks + s;
        }
        UCD::NFD_Engine engine(UCD::NFD);
        UCD::UnicodeSet result;
        for (const auto & range : decomposable) {
            for (UCD::codepoint_t cp = range.first; cp <= range.second; cp++) {
                std::u32string d;
                engine.NFD_append1(d, cp);
                for (char32_t c : d) if (marks.contains(c)) {result.insert(cp); break;}
            }
        }
        return result;
    }();
    const std::vector<Rule *> parsed = parseTransformRules(tRules);
    for (const Extract e : {Extract::Forward, Extract::Backward}) {
        if (!(e == Extract::Forward ? directions.first : directions.second)) continue;
        unsigned k = 0;
        for (const NormalizationInteraction & r : analyzer.Analyze(extract(parsed, e))) {
            k++;
            if (r.form != "NFD" || r.noConsumers || !r.stoppedAt.empty() || !r.endsAtNormalization) continue;
            const UCD::UnicodeSet scopeDec = decomposable & r.scope;
            const UCD::UnicodeSet marksForOrder = r.markOrderSensitive ? (withMark & r.scope) - r.D : UCD::UnicodeSet();
            const UCD::UnicodeSet E = r.D + marksForOrder;
            unsigned classCount = 0;
            for (const auto & c : classes) classCount += c.second.intersects(r.scope);
            const size_t ordering = r.markOrderSensitive && classCount > 1 ? classCount - 1 : 0;
            total.steps++;
            total.orderSensitive += r.markOrderSensitive;
            total.noneB += E.empty();
            total.noneA += E.empty() && ordering == 0;
            total.decompositions += E.count();
            total.scopeDecompositions += scopeDec.count();
            total.withMarks += marksForOrder.count();
            total.orderingRules += ordering;
            if (!E.empty()) {
                if (E.count() <= 10) total.small++; else if (E.count() <= 100) total.medium++; else total.large++;
            }
            total.all += !scopeDec.empty() && E == scopeDec;
            if (quiet) continue;
            toolio::stream() << label << (e == Extract::Forward ? " forward " : " backward ") << k << ": (b) "
                             << E.count() << " of " << scopeDec.count() << " decompositions (D " << r.D.count() << ", "
                             << marksForOrder.count() << " for the order of marks); (a) also " << ordering
                             << " ordering rules (" << classCount << " classes of marks in the scope)\n";
        }
    }
}

static void reportUnreachableRules(const std::vector<std::string> & tRules, const std::string & label, bool quiet,
                                   std::pair<bool, bool> directions, unsigned & total, unsigned & directionsWith) {
    const std::vector<Rule *> parsed = parseTransformRules(tRules);
    for (const Extract e : {Extract::Forward, Extract::Backward}) {
        if (!(e == Extract::Forward ? directions.first : directions.second)) continue;
        std::vector<UnreachableRule> removed;
        RemoveUnreachableRules(extract(parsed, e), &removed);
        if (removed.empty()) continue;
        total += removed.size();
        directionsWith++;
        const char * const d = e == Extract::Forward ? " forward" : " backward";
        if (quiet) {
            toolio::stream() << label << d << ": " << removed.size() << " unreachable rules\n";
            continue;
        }
        for (const UnreachableRule & u : removed) {
            toolio::stream() << label << d << ": after " << printRule(u.step) << " " << printRule(u.rule) << "\n";
        }
    }
}

static void reportComponents(const std::vector<std::string> & tRules, const std::string & label, bool quiet) {
    const std::vector<Rule *> parsed = parseTransformRules(tRules);
    for (const Extract e : {Extract::Forward, Extract::Backward}) {
        const std::vector<std::vector<Rule *>> groups = ConversionGroups(extract(parsed, e));
        for (size_t g = 0; g < groups.size(); g++) {
            const std::vector<std::vector<size_t>> components = IndependentComponents(groups[g]);
            size_t rules = 0, largest = 0;
            for (const auto & c : components) {
                rules += c.size();
                largest = std::max(largest, c.size());
            }
            if (quiet && rules < 100) continue;
            toolio::stream() << label << (e == Extract::Forward ? " forward" : " backward") << " group " << g + 1 << ": " << rules
                             << " rules, " << components.size() << " components, largest " << largest << "\n";
            if (quiet) continue;
            //  The components with rules that have before contexts: the size, and
            //  the first such rule.
            for (size_t c = 0; c < components.size(); c++) {
                for (size_t i : components[c]) {
                    const ConversionRule * const rule = llvm::cast<ConversionRule>(groups[g][i]);
                    if (!rule->getSourceSide(Direction::Forward)->hasBeforeContext()) continue;
                    toolio::stream() << "    component " << c + 1 << " (" << components[c].size() << " rules), with before contexts: "
                                     << printRule(rule) << "\n";
                    break;
                }
            }
        }
    }
}

static void reportOverlaps(const std::vector<std::string> & tRules, const std::string & label, bool quiet, OverlapCounts & total) {
    const std::vector<Rule *> parsed = parseTransformRules(tRules);
    for (const Extract e : {Extract::Forward, Extract::Backward}) {
        const std::vector<Rule *> rules = extract(parsed, e);
        OverlapCounts n;
        size_t groupRules = 0;
        for (const Rule * r : rules) {
            if (llvm::isa<TransformRule>(r)) {
                n.pairs += groupRules * (groupRules - (groupRules > 0)) / 2;
                groupRules = 0;
            } else if (llvm::isa<ConversionRule>(r)) {
                n.rules++;
                groupRules++;
            }
        }
        n.pairs += groupRules * (groupRules - (groupRules > 0)) / 2;
        const std::vector<RuleOverlap> overlaps = findRuleOverlaps(rules);
        n.overlaps = overlaps.size();
        if (n.rules == 0) continue;
        toolio::stream() << label << (e == Extract::Forward ? " forward: " : " backward: ") << n.rules << " rules, "
                  << n.pairs << " pairs, " << n.overlaps << " overlapping\n";
        if (!quiet) {
            for (const RuleOverlap & o : overlaps) {
                toolio::stream() << "    " << printRule(rules[o.earlier]) << "   |   " << printRule(rules[o.later]) << "\n";
            }
        }
        total.rules += n.rules;
        total.pairs += n.pairs;
        total.overlaps += n.overlaps;
    }
}

static void countTrivialCaptures(const std::vector<std::string> & tRules, const std::string & label, TrivialCaptureStats & total) {
    const std::vector<Rule *> rules = parseTransformRules(tRules);
    for (const Extract e : {Extract::Forward, Extract::Backward}) {
        TrivialCaptureStats stats;
        TrivialCaptureElimination(extract(rules, e), &stats);
        if (stats.candidates == 0) continue;
        toolio::stream() << label << (e == Extract::Forward ? " forward: " : " backward: ") << stats.candidates << " candidates, "
                  << stats.transformed.size() << " transformed (" << stats.endPositionConflicts << " with end position conflicts), "
                  << stats.blockedByLaterRule << " blocked by later rules, " << stats.blockedWithinCapture << " blocked within captures\n";
        for (const Rule * r : stats.transformed) toolio::stream() << "    transformed: " << printRule(r) << "\n";
        for (const auto & b : stats.blocked) {
            toolio::stream() << "    blocked:     " << printRule(b.rule) << "\n";
            for (const Rule * r : b.laterRules) toolio::stream() << "        later rule may match at start: " << printRule(r) << "\n";
            for (const Rule * r : b.withinRules) toolio::stream() << "        rule may match within capture: " << printRule(r) << "\n";
        }
        total.candidates += stats.candidates;
        total.blockedByLaterRule += stats.blockedByLaterRule;
        total.blockedWithinCapture += stats.blockedWithinCapture;
        total.endPositionConflicts += stats.endPositionConflicts;
        total.transformed.insert(total.transformed.end(), stats.transformed.begin(), stats.transformed.end());
    }
}

struct EliminationTestCase {
    const char * input;
    const char * expected;
};

static const EliminationTestCase eliminationTestCases[] = {
    {"(a*) b → $1 x ;", "(a+) b → $1 x ;\nb → x ;\n"},
    // A capture of a fixed string is replaced by the string.
    {"(a?) b → $1 ;", "ab → a ;\nb → ;\n"},
    {"$m = m ; ($m?) z → $1 $1 ;", "$m = m ;\n$m z → $m $m ;\nz → ;\n"},
    {"([ab]?) z → $1 ;", "([ab]) z → $1 ;\nz → ;\n"},
    // Multiple nullable captures; remaining captures are renumbered.
    {"(a*) (b?) c → $2 $1 ;", "(a+) bc → b $1 ;\n(a+) c → $1 ;\nbc → b ;\nc → ;\n"},
    {"(x) (a*) (y) → $3 $2 $1 ;", "(x) (a+) (y) → $3 $2 $1 ;\n(x) (y) → $2 $1 ;\n"},
    {"(x) (a?) (y) → $3 $2 $1 ;", "(x) a (y) → $2 a $1 ;\n(x) (y) → $2 $1 ;\n"},
    // References within function calls and cursors.
    //  An item absent: the next character is not in its set (ICU matches it
    //  possessively), at the end of the text.
    {"$v = [ab] ; x ($v*) → &Any-Hex($1) | y ;",
     "$v = [ab] ;\nx ($v+) → &Any-Hex($1) | y ;\nx } [\\u0000-\\`c-􏿿$] → &Any-Hex() | y ;\n"},
    // Deleting a capture deletes the captures within it.
    {"((a)?) b → $2 $1 ;", "((a)) b → $2 $1 ;\nb → ;\n"},
    // Captures in contexts.
    {"(x*) { y → z $1 ;", "(x+) { y → z $1 ;\ny → z ;\n"},
    // Variables defined as optional items.
    {"$v = [ab]* ; ($v) c → $1 ;", "$v = [ab]* ;\n([ab]+) c → $1 ;\nc → ;\n"},
    // Sequences of optional items: all combinations, from all present to none present.
    {"(a* b*) c → $1 ;", "(a+ b+) c → $1 ;\n(a+) c → $1 ;\n(b+) c → $1 ;\nc → ;\n"},
    {"$m = m ; $d = d ; (x) ($m? $d?) y → $2 $1 ;",
     "$m = m ;\n$d = d ;\n(x) $m $d y → $m $d $1 ;\n(x) $m y → $m $1 ;\n(x) $d y → $d $1 ;\n(x) y → $1 ;\n"},
    {"$V = [aeiou] ; z ([jw]? $V?) → $1 ;",
     "$V = [aeiou] ;\nz ([jw] $V) → $1 ;\nz ([jw]) } [\\u0000-\\`b-df-hj-np-tv-􏿿$] → $1 ;\nz ($V) → $1 ;\nz } [\\u0000-\\`b-df-hk-np-tvx-􏿿$] → ;\n"},
    {"((a)? b*) c → $2 $1 ;", "((a) b+) c → $2 $1 ;\n((a)) c → $2 $1 ;\n(b+) c → $1 ;\nc → ;\n"},
    {"z { (a? b? c?) → $1 ;",
     "z { abc → abc ;\nz { ab } [\\u0000-bd-􏿿$] → ab ;\nz { ac → ac ;\nz { a } [\\u0000-ad-􏿿$] → a ;\nz { bc → bc ;\nz { b } [\\u0000-bd-􏿿$] → b ;\nz { c → c ;\nz { } [\\u0000-\\`d-􏿿$] → ;\n"},
    {"(x? y?) (z*) w → $2 $1 ;",
     "xy (z+) w → $1 xy ;\nxyw → xy ;\nx (z+) w → $1 x ;\nxw → x ;\ny (z+) w → $1 y ;\nyw → y ;\n(z+) w → $1 ;\nw → ;\n"},
    // Unchanged: captures within repetitions, non-nullable captures, non-forward rules.
    {"((a*) b)+ → x ;", "((a*) b)+ → x ;\n"},
    {"(a+) b → $1 ;", "(a+) b → $1 ;\n"},
    {"(a b?) c → $1 ;", "(a b?) c → $1 ;\n"},
    {"(a*) ← b ;", "(a*) ← b ;\n"},
};

static const EliminationTestCase unreferencedTestCases[] = {
    {"(a) b → c ;", "ab → c ;\n"},
    {"(a)+ (b) → $2 ;", "a+ (b) → $1 ;\n"},
    {"(a+) (b) → $2 $1 ;", "(a+) (b) → $2 $1 ;\n"},
    // In the contexts, nested, and referenced from a function call.
    {"(x)? [a-z] { y → z ;", "x? [a-z] { y → z ;\n"},
    {"a { b } (c (d)) → $2 ;", "a { b } c (d) → $1 ;\n"},
    {"((a) b) (c) → &Any-Hex($3) $1 ;", "(ab) (c) → &Any-Hex($2) $1 ;\n"},
    {"(a) (b) → | $2 ;", "a (b) → | $1 ;\n"},
    // Rules other than forward conversion rules are unchanged.
    {"(a) b ↔ c ;", "(a) b ↔ c ;\n"},
};

static const EliminationTestCase trivialTestCases[] = {
    {"a { (b) } c → $1 x ;", "ab { } c → x ;\n"},
    {"(b) → $1 x | y ;", "b { → x | y ;\n"},
    {"(b) → $1 ;", "b { → ;\n"},
    {"(b+) → $1 x @| ;", "b+ { → x @| ;\n"},
    // The capture is retained if referenced elsewhere in the result.
    {"(b) → $1 x $1 ;", "(b) { → x $1 ;\n"},
    {"(b) → $1 x | &Any-Hex($1) ;", "(b) { → x | &Any-Hex($1) ;\n"},
    // Other captures are renumbered.
    {"(a) { (b) } (c) → $2 $3 $1 ;", "(a) b { } (c) → $2 $1 ;\n"},
    {"{ ((a)(b)) } → $1 $3 $2 ;", "(a) (b) { → $2 $1 ;\n"},
    {"{ ((a)(b)) } → $1 $1 $3 ;", "((a) (b)) { → $1 $3 ;\n"},
    {"{ ((a)(b)) } → $1 $3 ;", "(a) (b) { → $2 ;\n"},
    // Not transformed when a later rule of the group may match at the start
    // of X, or any other rule within X.  Properties are resolved; rules whose
    // text to replace may be empty may match anywhere.
    {"a { (b) } → $1 x ; b → y ;", "a { (b) → $1 x ;\nb → y ;\n"},
    {"b → y ; (b) → $1 x ;", "b → y ;\nb { → x ;\n"},
    {"(bc) → $1 x ; c → y ;", "(bc) → $1 x ;\nc → y ;\n"},
    {"c → y ; (bc) → $1 x ;", "c → y ;\n(bc) → $1 x ;\n"},
    {"(bc) → $1 x ; d → y ;", "bc { → x ;\nd → y ;\n"},
    {"(b) → $1 x ; :: Null ; b → y ;", "b { → x ;\n:: Null ;\nb → y ;\n"},
    {"(b) → $1 x ; [:L:] → y ;", "(b) → $1 x ;\n[:l:] → y ;\n"},
    {"(b) → $1 x ; [:Nd:] → y ;", "b { → x ;\n[:nd:] → y ;\n"},
    {"(b) → $1 x ; { } c → y ;", "b { → x ;\n} c → y ;\n"},
    {"(b) → $1 x ; { } b → y ;", "(b) → $1 x ;\n} b → y ;\n"},
    // Contexts are considered.
    {"x { (b) } → $1 z ; y { b → w ;", "xb { → z ;\ny { b → w ;\n"},
    {"[xy] { (b) } → $1 z ; y { b → w ;", "[xy] { (b) → $1 z ;\ny { b → w ;\n"},
    {"(b) } [$] → $1 z ; b } \\. → w ;", "b { } [$] → z ;\nb } \\. → w ;\n"},
    {"(bc) → $1 z ; x { c → w ;", "bc { → z ;\nx { c → w ;\n"},
    {"(bc) → $1 z ; b { c → w ;", "(bc) → $1 z ;\nb { c → w ;\n"},
    {"(b) → $1 x ; b ← y ;", "b { → x ;\nb ← y ;\n"},
    // A text beginning with the capture: the rest stays the text, if the
    // transformed rule cannot apply again right after itself (on bcc, (b) c → $1
    // gives bc, where b { c → ; would give b).
    {"(b) c → $1 ;", "(b) c → $1 ;\n"},
    {"(b) c → $1 x ;", "b { c → x ;\n"},
    {"(b) c d → $1 x ; e → y ;", "b { cd → x ;\ne → y ;\n"},
    // ... unless the rule itself may match within its text, other than as (X) X+.
    {"(a) a → $1 ;", "(a) a → $1 ;\n"},
    {"(a) a+ → $1 x ;", "a { a+ → x ;\n"},
    {"(b) c → $1 ; c → y ;", "(b) c → $1 ;\nc → y ;\n"},
    // Unchanged: reference not first, not a forward rule.
    {"(b) → x $1 ;", "(b) → x $1 ;\n"},
    {"(b) → &Any-Hex($1) ;", "(b) → &Any-Hex($1) ;\n"},
    {"(b) ↔ $1 x ;", "(b) ↔ $1 x ;\n"},
    {"$1 x ← (b) ;", "$1 x ← (b) ;\n"},
};

struct OverlapTestCase {
    const char * rules;     // two rules
    bool overlap;
};

static const OverlapTestCase overlapTestCases[] = {
    {"a → x ; a → y ;", true},
    {"a → x ; b → y ;", false},
    {"ab → x ; a → y ;", true},
    {"abc → x ; ad → y ;", false},
    {"a } b → x ; a } c → y ;", false},
    {"a } [bc] → x ; a } c → y ;", true},
    {"a } [$] → x ; a } \\. → y ;", false},
    {"a } $ → x ; ab → y ;", false},
    {"a } $ → x ; a+ → y ;", true},
    {"x { a → 1 ; y { a → 2 ;", false},
    {"[xy] { a → 1 ; y { a → 2 ;", true},
    {"^ { a → 1 ; b { a → 2 ;", false},
    {"b* { a → 1 ; ^ { a → 2 ;", true},
    {"[^b] { a → 1 ; b { a → 2 ;", false},
    {"[^b] { a → 1 ; ^ { a → 2 ;", true},
    {"^ a → 1 ; b { a → 2 ;", false},
    {"^ a → 1 ; [^b] { a → 2 ;", true},
    {"a } [^b] → 1 ; a } $ → 2 ;", true},
    {"a } [^b] → 1 ; ab → 2 ;", false},
    {"(a*) b → 1 ; b → 2 ;", true},
    {"[:Lu:] → 1 ; [:Ll:] → 2 ;", false},
    {"[:Greek:] → 1 ; α → 2 ;", true},
    {"{ } c → 1 ; b → 2 ;", false},
    {"{ } c → 1 ; c → 2 ;", true},
};

//  NFD preservation of a rule list's single conversion group (forward rules).
struct NFD_TestCase {
    const char * rules;
    bool preserving;
};

static const NFD_TestCase nfdTestCases[] = {
    {"a → b ;", true},                               // starters
    {"c → ;", false},                                // deleting a starter: ́ c ̣ → ́ ̣
    {"[:L:] { c → ;", true},                         // (after a letter, a starter)
    {"x → y \\u0301 ;", false},                    // ends with a mark: x ̣ → y ́ ̣
    {"x } [:L:] → y \\u0301 ;", true},             // followed by a letter (a starter)
    {"x } \\u0323 → y \\u0301 ;", false},          // followed by ̣ (220)
    {"x } \\u0301 → y \\u0300 ;", true},           // followed by a mark of the same class
    {"x → é ;", false},                              // é has a canonical decomposition
    {"x → e \\u0301 ;", false},
    {"x } [:^M:] → e \\u0301 ;", false},           // (a negated set includes the text boundary: no bound)
    {"x → \\u0301 e ;", false},                    // begins with a mark: ̣ x → ̣ ́ e
    {"\\u0323 → \\u0301 ;", false},                // ̣ may be followed by a mark of ccc 222 (U+059A)
    {"\\u0301 → \\u0300 ;", true},                 // a mark replaced by one of the same class
    {"\\u0301 → ;", true},                          // deleting marks keeps their order
    {"x → \\u0301 \\u0323 ;", false},              // out of order within the result
    {"x → \\u0323 \\u0301 ;", false},              // (begins with a mark)
    {"[:L:] { x → \\u0323 \\u0301 ; ", false},     // (ends with 230, followed by anything)
    {"[:L:] { x } [:L:] → \\u0323 \\u0301 ;", true},
    {"(a) x → $1 y ;", true},
    {"([:M:]) x → $1 y ;", true},                    // the mark stays where it was
    {"(\\u0301) x → $1 y ;", true},
    {"(\\u0301?) x → $1 y ;", false},                // (conservative: the capture may be empty)
    {"x ([:M:]) → y $1 ;", true},
    {"x ([:M:]) → $1 y ;", false},                   // the mark moves before y, after the text before x
    {"x → &Any-Upper(x) ;", false},                  // functions are not analysed
    {"$v = \\u0301 ; x } [:L:] → y $v ;", true},
    {"x → 가 ;", false},                              // Hangul syllables decompose
    {"x → ᄀ ᅡ ;", true},
};

//  The analysis of the first normalization step of a list of rules, without a
//  registry (see AnalyzeNormalizationSteps), as normalizationSummary gives it.
struct NormalizationTestCase {
    const char * rules;
    const char * expected;
};

static const NormalizationTestCase normalizationTestCases[] = {
    // ئ (U+0626) decomposes: the rule cannot match after NFD.
    {":: NFD ; ئ → ;", "rules 1; D 0626; unreachable 0626; contexts 0/0; order 0"},
    // After NFC, ي U+0654 composes to ئ: U+0654 (NFC_QC=M) must be normalized.
    {":: NFC ; ئ → ;", "rules 1; D 0654; unreachable -; contexts 0/0; order 0"},
    // e is separated from every character whose NFD contains it (the counts
    // agree with Python's unicodedata, Unicode 16.0).
    {":: NFD ; e → x ;", "rules 1; D #25; unreachable -; contexts 0/0; order 0"},
    // [:L:] separates é (U+0301 is not a letter); . separates nothing.
    {":: NFD ; [:L:] { a → b ;", "rules 1; D #934; unreachable -; contexts 0/1; order 0"},
    {":: NFD ; . { a → b ;", "rules 1; D #29; unreachable -; contexts 1/1; order 0"},
    // At several positions, . touches every decomposition: for aé, xlit gives
    // x U+0301 (after NFD), but x with é left composed.  Which mark follows a
    // depends on the order of marks.
    {":: NFD ; a . → x ; :: NFC ;", "rules 1; D #13253; unreachable -; contexts 0/0; order 1"},
    {":: NFD ; . . { a → b ;", "rules 1; D #13253; unreachable -; contexts 0/1; order 1"},
    {":: NFD ; a } [:L:] [:L:] → b ;", "rules 1; D #13115; unreachable -; contexts 0/1; order 0"},
    // A set of Hangul syllables touches only them (their jamo are not in it;
    // unreachable characters are reported for sets of at most 64).
    {":: NFD ; [가-힣] → x ;", "rules 1; D #11172; unreachable -; contexts 0/0; order 0"},
    // Hex writes é and e U+0301 differently: filtered, it touches; unfiltered,
    // it consumes every character.
    {":: NFD ; :: [é] Any-Hex ;", "filtered 1; D 00E9; unreachable 00E9; contexts 0/0; order 0"},
    {":: NFD ; :: [e] Any-Hex ;", "filtered 1; D #25; unreachable -; contexts 0/0; order 0"},
    {":: NFD ; :: Any-Hex ;", "filtered 1; D #13253; unreachable -; contexts 0/0; order 1"},
    // A filtered case mapping applies character by character: e and é both
    // in the filter, with U+0301, are not separated.
    {":: NFD ; :: [e é \\u0301] Lower ;", "filtered 1; D #174; unreachable 00E9; contexts 0/0; order 1"},
    // The global filter bounds D: the characters outside it are neither
    // normalized nor seen by the rules ([a-z] has no decompositions).
    {":: [a-z] ; :: NFD ; . . → x ; :: NFC ;", "rules 1; D -; unreachable -; contexts 0/0; order 1"},
    // BreakInternal commutes with the normalization.
    {":: NFD ; :: Any-BreakInternal ; a → b ;", "rules 1; D #29; unreachable -; contexts 0/0; order 0"},
    // The consumers end at the next normalization step.
    {":: NFD ; a → b ; :: NFC ; c → d ;", "rules 1; D #29; unreachable -; contexts 0/0; order 0"},
    // A set with some marks but not all: the order of marks matters.
    {":: NFD ; \\u0301 → ;", "rules 1; D #153; unreachable -; contexts 0/0; order 1"},
    // A filtered built-in consumes its filter.
    {":: NFD ; :: [é] Remove ;", "filtered 1; D 00E9; unreachable 00E9; contexts 0/0; order 0"},
    {":: NFC ;", "no consumers"},
    // Without a registry, another transform ends the consumers.
    {":: NFD ; a → b ; :: Latin-Greek ;", "rules 1; stopped; D #29; unreachable -; contexts 0/0; order 0"},
    // Hangul syllables decompose.
    {":: NFD ; 가 → ga ;", "rules 1; D AC00; unreachable AC00; contexts 0/0; order 0"},
    // Å U+212B is never in NFC (it is U+00C5 there); A U+030A composes to U+00C5.
    {":: NFC ; \\u212B → x ;", "rules 1; D 030A 212B; unreachable 212B; contexts 0/0; order 0"},
};

//  The number of rules RemoveUnreachableRules removes (U+0451 ё has a canonical
//  decomposition, NFD_QC=N).
struct UnreachableTestCase {
    const char * rules;
    size_t removed;
};

static const UnreachableTestCase unreachableTestCases[] = {
    // ё decomposes after NFD
    {":: NFD ; \\u0451 → yo ; e → ye ;", 1},
    // written by a rule of its group
    {":: NFD ; x → \\u0451 ; \\u0451 → yo ;", 0},
    // written by an earlier group
    {":: NFD ; x → \\u0451 ; :: Null ; \\u0451 → yo ;", 0},
    // written only by a later group
    {":: NFD ; \\u0451 → yo ; :: Null ; x → \\u0451 ;", 1},
    // another transform may write anything
    {":: NFD ; :: Lower ; \\u0451 → yo ;", 0},
    // a set with other characters
    {":: NFD ; [\\u0451 e] → x ;", 0},
    // an optional item
    {":: NFD ; \\u0451? e → x ;", 0},
    // a repetition of at least one
    {":: NFD ; \\u0451+ → x ;", 1},
    // a before context
    {":: NFD ; \\u0451 { a → x ;", 1},
    // an after context
    {":: NFD ; a } \\u0451 → x ;", 1},
    // a set with the text boundary may match nothing
    {":: NFD ; a } [\\u0451 $] → x ;", 0},
    // NFC: U+0344 never stays
    {":: NFC ; \\u0344 → x ;", 1},
    // NFC: e U+0301 may stay (NFC_QC=M)
    {":: NFC ; e \\u0301 → x ;", 0},
    // outside the step's filter
    {":: [a-z] NFD ; \\u0451 → yo ;", 0},
    // a function call may write anything
    {":: NFD ; (x) → &Any-Lower($1) ; \\u0451 → yo ;", 0},
    // before the step
    {"\\u0451 → yo ; :: NFD ;", 0},
};

static std::string normalizationSummary(const NormalizationInteraction & r) {
    if (r.noConsumers) return "no consumers";
    auto list = [](const UCD::UnicodeSet & s) {
        if (s.empty()) return std::string("-");
        if (s.count() > 6) return "#" + std::to_string(s.count());
        std::string out;
        for (const auto & range : s) {
            for (UCD::codepoint_t cp = range.first; cp <= range.second; cp++) {
                char hex[16];
                snprintf(hex, sizeof(hex), "%04X", cp);
                out += (out.empty() ? "" : " ") + std::string(hex);
            }
        }
        return out;
    };
    unsigned contexts = 0, pass = 0;
    for (const NormalizationSetCheck & c : r.sets) {
        if (!c.context) continue;
        contexts++;
        pass += c.affected.empty();
    }
    std::string s = r.rules ? "rules " + std::to_string(r.rules) + "; " : "";
    if (!r.filteredTransforms.empty()) s += "filtered " + std::to_string(r.filteredTransforms.size()) + "; ";
    if (!r.stoppedAt.empty()) s += "stopped; ";
    return s + "D " + list(r.D) + "; unreachable " + list(r.unreachable) + "; contexts " + std::to_string(pass) + "/" +
           std::to_string(contexts) + "; order " + (r.markOrderSensitive ? "1" : "0");
}

//  The NFD status of the forward rules of a transform invoking built-ins.
struct NFD_StatusTestCase {
    const char * rules;
    NFD_Status status;
    bool filterSafe;
};

static const NFD_StatusTestCase nfdStatusTestCases[] = {
    {":: NFD ; a → b ;", NFD_Status::Always, true},
    {":: NFD ; x → y \\u0301 ;", NFD_Status::NotGuaranteed, false},
    {":: NFD ; a → b ; :: NFC ;", NFD_Status::NotGuaranteed, false},
    {":: NFC ; a → b ; :: NFD ;", NFD_Status::Always, false},
    {"a → b ;", NFD_Status::Preserving, true},
    {":: [:Latin:] ; :: NFD ;", NFD_Status::Preserving, true},
    {":: [a-z] NFD ;", NFD_Status::Preserving, true},
    {":: [a-z] NFKD ;", NFD_Status::NotGuaranteed, false},
    {":: [[a-z][:M:]] NFKD ;", NFD_Status::Preserving, false},
    {":: NFKD ;", NFD_Status::Always, false},
    {":: NFKD ; :: [a-z] Upper ;", NFD_Status::Always, false},
    {":: Any-Hex ;", NFD_Status::Always, true},
    {":: Any-Hex/XML ; :: Null ;", NFD_Status::Always, true},
    {":: Hex-Any ;", NFD_Status::NotGuaranteed, false},
    {":: Null ;", NFD_Status::Preserving, true},
    {":: NFD ; :: Lower ; :: Upper ; :: CaseFold ;", NFD_Status::Always, true},
    {":: [a-z] Null ; :: NFD ;", NFD_Status::Preserving, true},     // (ICU carries [a-z] to NFD)
    {":: Null ; :: [a-z] Null ; :: NFD ;", NFD_Status::Always, true},
    {":: NFD ; :: Unknown-Transform ;", NFD_Status::NotGuaranteed, false},
    {":: NFD ; :: Any-Remove ;", NFD_Status::Always, false},
};

static const EliminationTestCase partitionTestCases[] = {
    // Only the variables used by the rules are partitioned ($front is not used).
    {"$vowel = [aeiou] ; $front = [ei] ; $m = m ; $vowel $m → x ; a → b ;",
     "# group 1: rules 1-5\n# literal characters: a b x\n$vowel_1 = [eiou] ;\n$m = m ;\n$vowel = [a $vowel_1] ;\n"},
    // Overlapping sets are divided into their common and distinct parts.
    {"$A = [a-d] ; $B = [c-f] ; $A $B → x ;",
     "# group 1: rules 1-3\n# literal characters: x\n$A_1 = [ab] ;\n$A_2 = [cd] ;\n$B_1 = [ef] ;\n$A = [$A_1 $A_2] ;\n$B = [$A_2 $B_1] ;\n"},
    // Variables used only within the definitions of set variables are not partitioned.
    {"$LO = [ace] ; $HI = [bdf] ; $W = f ; $C = [$LO $HI] ; $F = $C ; $C $W → y ;",
     "# group 1: rules 1-6\n# literal characters: y\n$C_1 = [a-e] ;\n$W = f ;\n$C = [$C_1 $W] ;\n"},
    // Characters of strings in sets are literal; properties are resolved.
    {"$v = [{ch}a-c] ; $v → x ;", "# group 1: rules 1-2\n# literal characters: c h x\n$v_1 = [ab] ;\n$v = [$v_1 c] ;\n"},
    {"$d = [:Nd:] ; $d → 1 ;", "# group 1: rules 1-2\n# literal characters: 1\n$d_1 = [02-9٠-٩۰-۹߀-߉"},
    // Inline sets, including sets within variable definitions that are not
    // sets; inline sets that are not divided remain as written.
    {"$v = [a-e] ; $v [cx] → 1 ; $sp = [fg]+ ; $sp → 2 ;",
     "# group 1: rules 1-4\n# literal characters: 1 2\n$v_1 = [abde] ;\n$v_2 = c ;\n$set_1 = x ;\n$v = [$v_1 $v_2] ;\n"
     "# [cx] = [$v_2 $set_1]\n"},
    {"$v = [a-e] ; $v → 1 ; [cd] → 2 ;", "# group 1: rules 1-3\n# literal characters: 1 2\n$v_1 = [abe] ;\n$v = [$v_1 [cd]] ;\n"},
    // Variables whose sets include strings, or variables defined as strings.
    {"$d = [{ab}{cd}] ; $v = [x y $d] ; $v → 1 ;", "# group 1: rules 1-3\n# literal characters: 1 a b c d\n$v = [xy] ;\n"},
    {"$a = [ab] ; $s = [{xy}{zw}] ; $m = [$a $s c] ; $m → 1 ;",
     "# group 1: rules 1-4\n# literal characters: 1 w x y z\n$m = [a-c] ;\n"},
    // Differences and complements of sets with strings (re::SetWithStrings):
    // a difference keeps the strings the subtrahend lacks ("ab" and its b), and
    // a complement drops them, as ICU's ([^b{ab}] has a).
    {"$v = [[a{ab}]-[b]] ; $v → 1 ;", "# group 1: rules 1-2\n# literal characters: 1 b\n$v = a ;\n"},
    {"$v = [x [[a-c]-[^b{ab}]]] ; $v → 1 ;", "# group 1: rules 1-2\n# literal characters: 1\n$v = [bx] ;\n"},
    // Groups are partitioned separately; filter and transform rules are excluded.
    {"[ab] → 1 ; :: [a-c] Upper ; [ab] → 2 ;",
     "# group 1: rules 1-1\n# literal characters: 1\n# group 2: rules 3-3\n# literal characters: 2\n"},
    // Variables defined in an earlier group and used in a later one, including
    // through a variable that is not a set.
    {"$v = [a-d] ; $w = [cd] ; $s = $v+ x ; :: NFD ; $s → 1 ; :: Null ; [b-e] → 2 ;",
     "# group 1: rules 1-3\n# group 2: rules 5-5\n# literal characters: 1 x\n$v = [a-d] ;\n"
     "# group 3: rules 7-7\n# literal characters: 2\n"},
};

static const EliminationTestCase exclusiveTestCases[] = {
    // Divided variables are replaced by the unions of their classes.
    {"$A = [a-d] ; $B = [c-f] ; $A $B → x ;",
     "$A = [a-d] ;\n$B = [c-f] ;\n$A_1 = [ab] ;\n$A_2 = [cd] ;\n$B_1 = [ef] ;\n[$A_1$A_2] [$A_2$B_1] → x ;\n"},
    // Variables that are exactly one class, and inline sets that are not divided, remain.
    {"$v = [a-e] ; $w = [xy] ; $v $w → 1 ; [cd] → 2 ; [pq] → 3 ;",
     "$v = [a-e] ;\n$w = [xy] ;\n$v_1 = [abe] ;\n[$v_1 cd] $w → 1 ;\n[cd] → 2 ;\n[pq] → 3 ;\n"},
    // Literal characters are classes; strings and the text boundary are retained.
    {"$v = [{ch}a-c] ; $v → x ; [a-d$] { y → z ;",
     "$v = [{ch}a-c] ;\n$v_1 = [ab] ;\n$set_1 = d ;\n[$v_1{ch}c] → x ;\n[$v_1$set_1 c$] { y → z ;\n"},
    // Variables that are not sets are copied with their sets rewritten.
    {"$v = [a-d] ; $s = $v+ x ; $s → 1 ; [bc] → 2 ;",
     "$v = [a-d] ;\n$s = $v+ x ;\n$v_1 = [ad] ;\n$s_g1 = [$v_1 bc]+ x ;\n$s_g1 → 1 ;\n[bc] → 2 ;\n"},
    // Groups are rewritten separately; captures and references are retained.
    {"$v = [a-d] ; ($v) b → $1 ; :: Null ; $v → 2 ;",
     "$v = [a-d] ;\n$v_1 = [acd] ;\n([$v_1 b]) b → $1 ;\n:: Null ;\n$v → 2 ;\n"},
};

static const EliminationTestCase disambiguationTestCases[] = {
    // The Han-Latin case: an optional item then a required item.
    {"a } \\u0020? b → x ; [ac] → y ;",
     "a } \\u0020? b → x ;\nc → y ;\na } [^\\u0020b] → y ;\na } \\u0020 [^b] → y ;\n"},
    // A longer key: the longest match idiom.
    {"ab → x ; a → y ;", "ab → x ;\na } [^b] → y ;\n"},
    {"abc → x ; a → y ;", "abc → x ;\na } [^b] → y ;\na } b [^c] → y ;\n"},
    // Before contexts.
    {"b { a → x ; [ac] → y ;", "b { a → x ;\nc → y ;\n[^b] { a → y ;\n"},
    {"c b? { a → x ; a → y ;", "c b? { a → x ;\n[^bc] { a → y ;\n[^c] b { a → y ;\n"},
    // A rule without context masks its key.
    {"a → x ; [ab] → y ;", "a → x ;\nb → y ;\n"},
    // Several earlier rules with distinct keys.
    {"a } b → x ; c } d → z ; [ac] → y ;", "a } b → x ;\nc } d → z ;\na } [^b] → y ;\nc } [^d] → y ;\n"},
    // Sets and variables.
    {"$v = [bc] ; a } $v → x ; [ae] → y ;", "$v = [bc] ;\na } $v → x ;\ne → y ;\na } [^$v] → y ;\n"},
    // Earlier rules with items on both sides; not handled: optional items
    // overlapping following items.
    {"c { a } b → x ; a → y ;", "c { a } b → x ;\na } [^b] → y ;\n[^c] { a } b → y ;\n"},
    {"c { a } b → x ; a } b → y ;", "c { a } b → x ;\n[^c] { a } b → y ;\n"},
    {"c { a } b → x ; ab → z ; a → y ;", "c { a } b → x ;\n[^c] { ab → z ;\na } [^b] → y ;\n"},
    // Earlier rules with shared keys are explored together.
    {"a } b → x ; a } c → z ; a → y ;", "a } b → x ;\na } c → z ;\na } [^bc] → y ;\n"},
    {"ab → x ; ac → z ; a → y ;", "ab → x ;\nac → z ;\na } [^bc] → y ;\n"},
    // Later rules with longer keys.
    {"abc → x ; ab → y ;", "abc → x ;\nab } [^c] → y ;\n"},
    {"abcd → x ; ab → y ;", "abcd → x ;\nab } [^c] → y ;\nab } c [^d] → y ;\n"},
    // Segments of earlier rules are disregarded.
    {"(a) } b → $1 x ; a → y ;", "(a) } b → $1 x ;\na } [^b] → y ;\n"},
    // Earlier rules on both sides of the position.
    {"a } b → x ; c { a → z ; a → y ;", "a } b → x ;\nc { a } [^b] → z ;\n[^c] { a } [^b] → y ;\n"},
    // Later rules with contexts: the pieces are within the contexts of L.
    {"ab → x ; a } [bc] → y ;", "ab → x ;\na } c → y ;\n"},
    {"b { a → x ; [bc] { a → y ;", "b { a → x ;\nc { a → y ;\n"},
    {"a } b → x ; c { a → y ;", "a } b → x ;\nc { a } [^b] → y ;\n"},
    {"b { a → x ; d { a } e → y ;", "b { a → x ;\nd { a } e → y ;\n"},
    {"a } b → x ; a } b c → y ;", "a } b → x ;\n"},
    {"a } b c → x ; a } b → y ;", "a } bc → x ;\na } b [^c] → y ;\n"},
    // Sets with strings or the text boundary in L are split into their alternatives.
    {"ch → x ; [{ch}c] → y ;", "ch → x ;\nc } [^h] → y ;\n"},
    {"c → x ; [{ch}{qu}ckq] → k ;", "c → x ;\nqu → k ;\nk → k ;\nq } [^u] → k ;\n"},
    {"a { b → x ; [a$] { b → y ;", "a { b → x ;\n[$] { b → y ;\n"},
    {"a } b → x ; a } [b$] → y ;", "a } b → x ;\na } [$] → y ;\n"},
    // Insertion rules (empty texts to replace), earlier and later.
    {"a { } b → x ; b → y ;", "a { } b → x ;\n[^a] { b → y ;\n"},
    {"} b → x ; b → y ;", "} b → x ;\n"},
    {"a? { } b → x ; bc → y ;", "a? { } b → x ;\n"},
    {"ab → x ; a { } b → y ;", "ab → x ;\na { } b → y ;\n"},
    {"a } c → x ; { } b → y ;", "a } c → x ;\n} b → y ;\n"},
    {"b → x ; a { } → y ;", "b → x ;\na { } [^b] → y ;\n"},
    // ^ at the start of the text to replace of E is a condition preceding it.
    {"^ k → g ; k → y ;", "^ k → g ;\n[:any:] { k → y ;\n"},
    // The text boundary as an item of L.
    {"a } b → x ; ^ a → y ;", "a } b → x ;\n^ { a } [^b] → y ;\n"},
    {"a } [b$] → x ; a } $ → y ;", "a } [b$] → x ;\n"},
    // Repetitions in L: each item is replaced by the classes it matches.
    {"ab → x ; a+ → y ;", "ab → x ;\naa a* → y ;\na } [^ab] → y ;\n"},
    {"ab → x ; a c? → y ;", "ab → x ;\nac → y ;\na } [^bc] → y ;\n"},
    {"b { a → x ; c* { a → y ;", "b { a → x ;\nc* c { a → y ;\n[^bc] { a → y ;\n"},
    {"ab → x ; (a+) → $1 ;", "ab → x ;\n(aa a*) → $1 ;\n(a) } [^ab] → $1 ;\n"},
    {"ab → x ; a+ a → y ;", "ab → x ;\na+ a → y ;\n"},
    // A later rule matched possessively: [ab]? b matches only ab and bb.
    {"bc → x ; [ab]? b → y ;", "bc → x ;\nab → y ;\nbb → y ;\n"},
    // Segments in the key of L are retained, with references to them.
    {"ab → x ; (a) → $1 y ;", "ab → x ;\n(a) } [^b] → $1 y ;\n"},
    {"ab → x ; ([ac]) → z $1 ;", "ab → x ;\n(c) → z $1 ;\n(a) } [^b] → z $1 ;\n"},
    {"$v = xy ; xyz → z ; ($v) → w $1 ;", "$v = xy ;\nxyz → z ;\n(xy) } [^z] → w $1 ;\n"},
    {"abc → x ; (a) (b) → &Any-Hex($2) $1 ;", "abc → x ;\n(a) (b) } [^c] → &Any-Hex($2) $1 ;\n"},
    // A later rule masked by its earlier rules is removed.
    {"a → x ; a } b → z ; a → y ;", "a → x ;\n"},
    {"a } [bc]? c → x ; a → y ;", "a } [bc]? c → x ;\na } [^bc] → y ;\na } [bc] [^c] → y ;\n"},
    // Groups are independent.
    {"ab → x ; :: Null ; a → y ;", "ab → x ;\n:: Null ;\na → y ;\n"},
    // The text boundary: [$] and $ in contexts.
    {"a } [b$] → x ; a → y ;", "a } [b$] → x ;\na } [^b$] → y ;\n"},
    {"a } $ → x ; a → y ;", "a } $ → x ;\na } [:any:] → y ;\n"},
    {"[b$] { a → x ; a → y ;", "[b$] { a → x ;\n[^b$] { a → y ;\n"},
    {"a } b [$] → x ; a → y ;", "a } b [$] → x ;\na } [^b] → y ;\na } b [:any:] → y ;\n"},
    // Strings in sets.
    {"a } [{bc}d] → x ; a → y ;", "a } [{bc}d] → x ;\na } [^bd] → y ;\na } b [^c] → y ;\n"},
    // Repetitions.
    {"a } b* c → x ; a → y ;", "a } b* c → x ;\na } b* [^bc] → y ;\n"},
    {"a } b+ c → x ; a → y ;", "a } b+ c → x ;\na } [^b] → y ;\na } b b* [^bc] → y ;\n"},
    {"ab*c → x ; a → y ;", "a b* c → x ;\na } b* [^bc] → y ;\n"},
    {"c* d { a → x ; a → y ;", "c* d { a → x ;\n[^d] { a → y ;\n"},
    // Variables that are not sets are expanded, in the key of L as well.
    {"$h = h ; $u = u ; $e = ; $h $u → x ; $h $e → y ;",
     "$h = h ;\n$u = u ;\n$e = ;\n$h $u → x ;\n$h } [^$u] → y ;\n"},
    {"$s = hu ; $s → x ; h → y ;", "$s = hu ;\n$s → x ;\nh } [^u] → y ;\n"},
    {"$c = cd ; $c { a → x ; a → y ;", "$c = cd ;\n$c { a → x ;\n[^d] { a → y ;\n[^c] d { a → y ;\n"},
    // Not handled: repetitions through several classes, possessive differences.
    {"a } [{bc}{de}]* f → x ; a → y ;", "a } [{bc}{de}]* f → x ;\na → y ;\n"},
    {"a } b* b → x ; a → y ;", "a } b* b → x ;\na } b* [^b] → y ;\n"},
    {"a } [{b}{bc}] → x ; a → y ;", "a } [{bc}b] → x ;\na } [^b] → y ;\n"},
    {"a } [{bc}b] c → x ; a → y ;", "a } [{bc}b] c → x ;\na } [^b] → y ;\na } b [^c] → y ;\na } bc [^c] → y ;\n"},
    {"[{ab}ac] d? → x ; c → y ;", "[{ab}ac] d? → x ;\n"},
    {"yw } [{m̥}bm]* [$] → ɨu ; yw → əu ; y → ə ;", "yw } [{m̥}bm]* [$] → ɨu ;\nyw } [{m̥}bm]* [^bm$] → əu ;\ny } [^w] → ə ;\n"},
    {"b a { b → y ; ([a-c] a) { b → $1 ;", "ba { b → y ;\n([ac] a) { b → $1 ;\n"},
    {"a b { c → y ; (a+ [bd]) { c → $1 ;", "ab { c → y ;\n(a+ d) { c → $1 ;\n"},
    {"b } c → y ; ([a-c] (a)) { b → $1 $2 ;", "b } c → y ;\n([a-c] (a)) { b } [^c] → $1 $2 ;\n"},
    {"u → q ; [{o̞}ou] ː? → w ;", "u → q ;\no̞ ː? → w ;\noː → w ;\no } [^ː̞] → w ;\n"},
    {"c → q ; [{ab}ac] b → z ;", "c → q ;\nabb → z ;\n"},
    {"c → q ; [{ab}{abd}ac] b → z ;", "c → q ;\nabdb → z ;\nabb → z ;\n"},
    {"c e { d → q ; [by] [{ba}ca] e { d → z ;", "ce { d → q ;\n[by] bae { d → z ;\nyae { d → z ;\n"},
    {"a } [^b]+ → x ; a → y ;", "a } [^b]+ → x ;\na } [^[^b$]$] → y ;\n"},
    {"I → y ; I } [^[:ccc=Above:]]* [:ccc=Above:] → x ;", "I → y ;\n"},
    {"a ([bc])+ → x ; a → y ;", "a ([bc])+ → x ;\na } [^bc] → y ;\n"},
    {"a b → y ; a ([bc])+ → x ;", "ab → y ;\nac [bc]* → x ;\n"},
    {"a { . → y ; d [^b]* { c → ;", "a { . → y ;\nd [^b]* [^ab$] { c → ;\n"},
    {"([^0-9]) 0 $ → $1 o ; ([a-z]) 0 ([^0-9]) → $1 o $2 ;", "([^0-9$]) 0 $ → $1 o ;\n([a-z]) 0 ([^0-9$]) → $1 o $2 ;\n"},
    {"^ x+ → ; x+ $ → ;", "^ x+ → ;\n[:any:] { x x* } $ → ;\n"},
    {"a 0 → y ; ([a-z]) 0 ($) → $1 o $2 ;", "a0 → y ;\n([b-z]) 0 () } $ → $1 o $2 ;\n"},
    {"$c = [{m̥}bmw] ; yw } $c* [$] → u ; yw → o ;", "$c = [{m̥}bmw] ;\nyw } $c* [$] → u ;\nyw } $c* [^bmw$] → o ;\n"},
    {"$c = [{m̥}bmw] ; y } $c* [$] → i ; y → e ;", "$c = [{m̥}bmw] ;\ny } $c* [$] → i ;\ny } $c* [^bmw$] → e ;\n"},
    {"$c = [{m̥}bmw] ; yw → əu ; y } $c* [$] → ɨ ;", "$c = [{m̥}bmw] ;\nyw → əu ;\ny } [{m̥}bm] $c* [$] → ɨ ;\ny } [$] → ɨ ;\n"},
    {"$c = [{m̥}bm] ; a → y ; [$] $c* { a → x ;", "$c = [{m̥}bm] ;\na → y ;\n"},
    {"a } [{bc}{bcd}] e → x ; a → y ;", "a } [{bc}{bcd}] e → x ;\na } [^b] → y ;\na } b [^c] → y ;\na } bc [^de] → y ;\na } bcd [^e] → y ;\n"},
    // Deletion closure: the characters deleted by a rule are added to the
    // repeated set preceding it in its before context (el-Upper).
    {"x [cd]* { [ab] → ;", "x [a-d]* { [ab] → ;\n"},
    {"y [cd]* { [ab] → ; [ef] → g ;", "y [a-d]* { [ab] → ;\n[ef] → g ;\n"},
    // The item before the repeated set may overlap the set, but not the deleted characters.
    {"[xc] [cd]* { [ab] → ;", "[cx] [a-d]* { [ab] → ;\n"},
    {"x [^ab]* { [ab] → ;", "x [[^ab$]ab$]* { [ab] → ;\n"},
    // Not applied: another rule produces a deleted character, an after context,
    // an item before the repeated set that includes a deleted character.
    {"x [cd]* { [ab] → ; e → a ;", "x [cd]* { [ab] → ;\ne → a ;\n"},
    {"x [cd]* { [ab] } y → ;", "x [cd]* { [ab] } y → ;\n"},
    {"[xa] [cd]* { [ab] → ;", "[ax] [cd]* { [ab] → ;\n"},
};

struct DirectionTestCase {
    const char * input;
    const char * forward;
    const char * backward;
};

static const DirectionTestCase directionTestCases[] = {
    // The Inverse Summary example of UTS #35.
    {":: [:Uppercase Letter:] ; :: latin-greek ; :: greek-japanese ; x ↔ y ; z → w ; r ← m ;"
     " :: upper; a → b ; c ↔ d ; :: any-publishing ; :: ([:Number:]) ;",
     ":: [:uppercaseletter:] ;\n:: latin-greek ;\n:: greek-japanese ;\nx → y ;\nz → w ;\n"
     ":: upper ;\na → b ;\nc → d ;\n:: any-publishing ;\n",
     ":: [:number:] ;\n:: publishing-any ;\nd → c ;\n:: Lower ;\ny → x ;\nm → r ;\n"
     ":: japanese-greek ;\n:: greek-latin ;\n"},
    // Contexts and cursors are ignored on the sides where they do not belong.
    {"a { b | c } d ↔ e { f | g } h ;", "a { bc } d → f | g ;\n", "e { fg } h → b | c ;\n"},
    {"x → Ab@| ; |@ab ← [a-z] { y ;", "x → Ab @| ;\n", "[a-z] { y → |@ ab ;\n"},
    // Segments and references.
    {"$1 ← (x) ; (y) → &Any-Hex($1) ;", "(y) → &Any-Hex($1) ;\n", "(x) → $1 ;\n"},
    // Explicit inverses and filters of transform rules.
    {":: NFD (NFC) ; :: [a-z] Upper () ; :: ([A-Z] Lower) ;",
     ":: NFD ;\n:: [a-z] Upper ;\n", ":: [A-Z] Lower ;\n:: NFC ;\n"},
    // Transform rules not applying in a direction still separate groups.
    {"a ↔ b ; :: X () ; c ↔ d ; :: (Y) ; e ↔ f ;",
     "a → b ;\n:: X ;\nc → d ;\n:: Null ;\ne → f ;\n",
     "f → e ;\n:: Y ;\nd → c ;\n:: Null ;\nb → a ;\n"},
    {"a → b ; :: (Lower) ; c → d ;", "a → b ;\n:: Null ;\nc → d ;\n", ":: Lower ;\n"},
    // Only the variables used in each direction are retained, including
    // variables used in the definitions of used variables.
    {"$a = x ; $b = [$a y] ; $c = z ; $u = u ; $b → q ; r ← $c ;",
     "$a = x ;\n$b = [$a y] ;\n$b → q ;\n", "$c = z ;\n$c → r ;\n"},
    {"$t = [a-z] ; :: [$t] Upper () ; $n = n ; n ← $n ;",
     "$t = [a-z] ;\n:: [$t] Upper ;\n", "$n = n ;\n$n → n ;\n"},
    {"$h = h ; $g = [:L:] ; (x) → &Any-Hex($1 $h) ; $g { y ← z ;",
     "$h = h ;\n(x) → &Any-Hex($1 $h) ;\n", "z → y ;\n"},
    // Variable definitions precede the reversed rules.
    {"$v = [ab] ; $v ↔ x ; $w = y ; :: Null ; $w ↔ z ; :: ([:L:]) ;",
     "$v = [ab] ;\n$v → x ;\n$w = y ;\n:: Null ;\n$w → z ;\n",
     ":: [:l:] ;\n$v = [ab] ;\n$w = y ;\nz → $w ;\n:: Null ;\nx → $v ;\n"},
};

static bool checkOutput(const char * label, const char * input, const std::string & actual, const char * expected, bool exact = true) {
    bool ok = actual == expected;
    std::string reprinted;
    if (ok) {
        ok = reparses(actual, exact, reprinted);
    }
    if (!ok) {
        std::cerr << "FAIL (" << label << "): " << input << "\n  expected: " << expected
                  << "  actual:   " << actual << (reprinted.empty() ? "" : "  reprinted: " + reprinted);
    }
    return ok;
}

//
// Classification of the after contexts of conversion rules by their support
// in the regular expression engine, as lookaheads (?=after) prepared as for
// icgrep (property resolution and the RE passes, including the lookahead
// standardizations) and then compiled as the LookAheadNamer would.
//

// Replace variables by their definitions (function calls are kept).
class InlineVariables final : public re::RE_Transformer {
public:
    InlineVariables() : RE_Transformer("InlineVariables") {}
protected:
    re::RE * transformName(re::Name * n) override {
        if (isFunctionCall(n) || (n->getDefinition() == nullptr)) return n;
        return transform(n->getDefinition());
    }
};

static void collectLookaheads(re::RE * r, std::vector<re::Assertion *> & found) {
    using namespace re;
    if (Assertion * a = llvm::dyn_cast<Assertion>(r)) {
        if (a->getKind() == Assertion::Kind::LookAhead) found.push_back(a);
    } else if (Seq * s = llvm::dyn_cast<Seq>(r)) {
        for (RE * e : *s) collectLookaheads(e, found);
    } else if (Alt * alt = llvm::dyn_cast<Alt>(r)) {
        for (RE * e : *alt) collectLookaheads(e, found);
    } else if (Rep * rep = llvm::dyn_cast<Rep>(r)) {
        collectLookaheads(rep->getRE(), found);
    } else if (Capture * c = llvm::dyn_cast<Capture>(r)) {
        collectLookaheads(c->getCapturedRE(), found);
    } else if (Group * g = llvm::dyn_cast<Group>(r)) {
        collectLookaheads(g->getRE(), found);
    }
}

static bool containsKind(re::RE * r, bool (*pred)(re::RE *)) {
    using namespace re;
    if (pred(r)) return true;
    if (Seq * s = llvm::dyn_cast<Seq>(r)) {
        for (RE * e : *s) if (containsKind(e, pred)) return true;
    } else if (Alt * alt = llvm::dyn_cast<Alt>(r)) {
        for (RE * e : *alt) if (containsKind(e, pred)) return true;
    } else if (Rep * rep = llvm::dyn_cast<Rep>(r)) {
        return containsKind(rep->getRE(), pred);
    } else if (Capture * c = llvm::dyn_cast<Capture>(r)) {
        return containsKind(c->getCapturedRE(), pred);
    } else if (Assertion * a = llvm::dyn_cast<Assertion>(r)) {
        return containsKind(a->getAsserted(), pred);
    } else if (Group * g = llvm::dyn_cast<Group>(r)) {
        return containsKind(g->getRE(), pred);
    }
    return false;
}

static void flattenBody(re::RE * r, std::vector<re::RE *> & elems) {
    using namespace re;
    if (Alt * alt = llvm::dyn_cast<Alt>(r)) {
        if (alt->size() == 1) { flattenBody(alt->front(), elems); return; }
    } else if (Seq * s = llvm::dyn_cast<Seq>(r)) {
        for (RE * e : *s) flattenBody(e, elems);
        return;
    }
    elems.push_back(r);
}

// The class of a lookahead body: "+..." supported, "b..." unsupported with a
// known limitation, "c..." unsupported, other.
static std::string classifyLookaheadBody(re::RE * body) {
    using namespace re;
    const auto range = getLengthRange(body, &cc::Unicode);
    if (range.second == 0) return "+zero-width";
    if (range.first == range.second) return range.first == 1 ? "+one character" : "+fixed length";
    if (hasUniquePrefix(body)) return "+unique prefix";
    std::vector<LookaheadSegment> segments;
    if (parseLookaheadChain(body, &cc::Unicode, segments)) return "+lookahead chain";
    if (containsKind(body, [](RE * e) { return llvm::isa<Reference>(e); })) return "creference";
    if (containsKind(body, [](RE * e) { return llvm::isa<Assertion>(e); })) return "cnested lookaround";
    if (containsKind(body, [](RE * e) { return llvm::isa<Start>(e); })) return "ctext start";
    if (containsKind(body, [](RE * e) { return llvm::isa<Capture>(e); })) return "bcapture";
    std::vector<RE *> elems;
    flattenBody(body, elems);
    bool nonClassStar = false, variableItem = false;
    for (RE * e : elems) {
        const auto r = getLengthRange(e, &cc::Unicode);
        if (const Rep * rep = llvm::dyn_cast<Rep>(e)) {
            if (rep->getUB() == Rep::UNBOUNDED_REP) {
                if (resolveCharClass(rep->getRE()) == nullptr) nonClassStar = true;
                continue;
            }
        }
        if (r.first != r.second) variableItem = true;
    }
    if (nonClassStar) return "bstar of a non-class";
    if (llvm::isa<End>(elems.back())) return "crun of a class to the end of the text";
    if (variableItem) return "bvariable-length item (bounded repetition or alternation)";
    if (llvm::isa<Rep>(elems.back())) return "cending with a star";
    return "boverlapping star class";
}

struct AfterContextCounts {
    std::map<std::string, unsigned> rules;                  // by class
    std::map<std::string, std::map<std::string, std::string>> examples;   // class -> after context -> file
};

static void classifyAfterContexts(const std::vector<std::string> & tRules, const std::string & label, AfterContextCounts & counts) {
    for (const Extract e : {Extract::Forward, Extract::Backward}) {
        std::vector<Rule *> rules = DisambiguateOrder(extract(parseTransformRules(tRules), e));
        for (Rule * r : rules) {
            ConversionRule * const cr = llvm::dyn_cast<ConversionRule>(r);
            if ((cr == nullptr) || !cr->getSourceSide(Direction::Forward)->hasAfterContext()) continue;
            re::RE * const after = cr->getSourceSide(Direction::Forward)->getAfterContext();
            re::RE * inlined = InlineVariables().transformRE(engineContext(after, true));
            re::RE * la = re::makeAssertion(inlined, re::Assertion::Kind::LookAhead, re::Assertion::Sense::Positive);
            la = re::resolveModesAndExternalSymbols(la);
            la = re::regular_expression_passes(la);
            std::vector<re::Assertion *> lookaheads;
            collectLookaheads(la, lookaheads);
            // The class of the context is the least supported class of its lookaheads.
            auto rank = [](const std::string & c) -> int {
                static const std::vector<std::string> supported{"+always or never holds", "+zero-width",
                    "+one character", "+fixed length", "+unique prefix", "+lookahead chain"};
                for (unsigned i = 0; i < supported.size(); ++i) if (c == supported[i]) return i;
                return (c[0] == 'b') ? 10 : 20;
            };
            std::string cls = "+always or never holds";
            std::string body;
            for (re::Assertion * a : lookaheads) {
                const std::string c = classifyLookaheadBody(a->getAsserted());
                if (rank(c) > rank(cls)) {
                    cls = c;
                    body = Printer_RE::PrintRE(a->getAsserted());
                }
            }
            if ((cls[0] != '+') && getenv("SHOW_BODIES")) {
                std::cerr << cls << "\t" << label << "\t" << printPattern(after) << "\n    " << body << "\n";
            }
            const std::string dir = (e == Extract::Forward) ? "forward" : "backward";
            counts.rules[dir + " " + cls]++;
            counts.examples[cls].emplace(printPattern(after), label);
        }
    }
}

//
// Classification of conversion rules (forward and backward, as extracted
// forward rules) by the length of the text to replace, the number of
// captures, the order of the references to the captures in the result, and
// the revisiting status of the result (its cursor).
//

// Variables inlined, with the text boundary marker as the empty string (it
// matches no character).
class InlineVariablesAndBoundary final : public re::RE_Transformer {
public:
    InlineVariablesAndBoundary() : RE_Transformer("InlineVariablesAndBoundary") {}
protected:
    re::RE * transformName(re::Name * n) override {
        if (isTextBoundary(n)) return re::makeSeq();
        if (isFunctionCall(n) || (n->getDefinition() == nullptr)) return n;
        return transform(n->getDefinition());
    }
    // Empty sets match nothing: [$] is Alt{CC{}, End}, of length 0.
    re::RE * transformAlt(re::Alt * alt) override {
        std::vector<re::RE *> elems;
        for (re::RE * e : *alt) {
            re::RE * const e1 = transform(e);
            const re::CC * const cc = llvm::dyn_cast<re::CC>(e1);
            if ((cc == nullptr) || !cc->empty()) elems.push_back(e1);
        }
        return re::makeAlt(elems.begin(), elems.end());
    }
};

static std::string classifyTextLength(re::RE * text) {
    const auto range = re::getLengthRange(InlineVariablesAndBoundary().transformRE(text), &cc::Unicode);
    if (range.first == range.second) {
        if (range.first <= 2) return std::to_string(range.first) + (range.first == 0 ? " (insertion)" : "");
        return "fixed >2";
    }
    return range.second == INT_MAX ? "variable (unbounded)" : "variable (bounded)";
}

static void collectCaptures(re::RE * r, std::vector<re::Capture *> & found) {
    using namespace re;
    if (r == nullptr) return;
    if (Capture * c = llvm::dyn_cast<Capture>(r)) {
        found.push_back(c);
        collectCaptures(c->getCapturedRE(), found);
    } else if (Seq * s = llvm::dyn_cast<Seq>(r)) {
        for (RE * e : *s) collectCaptures(e, found);
    } else if (Alt * alt = llvm::dyn_cast<Alt>(r)) {
        for (RE * e : *alt) collectCaptures(e, found);
    } else if (Rep * rep = llvm::dyn_cast<Rep>(r)) {
        collectCaptures(rep->getRE(), found);
    } else if (Group * g = llvm::dyn_cast<Group>(r)) {
        collectCaptures(g->getRE(), found);
    } else if (Assertion * a = llvm::dyn_cast<Assertion>(r)) {
        collectCaptures(a->getAsserted(), found);
    }
}

// The references of a result in order, noting those within function calls.
static void collectReferences(re::RE * r, std::vector<re::Reference *> & found, bool & inFunction, bool withinCall = false) {
    using namespace re;
    if (Reference * ref = llvm::dyn_cast<Reference>(r)) {
        found.push_back(ref);
        inFunction |= withinCall;
    } else if (Seq * s = llvm::dyn_cast<Seq>(r)) {
        for (RE * e : *s) collectReferences(e, found, inFunction, withinCall);
    } else if (Alt * alt = llvm::dyn_cast<Alt>(r)) {
        for (RE * e : *alt) collectReferences(e, found, inFunction, withinCall);
    } else if (Name * n = llvm::dyn_cast<Name>(r)) {
        if (isFunctionCall(n) && n->getDefinition()) collectReferences(n->getDefinition(), found, inFunction, true);
    }
}

static std::string classifyCaptureCount(size_t n) {
    return n >= 3 ? "3+" : std::to_string(n);
}

static std::string classifyCaptureOrder(const std::vector<re::Capture *> & captures, re::RE * result) {
    if (captures.empty()) return "no captures";
    std::vector<re::Reference *> refs;
    bool inFunction = false;
    collectReferences(result, refs, inFunction);
    if (refs.empty()) return "unreferenced";
    std::vector<unsigned> order;
    for (re::Reference * r : refs) order.push_back(std::stoul(r->getName()));
    bool increasing = true;
    for (size_t i = 1; i < order.size(); i++) increasing &= order[i - 1] < order[i];
    std::vector<unsigned> distinct(order);
    std::sort(distinct.begin(), distinct.end());
    const bool repeated = std::adjacent_find(distinct.begin(), distinct.end()) != distinct.end();
    distinct.erase(std::unique(distinct.begin(), distinct.end()), distinct.end());
    std::string c = repeated ? "repeated" : (increasing ? "in order" : "reordered");
    if (distinct.size() < captures.size()) c += ", partial";
    if (inFunction) c += ", in function call";
    return c;
}

static std::string classifyRevisit(const RuleSide * result) {
    // A part of one item is that item, not a Seq.
    const bool revisit = !re::isEmptySeq(result->getResultToRevisit());
    const bool completed = !re::isEmptySeq(result->getCompletedResult());
    const int offset = result->getCursorOffset();
    if (!result->hasCursor() || (offset == 0 && !revisit)) return "none";
    if (offset < 0) return "back up before result (|@)";
    if (offset > 0) return "skip past result (@|)";
    return completed ? "revisit part of result" : "revisit entire result";
}

// Fixed text: characters, or variables defined as fixed text.
static bool isFixedText(re::RE * r) {
    using namespace re;
    if (CC * cc = llvm::dyn_cast<CC>(r)) return cc->count() == 1;
    if (Seq * seq = llvm::dyn_cast<Seq>(r)) {
        for (RE * e : *seq) if (!isFixedText(e)) return false;
        return true;
    }
    if (Alt * alt = llvm::dyn_cast<Alt>(r)) return alt->size() == 1 && isFixedText(alt->front());
    if (Name * n = llvm::dyn_cast<Name>(r)) {
        return !isFunctionCall(n) && n->getDefinition() && isFixedText(n->getDefinition());
    }
    return false;
}

static void flattenItems(re::RE * r, std::vector<re::RE *> & items) {
    if (re::Seq * seq = llvm::dyn_cast<re::Seq>(r)) {
        for (re::RE * e : *seq) flattenItems(e, items);
    } else {
        items.push_back(r);
    }
}

// A simple insertion rule: the text to replace is a capture, and the result
// (without text to revisit) is fixed text, the reference to the capture, and
// fixed text, e.g. ($v) → $1 x ;  inserts x after the text.  Returns the kind
// of insertion (before, after, before and after, or none: a copy), or an
// empty string if the rule is not a simple insertion rule.
static std::string classifyInsertion(const ConversionRule * cr, re::RE ** captured = nullptr) {
    using namespace re;
    const RuleSide * const source = cr->getSourceSide(Direction::Forward);
    const RuleSide * const result = cr->getResultSide(Direction::Forward);
    std::vector<RE *> text;
    flattenItems(source->getText(), text);
    Capture * const capture = (text.size() == 1) ? llvm::dyn_cast<Capture>(text[0]) : nullptr;
    if (capture == nullptr || classifyRevisit(result) != "none") return "";
    std::vector<RE *> items;
    flattenItems(result->getText(), items);
    size_t refIndex = items.size();
    for (size_t i = 0; i < items.size(); i++) {
        if (Reference * ref = llvm::dyn_cast<Reference>(items[i])) {
            if (refIndex != items.size() || ref->getName() != capture->getName()) return "";
            refIndex = i;
        } else if (!isFixedText(items[i])) {
            return "";
        }
    }
    if (refIndex == items.size()) return "";
    if (captured) *captured = capture->getCapturedRE();
    const bool before = refIndex > 0;
    const bool after = refIndex + 1 < items.size();
    if (before && after) return "insert before and after";
    if (before) return "insert before";
    if (after) return "insert after";
    return "copy (no insertion)";
}

// The SingleCaptureDoubleReplacement pattern A (B) C → D $1 E: a text to
// replace with one capture, between
// fixed-length texts A and C (possibly empty), and a result of fixed text D,
// the reference to the capture and fixed text E.  Returns an empty string if
// the rule does not have this form, and otherwise its class: the length of B,
// whether A and C are strings (or have sets), and whether the result has
// text to revisit.
static std::string classifySingleCaptureDoubleReplacement(const ConversionRule * cr) {
    using namespace re;
    const RuleSide * const source = cr->getSourceSide(Direction::Forward);
    const RuleSide * const result = cr->getResultSide(Direction::Forward);
    std::vector<RE *> text;
    flattenItems(source->getText(), text);
    size_t at = text.size();
    for (size_t i = 0; i < text.size(); i++) {
        if (llvm::isa<Capture>(text[i])) {
            if (at != text.size()) return "";
            at = i;
        }
    }
    if (at == text.size()) return "";
    Capture * const capture = llvm::cast<Capture>(text[at]);
    std::vector<Capture *> captures;
    collectCaptures(source->getText(), captures);
    if (captures.size() != 1) return "";
    bool literal = true;
    for (size_t i = 0; i < text.size(); i++) {
        if (i == at) continue;
        const std::string length = classifyTextLength(text[i]);
        if (length.compare(0, 8, "variable") == 0) return "";
        literal &= isFixedText(text[i]);
    }
    std::vector<RE *> items;
    flattenItems(result->getText(), items);
    bool referenced = false;
    for (RE * item : items) {
        if (Reference * ref = llvm::dyn_cast<Reference>(item)) {
            if (referenced || ref->getName() != capture->getName()) return "";
            referenced = true;
        } else if (!isFixedText(item)) {
            return "";
        }
    }
    if (!referenced) return "";
    std::string b = classifyTextLength(capture->getCapturedRE());
    if (b.compare(0, 8, "variable") != 0) b = "fixed";
    return "B " + b + " | A, C " + (literal ? "strings" : "with sets") + " | " + classifyRevisit(result);
}

// The MultipleCaptureMultipleReplacement pattern, generalizing
// SingleCaptureDoubleReplacement: a text to replace
//      T0 (B1) T1 (B2) ... (Bk) Tk
// with k >= 1 captures, of any patterns Bi, and fixed-length texts Ti
// (possibly empty), and a result
//      R0 $1 R1 $2 ... $k Rk
// of fixed texts Ri and a reference to each capture, in the order of the
// captures.  Returns an empty string if the rule does not have this form, and
// otherwise its class: the number of captures, whether their patterns all have
// fixed lengths, and whether the result has text to revisit.
static std::string classifyMultipleCaptureMultipleReplacement(const ConversionRule * cr) {
    using namespace re;
    const RuleSide * const source = cr->getSourceSide(Direction::Forward);
    const RuleSide * const result = cr->getResultSide(Direction::Forward);
    std::vector<RE *> text;
    flattenItems(source->getText(), text);
    std::vector<Capture *> captures;
    bool fixedCaptures = true;
    for (RE * item : text) {
        if (Capture * c = llvm::dyn_cast<Capture>(item)) {
            std::vector<Capture *> nested;
            collectCaptures(c->getCapturedRE(), nested);
            if (!nested.empty()) return "";
            captures.push_back(c);
            fixedCaptures &= classifyTextLength(c->getCapturedRE()).compare(0, 8, "variable") != 0;
        } else {
            std::vector<Capture *> nested;
            collectCaptures(item, nested);
            if (!nested.empty()) return "";
            if (classifyTextLength(item).compare(0, 8, "variable") == 0) return "";
        }
    }
    if (captures.empty()) return "";
    std::vector<RE *> items;
    flattenItems(result->getText(), items);
    size_t next = 0;
    for (RE * item : items) {
        if (Reference * ref = llvm::dyn_cast<Reference>(item)) {
            if (next == captures.size() || ref->getName() != captures[next]->getName()) return "";
            next++;
        } else if (!isFixedText(item)) {
            return "";
        }
    }
    if (next != captures.size()) return "";
    const std::string k = captures.size() == 1 ? "1 (SingleCaptureDoubleReplacement)" : std::to_string(captures.size());
    return k + " | captures " + (fixedCaptures ? "fixed length" : "variable") + " | " + classifyRevisit(result);
}

struct RuleClassCounts {
    // dimension -> direction -> class -> count
    std::map<std::string, std::map<std::string, std::map<std::string, unsigned>>> byDimension;
    // signature -> (count, example rule, file)
    std::map<std::string, std::tuple<unsigned, std::string, std::string>> signatures;
    std::map<std::string, unsigned> patternFiles;     // the rules of the pattern A (B) C → D $1 E, by file
    std::map<std::string, unsigned> multipleFiles;    // the MultipleCaptureMultipleReplacement rules, by file
    unsigned rules = 0;
};

// The classes of a forward conversion rule: text to replace, captures,
// capture order and revisiting.
struct RuleClass {
    std::string length;
    std::string captures;
    std::string order;
    std::string revisit;
    std::string signature() const {return length + " | " + captures + " | " + order + " | " + revisit;}
};

static RuleClass classifyRule(const ConversionRule * cr) {
    const RuleSide * const source = cr->getSourceSide(Direction::Forward);
    const RuleSide * const result = cr->getResultSide(Direction::Forward);
    std::vector<re::Capture *> captures;
    collectCaptures(source->getBeforeContext(), captures);
    collectCaptures(source->getAfterContext(), captures);
    const size_t contextCaptures = captures.size();
    collectCaptures(source->getText(), captures);
    RuleClass c;
    c.length = classifyTextLength(source->getText());
    c.captures = classifyCaptureCount(captures.size());
    if (contextCaptures) c.captures += " (" + std::to_string(contextCaptures) + " in contexts)";
    c.order = classifyCaptureOrder(captures, result->getText());
    c.revisit = classifyRevisit(result);
    return c;
}

static void classifyRules(const std::vector<std::string> & tRules, const std::string & label, bool quiet, RuleClassCounts & counts) {
    const std::vector<Rule *> parsed = parseTransformRules(tRules);
    for (const Extract e : {Extract::Forward, Extract::Backward}) {
        const std::string dir = (e == Extract::Forward) ? "forward" : "backward";
        for (const Rule * r : extract(parsed, e)) {
            const ConversionRule * const cr = llvm::dyn_cast<ConversionRule>(r);
            if (cr == nullptr) continue;
            const RuleClass c = classifyRule(cr);
            counts.rules++;
            counts.byDimension["text to replace"][dir][c.length]++;
            counts.byDimension["captures"][dir][c.captures]++;
            counts.byDimension["capture order"][dir][c.order]++;
            counts.byDimension["revisiting"][dir][c.revisit]++;
            re::RE * captured = nullptr;
            const std::string insertion = classifyInsertion(cr, &captured);
            counts.byDimension["simple insertion"][dir][insertion.empty() ? "not a simple insertion rule" : insertion]++;
            const std::string multiple = classifyMultipleCaptureMultipleReplacement(cr);
            counts.byDimension["MultipleCaptureMultipleReplacement"][dir][multiple.empty() ? "other rules" : multiple]++;
            if (!multiple.empty()) {
                auto & e = counts.signatures["MultipleCaptureMultipleReplacement: " + multiple];
                if (std::get<0>(e)++ == 0) {
                    std::get<1>(e) = printRule(r);
                    std::get<2>(e) = label;
                }
                counts.multipleFiles[label]++;
            }
            const std::string pattern = classifySingleCaptureDoubleReplacement(cr);
            counts.byDimension["SingleCaptureDoubleReplacement A (B) C → D $1 E"][dir][pattern.empty() ? "other rules" : pattern]++;
            if (!pattern.empty()) {
                auto & e = counts.signatures["SingleCaptureDoubleReplacement A (B) C → D $1 E: " + pattern];
                if (std::get<0>(e)++ == 0) {
                    std::get<1>(e) = printRule(r);
                    std::get<2>(e) = label;
                }
                counts.patternFiles[label]++;
            }
            if (!insertion.empty()) {
                counts.byDimension["simple insertion: captured text"][dir][classifyTextLength(captured)]++;
            }
            const std::string sig = c.signature();
            auto & s = counts.signatures[sig];
            if (std::get<0>(s)++ == 0) {
                std::get<1>(s) = printRule(r);
                std::get<2>(s) = label;
            }
            if (!quiet) {
                toolio::stream() << label << " " << dir << "\t" << sig << (insertion.empty() ? "" : " | simple insertion: " + insertion)
                          << "\t" << printRule(r) << "\n";
            }
        }
    }
}

static const EliminationTestCase ruleClassTestCases[] = {
    {"a → x ;", "1 | 0 | no captures | none"},
    {"ab → x ;", "2 | 0 | no captures | none"},
    {"$v = abc ; $v → x ;", "fixed >2 | 0 | no captures | none"},
    {"[{ch}c] → x ;", "variable (bounded) | 0 | no captures | none"},
    {"a+ → x ;", "variable (unbounded) | 0 | no captures | none"},
    {"a { } b → x ;", "0 (insertion) | 0 | no captures | none"},
    {"a } [$] → x ;", "1 | 0 | no captures | none"},
    {"a [$] → x ;", "1 | 0 | no captures | none"},
    {"(a) (b) → $1 $2 ;", "2 | 2 | in order | none"},
    {"(a) (b) → $2 $1 ;", "2 | 2 | reordered | none"},
    {"(a) (b) → $1 $1 ;", "2 | 2 | repeated, partial | none"},
    {"(a) (b) (c) → $3 ;", "fixed >2 | 3+ | in order, partial | none"},
    {"(a) → &Any-Hex($1) ;", "1 | 1 | in order, in function call | none"},
    {"(a) { b → x ;", "1 | 1 (1 in contexts) | unreferenced | none"},
    {"a → x | y ;", "1 | 0 | no captures | revisit part of result"},
    {"a → | y ;", "1 | 0 | no captures | revisit entire result"},
    {"a → y | ;", "1 | 0 | no captures | none"},
    {"a → |@ y ;", "1 | 0 | no captures | back up before result (|@)"},
    {"a → y @| ;", "1 | 0 | no captures | skip past result (@|)"},
};

static const EliminationTestCase multipleCaptureTestCases[] = {
    {"a (b+) c → x $1 y ;", "1 (SingleCaptureDoubleReplacement) | captures variable | none"},
    {"a (b) c (d) → x $1 $2 ;", "2 | captures fixed length | none"},
    {"(b) [cd] (e+) f → $1 x $2 ;", "2 | captures variable | none"},
    {"(b) (c) → $1 x $2 | y ;", "2 | captures fixed length | revisit part of result"},
    {"(b) (c) → $2 $1 ;", ""},          // references out of order
    {"(b) (c) → $1 ;", ""},             // not every capture referenced
    {"(b) (c) → $1 $1 $2 ;", ""},       // a capture referenced twice
    {"a+ (b) → $1 ;", ""},              // variable-length text outside the captures
    {"(b) → &Any-Hex($1) ;", ""},       // a reference in a function call
    {"a → x ;", ""},
};

static const EliminationTestCase insertionClassTestCases[] = {
    {"(a) → $1 x ;", "insert after"},
    {"(a) → x $1 ;", "insert before"},
    {"(a) → x $1 yz ;", "insert before and after"},
    {"$v = [aeiou] ; ($v) → $1 ;", "copy (no insertion)"},
    {"$s = xy ; ([ab]+) → $s $1 ;", "insert before"},
    {"b { (a) } c → $1 x ;", "insert after"},
    {"(a) b → $1 x ;", ""},
    {"(a) → $1 $1 ;", ""},
    {"(a) (b) → $1 x $2 ;", ""},
    {"(a) → &Any-Hex($1) ;", ""},
    {"(a) → x | $1 ;", ""},
    {"a → x ;", ""},
};

static void reportRuleClasses(const RuleClassCounts & counts) {
    toolio::stream() << "Total: " << counts.rules << " conversion rules (forward and backward)\n";
    for (const char * dim : {"text to replace", "captures", "capture order", "revisiting",
                             "simple insertion", "simple insertion: captured text", "SingleCaptureDoubleReplacement A (B) C → D $1 E",
                             "MultipleCaptureMultipleReplacement"}) {
        const auto it = counts.byDimension.find(dim);
        if (it == counts.byDimension.end()) continue;
        std::map<std::string, std::pair<unsigned, unsigned>> rows;
        for (const auto & d : it->second) {
            for (const auto & c : d.second) {
                (d.first == "forward" ? rows[c.first].first : rows[c.first].second) += c.second;
            }
        }
        toolio::stream() << "\n== " << dim << "\tforward\tbackward\ttotal\n";
        for (const auto & row : rows) {
            toolio::stream() << "  " << row.first << "\t" << row.second.first << "\t" << row.second.second
                      << "\t" << (row.second.first + row.second.second) << "\n";
        }
    }
    std::vector<std::pair<std::string, std::tuple<unsigned, std::string, std::string>>> sigs(counts.signatures.begin(), counts.signatures.end());
    std::stable_sort(sigs.begin(), sigs.end(), [](const auto & a, const auto & b) { return std::get<0>(a.second) > std::get<0>(b.second); });
    toolio::stream() << "\n== combined classes (text to replace | captures | capture order | revisiting): count, example\n";
    for (const auto & s : sigs) {
        toolio::stream() << "  " << std::get<0>(s.second) << "\t" << s.first << "\n      e.g. " << std::get<1>(s.second)
                  << "\t" << std::get<2>(s.second) << "\n";
    }
    toolio::stream() << "\n== SingleCaptureDoubleReplacement A (B) C → D $1 E: rules by file\n";
    for (const auto & f : counts.patternFiles) toolio::stream() << "  " << f.second << "\t" << f.first << "\n";
    toolio::stream() << "\n== MultipleCaptureMultipleReplacement: rules by file\n";
    for (const auto & f : counts.multipleFiles) toolio::stream() << "  " << f.second << "\t" << f.first << "\n";
}

// The contexts of the first rule, for the regular expression engine
// (engineContext), as printed by Printer_RE ("" for no context).
struct EngineContextTestCase {
    const char * input;
    const char * before;
    const char * after;
};

static const EngineContextTestCase engineContextTestCases[] = {
    // A negated set as the outermost item: a negative assertion.
    {"[^ab] { x } [^cd] → y ;",
     "NegativeLookBehindAssertion(CC \"Unicode_61_62\" )", "NegativeLookAheadAssertion(CC \"Unicode_63_64\" )"},
    // A negated set followed (or preceded) by a character: no boundary (and
    // the outermost item of the before context is a negative assertion).
    {"[^ab] c { x } c [^de]* e → y ;",
     "(Seq[NegativeLookBehindAssertion(CC \"Unicode_61_62\" ),CC \"Unicode_63\" ])",
     "(Seq[CC \"Unicode_63\" ,Rep(Diff (Any(Unicode) , CC \"Unicode_64_65\" ),0,Unbounded),CC \"Unicode_65\" ])"},
    // A negated set followed only by an optional item: the boundary is kept.
    {"x } [^cd] e? → y ;", "",
     "(Seq[(Alt[Diff (Any(Unicode) , CC \"Unicode_63_64\" ),End]),Rep(CC \"Unicode_65\" ,0,1)])"},
    // The boundary set [$] (End or Start) is kept.
    {"[$] { x } [$] → y ;", "(Alt[Start,CC \"Unicode\" ])", "(Alt[End,CC \"Unicode\" ])"},
};

static std::string printEngineContext(re::RE * context, bool after) {
    return context ? Printer_RE::PrintRE(engineContext(context, after)) : "";
}

// All the errors of a rule text are reported, one per line, after recovery
// at the end of each rule.
struct MultipleErrorTestCase {
    const char * input;
    const char * expected;
};

static const MultipleErrorTestCase multipleErrorTestCases[] = {
    {"a b ; c → d ; e f ;",
     "Expected a conversion operator (→, ←, ↔) but found ';' (line 1, column 5)\n"
     "Expected a conversion operator (→, ←, ↔) but found ';' (line 1, column 19)"},
    // Recovery skips quoted, escaped and bracketed ';' and comments.
    {"a ';' b ; [;] c → d ; x\\; y ; # ; \n e $ f → g ;",
     "Expected a conversion operator (→, ←, ↔) but found ';' (line 1, column 9)\n"
     "Expected a conversion operator (→, ←, ↔) but found ';' (line 1, column 29)\n"
     "The '$' anchor must be at the end of the pattern (line 2, column 6)"},
    // An unterminated set: recovery at the next ';' after the error (here,
    // the variable $v used within the set while being defined).
    {"$v = [a-z ; $v → x ; y → $w ;",
     "Undefined variable $v (line 1, column 15)\n"
     "Undefined variable $w (line 1, column 28)"},
    // Uses of a variable whose definition has an error.
    {"$v = a ] ; $v → x ; y → $w ;",
     "Unquoted syntax character ']' (line 1, column 8)\n"
     "Variable $v is undefined, as its definition has an error (line 1, column 14)\n"
     "Undefined variable $w (line 1, column 27)"},
    // Validation errors are all reported, by check.
    {"a → b ; :: [a] ; x* → y ; (a)+ → $1 ; z* ↔ w* ;",
     "Filter rule :: [a] ; is not the first rule\n"
     "Rule x* → y ; matches the empty text without contexts, indefinitely\n"
     "Rule z* ↔ w* ; matches the empty text without contexts, indefinitely\n"
     "Rule (a)+ → $1 ; references a segment within a repetition, which captures only its last repetition"},
    // Syntax errors, then validation errors of the rules without syntax errors.
    {"a b ; x* → y ;",
     "Expected a conversion operator (→, ←, ↔) but found ';' (line 1, column 5)\n"
     "Rule x* → y ; matches the empty text without contexts, indefinitely"},
};

static int runSelfTest() {
    unsigned failures = 0;
    unsigned count = 0;
    for (const TestCase & t : testCases) {
        count++;
        std::string actual;
        bool error = false;
        try {
            actual = printRules(parseTransformRules({t.input}));
        } catch (const TransformRuleParseError & e) {
            error = true;
            actual = e.what();
        }
        bool ok;
        if (t.expected == nullptr) {
            ok = error;
        } else {
            ok = !error && actual == t.expected;
            if (ok) {
                // The canonical form must reparse to itself.
                try {
                    ok = printRules(parseTransformRules({actual})) == actual;
                } catch (const TransformRuleParseError & e) {
                    ok = false;
                    actual = std::string("reparse failed: ") + e.what();
                }
            }
        }
        if (!ok) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  expected: "
                      << (t.expected ? t.expected : "(parse error)\n")
                      << "  actual:   " << actual << (error ? "\n" : "");
        }
    }
    for (const DirectionTestCase & t : directionTestCases) {
        count += 2;
        try {
            const std::vector<Rule *> rules = parseTransformRules({t.input});
            failures += !checkOutput("forward", t.input, printRules(ExtractForwardRules(rules)), t.forward);
            failures += !checkOutput("backward", t.input, printRules(ExtractReverseBackwardRules(rules)), t.backward);
        } catch (const TransformRuleParseError & e) {
            failures += 2;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    for (const EliminationTestCase & t : partitionTestCases) {
        count++;
        try {
            const std::vector<CharacterClassPartition> p = partitionCharacterClasses(parseTransformRules({t.input}));
            const std::string actual = printPartitions(p);
            const std::string error = verifyPartitions(p);
            // A prefix of the output is expected when the classes are large.
            if (!error.empty() || actual.compare(0, std::strlen(t.expected), t.expected) != 0) {
                failures++;
                std::cerr << "FAIL (partition): " << t.input << "\n  expected: " << t.expected << "\n  actual:   " << actual
                          << (error.empty() ? "" : "  error: " + error + "\n");
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    for (const EliminationTestCase & t : exclusiveTestCases) {
        count++;
        try {
            MutuallyExclusiveStats stats;
            const std::vector<Rule *> rules = MutuallyExclusivePartitioning(parseTransformRules({t.input}), &stats);
            failures += !checkOutput("exclusive", t.input, printRules(rules), t.expected, false);
            if (stats.mismatches) {
                failures++;
                std::cerr << "FAIL (exclusive mismatches): " << t.input << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    for (const EliminationTestCase & t : disambiguationTestCases) {
        count++;
        try {
            DisambiguationStats stats;
            const std::vector<Rule *> rules = DisambiguateOrder(parseTransformRules({t.input}), &stats);
            failures += !checkOutput("disambiguate", t.input, printRules(rules), t.expected);
            if (stats.verificationFailures) {
                failures++;
                std::cerr << "FAIL (disambiguate verification): " << t.input << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    for (const OverlapTestCase & t : overlapTestCases) {
        count++;
        try {
            const std::vector<Rule *> rules = parseTransformRules({t.rules});
            RuleOverlapAnalysis analysis;
            const bool overlap = analysis.mayOverlap(llvm::cast<ConversionRule>(rules[0]), llvm::cast<ConversionRule>(rules[1]));
            const bool reverse = analysis.mayOverlap(llvm::cast<ConversionRule>(rules[1]), llvm::cast<ConversionRule>(rules[0]));
            if (overlap != t.overlap || reverse != t.overlap) {
                failures++;
                std::cerr << "FAIL (overlap): " << t.rules << "\n  expected: " << t.overlap << " actual: " << overlap << " " << reverse << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.rules << "\n  " << e.what() << "\n";
        }
    }
    {
        TransformRegistry builtIns;
        NFD_StatusAnalyzer analyzer(builtIns);
        for (const NFD_StatusTestCase & t : nfdStatusTestCases) {
            count++;
            try {
                const NFD_StatusReport r = analyzer.Determine_NFD_Status(ExtractForwardRules(parseTransformRules({t.rules})));
                if (r.status != t.status || r.filterSafe != t.filterSafe) {
                    failures++;
                    std::cerr << "FAIL (NFD status): " << t.rules << "\n  expected: " << NFD_StatusName(t.status) << " " << t.filterSafe
                              << " actual: " << NFD_StatusName(r.status) << " " << r.filterSafe << " (" << r.reason << ")\n";
                }
            } catch (const TransformRuleParseError & e) {
                failures++;
                std::cerr << "FAIL: " << t.rules << "\n  " << e.what() << "\n";
            }
        }
    }
    for (const NFD_TestCase & t : nfdTestCases) {
        count++;
        try {
            const std::vector<std::vector<Rule *>> groups = ConversionGroups(ExtractForwardRules(parseTransformRules({t.rules})));
            NFD_PreservationFailure failure;
            const bool actual = groups.size() == 1 && Is_NFD_Preserving(groups[0], &failure);
            if (actual != t.preserving) {
                failures++;
                std::cerr << "FAIL (NFD preservation): " << t.rules << "\n  expected: " << t.preserving << " actual: " << actual
                          << (actual ? "" : " (" + failure.reason + ")") << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.rules << "\n  " << e.what() << "\n";
        }
    }
    for (const NormalizationTestCase & t : normalizationTestCases) {
        count++;
        try {
            const std::vector<NormalizationInteraction> steps = AnalyzeNormalizationSteps(ExtractForwardRules(parseTransformRules({t.rules})));
            const std::string actual = steps.empty() ? std::string("no steps") : normalizationSummary(steps.front());
            if (actual != t.expected) {
                failures++;
                std::cerr << "FAIL (normalization steps): " << t.rules << "\n  expected: " << t.expected << "\n  actual:   " << actual << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.rules << "\n  " << e.what() << "\n";
        }
    }
    for (const UnreachableTestCase & t : unreachableTestCases) {
        count++;
        try {
            std::vector<UnreachableRule> removed;
            RemoveUnreachableRules(ExtractForwardRules(parseTransformRules({t.rules})), &removed);
            if (removed.size() != t.removed) {
                failures++;
                std::cerr << "FAIL (unreachable rules): " << t.rules << "\n  expected: " << t.removed << " actual: " << removed.size() << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.rules << "\n  " << e.what() << "\n";
        }
    }
    for (const EliminationTestCase & t : unreferencedTestCases) {
        count++;
        try {
            const std::vector<Rule *> rules = RemoveUnreferencedCaptures(parseTransformRules({t.input}));
            failures += !checkOutput("unreferenced", t.input, printRules(rules), t.expected);
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    for (const EliminationTestCase & t : trivialTestCases) {
        count++;
        try {
            const std::vector<Rule *> rules = TrivialCaptureElimination(parseTransformRules({t.input}));
            failures += !checkOutput("trivial", t.input, printRules(rules), t.expected);
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    // Trivial capture elimination followed by nullable capture elimination.
    {
        count++;
        const char * input = "w { ($v?) } y → z $1 ; x { ($v?) } y → $1 z ;";
        const char * expected = "w { $v } y → z $v ;\nw { } y → z ;\nx $v? { } y → z ;\n";
        try {
            TransformRuleParser parser;
            parser.parse("$v = v ;");
            std::vector<Rule *> rules = parser.parse(input);
            rules = NullableCaptureElimination(TrivialCaptureElimination(rules));
            const std::string actual = printRules(rules);
            if (actual != expected) {
                failures++;
                std::cerr << "FAIL (trivial+nullable): " << input << "\n  expected: " << expected << "  actual:   " << actual;
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << input << "\n  " << e.what() << "\n";
        }
    }
    for (const EliminationTestCase & t : eliminationTestCases) {
        count++;
        try {
            const std::vector<Rule *> rules = NullableCaptureElimination(parseTransformRules({t.input}));
            failures += !checkOutput("elimination", t.input, printRules(rules), t.expected);
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    for (const EliminationTestCase & t : multipleCaptureTestCases) {
        count++;
        try {
            const std::vector<Rule *> rules = parseTransformRules({t.input});
            const std::string actual = classifyMultipleCaptureMultipleReplacement(llvm::cast<ConversionRule>(rules.back()));
            if (actual != t.expected) {
                failures++;
                std::cerr << "FAIL (multiple capture class): " << t.input << "\n  expected: " << t.expected << "\n  actual:   " << actual << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    for (const EliminationTestCase & t : insertionClassTestCases) {
        count++;
        try {
            const std::vector<Rule *> rules = parseTransformRules({t.input});
            const std::string actual = classifyInsertion(llvm::cast<ConversionRule>(rules.back()));
            if (actual != t.expected) {
                failures++;
                std::cerr << "FAIL (insertion class): " << t.input << "\n  expected: " << t.expected << "\n  actual:   " << actual << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    for (const EliminationTestCase & t : ruleClassTestCases) {
        count++;
        try {
            const std::vector<Rule *> rules = parseTransformRules({t.input});
            const std::string actual = classifyRule(llvm::cast<ConversionRule>(rules.back())).signature();
            if (actual != t.expected) {
                failures++;
                std::cerr << "FAIL (rule class): " << t.input << "\n  expected: " << t.expected << "\n  actual:   " << actual << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    for (const MultipleErrorTestCase & t : multipleErrorTestCases) {
        count++;
        std::string actual = "(no error)";
        try {
            parseTransformRules({t.input});
        } catch (const TransformRuleParseError & e) {
            actual = e.what();
        }
        if (actual != t.expected) {
            failures++;
            std::cerr << "FAIL (multiple errors): " << t.input << "\n  expected: " << t.expected << "\n  actual:   " << actual << "\n";
        }
    }
    for (const EngineContextTestCase & t : engineContextTestCases) {
        count++;
        try {
            const std::vector<Rule *> rules = parseTransformRules({t.input});
            const RuleSide * const side = llvm::cast<ConversionRule>(rules[0])->getSourceSide(Direction::Forward);
            const std::string before = printEngineContext(side->getBeforeContext(), false);
            const std::string after = printEngineContext(side->getAfterContext(), true);
            if ((before != t.before) || (after != t.after)) {
                failures++;
                std::cerr << "FAIL (engine context): " << t.input << "\n  expected: " << t.before << " | " << t.after
                          << "\n  actual:   " << before << " | " << after << "\n";
            }
        } catch (const TransformRuleParseError & e) {
            failures++;
            std::cerr << "FAIL: " << t.input << "\n  " << e.what() << "\n";
        }
    }
    toolio::stream() << (count - failures) << "/" << count << " tests passed\n";
    return failures == 0 ? 0 : 1;
}

static int run();

int main(int argc, char * argv[]) {
    // The reports go to the output (toolio::stream()): the standard output,
    // or the file of --output.
    codegen::ParseCommandLineOptions(argc, argv, {&TRulesOptions, &toolio::InputOutputOptions},
                                     "Parse, print and analyze LDML transform rules (the header comment of "
                                     "tools/ldml/ldml_trules.cpp describes each analysis).", 2);
    if (!toolio::openOutput()) return 2;
    const int status = run();
    return toolio::finishOutput() ? status : 2;
}

static int run() {
    const Mode mode = ModeOption;
    if (mode == Mode::SelfTest) return runSelfTest();
    if (mode == Mode::NFD_Status) {
        return reportNFD_Status(std::vector<std::string>(Files.begin(), Files.end()));
    }
    const bool xml = XML;
    const bool quiet = Quiet;
    const Extract e = DirectionOption;
    const bool simplifyCaptures = !DisableCaptureSimplification;
    const bool exclusive = MutuallyExclusive;
    const bool disambiguate = DisambiguateOrderOption;
    const bool countTrivial = mode == Mode::CountTrivialCaptures;
    const bool overlaps = mode == Mode::Overlaps;
    const bool partition = mode == Mode::Partition;
    const bool count = mode == Mode::CountNullableCaptures;
    const bool classifyAfter = mode == Mode::ClassifyAfterContexts;
    const bool classifyRuleKinds = mode == Mode::ClassifyRules;
    const bool nfdPreserving = mode == Mode::NFD_Preserving;
    const bool components = mode == Mode::Components;
    const bool normalizationSteps = mode == Mode::NormalizationSteps;
    const bool unreachableRules = mode == Mode::UnreachableRules;
    const bool dropNFD = mode == Mode::DropNFD;
    DropCounts dropTotal;
    unsigned unreachableTotal = 0, unreachableDirections = 0;
    const std::vector<std::string> files(Files.begin(), Files.end());
    if (files.empty()) {
        std::cerr << toolio::programName() << ": no files (see --help)\n";
        return 2;
    }
    bool ok = true;
    NullableCounts total;
    TrivialCaptureStats trivialTotal;
    OverlapCounts overlapTotal;
    PartitionCounts partitionTotal;
    AfterContextCounts afterCounts;
    RuleClassCounts ruleClassCounts;
    NFD_Counts nfdTotal;
    NormalizationCounts normalizationTotal;
    TransformRegistry registry;
    bool registryLoaded = false;
    NormalizationStepAnalyzer normalizationAnalyzer(&registry);
    for (const std::string & f : files) {
        try {
            const std::string text = readFile(f);
            const std::vector<std::string> tRules = xml ? extractTRules(text) : std::vector<std::string>{text};
            if (normalizationSteps || dropNFD) {
                if (!registryLoaded) {
                    std::vector<std::string> warnings;
                    if (!loadRegistry(registry, warnings)) {
                        std::cerr << "cannot read " << defaultTransformDirectory() << "; invoked transforms not followed\n";
                    }
                    registryLoaded = true;
                }
                if (dropNFD) {
                    reportDropNFD(tRules, f, quiet, normalizationAnalyzer, dropTotal,
                                  xml ? definedDirections(text) : std::make_pair(true, true));
                } else {
                    reportNormalizationSteps(tRules, f, quiet, normalizationAnalyzer, normalizationTotal,
                                             xml ? definedDirections(text) : std::make_pair(true, true));
                }
            } else if (unreachableRules) {
                reportUnreachableRules(tRules, f, quiet, xml ? definedDirections(text) : std::make_pair(true, true),
                                       unreachableTotal, unreachableDirections);
            } else if (components) {
                reportComponents(tRules, f, quiet);
            } else if (nfdPreserving) {
                reportNFD_Preservation(tRules, f, quiet, nfdTotal);
            } else if (classifyRuleKinds) {
                classifyRules(tRules, f, quiet, ruleClassCounts);
            } else if (classifyAfter) {
                classifyAfterContexts(tRules, f, afterCounts);
            } else if (partition) {
                ok &= reportPartition(tRules, f, quiet, partitionTotal);
            } else if (overlaps) {
                reportOverlaps(tRules, f, quiet, overlapTotal);
            } else if (countTrivial) {
                countTrivialCaptures(tRules, f, trivialTotal);
            } else if (count) {
                countNullableCaptures(tRules, f, total);
            } else {
                ok &= processRules(tRules, f, quiet, e, simplifyCaptures, exclusive, disambiguate);
            }
        } catch (const TransformRuleParseErrors & e) {
            reportErrors(f, e);
            ok = false;
        } catch (const std::exception & e) {
            std::cerr << f << ": " << e.what() << "\n";
            ok = false;
        }
    }
    if (classifyAfter) {
        // Classes: + supported, b unsupported (known limitation), c unsupported (other).
        for (const auto & c : afterCounts.rules) {
            toolio::stream() << c.second << "\t" << c.first << "\n";
        }
        for (const auto & c : afterCounts.examples) {
            toolio::stream() << "\n== " << c.first << " (" << c.second.size() << " distinct after contexts)\n";
            for (const auto & x : c.second) {
                toolio::stream() << "  " << x.first << "\t" << x.second << "\n";
            }
        }
    }
    if (classifyRuleKinds) {
        reportRuleClasses(ruleClassCounts);
    }
    if (dropNFD) {
        const DropCounts & t = dropTotal;
        toolio::stream() << "Total: " << t.steps << " NFD steps before a normalization (" << t.orderSensitive
                         << " sensitive to the order of marks)\n"
                         << "  (b) no decomposition needed: " << t.noneB << " (and no ordering, (a): " << t.noneA << ")\n"
                         << "  (b) decompositions needed, of those of the scope: " << t.decompositions << " of "
                         << t.scopeDecompositions << " (" << t.withMarks << " for the order of marks); by step: "
                         << t.small << " at most 10, " << t.medium << " 11 to 100, " << t.large << " more\n"
                         << "  (b) all of the scope's decompositions needed: " << t.all << "\n"
                         << "  (a) ordering rules: " << t.orderingRules << " in " << t.orderSensitive << " steps\n";
    }
    if (unreachableRules) {
        toolio::stream() << "Total: " << unreachableTotal << " unreachable rules in " << unreachableDirections << " directions\n";
    }
    if (normalizationSteps) {
        for (const auto & s : normalizationTotal.steps) {
            const std::string & f = s.first;
            const unsigned analyzed = s.second - normalizationTotal.noConsumers[f];
            toolio::stream() << "Total " << f << ": " << s.second << " steps, " << normalizationTotal.noConsumers[f]
                             << " without consumers; of the other " << analyzed << ": " << normalizationTotal.stopped[f]
                             << " stopping at a transform not followed, " << normalizationTotal.emptyD[f] << " with D empty, "
                             << normalizationTotal.contextPass[f] << " with every context set passing, "
                             << normalizationTotal.unreachable[f] << " with unreachable rule characters, "
                             << normalizationTotal.orderSensitive[f] << " sensitive to the order of marks\n";
        }
    }
    if (nfdPreserving) {
        toolio::stream() << "Total: " << nfdTotal.preserving << " of " << nfdTotal.groups << " groups NFD-preserving\n";
    }
    if (partition) {
        toolio::stream() << "Total: " << partitionTotal.groups << " groups, " << partitionTotal.variables << " set variables (" << partitionTotal.divided << " divided), "
                  << partitionTotal.inlineSets << " inline sets (" << partitionTotal.inlineDivided << " divided), "
                  << partitionTotal.classes << " classes: " << partitionTotal.literals << " literal characters, "
                  << (partitionTotal.classes - partitionTotal.literals - partitionTotal.generated - partitionTotal.inlineClasses) << " existing variables, "
                  << partitionTotal.inlineClasses << " inline sets, " << partitionTotal.generated << " new variables\n";
    }
    if (overlaps) {
        toolio::stream() << "Total: " << overlapTotal.rules << " rules, " << overlapTotal.pairs << " pairs, "
                  << overlapTotal.overlaps << " overlapping\n";
    }
    if (countTrivial) {
        toolio::stream() << "Total: " << trivialTotal.candidates << " candidates, " << trivialTotal.transformed.size()
                  << " transformed (" << trivialTotal.endPositionConflicts << " with end position conflicts), "
                  << trivialTotal.blockedByLaterRule << " blocked by later rules, "
                  << trivialTotal.blockedWithinCapture << " blocked within captures\n";
    }
    if (count) {
        toolio::stream() << "Total: " << total.captures << " nullable captures in " << total.rules << " rules of "
                  << total.files << " files (+" << total.forwardAdded << " forward rules, +"
                  << total.backwardAdded << " backward rules); " << total.repeated << " within repetitions\n";
    }
    return ok ? 0 : 1;
}
