/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/transforms/inline_grammar_rules.h>

#include <re/adt/adt.h>
#include <re/transforms/re_transformer.h>
#include <llvm/Support/Casting.h>
#include <algorithm>
#include <map>
#include <utility>
#include <vector>

using namespace llvm;

namespace re {

namespace {

bool isASCIILetter(const codepoint_t c) {
    return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
}

//  The set with the ASCII case partners of its letters.
UCD::UnicodeSet asciiCaseFolded(const UCD::UnicodeSet & s) {
    const codepoint_t shift = 'a' - 'A';
    UCD::UnicodeSet folded(s);
    for (const interval_t & i : s) {
        codepoint_t lo = std::max<codepoint_t>(lo_codepoint(i), 'A');
        codepoint_t hi = std::min<codepoint_t>(hi_codepoint(i), 'Z');
        if (lo <= hi) folded.insert_range(lo + shift, hi + shift);
        lo = std::max<codepoint_t>(lo_codepoint(i), 'a');
        hi = std::min<codepoint_t>(hi_codepoint(i), 'z');
        if (lo <= hi) folded.insert_range(lo - shift, hi - shift);
    }
    return folded;
}

class GrammarRuleInliner final : public RE_Transformer {
public:
    GrammarRuleInliner() : RE_Transformer("InlineGrammarRules") {}
protected:
    RE * transformName(Name * name) override {
        if (!name->isGrammarRule()) return name;
        if (mFolding) return inlined(name, true);
        if (mCaseInsensitive) {
            //  Folded by the grammar (ASCII), and protected from the Unicode
            //  folding of the case-insensitive mode.
            return makeGroup(Group::Mode::CaseInsensitiveMode, inlined(name, true), Group::Sense::Off);
        }
        return inlined(name, false);
    }
    RE * transformGroup(Group * g) override {
        if (g->getMode() != Group::Mode::CaseInsensitiveMode) return RE_Transformer::transformGroup(g);
        const bool outer = mCaseInsensitive;
        mCaseInsensitive = g->getSense() == Group::Sense::On;
        RE * const r = RE_Transformer::transformGroup(g);
        mCaseInsensitive = outer;
        return r;
    }
    RE * transformCC(CC * cc) override {
        //  The octets of a grammar of octets are the code units of the input.
        const cc::Alphabet * const a = (cc->getAlphabet() == &cc::Byte) ? &cc::UTF8 : cc->getAlphabet();
        if (mFolding) {
            UCD::UnicodeSet folded = asciiCaseFolded(*cc);
            if (!(folded == *cc)) return makeCC(std::move(folded), a);
        }
        return (a == cc->getAlphabet()) ? cc : makeCC(UCD::UnicodeSet(*cc), a);
    }
    RE * transformString(String * s) override {
        if (!mFolding) return s;
        bool letters = false;
        for (const char32_t c : *s) letters |= isASCIILetter(c);
        if (!letters) return s;
        std::vector<RE *> items;
        for (const char32_t c : *s) items.push_back(transformCC(makeCC(c)));
        return makeSeq(items.begin(), items.end());
    }
private:
    //  The definition of the rule, the rules it uses inlined in turn, folded
    //  by ASCII case if fold; each computed once.
    RE * inlined(Name * name, const bool fold) {
        const auto key = std::make_pair(static_cast<const Name *>(name), fold);
        const auto f = mInlined.find(key);
        if (f != mInlined.end()) return f->second;
        RE * const defn = name->getDefinition();
        if (defn == nullptr) UndefinedNameError(name);
        const bool outer = mFolding;
        mFolding = fold;
        RE * const r = transform(defn);
        mFolding = outer;
        mInlined.emplace(key, r);
        return r;
    }
    bool mCaseInsensitive = false;
    bool mFolding = false;
    std::map<std::pair<const Name *, bool>, RE *> mInlined;
};

}

RE * inlineGrammarRules(RE * re) {
    return GrammarRuleInliner().transformRE(re);
}

}
