/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Combining repetition levels (re::makeRep), the star normal form and the
//  minimizer. The languages of random nested repetitions are compared before and
//  after, as the sets of their strings over a, b and c up to a maximum length, and
//  some results are compared with the REs expected. No pipeline is compiled.

#include <re/adt/adt.h>
#include <re/adt/memoization.h>
#include <re/parse/parser.h>
#include <re/printer/re_printer.h>
#include <re/transforms/re_minimizer.h>
#include <re/transforms/re_star_normal.h>
#include <re/transforms/resolve_possessive.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/raw_ostream.h>
#include <algorithm>
#include <random>
#include <set>
#include <string>
#include <vector>

using namespace llvm;
using namespace re;

namespace {

unsigned errors = 0;

codegen::OptionCategory testOptions("re_star_normal Options", "re_star_normal options.");
// (The default keeps the test under a second; more find rarer cases.)
cl::opt<unsigned> RandomCount("random-res", cl::init(2000), cl::desc("The number of random REs compared"), cl::cat(testOptions));

constexpr unsigned MaxLength = 5;

using Language = std::set<std::string>;

Language concatenate(const Language & A, const Language & B) {
    Language r;
    for (const std::string & a : A) {
        for (const std::string & b : B) {
            if (a.size() + b.size() <= MaxLength) r.insert(a + b);
        }
    }
    return r;
}

Language languageOf(const RE * re) {
    Language r;
    if (const CC * cc = dyn_cast<CC>(re)) {
        for (char c = 'a'; c <= 'c'; c++) {
            if (cc->contains(c)) r.insert(std::string(1, c));
        }
    } else if (const String * s = dyn_cast<String>(re)) {
        std::string t;
        for (const char32_t c : *s) t.push_back(static_cast<char>(c));
        if (t.size() <= MaxLength) r.insert(t);
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        r.insert("");
        for (const RE * e : *seq) r = concatenate(r, languageOf(e));
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * e : *alt) {
            const Language s = languageOf(e);
            r.insert(s.begin(), s.end());
        }
    } else if (const Group * g = dyn_cast<Group>(re)) {
        return languageOf(g->getRE());
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        const Language body = languageOf(rep->getRE());
        const int lb = rep->getLB();
        const int ub = rep->getUB();
        // Each power is the set of the strings of exactly k repetitions. After enough of
        // them, the powers of any body here repeat: only the empty string adds no length.
        Language power{""};
        for (int k = 0; (ub == Rep::UNBOUNDED_REP) || (k <= ub); k++) {
            if (k >= lb) r.insert(power.begin(), power.end());
            Language next = concatenate(power, body);
            if ((next == power) || next.empty()) {
                if (k < lb) r = next;
                break;
            }
            if ((k > lb) && (k > static_cast<int>(2 * MaxLength))) break;
            power = std::move(next);
        }
    } else {
        report_fatal_error("unexpected RE in the star normal form test");
    }
    return r;
}

unsigned starHeight(const RE * re) {
    unsigned h = 0;
    if (const Seq * seq = dyn_cast<Seq>(re)) {
        for (const RE * e : *seq) h = std::max(h, starHeight(e));
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * e : *alt) h = std::max(h, starHeight(e));
    } else if (const Group * g = dyn_cast<Group>(re)) {
        h = starHeight(g->getRE());
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        h = starHeight(rep->getRE()) + (rep->getUB() == Rep::UNBOUNDED_REP);
    }
    return h;
}

void check(RE * const original, RE * const result, const char * what) {
    if (languageOf(original) != languageOf(result)) {
        errors++;
        errs() << "FAIL " << what << " changes the language of " << Printer_RE::PrintRE(original)
               << "\n     to that of " << Printer_RE::PrintRE(result) << "\n";
    }
}

std::mt19937 rng(1);

unsigned random(const unsigned n) {
    return static_cast<unsigned>(rng() % n);
}

const std::pair<int, int> Bounds[] = {
    {0, Rep::UNBOUNDED_REP}, {0, Rep::UNBOUNDED_REP}, {0, Rep::UNBOUNDED_REP},
    {1, Rep::UNBOUNDED_REP}, {1, Rep::UNBOUNDED_REP}, {1, Rep::UNBOUNDED_REP},
    {0, 1}, {0, 1}, {2, Rep::UNBOUNDED_REP}, {2, 3}, {3, 4}, {0, 2}, {1, 2}, {2, 2}, {0, 0}};

//  A random RE with no simplification but that of the constructors, where combine
//  is set, or none at all.
RE * randomRE(const unsigned depth, const bool combine) {
    const unsigned k = random(20);
    if ((depth == 0) || (k < 3)) {
        return makeCC(static_cast<codepoint_t>('a' + random(3)));
    }
    if (k < 12) {
        std::vector<RE *> items;
        const unsigned n = 2 + (random(3) == 0);
        for (unsigned i = 0; i < n; i++) items.push_back(randomRE(depth - 1, combine));
        return (k < 8) ? makeSeq(items.begin(), items.end()) : makeAlt(items.begin(), items.end());
    }
    RE * const body = randomRE(depth - 1, combine);
    const auto bounds = Bounds[random(sizeof(Bounds) / sizeof(Bounds[0]))];
    return combine ? makeRep(body, bounds.first, bounds.second) : Rep::Create(body, bounds.first, bounds.second);
}

void randomREs(const unsigned count) {
    unsigned before = 0;
    unsigned after = 0;
    for (unsigned i = 0; i < count; i++) {
        // makeRep is checked by building the same RE with and without it.
        const std::mt19937 state = rng;
        RE * const original = randomRE(5, false);
        rng = state;
        RE * const combined = randomRE(5, true);
        check(original, combined, "makeRep");
        RE * const normal = convertToStarNormalForm(original);
        check(original, normal, "star normal form");
        check(original, convertToStarNormalForm(combined), "makeRep and star normal form");
        check(original, minimizeRE(normal), "star normal form and the minimizer");
        if (starHeight(normal) > starHeight(original)) {
            errors++;
            errs() << "FAIL star height of " << Printer_RE::PrintRE(original) << " raised by "
                   << Printer_RE::PrintRE(normal) << "\n";
        }
        before += starHeight(original);
        after += starHeight(normal);
    }
    errs() << count << " random REs: total star height " << before << ", in star normal form " << after << "\n";
}

struct Case {
    const char * re;
    const char * expected;     // an RE with the same result
};

//  The result of parsing (with makeRep), star normal form and the minimizer.
const Case Cases[] = {
    // nullable bodies
    {"(?:a*b*)*", "[ab]*"},
    {"(?:a*|b*)*", "[ab]*"},
    {"(?:a*|b*)+", "[ab]*"},
    {"(?:a*b*){3,}", "[ab]*"},
    {"(?:(?:a?b?)+c?)*", "[abc]*"},
    {"(?:a{0,3}b{0,2})*", "[ab]*"},
    // X+ as an alternative
    {"(?:a+|b)*", "[ab]*"},
    {"(?:a+|b)+", "[ab]+"},
    {"(?:(?:ab)+|c)*", "(?:ab|c)*"},
    // adjacent repetitions
    {"(?:aa*)*", "a*"},
    {"(?:a*a|b)*", "[ab]*"},
    {"(?:aa{2,3}|b)*", "(?:a{3,4}|b)*"},
    // directly nested repetitions
    {"(?:(?:ab)+)+", "(?:ab)+"},
    {"(?:(?:ab){2,3})*", "(?:(?:ab){2,}|)"},
    {"(?:(?:ab){2,3}){4}", "(?:ab){8,12}"},
    // no change: the body is not nullable
    {"(?:a*b)*", "(?:a*b)*"},
    {"(?:a{2}|b)*", "(?:a{2}|b)*"},
};

RE * parse(const std::string & s) {
    return RE_Parser::parse(s);
}

void cases() {
    auto print = [](const char * s) {
        return Printer_RE::PrintRE(minimizeRE(convertToStarNormalForm(resolvePossessiveQuantifiers(parse("^" + std::string(s) + "$")))));
    };
    for (const Case & c : Cases) {
        const std::string result = print(c.re);
        const std::string expected = print(c.expected);
        if (result != expected) {
            errors++;
            errs() << "FAIL " << c.re << ": " << result << ", not " << expected << " (" << c.expected << ")\n";
        }
    }
    auto expect = [](const char * what, const bool ok) {
        if (!ok) {
            errors++;
            errs() << "FAIL " << what << "\n";
        }
    };
    RE * const a = makeCC('a');
    RE * const X = makeAlt({makeSeq({makeCC('a'), makeCC('b')}), makeCC('c')});
    // Combining must not need more copies of the body than there are: X{4,5}{0,} has gaps
    // up to X{12}, so X{12,} would be needed.
    RE * r = makeRep(makeRep(X, 4, 5), 0, Rep::UNBOUNDED_REP);
    expect("X{4,5}{0,} is kept", isa<Rep>(r) && isa<Rep>(cast<Rep>(r)->getRE()));
    // (For a class, the higher bound costs nothing.)
    r = makeRep(makeRep(a, 4, 5), 0, Rep::UNBOUNDED_REP);
    expect("a{4,5}{0,} is split", isa<Alt>(r));
    // No repetitions.
    expect("(a*){0} is empty", isEmptySeq(makeRep(makeRep(a, 0, Rep::UNBOUNDED_REP), 0, 0)));
    expect("(empty set)* is empty", isEmptySeq(makeRep(makeAlt(), 0, Rep::UNBOUNDED_REP)));
    // Equal REs of many nested levels (compared in linear time: 2^100 steps would not finish).
    auto nested = [](RE * re) {
        for (unsigned i = 0; i < 100; i++) {
            re = Rep::Create(Seq::Create({re, makeCC('b')}), 1, Rep::UNBOUNDED_REP);
        }
        return re;
    };
    MemoizerComparator less;
    expect("equal nested REs", !less(nested(a), nested(makeCC('a'))));
    expect("nested REs in order", less(nested(a), nested(makeCC('c'))) && !less(nested(makeCC('c')), nested(a)));
    // A body with a capture and a reference to it is left as it is.
    RE * const capture = makeCapture("x", makeRep(a, 0, 1));
    RE * const captured = makeRep(makeSeq({capture, makeRep(makeReference("x", cast<Capture>(capture), 0), 0, 1)}), 0, Rep::UNBOUNDED_REP);
    expect("captures are kept", convertToStarNormalForm(captured) == captured);
}

}

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions});
    cases();
    randomREs(RandomCount);
    if (errors) {
        errs() << errors << " errors\n";
        return 1;
    }
    errs() << "All tests passed\n";
    return 0;
}
