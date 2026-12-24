/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  The analyses that find where the text need not be reversed for the
//  lookaheads of an RE matched by reversal (re::fixedPrefixes,
//  re::relaxLookaheads, re::lookaheadReach): each result is compared, as
//  printed, with that of an RE written with the relaxed lookaheads.  Only the
//  RE passes are run: no pipeline is compiled.

#include <kernel/re/regexp_engine.h>
#include <re/adt/adt.h>
#include <re/analysis/re_analysis.h>
#include <re/parse/parser.h>
#include <re/printer/re_printer.h>
#include <re/transforms/name_lookaheads.h>
#include <re/transforms/re_transformer.h>
#include <re/transforms/relax_lookaheads.h>
#include <re/unicode/regex_passes.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/raw_ostream.h>
#include <string>
#include <vector>

using namespace re;

namespace {

PreparedRE prepared(RE * re) {
    RE_ModeOptions opts;
    opts.forceUnicodeIndexing = true;
    opts.reversal = false;
    return prepareRE(re, opts);
}

bool forward(RE * re) {
    return checkPreconditions(prepared(re), &cc::Unicode).empty();
}

// The lookaheads without a forward strategy named, as the engine names them.
struct HardLookaheadNamer final : public RE_Transformer {
    HardLookaheadNamer() : RE_Transformer("") {}
    RE * transformAssertion(Assertion * a) override {
        if ((a->getKind() == Assertion::Kind::LookAhead) && !forward(a)) {
            mNames.push_back(ReversedLookaheadPrefix + std::to_string(mNames.size()));
            return makeName(mNames.back(), a);
        }
        return RE_Transformer::transformAssertion(a);
    }
    std::vector<std::string> mNames;
};

std::string print(RE * re) {
    return Printer_RE::PrintRE(prepared(re).re);
}

unsigned errors = 0;

void check(const std::string & what, const char * pattern, RE * got, const char * expected) {
    const std::string g = got ? print(got) : "none";
    const std::string e = expected ? print(RE_Parser::parse(expected)) : "none";
    if (g == e) return;
    errors++;
    llvm::errs() << "FAIL " << what << " of " << pattern << ":\n  " << g << "\n  expected " << e << "\n";
}

struct Case {
    const char * pattern;
    const char * expected;      // (null: none)
};

// (H = (?:a*b)+c has no forward strategy, nor has (?:b*a)+d.  With * for +,
// the RE passes separate the alternative c, which has one.)
const Case Relaxed[] = {
    // Weakened: the fixed prefixes of the body.
    {"x(?=(?:a*b)+c)", "x(?=[ab])"},
    {"x(?=(?:a*b)*c)", "x(?:(?=[ab])|(?=c))"},
    {"x(?=[ab][abc](?:a*b)+c)", "x(?=[ab][abc])"},
    {"x(?=[ab]*(?:a*b)+c)", "x(?=[ab])"},
    // Strengthened: the alternatives with a forward strategy.
    {"x(?!(?:a*b)+c)", "x"},
    {"x(?!(?:a*b)+c|pq)", "x(?!pq)"},
    // Within a negative lookaround, the other way.
    {"(?<!x(?!(?:a*b)+c))y", "(?<!x(?![ab]))y"},
    {"(?<!z(?<!x(?=(?:a*b)+c)))y", "(?<!z(?<!x(?=[ab])))y"},
    // Without hard lookaheads, as it is.
    {"x(?=pq)", "x(?=pq)"},
};

// Where the first hard lookahead is tested.
const Case Reached[] = {
    {"[xy](?=(?:a*b)+c)z", "[xy]"},
    {"(?:[xy](?=(?:a*b)+c)|z)w", "[xy]"},
    {"[pq](?:[xy](?=(?:a*b)+c)[yz])+", "[pq](?:[xy][yz])*[xy]"},
    {"[pq](?:[xy](?=(?:a*b)+c)[yz])?z", "[pq][xy]"},
    {"[pq](?:[xy](?=(?:a*b)+c)|yz(?=(?:b*a)+d))", "[pq][xy]"},
    {"^(?=(?:a*b)+c)[ab]", "^"},
    // It may begin the RE: anywhere.
    {"(?=(?:a*b)+c)x", nullptr},
    {"(?:x|(?=(?:a*b)+c))y", nullptr},
    {"[xy]*(?=(?:a*b)+c)z", nullptr},
    // Within another lookaround.
    {"x(?<=y(?=(?:a*b)+c))z", nullptr},
};

}

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv);
    auto named = [](const char * pattern, HardLookaheadNamer & namer) {
        return namer.transformRE(prepared(RE_Parser::parse(pattern)).re);
    };
    for (const Case & c : Relaxed) {
        HardLookaheadNamer namer;
        check("relaxed RE", c.pattern, relaxLookaheads(named(c.pattern, namer), forward), c.expected);
    }
    for (const Case & c : Reached) {
        HardLookaheadNamer namer;
        RE * const re = named(c.pattern, namer);
        if (namer.mNames.empty()) {
            errors++;
            llvm::errs() << "FAIL " << c.pattern << ": no hard lookahead\n";
            continue;
        }
        check("reach", c.pattern, lookaheadReach(re, namer.mNames.front()), c.expected);
    }
    if (errors == 0) {
        llvm::outs() << "re_relax_lookaheads: all tests passed\n";
    }
    return errors == 0 ? 0 : 1;
}
