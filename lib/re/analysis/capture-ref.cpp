/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/analysis/capture-ref.h>
#include <re/adt/adt.h>
#include <re/analysis/re_analysis.h>
#include <re/alphabet/alphabet.h>
#include <llvm/Support/raw_ostream.h>
#include <algorithm>
#include <limits.h>

using namespace llvm;

namespace re {

using CapturePostfixMap = std::map<std::string, std::vector<RE *>>;

void updateCaptures(RE * re, CapturePostfixMap & cm) {
    if (Seq * seq = dyn_cast<Seq>(re)) {
        for (RE * e : *seq) updateCaptures(e, cm);
    } else if (Capture * c = dyn_cast<Capture>(re)) {
        updateCaptures(c->getCapturedRE(), cm);
        cm[c->getName()] = std::vector<RE *>{};
    } else {
        for (auto & mapping : cm) {
            mapping.second.push_back(re);
        }
    }
}

namespace {

// The length of the matches of an RE in characters, or -1 if it varies.
int fixedLength(RE * re) {
    const auto r = getLengthRange(re, &cc::Unicode);
    return (r.first == r.second) ? r.first : -1;
}

// A reference within the body of a repetition: the offset of its text from the
// start of the body (-1 if it varies), and whether each repetition matches it.
struct Occurrence {
    Reference * ref;
    int offset;
    bool always;
};

void gatherOccurrences(RE * re, int offset, bool always, std::vector<Occurrence> & found) {
    if (Reference * ref = dyn_cast<Reference>(re)) {
        found.push_back(Occurrence{ref, offset, always});
    } else if (PropertyExpression * pe = dyn_cast<PropertyExpression>(re)) {
        if (Reference * ref = dyn_cast_or_null<Reference>(pe->getResolvedRE())) {
            found.push_back(Occurrence{ref, offset, always});
        }
    } else if (Capture * c = dyn_cast<Capture>(re)) {
        gatherOccurrences(c->getCapturedRE(), offset, always, found);
    } else if (Seq * seq = dyn_cast<Seq>(re)) {
        for (RE * e : *seq) {
            gatherOccurrences(e, offset, always, found);
            const int length = fixedLength(e);
            offset = ((offset < 0) || (length < 0)) ? -1 : (offset + length);
        }
    } else if (Alt * alt = dyn_cast<Alt>(re)) {
        for (RE * e : *alt) gatherOccurrences(e, offset, always && (alt->size() == 1), found);
    } else if (Rep * rep = dyn_cast<Rep>(re)) {
        const int length = fixedLength(rep->getRE());
        constexpr int Limit = 16;
        if ((rep->getLB() == rep->getUB()) && (rep->getUB() <= Limit) && (length >= 0)) {
            for (int i = 0; i < rep->getUB(); i++) {
                gatherOccurrences(rep->getRE(), (offset < 0) ? -1 : (offset + i * length), always, found);
            }
        } else {
            gatherOccurrences(rep->getRE(), (rep->getUB() == 1) ? offset : -1, false, found);
        }
    } else if (Diff * diff = dyn_cast<Diff>(re)) {
        gatherOccurrences(diff->getLH(), offset, false, found);
        gatherOccurrences(diff->getRH(), offset, false, found);
    } else if (Intersect * ix = dyn_cast<Intersect>(re)) {
        gatherOccurrences(ix->getLH(), offset, false, found);
        gatherOccurrences(ix->getRH(), offset, false, found);
    }
    // (The references of a lookaround are to its own captures.)
}

// Whether an RE has nothing but references to the capture named.
bool onlyReferences(RE * re, const std::string & name) {
    if (Reference * ref = dyn_cast<Reference>(re)) {
        return (ref->getName() == name) && (ref->getReferencedProperty() == UCD::identity);
    } else if (Seq * seq = dyn_cast<Seq>(re)) {
        return std::all_of(seq->begin(), seq->end(), [&](RE * e) {return onlyReferences(e, name);});
    } else if (Alt * alt = dyn_cast<Alt>(re)) {
        return std::all_of(alt->begin(), alt->end(), [&](RE * e) {return onlyReferences(e, name);});
    } else if (Rep * rep = dyn_cast<Rep>(re)) {
        return onlyReferences(rep->getRE(), name);
    }
    return false;
}

// Remove from info the references within the body of a repetition, to captures
// before it (those of cm), whose distance in the first repetition does not
// serve for the others.
void checkRepeatedReferences(RE * body, const CapturePostfixMap & cm, ReferenceInfo & info) {
    std::vector<Occurrence> found;
    gatherOccurrences(body, 0, true, found);
    const int length = fixedLength(body);
    for (const Occurrence & o : found) {
        const std::string name = o.ref->getName();
        if (cm.count(name) == 0) continue;
        auto f = info.twixtREs.find(o.ref->getInstanceName());
        if (f == info.twixtREs.end()) continue;
        const int captured = fixedLength(o.ref->getCapture());
        const int twixt = fixedLength(f->second);
        if ((captured < 0) || (twixt < 0)) continue;    // (not at a fixed distance)
        if ((twixt == 0) && onlyReferences(body, name)) continue;
        bool serves = false;
        if ((length >= 0) && (o.offset >= 0)) {
            // The text compared, from the start of the body: in the same
            // repetition (checked with an inner one), or in the previous one.
            const int target = o.offset - (captured + twixt);
            serves = (target >= 0) || std::any_of(found.begin(), found.end(), [&](const Occurrence & p) {
                return p.always && (p.offset == target + length) && (p.ref->getName() == name) &&
                    ((p.ref->getReferencedProperty() == UCD::identity) ||
                     (p.ref->getReferencedProperty() == o.ref->getReferencedProperty()));
            });
        }
        if (!serves) info.twixtREs.erase(f);
    }
}

}

void update1reference(Reference * ref, CapturePostfixMap & cm, ReferenceInfo & info) {
    std::string refName = ref->getName();
    std::string instanceName = ref->getInstanceName();
    auto f = cm.find(refName);
    if (f != cm.end()) {
        RE * twixt = makeSeq(f->second.begin(), f->second.end());
        info.twixtREs.emplace(instanceName, twixt);
    }
}
void updateReferenceInfo(RE * re, CapturePostfixMap & cm, ReferenceInfo & info) {
    if (Capture * c = dyn_cast<Capture>(re)) {
        updateReferenceInfo(c->getCapturedRE(), cm, info);
        info.captureRefs.emplace(c->getName(), std::vector<std::string>{});
    } else if (Seq * seq = dyn_cast<Seq>(re)) {
        if (!seq->empty()) {
            CapturePostfixMap cm1 = cm;  // copy
            RE * r1 = seq->front();
            updateReferenceInfo(r1, cm1, info);
            for (auto it = seq->begin()+1; it != seq->end(); it++)  {
                updateCaptures(r1, cm1);
                r1 = *it;
                updateReferenceInfo(r1, cm1, info);
            }
        }
    } else if (Alt * alt = dyn_cast<Alt>(re)) {
        for (auto & ai : *alt) {
            updateReferenceInfo(ai, cm, info);
        }
    } else if (Rep * rep = dyn_cast<Rep>(re)) {
        updateReferenceInfo(rep->getRE(), cm, info);
        if ((rep->getUB() == Rep::UNBOUNDED_REP) || (rep->getUB() > 1)) checkRepeatedReferences(rep->getRE(), cm, info);
    } else if (Diff * diff = dyn_cast<Diff>(re)) {
        updateReferenceInfo(diff->getLH(), cm, info);
        updateReferenceInfo(diff->getRH(), cm, info);
    } else if (Intersect * ix = dyn_cast<Intersect>(re)) {
        updateReferenceInfo(ix->getLH(), cm, info);
        updateReferenceInfo(ix->getRH(), cm, info);
    } else if (Reference * ref = dyn_cast<Reference>(re)) {
        update1reference(ref, cm, info);
    } else if (Assertion * a = dyn_cast<Assertion>(re)) {
        updateReferenceInfo(a->getAsserted(), cm, info);
    } else if (PropertyExpression * pe = dyn_cast<PropertyExpression>(re)) {
        RE * defn = pe->getResolvedRE();
        if (defn && isa<Reference>(defn)) {
            update1reference(cast<Reference>(defn), cm, info);
        }
    } else if (!isa<Any, CC, Range, End, Name, Group, Start, Permute, Interleavable, String>(re)) {
        UnexpectedRE("updateReferenceInfo", re);
    }
}

ReferenceInfo buildReferenceInfo(RE * re) {
    ReferenceInfo info;
    CapturePostfixMap cm;
    updateReferenceInfo(re, cm, info);
    return info;
}
}
