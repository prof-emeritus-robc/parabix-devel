/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/unicode/cluster_lowering.h>

#include <algorithm>
#include <map>
#include <set>
#include <vector>
#include <re/adt/adt.h>
#include <re/alphabet/cluster_alphabet.h>
#include <re/analysis/re_inspector.h>
#include <re/transforms/re_transformer.h>
#include <re/unicode/boundaries.h>
#include <ucd/data/PropertyAliases.h>
#include <llvm/Support/Casting.h>

using namespace llvm;

namespace re {

namespace {

struct GraphemeModeFinder final : public RE_Inspector {
    bool found = false;
    GraphemeModeFinder() : RE_Inspector(NameProcessingMode::None) {}
    void inspectGroup(Group * g) override {
        if (g->getMode() == Group::Mode::GraphemeMode) found = true;
        RE_Inspector::inspectGroup(g);
    }
};

bool isGraphemeBoundary(const RE * re) {
    const PropertyExpression * const pe = dyn_cast<PropertyExpression>(re);
    return pe && (pe->getKind() == PropertyExpression::Kind::Boundary) &&
           ((pe->getPropertyCode() == UCD::g) || (pe->getPropertyIdentifier() == "g"));
}

bool isSingle(const RE * re) {
    const CC * const cc = dyn_cast<CC>(re);
    return cc && (cc->count() == 1);
}

// The items of an extended grapheme cluster \X, as parsed: Any (?:\B{g} Any)* \b{g}.
bool isExtendedGraphemeCluster(RE * any, RE * more, RE * boundary) {
    Rep * const rep = dyn_cast<Rep>(more);
    if (!isa<Any>(any) || (rep == nullptr) || (rep->getLB() != 0) || (rep->getUB() != Rep::UNBOUNDED_REP) || !isGraphemeBoundary(boundary)) return false;
    Seq * const seq = dyn_cast<Seq>(rep->getRE());
    if ((seq == nullptr) || (seq->size() != 2) || !isa<Any>((*seq)[1])) return false;
    Diff * const d = dyn_cast<Diff>((*seq)[0]);
    return d && isEmptySeq(d->getLH()) && isGraphemeBoundary(d->getRH());
}

class ClusterLiteralMarker final : public RE_Transformer {
public:
    ClusterLiteralMarker(std::string & failure) : RE_Transformer("MarkClusterLiterals"), mFailure(failure) {}

    RE * transformGroup(Group * g) override {
        if (g->getMode() == Group::Mode::GraphemeMode) {
            const bool outer = mGraphemeMode;
            mGraphemeMode = g->getSense() == Group::Sense::On;
            RE * const t = transform(g->getRE());
            mGraphemeMode = outer;
            return t;
        }
        if (g->getMode() == Group::Mode::CompatibilityMode) fail("compatibility equivalents");
        return RE_Transformer::transformGroup(g);
    }

    RE * transformAny(Any * a) override {return item(a);}
    RE * transformCC(CC * cc) override {return item(cc);}
    RE * transformRange(Range * r) override {return item(r);}

    RE * transformPropertyExpression(PropertyExpression * pe) override {
        if (isGraphemeBoundary(pe) && (pe->getOperator() == PropertyExpression::Operator::NEq)) fail(WithinCluster);
        return (pe->getKind() == PropertyExpression::Kind::Codepoint) ? item(pe) : pe;
    }

    RE * transformDiff(Diff * d) override {
        if (isEmptySeq(d->getLH()) && isGraphemeBoundary(d->getRH())) fail(WithinCluster);
        return RE_Transformer::transformDiff(d);
    }

    RE * transformName(Name * n) override {
        if (n->getName() == ".") return item(makeAny());
        fail("the name " + n->getFullName());
        return n;
    }

    RE * transformReference(Reference * r) override {
        fail("a back reference");
        return r;
    }

    RE * transformString(String * s) override {
        if (s->empty()) return s;
        item(s);
        return literal(s->getString());
    }

    RE * transformSeq(Seq * seq) override {
        std::vector<RE *> items;
        std::u32string run;
        auto endRun = [&]() {
            if (!run.empty()) items.push_back(literal(run));
            run.clear();
        };
        for (size_t i = 0; i < seq->size(); i++) {
            RE * const e = (*seq)[i];
            if (const String * const s = dyn_cast<String>(e)) {
                if (!s->empty()) item(e);
                run += s->getString();
            } else if (isSingle(e)) {
                item(e);
                run.push_back(static_cast<char32_t>(cast<CC>(e)->min_codepoint()));
            } else {
                endRun();
                if ((i + 2 < seq->size()) && isExtendedGraphemeCluster(e, (*seq)[i + 1], (*seq)[i + 2])) {
                    items.push_back(makeAny());
                    i += 2;
                } else {
                    items.push_back(transform(e));
                }
            }
        }
        endRun();
        return makeSeq(items.begin(), items.end());
    }

private:
    void fail(const std::string & reason) {
        if (mFailure.empty()) mFailure = reason;
    }

    RE * item(RE * re) {
        if (!mGraphemeMode) fail("an item outside grapheme mode");
        return re;
    }

    // A run of literal code points.
    static RE * literal(const std::u32string & s) {
        std::vector<RE *> ccs;
        for (const char32_t c : s) ccs.push_back(makeCC(static_cast<codepoint_t>(c), &cc::Unicode));
        if (ccs.size() == 1) return ccs.front();
        return makeGroup(Group::Mode::GraphemeMode, makeSeq(ccs.begin(), ccs.end()));
    }

    // (As a match that begins with one may begin within a cluster.)
    static constexpr const char * WithinCluster = "\\B{g}, which holds within a cluster";

    std::string & mFailure;
    bool mGraphemeMode = false;
};

// A class in grapheme mode: a set of clusters, and strings that are not one cluster.
//   chars     the clusters of one code point;
//   multi     whether clusters of several code points are members, other than those of except;
//   except    the clusters of several code points for which that is the other way round;
//   strings   the strings of several clusters, and the empty string (\q{ab}).
// The complement is among clusters: it has no strings of several (as in resolveGraphemeMode).
struct ClusterClass {
    UCD::UnicodeSet chars;
    bool multi = false;
    std::set<std::u32string> except;
    std::set<std::u32string> strings;

    bool contains(const std::u32string & cluster) const {
        return multi != (except.count(cluster) != 0);
    }

    template <typename Op>
    static ClusterClass combine(const ClusterClass & a, const ClusterClass & b, UCD::UnicodeSet chars, Op op) {
        ClusterClass r;
        r.chars = std::move(chars);
        r.multi = op(a.multi, b.multi);
        for (const auto * c : {&a, &b}) {
            for (const auto & s : c->except) {
                if (op(a.contains(s), b.contains(s)) != r.multi) r.except.insert(s);
            }
            for (const auto & s : c->strings) {
                if (op(a.strings.count(s) != 0, b.strings.count(s) != 0)) r.strings.insert(s);
            }
        }
        return r;
    }

    static ClusterClass unionOf(const ClusterClass & a, const ClusterClass & b) {
        return combine(a, b, a.chars + b.chars, [](bool x, bool y) {return x || y;});
    }
    static ClusterClass intersection(const ClusterClass & a, const ClusterClass & b) {
        return combine(a, b, a.chars & b.chars, [](bool x, bool y) {return x && y;});
    }
    static ClusterClass difference(const ClusterClass & a, const ClusterClass & b) {
        return combine(a, b, a.chars - b.chars, [](bool x, bool y) {return x && !y;});
    }
    static ClusterClass all() {
        ClusterClass r;
        r.chars = UCD::UnicodeSet(0, UCD::UNICODE_MAX);
        r.multi = true;
        return r;
    }
};

// The strings of a literal under case insensitivity, beyond which it isn't expanded.
constexpr size_t MaxLiteralVariants = 64;

// Each item of an RE of marked literals as a class of clusters.  Two passes are made, over
// the same items: the first (no alphabet yet) collects the classes, from which the
// alphabet is made, and the second replaces the items by CCs of it.
class ClusterLowering final : public RE_Transformer {
public:
    ClusterLowering(std::vector<ClusterClass> & classes, const cc::ClusterAlphabet * alphabet, std::string & failure)
    : RE_Transformer(alphabet ? "LowerToClusters" : ""), mClasses(classes), mAlphabet(alphabet), mFailure(failure) {}

    RE * transformAny(Any * a) override {return item(a);}
    RE * transformCC(CC * cc) override {return item(cc);}
    RE * transformRange(Range * r) override {return item(r);}

    RE * transformPropertyExpression(PropertyExpression * pe) override {
        if (pe->getKind() == PropertyExpression::Kind::Codepoint) return item(pe);
        if (isGraphemeBoundary(pe)) return makeSeq();
        return pe;
    }

    RE * transformGroup(Group * g) override {
        if (g->getMode() != Group::Mode::GraphemeMode) return RE_Transformer::transformGroup(g);
        std::vector<RE *> items;
        for (const std::vector<const CC *> & cluster : clustersOf(g)) items.push_back(lowered(clusterClass(cluster)));
        return makeSeq(items.begin(), items.end());
    }

    // (Of several code points, as it is not in a marked literal: one cluster each.)
    RE * transformString(String * s) override {
        return transformStringAsSeq(s);
    }

    RE * transformAlt(Alt * a) override {
        if (a->isOrdered()) return RE_Transformer::transformAlt(a);
        // The alternatives that are classes as one (\p{RGI_Emoji} has thousands).  A Seq
        // is not taken as a string here: a string is a marked literal.
        ClusterClass u;
        unsigned classes = 0;
        std::vector<RE *> others;
        for (RE * e : *a) {
            ClusterClass c;
            if (!isa<Seq>(e) && !isa<String>(e) && classOf(e, c)) {
                u = ClusterClass::unionOf(u, c);
                classes++;
            } else {
                others.push_back(transform(e));
            }
        }
        if (classes > 0) others.push_back(lowered(u));
        return makeAlt(others.begin(), others.end());
    }

    RE * transformDiff(Diff * d) override {
        ClusterClass c;
        if (classOf(d, c)) return lowered(c);
        RE * const lh = transform(d->getLH());
        RE * const rh = transform(d->getRH());
        return makeDiff(lh, rh);
    }

    RE * transformIntersect(Intersect * x) override {
        ClusterClass c;
        if (classOf(x, c)) return lowered(c);
        return RE_Transformer::transformIntersect(x);
    }

private:
    void fail(const std::string & reason) {
        if (mFailure.empty()) mFailure = reason;
    }

    RE * item(RE * re) {
        ClusterClass c;
        if (classOf(re, c)) return lowered(c);
        fail("a class that is not known");
        return re;
    }

    // A marked literal divided into clusters, each given as the CCs of its code points.
    std::vector<std::vector<const CC *>> clustersOf(const Group * g) {
        std::vector<const CC *> ccs;
        if (const String * const s = dyn_cast<String>(g->getRE())) {
            for (const char32_t c : *s) ccs.push_back(makeCC(static_cast<codepoint_t>(c), &cc::Unicode));
        } else if (const Seq * const seq = dyn_cast<Seq>(g->getRE())) {
            for (const RE * e : *seq) {
                if (const String * const s = dyn_cast<String>(e)) {
                    for (const char32_t c : *s) ccs.push_back(makeCC(static_cast<codepoint_t>(c), &cc::Unicode));
                } else if (isa<CC>(e) && !cast<CC>(e)->empty()) {
                    ccs.push_back(cast<CC>(e));
                } else {
                    fail("a literal that is not a string");
                    return {};
                }
            }
        }
        std::vector<ClusterProperties> properties;
        for (const CC * const cc : ccs) {
            properties.push_back(clusterProperties(cc->min_codepoint()));
            // (e.g. U+0345, a mark, and the letter iota are case variants.)
            for (const auto & range : *cc) {
                for (codepoint_t c = lo_codepoint(range); c <= hi_codepoint(range); c++) {
                    if (!(clusterProperties(c) == properties.back())) {
                        fail("a literal whose case variants are divided into clusters differently");
                        return {};
                    }
                }
            }
        }
        std::vector<std::vector<const CC *>> clusters;
        size_t start = 0;
        std::vector<size_t> breaks = clusterBreaksWithin(properties);
        breaks.push_back(ccs.size());
        for (const size_t b : breaks) {
            clusters.emplace_back(ccs.begin() + start, ccs.begin() + b);
            start = b;
        }
        return clusters;
    }

    // The strings of a sequence of CCs.
    std::set<std::u32string> stringsOf(const std::vector<const CC *> & ccs) {
        std::set<std::u32string> strings = {U""};
        for (const CC * const cc : ccs) {
            if (strings.size() * cc->count() > MaxLiteralVariants) {
                fail("a literal of more than " + std::to_string(MaxLiteralVariants) + " case variants");
                return {};
            }
            std::set<std::u32string> longer;
            for (const auto & range : *cc) {
                for (codepoint_t c = lo_codepoint(range); c <= hi_codepoint(range); c++) {
                    for (const auto & s : strings) longer.insert(s + static_cast<char32_t>(c));
                }
            }
            strings = std::move(longer);
        }
        return strings;
    }

    // The class of one cluster, given as the CCs of its code points.
    ClusterClass clusterClass(const std::vector<const CC *> & cluster) {
        ClusterClass c;
        if (cluster.size() == 1) {
            c.chars = *cluster.front();
        } else {
            c.except = stringsOf(cluster);
        }
        return c;
    }

    // The class of an expression of one, or false if it isn't.
    bool classOf(RE * re, ClusterClass & c) {
        c = ClusterClass();
        if (const CC * const cc = dyn_cast<CC>(re)) {
            if (cc->getAlphabet() != &cc::Unicode) return false;
            c.chars = *cc;
            return true;
        } else if (isa<Any>(re)) {
            c = ClusterClass::all();
            return true;
        } else if (const PropertyExpression * const pe = dyn_cast<PropertyExpression>(re)) {
            if ((pe->getKind() != PropertyExpression::Kind::Codepoint) || (pe->getResolvedRE() == nullptr)) return false;
            return classOf(pe->getResolvedRE(), c);
        } else if (const Group * const g = dyn_cast<Group>(re)) {
            if (g->getMode() != Group::Mode::GraphemeMode) return false;
            const auto clusters = clustersOf(g);
            if (clusters.size() == 1) {
                c = clusterClass(clusters.front());
            } else {
                std::vector<const CC *> ccs;
                for (const auto & cluster : clusters) ccs.insert(ccs.end(), cluster.begin(), cluster.end());
                c.strings = stringsOf(ccs);
            }
            return true;
        } else if (isEmptySeq(re)) {
            c.strings.insert(U"");
            return true;
        } else if (const Alt * const alt = dyn_cast<Alt>(re)) {
            if (alt->isOrdered()) return false;
            for (RE * e : *alt) {
                ClusterClass a;
                if (!classOf(e, a)) return false;
                c = ClusterClass::unionOf(c, a);
            }
            return true;
        } else if (const Diff * const d = dyn_cast<Diff>(re)) {
            ClusterClass l, r;
            if (isEmptySeq(d->getLH()) || !classOf(d->getLH(), l) || !classOf(d->getRH(), r)) return false;
            c = ClusterClass::difference(l, r);
            return true;
        } else if (const Intersect * const x = dyn_cast<Intersect>(re)) {
            ClusterClass l, r;
            if (!classOf(x->getLH(), l) || !classOf(x->getRH(), r)) return false;
            c = ClusterClass::intersection(l, r);
            return true;
        }
        return false;
    }

    // The CC of a class, and its strings of several clusters as alternatives to it.
    RE * lowered(const ClusterClass & c) {
        std::vector<RE *> alts;
        for (const std::u32string & s : c.strings) {
            std::vector<RE *> items;
            size_t start = 0;
            std::vector<size_t> breaks = clusterBreaksWithin(s);
            breaks.push_back(s.size());
            for (const size_t b : breaks) {
                if (b == start) continue;   // the empty string
                ClusterClass one;
                if (b == start + 1) {
                    one.chars.insert(static_cast<codepoint_t>(s[start]));
                } else {
                    one.except.insert(s.substr(start, b - start));
                }
                items.push_back(lowered(one));
                start = b;
            }
            alts.push_back(makeSeq(items.begin(), items.end()));
        }
        if (mAlphabet == nullptr) {
            mClasses.push_back(c);
            return makeSeq(alts.begin(), alts.end());       // (not used)
        }
        // (The surrogates of a class, as of \p{Cs}, match no text.)
        UCD::UnicodeSet codes = c.chars - UCD::UnicodeSet(cc::ClusterAlphabet::OtherClusters, cc::ClusterAlphabet::LastCode);
        const auto & sets = mAlphabet->getStringSets();
        codepoint_t code = cc::ClusterAlphabet::OtherClusters;
        if (c.multi) codes.insert(code);
        for (const auto & strings : sets) {
            code++;
            if (c.contains(*strings.begin())) codes.insert(code);
        }
        // (The codes not in use are those of no cluster: as the others, for fewer ranges.)
        if (c.multi && (code < cc::ClusterAlphabet::LastCode)) codes.insert_range(code + 1, cc::ClusterAlphabet::LastCode);
        if (codes == UCD::UnicodeSet(0, UCD::UNICODE_MAX)) {
            alts.push_back(makeAny(mAlphabet));
        } else if (alts.empty() || !codes.empty()) {
            alts.push_back(makeCC(std::move(codes), mAlphabet));
        }
        return (alts.size() == 1) ? alts.front() : makeAlt(alts.begin(), alts.end());
    }

    std::vector<ClusterClass> & mClasses;
    const cc::ClusterAlphabet * const mAlphabet;
    std::string & mFailure;
};

// The sets of the strings that are in the same classes, in the order of their first
// strings, without the set of those in the classes that the other clusters are in.
std::vector<cc::ClusterAlphabet::StringSet> stringSets(const std::vector<ClusterClass> & classes) {
    std::set<std::u32string> strings;
    std::vector<bool> others;
    for (const ClusterClass & c : classes) {
        strings.insert(c.except.begin(), c.except.end());
        others.push_back(c.multi);
    }
    std::map<std::vector<bool>, unsigned> index;
    std::vector<cc::ClusterAlphabet::StringSet> sets;
    for (const std::u32string & s : strings) {
        std::vector<bool> in;
        for (const ClusterClass & c : classes) in.push_back(c.contains(s));
        if (in == others) continue;
        const auto f = index.emplace(std::move(in), sets.size());
        if (f.second) sets.emplace_back();
        sets[f.first->second].insert(s);
    }
    return sets;
}

}

bool hasGraphemeMode(RE * re) {
    GraphemeModeFinder f;
    f.inspectRE(re);
    return f.found;
}

RE * markClusterLiterals(RE * re, std::string & failure) {
    return ClusterLiteralMarker(failure).transformRE(re);
}

RE * lowerToClusters(RE * re, const cc::ClusterAlphabet * & alphabet, std::string & failure) {
    std::vector<ClusterClass> classes;
    ClusterLowering(classes, nullptr, failure).transformRE(re);
    if (!failure.empty()) return re;
    const auto sets = stringSets(classes);
    if (sets.size() > cc::ClusterAlphabet::MaxStringSets) {
        failure = "more than " + std::to_string(cc::ClusterAlphabet::MaxStringSets) + " sets of strings";
        return re;
    }
    alphabet = cc::ClusterAlphabet::get(sets);
    return ClusterLowering(classes, alphabet, failure).transformRE(re);
}

}
