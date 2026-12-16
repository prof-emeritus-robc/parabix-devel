/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/transforms/inline_grammar_rules.h>

#include <re/adt/adt.h>
#include <re/transforms/re_transformer.h>
#include <llvm/Support/Casting.h>
#include <map>

namespace re {

namespace {

class GrammarRuleInliner final : public RE_Transformer {
public:
    GrammarRuleInliner() : RE_Transformer("InlineGrammarRules") {}
protected:
    RE * transformName(Name * name) override {
        if (!name->isGrammarRule()) return name;
        const auto f = mInlined.find(name);
        if (f != mInlined.end()) return f->second;
        RE * const defn = name->getDefinition();
        if (defn == nullptr) UndefinedNameError(name);
        RE * const inlined = transform(defn);
        mInlined.emplace(name, inlined);
        return inlined;
    }
private:
    std::map<const Name *, RE *> mInlined;
};

}

RE * inlineGrammarRules(RE * re) {
    return GrammarRuleInliner().transformRE(re);
}

}
