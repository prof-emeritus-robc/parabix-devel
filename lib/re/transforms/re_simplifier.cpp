/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/transforms/re_simplifier.h>

#include <re/adt/adt.h>
#include <re/analysis/re_inspector.h>
#include <re/transforms/re_memoizing_transformer.h>

#include <re/adt/memoization.h>
#include <util/small_flat_set.hpp>

using namespace llvm;

namespace re {

// The alternatives of an alternation, in the structural order of the
// memoizer: the order of an alternation then does not depend on the
// addresses of its alternatives (which vary between runs, and would vary the
// names of the kernels compiled from it).
using Set = SmallFlatSet<RE *, 16, MemoizerComparator>;
using List = std::vector<RE *>;

struct RE_Simplifier final : public RE_MemoizingTransformer {

RE * transformAlt(Alt * alt) override {
    Set set;
    set.reserve(alt->size());
    for (RE * item : *alt) {
        item = transform(item);
        if (LLVM_UNLIKELY(isa<Alt>(item))) {
            const Alt & alt = *cast<Alt>(item);
            set.reserve(set.size() + alt.size());
            set.insert(alt.begin(), alt.end());
        }  else {
            set.insert(item);
        }
    }
    return makeAlt(set.begin(), set.end());
}

RE * transformSeq(Seq * seq) override {
    List list;
    list.reserve(seq->size());
    for (RE * item : *seq) {
        item = transform(item);
        if (LLVM_UNLIKELY(isa<Seq>(item) && cast<Seq>(item)->empty())) {
            continue;
        }
        list.push_back(item);
    }
    return makeSeq(list.begin(), list.end());
}

// A String is the Seq of its singleton CCs: an empty String is the empty Seq
// (removed from sequences), and a String of one CC is that CC.
RE * transformString(String * s) override {
    if (s->empty()) return makeSeq();
    if (s->size() == 1) return transform(makeCC((*s)[0]));
    return s;
}

RE * transformName(Name * nm) override {
    nm->setDefinition(transform(nm->getDefinition()));
    return nm;
}

RE_Simplifier() : RE_MemoizingTransformer("Simplifier") { }

};

RE * simplifyRE(RE * re) {
    return RE_Simplifier().transformRE(re);
}
}
