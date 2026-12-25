#include <re/transforms/reference_transform.h>

#include <re/adt/adt.h>
#include <re/analysis/capture-ref.h>
#include <re/analysis/re_analysis.h>
#include <ucd/data/PropertyAliases.h>
#include <llvm/Support/raw_ostream.h>
#include <set>
#include <vector>

using namespace llvm;

namespace re {


RE * FixedReferenceTransformer::transformReference(Reference * r) {
    auto rg1 = getLengthRange(r->getCapture(), &mAlphabet);
    if (rg1.first != rg1.second) return r;
    std::string instanceName = r->getInstanceName();
    auto mapping = mRefInfo.twixtREs.find(instanceName);
    if (mapping == mRefInfo.twixtREs.end()) return r;
    auto rg2 = getLengthRange(mapping->second, &mAlphabet);
    if (rg2.first != rg2.second) return r;
    UCD::property_t p = r->getReferencedProperty();
    std::string pname = p == UCD::identity ? "Unicode" : UCD::getPropertyFullName(p);
    auto fixed_dist = std::to_string(rg1.first + rg2.first);
    auto matchLen = std::to_string(rg1.first);
    std::string externalName = pname + "_dist_" + fixed_dist + "_" + matchLen;
    mCompared.emplace(externalName, Compared{p, static_cast<unsigned>(rg1.first + rg2.first), static_cast<unsigned>(rg1.first)});
    return createName(externalName, r);
}

namespace {

// The captures and the references that every match of an RE has, by the names
// of the captures and the instance names of the references.
struct AlwaysMatched {
    std::set<std::string> captures;
    std::vector<Reference *> references;
    void gather(RE * re) {
        if (Seq * seq = dyn_cast<Seq>(re)) {
            for (RE * e : *seq) gather(e);
        } else if (Capture * c = dyn_cast<Capture>(re)) {
            captures.insert(c->getName());
            gather(c->getCapturedRE());
        } else if (Reference * r = dyn_cast<Reference>(re)) {
            references.push_back(r);
        }
    }
};

struct ReferenceRestater final : public RE_Transformer {
    ReferenceRestater(const ReferenceInfo & info) : RE_Transformer("ReferenceRestater"), mInfo(info) {}

    // A scope of captures: the whole RE, or the body of a lookaround.
    void enterScope(RE * re) {
        AlwaysMatched m;
        m.gather(re);
        for (Reference * r : m.references) {
            if (m.captures.count(r->getName()) && (r->getReferencedProperty() == UCD::identity)) {
                mExchanged.insert(r->getInstanceName());
            }
        }
    }

    RE * transformAssertion(Assertion * a) override {
        enterScope(a->getAsserted());
        return RE_Transformer::transformAssertion(a);
    }

    RE * transformReference(Reference * r) override {
        const std::string instance = r->getInstanceName();
        if (mExchanged.count(instance)) return r;
        const auto f = mInfo.twixtREs.find(instance);
        if (f == mInfo.twixtREs.end()) return r;
        const auto captured = getLengthRange(r->getCapture(), &cc::Unicode);
        const auto twixt = getLengthRange(f->second, &cc::Unicode);
        if ((captured.first != captured.second) || (twixt.first != twixt.second) || (captured.first == 0)) return r;
        auto any = [](int n) {
            RE * const c = makeCC(0, UCD::UNICODE_MAX, &cc::Unicode);
            return (n == 1) ? c : makeRep(c, n, n);
        };
        Capture * const c = makeCapture("@" + instance, any(captured.first));
        std::vector<RE *> body{c};
        if (twixt.first > 0) body.push_back(any(twixt.first));
        body.push_back(Reference::Create(c->getName(), c, 0, r->getReferencedProperty()));
        return makeSeq({any(captured.first),
                        makeAssertion(makeSeq(body.begin(), body.end()), Assertion::Kind::LookBehind, Assertion::Sense::Positive)});
    }

    const ReferenceInfo & mInfo;
    std::set<std::string> mExchanged;
};

}

RE * restateReferencesForReversal(RE * re) {
    if (!hasReference(re)) return re;
    const ReferenceInfo info = buildReferenceInfo(re);
    ReferenceRestater restater(info);
    restater.enterScope(re);
    return restater.transformRE(re);
}

}
