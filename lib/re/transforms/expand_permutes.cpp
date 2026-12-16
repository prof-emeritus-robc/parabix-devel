#include <re/adt/adt.h>
#include <re/analysis/permute_terms.h>
#include <re/transforms/re_transformer.h>
#include <re/transforms/expand_permutes.h>
#include <re/printer/re_printer.h>
#include <re/transforms/to_utf8.h>
#include <ucd/utf/utf_encoder.h>
#include <llvm/Support/ErrorHandling.h>
#include <map>

using namespace llvm;

namespace re {

//
//  A permutation phrase of k terms t1, ..., tk (doc/parabix-regex.md §7.1),
//  with the terms of an ordered group a<b counted separately, is matched as
//
//      D{k} (?<= t1 D{0,k-1}) ... (?<= tk D{0,k-1})
//
//  where D is the alternation of the terms.  The terms are suffix-disjoint
//  concatenations of character classes (see checkPermuteTerms): at most one
//  term matches the text ending at any position, so the text before a
//  position p divides into terms in only one way, read back from p.  D{k}
//  then matches the last k of those pieces, and each lookbehind requires its
//  term to be one of them; k pieces holding k distinct terms hold each term
//  once.  For a term tm after the first of an ordered group, the pieces after
//  it may not be the terms before it in the group:
//
//      (?<= tm D' {0,k-1})    with D' = D (?<! t1 | ... | tm-1)
//
//  (a piece ending where one of those terms ends is that term).  Each term
//  then precedes tm, as each occurs once among the k pieces.
//
//  D occurs about k^2 times, so its terms of two or more characters are
//  grouped by length (in characters and in UTF-8 code units) into names
//  (PermutePiecePrefix) whose definitions are compiled once, as externals of
//  fixed length.  Terms whose classes have characters of several UTF-8
//  lengths, and terms of one character, are left in D as written.
//

static int utf8Length(const CC * cc) {
    UTF_Encoder UTF8_Encoder(8);
    const int lo = UTF8_Encoder.encoded_length(cc->min_codepoint());
    const int hi = UTF8_Encoder.encoded_length(cc->max_codepoint());
    return (lo == hi) ? lo : 0;
}

static RE * termRE(const std::vector<CC *> & t) {
    return makeSeq(t.begin(), t.end());
}

// The alternation D of the terms, as described above.
static RE * pieces(const std::vector<std::vector<CC *>> & terms) {
    std::vector<RE *> alts;
    CC * singles = nullptr;
    std::map<std::pair<size_t, int>, std::vector<RE *>> groups;
    for (const auto & t : terms) {
        if (t.size() == 1) {
            singles = singles ? makeCC(singles, t.front()) : t.front();
            continue;
        }
        int bytes = 0;
        for (const CC * cc : t) {
            const int b = utf8Length(cc);
            if (b == 0) { bytes = 0; break; }
            bytes += b;
        }
        if (bytes == 0) {
            alts.push_back(termRE(t));
        } else {
            groups[{t.size(), bytes}].push_back(termRE(t));
        }
    }
    if (singles) alts.insert(alts.begin(), singles);
    for (auto & g : groups) {
        RE * const defn = makeAlt(g.second.begin(), g.second.end());
        alts.push_back(makeName(PermutePiecePrefix + Printer_RE::PrintRE(defn), defn));
    }
    return makeAlt(alts.begin(), alts.end());
}

class ExpandPermutes final : public RE_Transformer {
public:
    ExpandPermutes() : RE_Transformer("ExpandPermutes") {}
    RE * transformPermute(Permute * p) override;
};

RE * ExpandPermutes::transformPermute(Permute * p) {
    // The terms, with the ordered groups as ranges of them.
    std::vector<RE *> flattened;
    std::vector<std::pair<size_t, size_t>> groups;
    for (RE * perm : *p) {
        const size_t first = flattened.size();
        if (Interleavable * s = dyn_cast<Interleavable>(perm)) {
            for (RE * term : *s) flattened.push_back(term);
        } else {
            flattened.push_back(perm);
        }
        groups.emplace_back(first, flattened.size());
    }
    std::vector<std::vector<CC *>> terms;
    const std::string failure = checkPermuteTerms(flattened, terms);
    if (!failure.empty()) {
        report_fatal_error(Twine(failure));
    }
    const size_t k = terms.size();
    RE * const D = pieces(terms);
    std::vector<RE *> clauses;
    clauses.push_back(makeRep(D, k, k));
    for (const auto & g : groups) {
        std::vector<RE *> prior;
        for (size_t i = g.first; i < g.second; i++) {
            RE * const t = termRE(terms[i]);
            RE * rest = D;
            if (!prior.empty()) {
                rest = makeSeq({D, makeNegativeLookBehindAssertion(makeAlt(prior.begin(), prior.end()))});
            }
            clauses.push_back(makeLookBehindAssertion(makeSeq({t, makeRep(rest, 0, k - 1)})));
            prior.push_back(t);
        }
    }
    return makeSeq(clauses.begin(), clauses.end());
}

RE * expandPermutes(RE * r) {
    return ExpandPermutes().transformRE(r);
}

class PermutePiecesToUTF8 final : public RE_Transformer {
public:
    PermutePiecesToUTF8() : RE_Transformer("PermutePiecesToUTF8") {}
protected:
    RE * transformName(Name * n) override {
        const std::string name = n->getFullName();
        if ((name.compare(0, PermutePiecePrefix.size(), PermutePiecePrefix) != 0) || (n->getDefinition() == nullptr)) {
            return n;
        }
        auto f = mConverted.find(name);
        if (f != mConverted.end()) return f->second;
        Name * const converted = makeName(name, toUTF8(n->getDefinition()));
        mConverted.emplace(name, converted);
        return converted;
    }
private:
    std::map<std::string, Name *> mConverted;
};

RE * convertPermutePiecesToUTF8(RE * r) {
    return PermutePiecesToUTF8().transformRE(r);
}

}
