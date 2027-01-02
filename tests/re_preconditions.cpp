/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  The preconditions of the regular expression engine (checkPreconditions)
//  for REs that it supports and does not support, and the capture removal of
//  the goals; the mode chosen for an RE and those that can be given for it.
//  Only the RE passes are run: no pipeline is compiled.

#include <kernel/re/regexp_engine.h>
#include <re/adt/adt.h>
#include <re/analysis/re_inspector.h>
#include <re/parse/parser.h>
#include <re/parse/replacement_parser.h>
#include <re/printer/re_printer.h>
#include <re/unicode/regex_passes.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/raw_ostream.h>
#include <algorithm>
#include <string>
#include <vector>

using namespace re;

namespace {

struct PreconditionCase {
    const char * pattern;
    RE_Goal goal;
    const cc::Alphabet * sourceEncoding;
    bool supported;
};

const PreconditionCase Cases[] = {
    {"abc", RE_Goal::MatchEnds, &cc::UTF8, true},
    {"a(?=bc)", RE_Goal::MatchEnds, &cc::UTF8, true},              // fixed length
    {"x(?=ab*c)", RE_Goal::MatchEnds, &cc::UTF8, true},            // unique prefix
    {"x(?=b*c)", RE_Goal::MatchEnds, &cc::UTF8, true},             // chain (Unicode mode)
    {"x(?=b*c)", RE_Goal::MatchEnds, &cc::Unicode, true},
    {"x(?=(?:a*b)*c)", RE_Goal::MatchEnds, &cc::UTF8, true},         // no forward strategy: by reversal
    {"x(?=(?:a*b)*c)", RE_Goal::MatchSpans, &cc::Unicode, true},
    {"x(?=(?:a*b)*c$)", RE_Goal::MatchEnds, &cc::UTF8, true},        // reversal, anchored
    {"x(?=(?:a*b)*(?<!a)c)", RE_Goal::MatchEnds, &cc::UTF8, true},   // reversal, the reversed text extended
    {"x(?=(?:a*b)*(?<=^x[ab]*)c)", RE_Goal::MatchEnds, &cc::UTF8, true}, // reversal: a Start anchor within
    {"x(?=[a-c]*(?<=c(?:a*b)*)d)", RE_Goal::MatchEnds, &cc::UTF8, true}, // reversal, a lookbehind matched forward
    {"(a)\\1", RE_Goal::MatchEnds, &cc::UTF8, true},               // fixed back reference
    {"(a+)\\1", RE_Goal::MatchEnds, &cc::UTF8, false},             // variable capture
    {"(a)y(?:xx\\1)+", RE_Goal::MatchEnds, &cc::UTF8, false},       // at another distance when repeated
    {"(a)(?:x\\1)+", RE_Goal::MatchEnds, &cc::UTF8, true},          // at the distance of the previous one
    {"(?:(a)|b)\\1", RE_Goal::MatchEnds, &cc::UTF8, false},        // capture in one alternative
    {"x(?=([a-c])\\1)", RE_Goal::MatchEnds, &cc::UTF8, true},      // within a lookahead of fixed length
    {"x(?=(?:a*b)*([a-c])\\1*c)", RE_Goal::MatchEnds, &cc::UTF8, true}, // within one matched by reversal
    {"x(?=(?:a*b)*(?:(a)|b)\\1)", RE_Goal::MatchEnds, &cc::UTF8, false},
    {"x(?=(?:a*b)*([a-c]+)\\1)", RE_Goal::MatchEnds, &cc::UTF8, false},
    {"(?:ab|bcd|ba){10}", RE_Goal::MatchEnds, &cc::UTF8, true},      // expanded, to the limit
    {"(?:ab|bcd|ba){11}", RE_Goal::MatchEnds, &cc::UTF8, false},     // beyond it
    {"(?:(?:ab|bcd|ba){4}c?){3}", RE_Goal::MatchEnds, &cc::UTF8, false}, // nested: 12 copies
    {"(?:ab|ba){1000}", RE_Goal::MatchEnds, &cc::UTF8, true},        // of a fixed length
    {"(?:abcdefghi|ihgfedcba){3,1000}", RE_Goal::MatchEnds, &cc::UTF8, true},
    {"(?:\\w+,){2,1000}", RE_Goal::MatchEnds, &cc::UTF8, true},      // with a characteristic subexpression
    {"(?:[^,]*,){11}", RE_Goal::MatchEnds, &cc::UTF8, true},
    {"(?:(?:(?:(?:a+b)+c)+d)+e)+", RE_Goal::MatchEnds, &cc::UTF8, true},        // nested, to the limit
    {"(?:(?:(?:(?:(?:a+b)+c)+d)+e)+f)+", RE_Goal::MatchEnds, &cc::UTF8, false}, // beyond it
    {"(?:(?:(?:(?:(?:a+b)+c)+d)+e)+f)?", RE_Goal::MatchEnds, &cc::UTF8, true},  // (X? is not a repetition)
    {"(?:(?:(?:(?:(?:a*b*)*c*)*d*)*e*)*f*)*", RE_Goal::MatchEnds, &cc::UTF8, true}, // simplified to [a-f]*
    {"x(?=(?:(?:(?:(?:(?:a+b)+c)+d)+e)+f)+g)", RE_Goal::MatchEnds, &cc::UTF8, false}, // within a lookahead
    {"a{1048576}", RE_Goal::MatchEnds, &cc::UTF8, true},             // 20 log2 steps
    {"a{1048577}", RE_Goal::MatchEnds, &cc::UTF8, false},
    {"a{1048577,}", RE_Goal::MatchEnds, &cc::UTF8, false},
    {"(?:a{1000}b){1000}", RE_Goal::MatchEnds, &cc::UTF8, true},     // nested: 10 and 10 steps
    {"(?:a{1000}b){1025}", RE_Goal::MatchEnds, &cc::UTF8, false},
    {"a{1048576}b{1048576}", RE_Goal::MatchEnds, &cc::UTF8, true},   // (not nested)
    {"abc", RE_Goal::MatchSpans, &cc::UTF8, true},
    {"abc", RE_Goal::MatchStarts, &cc::UTF8, true},                // fixed length (byte mode)
    {"(?<=a)q[a-z]*u", RE_Goal::MatchStarts, &cc::UTF8, true},     // unique prefix
    {"[a-z]+ing", RE_Goal::MatchStarts, &cc::UTF8, true},          // chain (Unicode mode)
    {"ab(?=c+d)", RE_Goal::MatchStarts, &cc::UTF8, true},          // trailing lookahead folded
    {"[ab]{1,3}c", RE_Goal::MatchStarts, &cc::UTF8, true},         // length classes (byte mode)
    {"(?:ab|b)c*", RE_Goal::MatchStarts, &cc::UTF8, true},         // nullable suffix removed
    {"(?:ab|b){1,9}c", RE_Goal::MatchStarts, &cc::Unicode, true},  // too many length classes: by reversal
    {"(?:a*b)*c", RE_Goal::MatchStarts, &cc::UTF8, true},          // no forward strategy: by reversal
    {"(?:a*b)*c", RE_Goal::MatchStarts, &cc::Unicode, true},
    {"x(?=(?:a*b)*c)", RE_Goal::MatchStarts, &cc::UTF8, true},     // (a lookbehind of the reversed RE)
    {"(?:a*b)*c$", RE_Goal::MatchStarts, &cc::UTF8, true},         // reversal, anchored
    {"^(?:a*b)*c", RE_Goal::MatchStarts, &cc::UTF8, true},
    {"(?:a*b)*c?", RE_Goal::MatchStarts, &cc::UTF8, false},        // reversal: nullable
    {"(?<=c(?:a*b)*)(?:a*b)*d", RE_Goal::MatchStarts, &cc::UTF8, true}, // reversal, its lookbehind matched forward
    {"abc", RE_Goal::SearchReplace, &cc::UTF8, true},              // (the search pattern alone)
};

struct CaptureCounter final : public RE_Inspector {
    CaptureCounter() : RE_Inspector(NameProcessingMode::None, InspectionMode::IgnoreNonUnique) {}
    void inspectCapture(Capture * c) override {
        mCount++;
        RE_Inspector::inspectCapture(c);
    }
    unsigned mCount = 0;
};

unsigned captures(RE * r) {
    CaptureCounter counter;
    counter.inspectRE(r);
    return counter.mCount;
}

}

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv);
    unsigned errors = 0;
    for (const PreconditionCase & c : Cases) {
        RE_ModeOptions opts;
        opts.goal = c.goal;
        const PreparedRE prepared = prepareRE(RE_Parser::parse(c.pattern), opts);
        const auto failures = checkPreconditions(prepared, c.sourceEncoding);
        if (failures.empty() != c.supported) {
            errors++;
            llvm::errs() << "FAIL " << c.pattern << " (" << goalName(c.goal) << ", "
                         << c.sourceEncoding->getName() << "): expected "
                         << (c.supported ? "supported" : "unsupported") << "\n" << preconditionReport(failures);
        }
    }
    // The mode chosen for an RE, and the other modes given for it (--re-mode).
    {
        struct ModeCase {
            const char * pattern;
            RE_Goal goal;
            RE_ForcedMode chosen;
            std::vector<RE_ForcedMode> possible;    // those accepted, if given
            bool forceUnicode = false;              // RE_ModeOptions::forceUnicodeIndexing
            bool partialSpans = false;
        };
        constexpr auto Byte = RE_ForcedMode::Byte;
        constexpr auto Indexed = RE_ForcedMode::UTF8Indexed;
        constexpr auto Unicode = RE_ForcedMode::UnicodeIndexed;
        const ModeCase cases[] = {
            {"abc", RE_Goal::MatchEnds, Byte, {Byte, Indexed, Unicode}},
            {"abc", RE_Goal::MatchEnds, Unicode, {Unicode}, true},
            {"[a\\x{E9}]b", RE_Goal::MatchEnds, Indexed, {Indexed, Unicode}},       // several UTF-8 lengths
            {"([a-z])\\1", RE_Goal::MatchEnds, Byte, {Byte, Unicode}},             // at a distance in code units
            {"([a\\x{E9}])\\1", RE_Goal::MatchEnds, Unicode, {Unicode}},            // of several
            {"(?<!a)(?!b)", RE_Goal::MatchEnds, Indexed, {Indexed, Unicode}},      // empty, within a character
            {"a*", RE_Goal::MatchEnds, Byte, {Byte, Indexed, Unicode}},            // empty, with no assertion
            {"(?:\\x{E9}*\\s){20}", RE_Goal::MatchEnds, Unicode, {Unicode}},      // expanded on code units
            {"foo.*bar", RE_Goal::MatchSpans, Unicode, {Unicode}},                 // spans not exact
            {"\\x{E9}(?:\\x{E9}a|b){3,17}", RE_Goal::MatchEnds, Unicode, {Indexed, Unicode}, false, true}, // partial spans
        };
        for (const ModeCase & c : cases) {
            auto prepared = [&](RE_ForcedMode m) {
                RE_ModeOptions opts;
                opts.goal = c.goal;
                opts.forceUnicodeIndexing = c.forceUnicode;
                opts.partialSpans = c.partialSpans;
                opts.forcedMode = m;
                return prepareRE(RE_Parser::parse(c.pattern), opts);
            };
            const RE_Mode mode = prepared(RE_ForcedMode::Auto).mode;
            const RE_ForcedMode chosen = (mode.lengthAlphabet == &cc::UTF8) ? Byte
                                       : (mode.indexAlphabet == &cc::UTF8) ? Indexed : Unicode;
            bool expected = (chosen == c.chosen);
            for (const RE_ForcedMode m : {Byte, Indexed, Unicode}) {
                const bool possible = std::find(c.possible.begin(), c.possible.end(), m) != c.possible.end();
                expected = expected && (checkPreconditions(prepared(m)).empty() == possible);
            }
            if (!expected) {
                errors++;
                llvm::errs() << "FAIL the modes of " << c.pattern << " (" << goalName(c.goal) << "): "
                             << planRE(prepared(RE_ForcedMode::Auto)).modeName() << "\n";
                for (const std::string & other : otherModes(prepared(RE_ForcedMode::Auto))) llvm::errs() << "  not " << other << "\n";
            }
        }
    }
    // Search and replace: the search pattern with its replacement.
    {
        struct SearchReplaceCase {
            const char * search;
            const char * replacement;
            bool supported;
            bool reversal = true;                   // see RE_ModeOptions::reversal
        };
        const SearchReplaceCase cases[] = {
            {"cat", "dog", true},
            {"[a-z]+@", "<at>", true},              // overlapping matches end together
            {"[0-9]+(?![0-9])", "#", true},
            {"cr[e\xC3\xA8]me", "cream", true},       // bounded: its strings compared
            {"(b)c", "$1$1", true},                  // a capture of one string
            {"[0-9]+", "#", false},                  // greedy or lazy
            {"ab|abc", "X", false},                  // longest or first
            {"x{2}", "X", false},                    // overlapping matches with different ends
            {"x*", "X", false},                      // empty matches
            {"([a-z]+)@", "$1", true},               // a capture of a maximal run, from the start
            {"([a-z]+)@([a-z]+)\\.", "$1-$2", true},
            {"#([a-z0-9]*)([0-9]);", "$1.$2", true},  // boundaries from the end of the match
            // References in another order, repeated or nested, assembled by
            // sorting each match (doc/re-modes.md section 6, Assembly):
            {"([a-z]+)@([a-z]+)\\.", "$2$1", true},  // captures out of order (moved)
            {"([a-z]+)@", "$1$1", true},             // a capture copied
            {"(([a-z])[a-z]*)@", "$1$2", true},      // a capture within another
            {"(?:(a)|b)c", "$1", false},             // a capture on one path only (not folded)
            {"([a-z])+@", "$1", false},              // a capture within a repetition
            {"#([a-z0-9]*)([0-9]+);", "$1", false},  // the end of the capture is not found
            {"([a-z0-9]*[a-z])\\d+;", "<$1>", true},    // the end of the capture by a walk back
            {"([a-z0-9]*[a-z])\\d+;", "<$1>", true, false},     // (without reversal)
        };
        for (const SearchReplaceCase & c : cases) {
            RE * const search = RE_Parser::parse(c.search);
            std::string error;
            RE * const replacement = parseReplacement(c.replacement, search, error);
            RE_ModeOptions opts;
            opts.reversal = c.reversal;
            const auto failures = checkPreconditions(prepareSearchReplace(search, replacement, opts));
            if (failures.empty() != c.supported) {
                errors++;
                llvm::errs() << "FAIL s/" << c.search << "/" << c.replacement << "/: expected "
                             << (c.supported ? "supported" : "unsupported") << "\n" << preconditionReport(failures);
            }
        }
    }
    // The captures referenced by a replacement are kept for SearchReplace only.
    RE * const search = RE_Parser::parse("([a-z]+)@([a-z]+)");
    std::string error;
    RE * const replacement = parseReplacement("<$2>", search, error);
    const unsigned forEnds = captures(resolveModesAndExternalSymbols(search, nullptr, RE_Goal::MatchEnds));
    const unsigned forReplace = captures(resolveModesAndExternalSymbols(search, nullptr, RE_Goal::SearchReplace,
                                                                        replacement));
    if ((forEnds != 0) || (forReplace != 1)) {
        errors++;
        llvm::errs() << "FAIL capture removal: " << forEnds << " captures for MatchEnds (expected 0), "
                     << forReplace << " for SearchReplace (expected 1)\n";
    }
    if (errors == 0) {
        llvm::outs() << "re_preconditions: all tests passed\n";
    }
    return errors == 0 ? 0 : 1;
}
