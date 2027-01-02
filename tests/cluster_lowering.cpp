/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Regular expressions in grapheme mode as expressions over an alphabet of grapheme
//  clusters (resolveModesToClusters), and the alphabets, one for each mapping of the
//  surrogates.  No pipeline is compiled.

#include <re/adt/adt.h>
#include <re/adt/memoization.h>
#include <re/alphabet/cluster_alphabet.h>
#include <re/alphabet/multiplex_CCs.h>
#include <re/analysis/re_analysis.h>
#include <re/parse/parser.h>
#include <re/printer/re_printer.h>
#include <re/transforms/relax_lookaheads.h>
#include <re/unicode/regex_passes.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/raw_ostream.h>
#include <climits>
#include <string>
#include <vector>

using namespace re;
using cc::ClusterAlphabet;

namespace {

unsigned errors = 0;

void expect(const std::string & what, const std::string & got, const std::string & expected) {
    if (got == expected) return;
    errors++;
    llvm::errs() << "FAIL " << what << "\n     got " << got << "\nexpected " << expected << "\n";
}

void check(const std::string & what, bool holds) {
    expect(what, holds ? "yes" : "no", "yes");
}

const std::u32string EAcute = U"e\u0301", AAcute = U"a\u0301";

//  The same mapping is one alphabet; any other is another, and so are all that is made from it.
void alphabets() {
    const ClusterAlphabet * const e = ClusterAlphabet::get({{EAcute}});
    check("the same mapping is the same alphabet", e == ClusterAlphabet::get({{EAcute}}));
    const std::vector<const ClusterAlphabet *> all = {
        e, ClusterAlphabet::get({}), ClusterAlphabet::get({{AAcute}}), ClusterAlphabet::get({{AAcute, EAcute}}),
        ClusterAlphabet::get({{AAcute}, {EAcute}}), ClusterAlphabet::get({{EAcute}, {AAcute}}),
        ClusterAlphabet::get({{U"e\u0301\u0301"}})};
    const codepoint_t D801 = ClusterAlphabet::OtherClusters + 1;
    for (const ClusterAlphabet * const a : all) {
        for (const ClusterAlphabet * const b : all) {
            if (a == b) continue;
            const std::string what = a->describe() + " and " + b->describe() + ": ";
            check(what + "names", a->getName() != b->getName());
            CC * const x = makeCC(D801, a);
            CC * const y = makeCC(D801, b);
            check(what + "names of CCs", x->canonicalName() != y->canonicalName());
            MemoizerComparator less;
            check(what + "CCs as REs", less(x, y) != less(y, x));
            // The codes of a multiplexed alphabet, and the kernel that computes them.
            auto * const p = cc::makeMultiplexedAlphabet("mpx", {x});
            auto * const q = cc::makeMultiplexedAlphabet("mpx", {y});
            check(what + "multiplexed signatures", p->getPartitionSignature() != q->getPartitionSignature());
            check(what + "multiplexed basis", p->getMultiplexedCCs()[0]->canonicalName() != q->getMultiplexedCCs()[0]->canonicalName());
        }
    }
    const ClusterAlphabet * const both = ClusterAlphabet::get({{AAcute}, {EAcute}});
    check("codes", (both->codeOf(U"e") == 'e') && (both->codeOf(AAcute) == D801) && (both->codeOf(EAcute) == D801 + 1) &&
                   (both->codeOf(U"x\u0301") == ClusterAlphabet::OtherClusters));
}

struct Form {
    const char * pattern;
    const char * mapping;   // or the reason that there is none
    const char * re;        // with the name of the alphabet as Clusters
};

const Form Forms[] = {
    // . is every cluster, and a negated class has all those of several code points.
    {R"((?g).)", "d800 others",
     R"(Any(Clusters))"},
    {R"((?g)[^x])", "d800 others",
     R"(CC "Clusters_0_77,79_10ffff" )"},
    {R"((?g)[^a\q{x\u{323}}])", "d800 others, d801 {78.323}",
     R"(CC "Clusters_0_60,62_d800,d802_10ffff" )"},
    {R"((?g)[a\q{e\u{301}}&&[^a]])", "d800 others, d801 {65.301}",
     R"(CC "Clusters_d801" )"},
    {R"((?g)[^a\q{}])", "d800 others",
     R"(CC "Clusters_0_60,62_10ffff" )"},
    // A string has a code if it is in other classes than the rest, with those alike.
    {R"((?g)e\u{301}x)", "d800 others, d801 {65.301}",
     R"((Seq[CC "Clusters_d801" ,CC "Clusters_78" ]))"},
    {R"((?g:[a\q{e\u{301}|x\u{323}}]|[^a\q{e\u{301}|x\u{323}}]))", "d800 others",
     R"(Any(Clusters))"},
    {R"((?g:[a\q{e\u{301}}][^a\q{e\u{301}|x\u{323}}]))", "d800 others, d801 {65.301}, d802 {78.323}",
     R"((Seq[CC "Clusters_61,d801" ,CC "Clusters_0_60,62_d800,d803_10ffff" ]))"},
    {R"((?g:e\u{301}|a\u{301}))", "d800 others, d801 {61.301 65.301}",
     R"(CC "Clusters_d801" )"},
    // A literal of several clusters, a string of a class of several, and CR LF.
    {R"((?g)\u{1F1E8}\u{1F1E6}\u{1F1E8})", "d800 others, d801 {1f1e8.1f1e6}",
     R"((Seq[CC "Clusters_d801" ,CC "Clusters_1f1e8" ]))"},
    {R"((?g)[a\q{e\u{301}|xy}])", "d800 others, d801 {65.301}",
     R"((Alt[(Seq[CC "Clusters_78" ,CC "Clusters_79" ]),CC "Clusters_61,d801" ]))"},
    {R"((?g)\r\n)", "d800 others, d801 {d.a}",
     R"(CC "Clusters_d801" )"},
    // A literal under case insensitivity, and a class before a mark, which is not one.
    {R"((?gi)e\u{301})", "d800 others, d801 {45.301 65.301}",
     R"(CC "Clusters_d801" )"},
    {R"((?g)[eE]\u{301})", "d800 others",
     R"((Seq[CC "Clusters_45,65" ,CC "Clusters_301" ]))"},
    // Surrogates of the user are of no cluster.
    {R"((?g:[\x{D800}a]))", "d800 others",
     R"(CC "Clusters_61" )"},
    {R"((?g:[^\x{D800}-\x{DFFF}b]))", "d800 others",
     R"(CC "Clusters_0_61,63_10ffff" )"},
    // Boundaries.
    {R"((?g)\b{g}a)", "d800 others",
     R"(CC "Clusters_61" )"},
    {R"((?g)a\b{w})", "d800 others",
     R"((Seq[CC "Clusters_61" ,Boundary(w)]))"},
    // \X, in the mode or as the only item.
    {R"((?g)\X{3})", "d800 others",
     R"(Rep(Any(Clusters),3,3))"},
    {R"(^\X{2,40}$)", "d800 others",
     R"((Seq[Start,Rep(Any(Clusters),2,40),End]))"},
    // Passes after the lowering: a possessive repetition, resolved by its classes.
    {R"((?g)a++.)", "d800 others",
     R"((Seq[Rep(CC "Clusters_61" ,1,Unbounded),CC "Clusters_0_60,62_10ffff" ]))"},
    {R"((?g)a(?=.e\u{301}))", "d800 others, d801 {65.301}",
     R"((Seq[CC "Clusters_61" ,LookAheadAssertion((Seq[Any(Clusters),CC "Clusters_d801" ]))]))"},
    // REs that have no such form.
    {R"((?g:.)a)", "an item outside grapheme mode", ""},
    {R"((?g)x?\B{g})", "\\B{g}, which holds within a cluster", ""},
    {R"(a)", "an item outside grapheme mode", ""},
    {R"((?g)(.)\1)", "a back reference", ""},
    {R"((?gi)e\u{345})", "a literal whose case variants are divided into clusters differently", ""},
    {R"((?gK)é)", "compatibility equivalents", ""},
};

std::string replaced(std::string s, const std::string & from, const std::string & to) {
    for (size_t i = s.find(from); i != std::string::npos; i = s.find(from, i + to.size())) s.replace(i, from.size(), to);
    return s;
}

}

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv);
    alphabets();
    for (const Form & f : Forms) {
        const ClusterRE c = resolveModesToClusters(RE_Parser::parse(f.pattern));
        expect(std::string(f.pattern) + " mapping", c.re ? c.alphabet->describe() : c.failure, f.mapping);
        const std::string printed = c.re ? replaced(Printer_RE::PrintRE(c.re), c.alphabet->getName(), "Clusters") : "";
        expect(std::string(f.pattern) + " form", printed, f.re);
    }
    //  The analyses take a cluster as one character.
    RE * const counted = resolveModesToClusters(RE_Parser::parse("(?g)(?:.|e\\u{301}|[^x]){3,8}x\\u{323}")).re;
    check("length", counted && (getLengthRange(counted, &cc::Unicode) == std::make_pair(4, 9)));
    //  A class made by an analysis (the characters that can begin a match) is of the same alphabet.
    const ClusterRE begun = resolveModesToClusters(RE_Parser::parse("(?g)[a\\q{e\u{301}}]+x"));
    const std::vector<FixedPrefix> prefixes = fixedPrefixes(begun.re);
    const CC * const first = (prefixes.size() == 1) ? llvm::dyn_cast<CC>(prefixes[0].re) : nullptr;
    check("first characters", first && (first->getAlphabet() == begun.alphabet) && first->contains(begun.alphabet->codeOf(EAcute)));
    //  Of codepoints, a cluster has one or more without limit, whatever the class or its alphabet.
    const auto unitLengths = [](RE * re) { return getLengthRange(re, &cc::ClusterUnits); };
    check("codepoints of clusters", counted && (unitLengths(counted) == std::make_pair(4, INT_MAX)));
    check("codepoints of a string", unitLengths(RE_Parser::parse("abc")) == std::make_pair(3, INT_MAX));
    check("codepoints of any", unitLengths(makeAny()) == std::make_pair(1, INT_MAX));
    check("codepoints of nothing", unitLengths(makeStart()) == std::make_pair(0, 0));
    //  The modes that have an index stream.
    check("indexed modes", cc::isIndexed(&cc::Unicode, &cc::UTF8) && cc::isIndexed(&cc::Unicode, &cc::ClusterUnits));
    check("modes not indexed", !cc::isIndexed(&cc::UTF8, &cc::UTF8) && !cc::isIndexed(&cc::Unicode, &cc::Unicode));
    llvm::errs() << "cluster_lowering: " << errors << " errors\n";
    return errors ? 1 : 0;
}
