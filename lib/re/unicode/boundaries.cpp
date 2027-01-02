#include <re/unicode/boundaries.h>

#include <re/adt/adt.h>
#include <re/adt/set_with_strings.h>
#include <re/adt/re_name.h>
#include <re/parse/parser.h>
#include <re/printer/re_printer.h>
#include <re/analysis/validation.h>
#include <re/transforms/re_transformer.h>
#include <re/unicode/re_name_resolve.h>
#include <re/unicode/resolve_properties.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>

#include <vector>                  // for vector, allocator
#include <algorithm>
#include <map>
#include <set>
#include <string>
#include <llvm/Support/Casting.h>  // for dyn_cast, isa
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>


/*
 Unicode Technical Standard #18 defines grapheme cluster mode, signified by the (?g) switch.
 The mode is defined in terms of the assertion of grapheme cluster boundary assertions \b{g}
 after every atomic literal.  PXRE asserts them before each literal as well (as a match
 never begins within a UTF-8 character): each literal, run of single characters, character
 class (property classes included), range or `.` matches whole clusters only, so that a
 mark is never matched apart from its base (doc/pxre.md §6.2).

 resolveGraphemeMode transforms a regular expression to perform the required insertion of
 grapheme cluster boundaries, and the elimination of grapheme cluster mode groups.

*/

using namespace llvm;

namespace re {

struct GraphemeBoundaryAbsentValidator final : public RE_Validator {
    
    GraphemeBoundaryAbsentValidator()
    : RE_Validator() {}
    
    bool validatePropertyExpression(const PropertyExpression * e) override {
        return e->getPropertyCode() != UCD::g;
    }

    bool validateName(const Name * n) override {
        return n->getFullName() != "\\b{g}";
    }
};

bool hasGraphemeClusterBoundary(const RE * re) {
    GraphemeBoundaryAbsentValidator v;
    return !(v.validateRE(re));
}

    
// The properties of a code point that the rules of \b{g} test.
ClusterProperties clusterProperties(codepoint_t c) {
    using namespace UCD;
    static UCD::EnumeratedPropertyObject * const gcbObj = cast<UCD::EnumeratedPropertyObject>(getPropertyObject(GCB));
    static const UnicodeSet extPict = cast<BinaryPropertyObject>(getPropertyObject(extendedpictographic))->GetCodepointSet(Binary_ns::Y);
    static UCD::EnumeratedPropertyObject * const incbObj = cast<UCD::EnumeratedPropertyObject>(getPropertyObject(InCB));
    return ClusterProperties{static_cast<unsigned>(gcbObj->GetEnumerationValue(c)),
                             static_cast<unsigned>(incbObj->GetEnumerationValue(c)), extPict.contains(c)};
}

// The boundaries within a string where an extended grapheme cluster begins with it, by the
// rules of \b{g} (generateGraphemeClusterBoundaryRule: UAX #29 GB3-GB9c, GB11, GB12-GB13):
// the positions i > 0 with a boundary before s[i].  With a boundary before s, the boundaries
// within it depend on s alone: a rule reaching back past the start of s (GB9, GB9b, GB9c,
// GB11, the parity of GB12-GB13) would deny that boundary.
std::vector<size_t> clusterBreaksWithin(const std::vector<ClusterProperties> & s) {
    using namespace UCD;
    std::vector<size_t> breaks;
    auto control = [](unsigned v) {return (v == GCB_ns::CN) || (v == GCB_ns::CR) || (v == GCB_ns::LF);};
    for (size_t i = 1; i < s.size(); i++) {
        const unsigned a = s[i - 1].gcb, b = s[i].gcb;
        bool joined;
        if ((a == GCB_ns::CR) && (b == GCB_ns::LF)) {
            joined = true;                                                          // GB3
        } else if (control(a) || control(b)) {
            joined = false;                                                         // GB4, GB5
        } else if ((a == GCB_ns::L) && ((b == GCB_ns::L) || (b == GCB_ns::V) || (b == GCB_ns::LV) || (b == GCB_ns::LVT))) {
            joined = true;                                                          // GB6
        } else if (((a == GCB_ns::LV) || (a == GCB_ns::V)) && ((b == GCB_ns::V) || (b == GCB_ns::T))) {
            joined = true;                                                          // GB7
        } else if (((a == GCB_ns::LVT) || (a == GCB_ns::T)) && (b == GCB_ns::T)) {
            joined = true;                                                          // GB8
        } else if ((b == GCB_ns::EX) || (b == GCB_ns::ZWJ) || (b == GCB_ns::SM) || (a == GCB_ns::PP)) {
            joined = true;                                                          // GB9, GB9a, GB9b
        } else if (s[i].incb == INCB_ns::Consonant) {
            // GB9c (Unicode 18.0): Linker Extend* before.
            size_t j = i;
            while ((j > 0) && (s[j - 1].incb == INCB_ns::Extend)) j--;
            joined = (j > 0) && (s[j - 1].incb == INCB_ns::Linker);
        } else if ((a == GCB_ns::ZWJ) && s[i].extPict) {
            // GB11: ExtPict Extend* ZWJ before.
            size_t j = i - 1;
            while ((j > 0) && (s[j - 1].gcb == GCB_ns::EX)) j--;
            joined = (j > 0) && s[j - 1].extPict;
        } else if ((a == GCB_ns::RI) && (b == GCB_ns::RI)) {
            // GB12, GB13: an odd number of RI before.
            size_t n = 0;
            for (size_t j = i; (j > 0) && (s[j - 1].gcb == GCB_ns::RI); j--) n++;
            joined = (n % 2) == 1;
        } else {
            joined = false;                                                         // GB999
        }
        if (!joined) breaks.push_back(i);
    }
    return breaks;
}

std::vector<size_t> clusterBreaksWithin(const std::u32string & s) {
    std::vector<ClusterProperties> properties;
    for (const char32_t c : s) properties.push_back(clusterProperties(static_cast<codepoint_t>(c)));
    return clusterBreaksWithin(properties);
}

class GraphemeModeTransformer : public RE_Transformer {
public:
    GraphemeModeTransformer(bool inGraphemeMode = true) : RE_Transformer("ResolveGraphemeMode"),
    mGraphemeMode(inGraphemeMode),
    mGCB(makeBoundaryExpression("g"))
    {}
    
    // An item between cluster boundaries.
    RE * wholeClusters(RE * r) {
        return makeSeq({mGCB, r, mGCB});
    }

    RE * transformName(Name * n) override {
        if (mGraphemeMode && (n->getName() == ".")) {
            RE * nonGCB = makeDiff(makeSeq({}), mGCB);
            return wholeClusters(makeSeq({makeAny(), makeRep(makeSeq({nonGCB, makeAny()}), 0, Rep::UNBOUNDED_REP)}));
        }
        return n;
    }

    // In grapheme mode, `.` (parsed as Any) matches a whole cluster, as \X does.
    RE * transformAny(Any * a) override {
        if (mGraphemeMode) {
            RE * nonGCB = makeDiff(makeSeq({}), mGCB);
            return wholeClusters(makeSeq({a, makeRep(makeSeq({nonGCB, a}), 0, Rep::UNBOUNDED_REP)}));
        }
        return a;
    }

    RE * transformCC(CC * cc) override {
        if (mGraphemeMode) return wholeClusters(cc);
        return cc;
    }

    RE * transformRange(Range * rg) override {
        if (mGraphemeMode) return wholeClusters(rg);
        return rg;
    }

    // A String is the Seq of its singleton CCs: single chars.
    RE * transformString(String * s) override {
        if (mGraphemeMode && !s->empty()) return wholeClusters(s);
        return s;
    }

    // Property classes (\w, \p{L}) match whole clusters too; boundary
    // properties (\b{w}, \b{script}) are left as they are.
    RE * transformPropertyExpression(PropertyExpression * pe) override {
        if (mGraphemeMode && (pe->getKind() == PropertyExpression::Kind::Codepoint)) return wholeClusters(pe);
        return pe;
    }
    
    // The set operations of classes, [a-z&&[^x]], [^a-z--x], [^a\q{x\u{323}}]:
    // in grapheme mode a class is a set of clusters (doc/re-modes.md §9),
    // with these parts:
    //   S      a set of code points (an expression), their clusters of one;
    //   I      strings (\q{...}), each matched as whole clusters where it is a
    //          single cluster (WhereOne), where it is not (WhereNotOne), or both;
    //   multi  every cluster of more than one code point, except those of E;
    //   E      strings excluded from multi (matched where a string is a single
    //          cluster, so that the exclusion is exact).
    // A negated class or `.` has multi; its complement is the complement among
    // clusters, which leaves out the strings of the class that are clusters.
    // Whether a string is a single cluster where it begins one is known from the
    // string (singleClusterAfterBoundary), so that the strings are matched as
    // whole clusters, factored as plain strings.  (Matched as separate
    // sets of clusters, the operands of an intersection need not have the same
    // lengths.)
    enum : unsigned {WhereOne = 1, WhereNotOne = 2};
    struct ClusterSet {
        RE * S = nullptr;
        std::map<std::u32string, unsigned> I;
        bool multi = false;
        std::set<std::u32string> E;
        // Where a string is a member (through I, or as a cluster of multi).
        unsigned where(const std::u32string & t) const {
            auto f = I.find(t);
            unsigned w = (f == I.end()) ? 0 : f->second;
            if (multi && !E.count(t)) w |= WhereOne;
            return w;
        }
    };

    static bool isEmptyClass(const RE * re) {return isa<CC>(re) && cast<CC>(re)->empty();}
    static RE * unionOf(RE * a, RE * b) {
        if (isEmptyClass(a)) return b;
        if (isEmptyClass(b)) return a;
        return makeAlt({a, b});
    }
    static RE * intersectionOf(RE * a, RE * b) {
        if (isa<Any>(a)) return b;
        if (isa<Any>(b)) return a;
        if (isEmptyClass(a)) return a;
        if (isEmptyClass(b)) return b;
        return makeIntersect(a, b);
    }
    static RE * complementOf(RE * a) {
        if (const Diff * d = dyn_cast<Diff>(a)) {
            if (isa<Any>(d->getLH())) return d->getRH();
        }
        if (isa<Any>(a)) return makeCC(&cc::Unicode);
        if (isEmptyClass(a)) return makeAny();
        return makeDiff(makeAny(), a);
    }
    static RE * differenceOf(RE * a, RE * b) {
        if (isEmptyClass(a) || isEmptyClass(b)) return a;
        return intersectionOf(a, complementOf(b));
    }
    static void addString(std::map<std::u32string, unsigned> & I, const std::u32string & t, unsigned w) {
        if (t.empty()) w &= WhereNotOne;    // the empty string is never a cluster
        if (w) I[t] |= w;
    }

    static ClusterSet clusterUnion(const ClusterSet & a, const ClusterSet & b) {
        ClusterSet r;
        r.S = unionOf(a.S, b.S);
        r.I = a.I;
        for (const auto & t : b.I) addString(r.I, t.first, t.second);
        r.multi = a.multi || b.multi;
        if (a.multi && b.multi) {
            for (const auto & e : a.E) if (b.E.count(e)) r.E.insert(e);
        } else if (a.multi) {
            r.E = a.E;
        } else if (b.multi) {
            r.E = b.E;
        }
        return r;
    }

    static ClusterSet clusterIntersection(const ClusterSet & a, const ClusterSet & b) {
        ClusterSet r;
        r.S = intersectionOf(a.S, b.S);
        r.multi = a.multi && b.multi;
        if (r.multi) {
            r.E = a.E;
            r.E.insert(b.E.begin(), b.E.end());
        }
        for (const auto & t : a.I) addString(r.I, t.first, a.where(t.first) & b.where(t.first));
        for (const auto & t : b.I) addString(r.I, t.first, a.where(t.first) & b.where(t.first));
        return r;
    }

    static ClusterSet clusterDifference(const ClusterSet & a, const ClusterSet & b) {
        ClusterSet r;
        r.S = differenceOf(a.S, b.S);
        for (const auto & t : a.I) addString(r.I, t.first, a.where(t.first) & ~b.where(t.first));
        if (a.multi && !b.multi) {
            r.multi = true;
            r.E = a.E;
            for (const auto & t : b.I) if (t.second & WhereOne) r.E.insert(t.first);
        } else if (a.multi && b.multi) {
            // The clusters b excludes and a does not.
            for (const auto & e : b.E) {
                if (!a.E.count(e)) addString(r.I, e, WhereOne & ~b.where(e));
            }
        }
        return r;
    }

    static ClusterSet clusterComplement(const ClusterSet & a) {
        ClusterSet r;
        r.S = complementOf(a.S);
        if (a.multi) {
            // The excluded strings, where they are clusters not otherwise members.
            for (const auto & e : a.E) addString(r.I, e, WhereOne & ~a.where(e));
        } else {
            r.multi = true;
            for (const auto & t : a.I) if (t.second & WhereOne) r.E.insert(t.first);
        }
        return r;
    }

    // The string of a Seq of CCs of single code points.
    static bool literalString(const RE * re, std::u32string & s) {
        const Seq * const seq = dyn_cast<Seq>(re);
        if (seq == nullptr) return false;
        for (const RE * e : *seq) {
            const CC * const cc = dyn_cast<CC>(e);
            if ((cc == nullptr) || cc->empty() || (cc->min_codepoint() != cc->max_codepoint())) return false;
            s.push_back(static_cast<char32_t>(cc->min_codepoint()));
        }
        return true;
    }

    bool classOperand(RE * re, ClusterSet & v) {
        std::u32string str;
        if (isa<CC>(re) || isa<Range>(re)) {
            v = ClusterSet(); v.S = re; return true;
        } else if (const PropertyExpression * pe = dyn_cast<PropertyExpression>(re)) {
            if (pe->getKind() != PropertyExpression::Kind::Codepoint) return false;
            v = ClusterSet(); v.S = re; return true;
        } else if (isa<Any>(re) || (isa<Name>(re) && (cast<Name>(re)->getName() == "."))) {
            v = ClusterSet(); v.S = makeAny(); v.multi = true; return true;
        } else if (literalString(re, str)) {
            v = ClusterSet();
            if (str.size() == 1) {
                v.S = makeCC(static_cast<codepoint_t>(str[0]), &cc::Unicode);
            } else {
                v.S = makeCC(&cc::Unicode);
                addString(v.I, str, WhereOne | WhereNotOne);
            }
            return true;
        } else if (Alt * alt = dyn_cast<Alt>(re)) {
            if (alt->empty()) return false;
            ClusterSet u;
            u.S = makeCC(&cc::Unicode);
            for (RE * e : *alt) {
                ClusterSet ev;
                if (!classOperand(e, ev)) return false;
                u = clusterUnion(u, ev);
            }
            v = std::move(u);
            return true;
        } else if (Diff * d = dyn_cast<Diff>(re)) {
            ClusterSet l, r;
            if (!classOperand(d->getLH(), l) || !classOperand(d->getRH(), r)) return false;
            // (Diff(Any, x) is the complement: every cluster but those of x.)
            v = isa<Any>(d->getLH()) ? clusterComplement(r) : clusterDifference(l, r);
            return true;
        } else if (Intersect * x = dyn_cast<Intersect>(re)) {
            ClusterSet l, r;
            if (!classOperand(x->getLH(), l) || !classOperand(x->getRH(), r)) return false;
            v = clusterIntersection(l, r);
            return true;
        }
        return false;
    }

    RE * stringRE(const std::u32string & s) {
        std::vector<RE *> cs;
        for (const char32_t c : s) cs.push_back(makeCC(static_cast<codepoint_t>(c), &cc::Unicode));
        return makeSeq(cs.begin(), cs.end());
    }

    // Whether s is a single extended grapheme cluster where a cluster begins with it
    // (see clusterBreaksWithin).
    static bool singleClusterAfterBoundary(const std::u32string & s) {
        return !s.empty() && clusterBreaksWithin(s).empty();
    }

    RE * classOfClusters(RE * re) {
        ClusterSet v;
        if (!classOperand(re, v)) return nullptr;
        std::vector<RE *> alts;
        // The members matched as whole clusters share one pair of boundaries,
        // so that an alternation of many strings stays one (and its common
        // prefixes can be factored: \p{RGI_Emoji}).
        // Whether a string is a single cluster is known from the string alone
        // (see singleClusterAfterBoundary), so each is matched as whole
        // clusters, or not at all.
        std::vector<RE *> whole;
        for (const auto & t : v.I) {
            const bool one = singleClusterAfterBoundary(t.first);
            if (t.second & (one ? WhereOne : WhereNotOne)) whole.push_back(stringRE(t.first));
        }
        if (v.multi) {
            // Every cluster but those of one code point outside S, and those of
            // E.  (A single cluster that ends where one of E does is the same
            // cluster: the difference of the ends is exact.)
            std::vector<RE *> excluded;
            if (!isEmptyClass(complementOf(v.S))) excluded.push_back(complementOf(v.S));
            for (const auto & e : v.E) {
                if ((e.size() >= 2) && singleClusterAfterBoundary(e)) excluded.push_back(stringRE(e));
            }
            if (excluded.empty()) {
                alts.push_back(transformAny(makeAny()));
            } else {
                RE * const ex = (excluded.size() == 1) ? excluded.front() : makeAlt(excluded.begin(), excluded.end());
                alts.push_back(makeDiff(transformAny(makeAny()), wholeClusters(ex)));
            }
        } else if (!isEmptyClass(v.S)) {
            whole.push_back(v.S);
        }
        if (whole.size() == 1) {
            alts.push_back(wholeClusters(whole.front()));
        } else if (whole.size() > 1) {
            alts.push_back(wholeClusters(makeAlt(whole.begin(), whole.end())));
        }
        if (alts.empty()) return makeCC(&cc::Unicode);
        if (alts.size() == 1) return alts.front();
        return makeAlt(alts.begin(), alts.end());
    }

    RE * transformDiff(Diff * d) override {
        if (mGraphemeMode) {
            if (RE * c = classOfClusters(d)) return c;
        }
        return RE_Transformer::transformDiff(d);
    }

    // A class with strings outside a bracket expression (\p{RGI_Emoji}).
    RE * transformAlt(Alt * a) override {
        //  (The alternatives of an atomic group are not a set: they have an order.)
        if (mGraphemeMode && !a->isOrdered() && holdsSetStrings(a)) {
            if (RE * c = classOfClusters(a)) return c;
        }
        return RE_Transformer::transformAlt(a);
    }

    RE * transformIntersect(Intersect * x) override {
        if (mGraphemeMode) {
            if (RE * c = classOfClusters(x)) return c;
        }
        return RE_Transformer::transformIntersect(x);
    }

    RE * transformGroup(Group * g) override {
        if (g->getMode() == Group::Mode::GraphemeMode) {
            RE * r = g->getRE();
            bool modeSave = mGraphemeMode;
            mGraphemeMode = g->getSense() == Group::Sense::On;
            RE * t = transform(r);
            mGraphemeMode = modeSave;
            return t;
        } else {
            return RE_Transformer::transformGroup(g);
        }
    }
    
    RE * transformSeq(Seq * seq) override {
        std::vector<RE*> list;
        bool afterSingleChar = false;
        bool changed = false;
        for (auto i = seq->begin(); i != seq->end(); ++i) {
            // The CCs of a String are single chars within the sequence; an
            // empty String has none.
            if (isa<String>(*i) && cast<String>(*i)->empty()) {
                list.push_back(*i);
                continue;
            }
            bool atSingleChar = (isa<CC>(*i) && (cast<CC>(*i)->count() == 1)) || isa<String>(*i);
            if (afterSingleChar && mGraphemeMode && !atSingleChar) {
                list.push_back(mGCB);
                changed = true;
            }
            if (!afterSingleChar && mGraphemeMode && atSingleChar) {
                // A run of single characters begins at a boundary too.
                list.push_back(mGCB);
                changed = true;
            }
            if (isa<CC>(*i) || isa<String>(*i)) {
                list.push_back(*i);
            } else {
                RE * t = transform(*i);
                if (*i != t) changed = true;
                list.push_back(t);
            }
            afterSingleChar = atSingleChar;
        }
        if (afterSingleChar && mGraphemeMode) {
            list.push_back(mGCB);
            changed = true;
        }
        if (!changed) return seq;
        // Adjacent items share the boundary between them.
        RE * const r = makeSeq(list.begin(), list.end());
        Seq * const flat = dyn_cast<Seq>(r);
        if (flat == nullptr) return r;
        std::vector<RE *> items;
        for (RE * e : *flat) {
            if ((e == mGCB) && !items.empty() && (items.back() == mGCB)) continue;
            items.push_back(e);
        }
        return makeSeq(items.begin(), items.end());
    }

private:
    bool mGraphemeMode;
    RE * mGCB;
};

RE * resolveGraphemeMode(RE * re, bool inGraphemeMode) {
    return GraphemeModeTransformer(inGraphemeMode).transformRE(re);
}

#define Behind(x) makeLookBehindAssertion(x)
#define notBehind(x) makeNegativeLookBehindAssertion(x)
#define Ahead(x) makeLookAheadAssertion(x)
#define notAhead(x) makeNegativeLookAheadAssertion(x)

RE * generateGraphemeClusterBoundaryRule(bool extendedGraphemeClusters) {
    // 3.1.1 Grapheme Cluster Boundary Rules
    // Grapheme cluster boundary rules define a number of contexts where
    // breaks are not permitted.  In the following definitions, we identify
    // the points at which breaks are not permitted are identified by the
    // definitions marked GCX.
    
    // Rules GB1, GB2, GB4 and GB5 define rules where breaks occur overriding
    // later rules (specifically GB9, GB9a, GB9b).
    // Rules GB9 and GB9a are overridden by GB1 and GB4, to allow breaks
    // at start of text or after any control|CR|LF.  This is equivalent
    // to stating that the lookbehind context for GB9 and GB9b is any
    // non-control character (any actual character not in control|CR|LF).
    // Similarly, the overriding of GB9b simplifies to a lookahead assertion
    // on a noncontrol.
    //
    RE * GCB_CR = makePropertyExpression("gcb", "cr");
    RE * GCB_LF = makePropertyExpression("gcb", "lf");
    RE * GCB_Control = makePropertyExpression("gcb", "control");
    RE * GCB_Control_CR_LF = makeAlt({GCB_Control, GCB_CR, GCB_LF});

    // Break at the start and end of text.
    RE * GCB_1 = makeSOT();
    RE * GCB_2 = makeEOT();
    // Do not break between a CR and LF.
    RE * GCB_3 = makeSeq({Behind(GCB_CR), Ahead(GCB_LF)});
    // Otherwise, break before and after controls.
    RE * GCB_4 = Behind(GCB_Control_CR_LF);
    RE * GCB_5 = Ahead(GCB_Control_CR_LF);
    RE * GCB_1_5 = makeAlt({GCB_1, GCB_2, makeDiff(makeAlt({GCB_4, GCB_5}), GCB_3)});

    // Do not break Hangul syllable sequences.
    RE * GCB_L = makePropertyExpression("gcb", "l");
    RE * GCB_V = makePropertyExpression("gcb", "v");
    RE * GCB_LV = makePropertyExpression("gcb", "lv");
    RE * GCB_LVT = makePropertyExpression("gcb", "lvt");
    RE * GCB_T = makePropertyExpression("gcb", "t");
    RE * GCX_6 = makeSeq({Behind(GCB_L), Ahead(makeAlt({GCB_L, GCB_V, GCB_LV, GCB_LVT}))});
    RE * GCX_7 = makeSeq({Behind(makeAlt({GCB_LV, GCB_V})), Ahead(makeAlt({GCB_V, GCB_T}))});
    RE * GCX_8 = makeSeq({Behind(makeAlt({GCB_LVT, GCB_T})), Ahead(GCB_T)});

    // Do not break before extendiers or zero-width joiners.
    RE * GCB_EX = makePropertyExpression("gcb", "ex");
    RE * GCB_ZWJ = makePropertyExpression("gcb", "zwj");
    RE * GCX_9 = makeSeq({notBehind(GCB_Control_CR_LF), Ahead(makeAlt({GCB_EX, GCB_ZWJ}))});

    if (extendedGraphemeClusters) {
        RE * GCB_SpacingMark = makePropertyExpression("gcb", "sm");
        RE * GCB_Prepend = makePropertyExpression("gcb", "pp");
        RE * GCX_9a = makeSeq({notBehind(GCB_Control_CR_LF), Ahead(GCB_SpacingMark)});
        RE * GCX_9b = makeSeq({Behind(GCB_Prepend), notAhead(GCB_Control_CR_LF)});
        // GB9c (UAX #29 revision 49, Unicode 18.0):
        // \p{InCB=Linker} \p{InCB=Extend}* × \p{InCB=Consonant}.
        RE * InCB_Consonant = makePropertyExpression("InCB", "Consonant");
        RE * linked = makeSeq({makePropertyExpression("InCB", "Linker"),
                               makeRep(makePropertyExpression("InCB", "Extend"), 0, Rep::UNBOUNDED_REP)});
        RE * GCX_9c = makeSeq({Behind(linked), Ahead(InCB_Consonant)});
        GCX_9 = makeAlt({GCX_9, GCX_9a, GCX_9b, GCX_9c});
    }

    RE * ExtendedPictographic = makePropertyExpression("Extended_Pictographic");
    RE * EmojiSeq = makeSeq({ExtendedPictographic, makeRep(GCB_EX, 0, Rep::UNBOUNDED_REP), GCB_ZWJ});
    RE * GCX_11 = makeSeq({Behind(EmojiSeq), Ahead(ExtendedPictographic)});

    RE * GCB_RI = makePropertyExpression("gcb", "ri");
    // Note: notBehind(RI) == sot | [^RI]
    RE * odd_RI_seq = makeSeq({notBehind(GCB_RI), makeRep(makeSeq({GCB_RI, GCB_RI}), 0, Rep::UNBOUNDED_REP), GCB_RI});
    RE * GCX_12_13 = makeSeq({Behind(odd_RI_seq), Ahead(GCB_RI)});

    //Name * gcb = makePropertyExpression("gcb");
    //  (GCB_3 is here as well: GCB_999 would otherwise break between CR and LF.)
    RE * GCX = makeAlt({GCB_3, GCX_6, GCX_7, GCX_8, GCX_9, GCX_11, GCX_12_13});

    // Otherwise, break everywhere.
    RE * GCB_999 = makeSeq({Behind(makeAny()), Ahead(makeAny())});

    RE * gcb = makeAlt({GCB_1_5, makeDiff(GCB_999, GCX)});

    gcb = UCD::linkAndResolve(gcb);

    return gcb;
}

// Unicode word boundary rules
RE * generateWordBoundaryRule() {
    // Unicode Word Boundary Rules (UAX #29) - Basic Implementation
    // WB1: Break at the start of text, sot ÷ Any
    RE * WB_1 = makeSOT();

    // WB2: Break at the end of text, Any ÷ eot
    RE * WB_2 = makeEOT();

    // WB3: Do not break within CRLF.
    // CR × LF
    RE * WB_CR = makePropertyExpression("wb", "cr");
    RE * WB_LF = makePropertyExpression("wb", "lf");
    RE * WB_Newline = makePropertyExpression("wb", "newline");

    // Combine CR, LF, and Newline for breaking rules
    RE * WB_CRLFNewline = makeAlt({WB_CR, WB_LF, WB_Newline});

    // Do not break between a CR and LF.
    RE * WBX_3 = makeSeq({Behind(WB_CR), Ahead(WB_LF)});

    // break
    // WB3a: Break before Newlines (including CR and LF)
    RE * WB_3a = Behind(WB_CRLFNewline);

    // WB3b: Break after Newlines (including CR and LF)
    RE * WB_3b = Ahead(WB_CRLFNewline);

    // WB3c: Do not break within emoji zwj sequences.
    RE * WBX_ZWJ = makePropertyExpression("wb", "zwj");
    RE * ExtendedPictographic = makePropertyExpression("Extended_Pictographic");
    RE * WBX_3c = makeSeq({Behind(WBX_ZWJ), Ahead(ExtendedPictographic)});

    // WB3d: Keep horizontal whitespace together.
    // WSegSpace × WSegSpace
    RE * WB_WSegSpace = makePropertyExpression("wb", "wsegspace");
    RE * WBX_3d = makeSeq({Behind(WB_WSegSpace), Ahead(WB_WSegSpace)});

    // WB4: Ignore Format and Extend characters
    RE * WB_Extend = makePropertyExpression("wb", "extend");
    RE * WB_Format = makePropertyExpression("wb", "format");

    RE * WB_EFZ_Star = makeRep(makeAlt({WB_Extend, WB_Format, WBX_ZWJ}), 0, Rep::UNBOUNDED_REP);

    //RE * WB_4 = makeAlt({Behind(WB_Extend), Ahead(WB_Format)});
    RE * WBX_4 = makeSeq({Behind(makeAny()), Ahead(makeAlt({WB_Extend, WB_Format, WBX_ZWJ}))});

    // WB5: Do not break between most letters
    // AHLetter × AHLetter
    RE * WB_ALetter = makePropertyExpression("wb", "aletter");
    RE * WB_HebrewLetter = makePropertyExpression("wb", "hebrew_letter");

    // Underscore as part of AHLetter
    // RE * WB_Underscore = makeByte('_');

    RE * WB_AHLetter = makeAlt({WB_ALetter, WB_HebrewLetter});
    RE * WB_AHLetter_EFZ_Star = makeSeq({WB_AHLetter, WB_EFZ_Star});
    RE * WBX_5 = makeSeq({Behind(WB_AHLetter_EFZ_Star), Ahead(WB_AHLetter)});

    // WB6: Do not break letters across certain punctuation
    // AHLetter × (MidLetter | MidNumLetQ) × AHLetter
    //  punctuation inside words
    RE * WB_MidLetter = makePropertyExpression("wb", "midletter");
    RE * WB_MidNumLet = makePropertyExpression("wb", "midnumlet");
    RE * WB_SingleQuote = makePropertyExpression("wb", "single_quote");
    RE * WB_MidNumLetQ = makeAlt({WB_MidNumLet, WB_SingleQuote});
    RE * MidLetter_MidNumLetQ = makeAlt({WB_MidLetter, WB_MidNumLetQ});
    RE * WBX_6 = makeSeq({Behind(WB_AHLetter_EFZ_Star), Ahead(makeSeq({MidLetter_MidNumLetQ, WB_EFZ_Star, WB_AHLetter}))});

    // WB7: AHLetter (MidLetter | MidNumLetQ) × AHLetter
    RE * WBX_7 = makeSeq({
        Behind(makeSeq({WB_AHLetter_EFZ_Star, MidLetter_MidNumLetQ, WB_EFZ_Star})),
           Ahead(WB_AHLetter)
       });
    // WB7a: Hebrew_Letter    ×    Single_Quote
    RE * WBX_7a = makeSeq({Behind(makeSeq({WB_HebrewLetter, WB_EFZ_Star})), Ahead(WB_SingleQuote)});

    // WB7b: Hebrew_Letter    ×    Double_Quote Hebrew_Letter
    RE * WB_DoubleQuote = makePropertyExpression("wb", "double_quote");
    RE * WBX_7b = makeSeq({Behind(makeSeq({WB_HebrewLetter, WB_EFZ_Star})), Ahead(makeSeq({WB_DoubleQuote, WB_EFZ_Star, WB_HebrewLetter}))});

    // WB7c: Hebrew_Letter Double_Quote    ×    Hebrew_Letter
    RE * WBX_7c = makeSeq({Behind(makeSeq({WB_HebrewLetter, WB_EFZ_Star, WB_DoubleQuote, WB_EFZ_Star})), Ahead(WB_HebrewLetter)});

    // WB8: Do not break within sequences of digits, or digits adjacent to letters
    // Numeric × Numeric
    RE * WB_Numeric = makePropertyExpression("wb", "numeric");
    RE * WB_Numeric_EFZ_Star = makeSeq({WB_Numeric, WB_EFZ_Star});

    RE * WBX_8 = makeSeq({Behind(WB_Numeric_EFZ_Star), Ahead(WB_Numeric)});

    // WB9: AHLetter × Numeric
    RE * WBX_9 = makeSeq({Behind(WB_AHLetter_EFZ_Star), Ahead(WB_Numeric)});

    // WB10: Numeric × AHLetter
    RE * WBX_10 = makeSeq({Behind(WB_Numeric_EFZ_Star), Ahead(WB_AHLetter)});

    // am not using WB_midNumLetQ ?
    // WB11: Do not break within NUMERIC sequences
    // Numeric (MidNum | MidNumLetQ)    ×    Numeric
    RE * WB_MidNum = makePropertyExpression("wb", "midnum");
    RE * MidNum_MidNumLetQ = makeAlt({WB_MidNum, WB_MidNumLetQ});
    RE * WBX_11 = makeSeq({Behind(makeSeq({WB_Numeric_EFZ_Star, MidNum_MidNumLetQ, WB_EFZ_Star})), Ahead(WB_Numeric)});

    // WB12: Numeric    ×    (MidNum | MidNumLetQ) Numeric --?
    RE * WBX_12 = makeSeq({Behind(WB_Numeric_EFZ_Star), Ahead(makeSeq({MidNum_MidNumLetQ, WB_EFZ_Star, WB_Numeric}))});

    // WB13:Do not break between Katakana
    RE * WB_Katakana = makePropertyExpression("wb", "katakana");
    RE * WBX_13 = makeSeq({Behind(makeSeq({WB_Katakana, WB_EFZ_Star})), Ahead(WB_Katakana)});

    // WB13a: (AHLetter | Numeric | Katakana | ExtendNumLet) × ExtendNumLet , Do not break from extenders.
    RE * WB_ExtendNumLet = makePropertyExpression("wb", "extendnumlet");
    RE * WB_ALetNumKat = makeAlt({WB_AHLetter, WB_Numeric, WB_Katakana, WB_ExtendNumLet});
    RE * WBX_13a = makeSeq({Behind(makeSeq({WB_ALetNumKat, WB_EFZ_Star})), Ahead(WB_ExtendNumLet)});

    // WB13b:Do not break from extenders.
    RE * WB_ALetNumKat_1 = makeAlt({WB_AHLetter, WB_Numeric, WB_Katakana});
    RE * WBX_13b = makeSeq({Behind(makeSeq({WB_ExtendNumLet, WB_EFZ_Star})), Ahead(WB_ALetNumKat_1)});

    // WB15/16: Do not break within emoji flag sequences, do not break between regional indicator (RI)
    RE * WB_RI = makePropertyExpression("wb", "ri");
    // Note: notBehind(RI) == sot | [^RI]
    RE * odd_RI_seq = makeSeq({notBehind(WB_RI), makeRep(makeSeq({WB_RI, WB_EFZ_Star, WB_RI, WB_EFZ_Star}), 0, Rep::UNBOUNDED_REP), WB_RI, WB_EFZ_Star});
    RE * WBX_15_16 = makeSeq({Behind(odd_RI_seq), Ahead(WB_RI)});

    //  (WB3 comes before WB3a and WB3b: no break between CR and LF.)
    RE * WB_all = makeAlt({WB_1, WB_2, makeDiff(makeAlt({WB_3a, WB_3b}), WBX_3)});

    RE * WBX_all = makeAlt({WBX_3, WBX_3c, WBX_3d, WBX_4, WBX_5, WBX_6, WBX_7, WBX_7a, WBX_7b, WBX_7c, WBX_8, WBX_9, WBX_10, WBX_11, WBX_12, WBX_13, WBX_13a, WBX_13b, WBX_15_16});

    // WB999: Break everywhere else.
    RE * WB_999 = makeSeq({Behind(makeAny()), Ahead(makeAny())});

    // Final word boundary rule: break at start/end of text, or break everywhere except where WBX rules apply
    RE * wb = makeAlt({WB_all, makeDiff(WB_999, WBX_all)});

    wb = UCD::linkAndResolve(wb);

    return wb;
}


RE * EnumeratedPropertyBoundary(UCD::EnumeratedPropertyObject * enumObj) {
    unsigned enum_count = enumObj->GetEnumCount();
    std::vector<RE *> assertions;
    auto prop = enumObj->getPropertyCode();
    std::vector<RE *> alts;
    for (unsigned j = 0; j < enum_count; j++) {
        std::string enumVal = enumObj->GetValueEnumName(j);
        RE * expr = makePropertyExpression(UCD::getPropertyFullName(prop), enumVal);
        expr = UCD::linkAndResolve(expr);
        expr = UCD::externalizeProperties(expr);
        alts.push_back(makeSeq({notBehind(expr), Ahead(expr)}));
        alts.push_back(makeSeq({Behind(expr), notAhead(expr)}));
    }
    return makeAlt(alts.begin(), alts.end());
}

const static std::map<RE_TokenizerKind, std::string> PreTokenizerPatterns =

    {{GPT2R50K, R"GPT('(?:[sdmt]|ll|ve|re)| ?\p{L}++| ?\p{N}++| ?[^\s\p{L}\p{N}]++|\s++$|\s+(?!\S)|\s)GPT"},
        {WhitespaceBoundary, R"(\w++|[^\w\s]++)"},
        {WhitespaceSplitBoundary, R"(\S+(?!\S)|\s+(?!\s))"},
        {PunctuationBoundary, R"([[:punct:]]|[^[:punct:]]++)"},
        {DigitBoundary, R"(\d++|[^\d\s]++|\s++)"},
        {ByteLevelBoundary, R"GPT('(?:[sdmt]|ll|ve|re)| ?\p{L}++| ?\p{N}++| ?[^\s\p{L}\p{N}]++|\s+(?!\S)|\s+)GPT"},
        {BertPreTokenizer, R"(\w++|[^\w\s]++)"},
        {SequenceWhitespacePunctuation, R"(\w++|[^\w\s]++)"}};

RE * generateRE_TokenizerRule(RE_TokenizerKind k) {
    auto f = PreTokenizerPatterns.find(k);
    auto & pat = f->second;
    RE * r = re::RE_Parser::parse(pat, re::DEFAULT_MODE, re::RE_Syntax::PXRE, false);
    if (!r) {
        llvm::errs() << "Error: failed to parse Sequence[Whitespace,Punctuation] pattern.\n";
        return nullptr;
    }
    r = UCD::linkAndResolve(r);
    return r;
}

}
