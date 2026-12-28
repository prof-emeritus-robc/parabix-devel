/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/transforms/re_star_normal.h>
#include <re/transforms/re_transformer.h>
#include <re/adt/adt.h>
#include <re/adt/memoization.h>
#include <re/analysis/nullable.h>
#include <re/analysis/re_inspector.h>
#include <climits>
#include <vector>

using namespace llvm;

namespace re {

namespace {

struct CaptureFinder final : public RE_Inspector {
    bool found = false;
    CaptureFinder() : RE_Inspector(NameProcessingMode::ProcessDefinition) {}
    void inspectCapture(Capture *) override { found = true; }
    void inspectReference(Reference *) override { found = true; }
};

bool hasCaptureOrReference(RE * const re) {
    CaptureFinder f;
    f.inspectRE(re);
    return f.found;
}

bool isStandardRep(const RE * const re) {
    return isa<Rep>(re) && (cast<Rep>(re)->getKind() == Rep::Kind::Standard);
}

}

class RE_Star_Normal final : public RE_Transformer {
public:
    RE_Star_Normal(RE * re) : RE_Transformer("StarNormal"), mHasCaptures(hasCaptureOrReference(re)) {}
    RE * transformRep(Rep * rep) override;
    RE * transformSeq(Seq * seq) override;
private:
    static RE * starBody(RE * re);
    static RE * joined(RE * a, RE * b);
    const bool mHasCaptures;
    unsigned mRepDepth = 0;
};

//  For an RE H, an RE H' with fewer nested repetitions such that H'* = H*:
//
//      (A|B)' = A'|B'
//      (A B)' = A'|B'     if A and B are both nullable; otherwise A B
//      X{l,u}' = X'       if l <= 1 or X is nullable; otherwise X{l,u}
//
//  and the empty sequence and X{0} have no strings to add (the empty set).
//  Also, if H is not nullable, H'{l,} = H{l,} for any l: the only change is then of
//  alternatives X{1,u} to X.
RE * RE_Star_Normal::starBody(RE * const re) {
    if (Alt * const alt = dyn_cast<Alt>(re)) {
        std::vector<RE *> items;
        bool changed = false;
        for (RE * e : *alt) {
            RE * const e1 = starBody(e);
            changed |= (e1 != e);
            items.push_back(e1);
        }
        return changed ? makeAlt(items.begin(), items.end()) : re;
    } else if (Seq * const seq = dyn_cast<Seq>(re)) {
        if (isNullable(re)) {
            std::vector<RE *> items;
            for (RE * e : *seq) {
                items.push_back(starBody(e));
            }
            return makeAlt(items.begin(), items.end());
        }
    } else if (String * const s = dyn_cast<String>(re)) {
        // An empty String is the empty Seq.
        if (s->empty()) return makeAlt();
    } else if (isStandardRep(re)) {
        Rep * const rep = cast<Rep>(re);
        if (rep->getUB() == 0) return makeAlt();
        if ((rep->getLB() <= 1) || isNullable(rep->getRE())) {
            return starBody(rep->getRE());
        }
    }
    return re;
}

//  X{l,u} X{m,v} = X{l+m,u+v}, where X alone is X{1,1}; nullptr if a and b are not
//  repetitions of the same RE, or neither is a repetition.
RE * RE_Star_Normal::joined(RE * const a, RE * const b) {
    const Rep * const r1 = isStandardRep(a) ? cast<Rep>(a) : nullptr;
    const Rep * const r2 = isStandardRep(b) ? cast<Rep>(b) : nullptr;
    auto same = [](const RE * const x, const RE * const y) {
        MemoizerComparator less;
        return (x == y) || (!less(x, y) && !less(y, x));
    };
    auto join = [](RE * const x, const int64_t l, const int64_t u, const int64_t m, const int64_t v) -> RE * {
        const bool unbounded = (u == Rep::UNBOUNDED_REP) || (v == Rep::UNBOUNDED_REP);
        if ((l + m > INT_MAX) || (!unbounded && (u + v > INT_MAX))) return nullptr;
        return makeRep(x, l + m, unbounded ? static_cast<int64_t>(Rep::UNBOUNDED_REP) : (u + v));
    };
    if (r1 && r2 && same(r1->getRE(), r2->getRE())) {
        return join(r1->getRE(), r1->getLB(), r1->getUB(), r2->getLB(), r2->getUB());
    } else if (r1 && same(r1->getRE(), b)) {
        return join(b, r1->getLB(), r1->getUB(), 1, 1);
    } else if (r2 && same(a, r2->getRE())) {
        return join(a, 1, 1, r2->getLB(), r2->getUB());
    }
    return nullptr;
}

//  Within a repetition, adjacent repetitions of the same RE are joined, since the
//  result may combine with the repetition: (aa*)* is (a+)*.
RE * RE_Star_Normal::transformSeq(Seq * seq) {
    RE * const re = RE_Transformer::transformSeq(seq);
    if ((mRepDepth == 0) || mHasCaptures || !isa<Seq>(re)) {
        return re;
    }
    std::vector<RE *> items;
    for (RE * e : *cast<Seq>(re)) {
        RE * const j = items.empty() ? nullptr : joined(items.back(), e);
        if (j) {
            items.back() = j;
        } else {
            items.push_back(e);
        }
    }
    if (items.size() == cast<Seq>(re)->size()) return re;
    return makeSeq(items.begin(), items.end());
}

RE * RE_Star_Normal::transformRep(Rep * rep) {
    RE * const e0 = rep->getRE();
    mRepDepth++;
    RE * e = transform(e0);
    mRepDepth--;
    int lb = rep->getLB();
    const int ub = rep->getUB();
    //  (What a capture holds and a reference matches depend on how the body matched.)
    if ((rep->getKind() == Rep::Kind::Standard) && !(mHasCaptures && hasCaptureOrReference(e))) {
        if (isNullable(e)) {
            //  Any number of the repetitions may match the empty string.
            lb = 0;
            if (ub == 1) return e;
        }
        if (ub == Rep::UNBOUNDED_REP) {
            e = starBody(e);
        }
    }
    if ((e == e0) && (lb == rep->getLB())) return rep;
    return makeRep(e, lb, ub, rep->getKind());
}

RE * convertToStarNormalForm(RE * re) {
    return RE_Star_Normal(re).transformRE(re);
}

}
