#include <re/alphabet/cluster_alphabet.h>
#include <re/analysis/re_analysis.h>

#include <limits.h>
#include <algorithm>
#include <vector>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <re/adt/adt.h>
#include <re/printer/re_printer.h>
#include <re/alphabet/multiplex_CCs.h>
#include <re/analysis/cc_sequence_search.h>
#include <re/analysis/validation.h>
#include <ucd/core/unicode_set.h>
#include <ucd/utf/utf_encoder.h>
#include <ucd/data/PropertyObjectTable.h>
#include <util/small_flat_set.hpp>

using namespace llvm;

namespace re {

std::pair<int, int> getLengthRange(const RE * re, const cc::Alphabet * indexAlphabet) {
    // Each position of a multiplexed alphabet is one unit of its source alphabet.
    if (const auto * mpx = dyn_cast_or_null<cc::MultiplexedAlphabet>(indexAlphabet)) {
        indexAlphabet = mpx->getSourceAlphabet();
    }
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        std::pair<int, int> range = std::make_pair(INT_MAX, 0);
        for (const RE * a : *alt) {
            auto a_range = getLengthRange(a, indexAlphabet);
            range.first = std::min<int>(range.first, a_range.first);
            range.second = std::max<int>(range.second, a_range.second);
        }
        return range;
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        std::pair<int, int> range = std::make_pair(0, 0);
        for (const RE * re : *seq) {
            auto tmp = getLengthRange(re, indexAlphabet);
            if (LLVM_LIKELY(tmp.first < (INT_MAX - range.first))) {
                range.first += tmp.first;
            } else {
                range.first = INT_MAX;
            }
            if (LLVM_LIKELY(tmp.second < (INT_MAX - range.second))) {
                range.second += tmp.second;
            } else {
                range.second = INT_MAX;
            }
        }
        return range;
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        auto range = getLengthRange(rep->getRE(), indexAlphabet);
        if (LLVM_LIKELY(rep->getLB() != Rep::UNBOUNDED_REP && range.first < INT_MAX)) {
            range.first *= rep->getLB();
        } else {
            range.first = INT_MAX;
        }
        if (LLVM_LIKELY(rep->getUB() != Rep::UNBOUNDED_REP && range.second < INT_MAX)) {
            range.second *= rep->getUB();
        } else {
            range.second = INT_MAX;
        }
        return range;
    } else if (isa<Assertion>(re) || isa<Start>(re) || isa<End>(re)) {
        return std::make_pair(0, 0);
    } else if (const Diff * diff = dyn_cast<Diff>(re)) {
        // The range is determined by the first operand only.
        return getLengthRange(diff->getLH(), indexAlphabet);
    } else if (const Intersect * i = dyn_cast<Intersect>(re)) {
        const auto r1 = getLengthRange(i->getLH(), indexAlphabet);
        const auto r2 = getLengthRange(i->getRH(), indexAlphabet);
        // The matched string cannot be shorter than the largest of the min lengths
        // nor can it be longer than the smallest of the max lengths.
        return std::make_pair(std::max(r1.first, r2.first), std::min(r1.second, r2.second));
    } else if (const CC * cc = dyn_cast<CC>(re)) {
        // (A cluster has any number of codepoints.)
        if (indexAlphabet == &cc::ClusterUnits) return std::make_pair(1, INT_MAX);
        auto alphabet = cc->getAlphabet();
        if (const cc::MultiplexedAlphabet * a = dyn_cast<cc::MultiplexedAlphabet>(alphabet)) {
            alphabet = a->getSourceAlphabet();
        }
        if (isa<cc::CodeUnitAlphabet>(alphabet)) return std::make_pair(1, 1);
        if (indexAlphabet == alphabet) return std::make_pair(1, 1);
        // (A cluster is a character: see cc::isCharacterAlphabet.)
        if ((indexAlphabet == &cc::Unicode) && cc::isCharacterAlphabet(alphabet)) return std::make_pair(1, 1);
        if ((indexAlphabet == &cc::UTF8) && (alphabet == &cc::Unicode)) {
            UTF_Encoder UTF8_Encoder(8);
            return std::make_pair(UTF8_Encoder.encoded_length(lo_codepoint(cc->front())),
                                  UTF8_Encoder.encoded_length(hi_codepoint(cc->back())));
        }
        return std::make_pair(1, INT_MAX);
    } else if (const String * s = dyn_cast<String>(re)) {
        // The Seq of its singleton Unicode CCs.
        const int n = s->size();
        if (indexAlphabet == &cc::Unicode) return std::make_pair(n, n);
        if (indexAlphabet == &cc::UTF8) {
            UTF_Encoder UTF8_Encoder(8);
            int lgth = 0;
            for (const char32_t c : *s) {
                lgth += UTF8_Encoder.encoded_length(c);
            }
            return std::make_pair(lgth, lgth);
        }
        return std::make_pair(n, (n == 0) ? 0 : INT_MAX);
    } else if (const Any * a = dyn_cast<Any>(re)) {
        if (indexAlphabet == &cc::ClusterUnits) return std::make_pair(1, INT_MAX);
        if (indexAlphabet == a->getAlphabet()) return std::make_pair(1, 1);
        if ((indexAlphabet == &cc::Unicode) && cc::isCharacterAlphabet(a->getAlphabet())) return std::make_pair(1, 1);
        if (indexAlphabet == &cc::UTF8) {
            return std::make_pair(1, 4);
        }
        return std::make_pair(1, INT_MAX);
    } else if (const PropertyExpression * pe = dyn_cast<PropertyExpression>(re)) {
        if (pe->getKind() == PropertyExpression::Kind::Boundary) {
            return std::make_pair(0, 0);
        }
        if (indexAlphabet == &cc::Unicode) return std::make_pair(1, 1);
        RE * resolved = pe->getResolvedRE();
        if (resolved) return getLengthRange(resolved, indexAlphabet);
        if (indexAlphabet == &cc::UTF8) {
            return std::make_pair(1, 4);
        }
        return std::make_pair(1, INT_MAX);
    } else if (const Permute * p = dyn_cast<Permute>(re)) {
        std::pair<int, int> range = std::make_pair(0, 0);
        for (const RE * term : *p) {
            auto tmp = getLengthRange(term, indexAlphabet);
            if (LLVM_LIKELY(tmp.first < (INT_MAX - range.first))) {
                range.first += tmp.first;
            } else {
                range.first = INT_MAX;
            }
            if (LLVM_LIKELY(tmp.second < (INT_MAX - range.second))) {
                range.second += tmp.second;
            } else {
                range.second = INT_MAX;
            }
        }
        return range;
    } else if (const Interleavable * s = dyn_cast<Interleavable>(re)) {
        std::pair<int, int> range = std::make_pair(0, 0);
        for (const RE * term : *s) {
            auto tmp = getLengthRange(term, indexAlphabet);
            if (LLVM_LIKELY(tmp.first < (INT_MAX - range.first))) {
                range.first += tmp.first;
            } else {
                range.first = INT_MAX;
            }
            if (LLVM_LIKELY(tmp.second < (INT_MAX - range.second))) {
                range.second += tmp.second;
            } else {
                range.second = INT_MAX;
            }
        }
        return range;
    } else if (const Name * n = dyn_cast<Name>(re)) {
        RE * defn = n->getDefinition();
        if (defn) return getLengthRange(defn, indexAlphabet);
        return std::make_pair(0, INT_MAX);
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        return getLengthRange(c->getCapturedRE(), indexAlphabet);
    } else if (const Reference * r = dyn_cast<Reference>(re)) {
        return getLengthRange(r->getCapture(), indexAlphabet);
    } else if (const Group * g = dyn_cast<Group>(re)) {
        return getLengthRange(g->getRE(), indexAlphabet);
    } else if (const Range * rg = dyn_cast<Range>(re)) {
        // A single character between the two endpoints.
        const auto lo = getLengthRange(rg->getLo(), indexAlphabet);
        const auto hi = getLengthRange(rg->getHi(), indexAlphabet);
        return std::make_pair(std::min(lo.first, hi.first), std::max(lo.second, hi.second));
    }
    UnexpectedRE("getLengthRange", re);
}

struct LookaheadLengthInspector : public RE_Inspector {
    LookaheadLengthInspector(const cc::Alphabet * lengthAlpha) : RE_Inspector(), 
        mLengthAlphabet(lengthAlpha), mMaxLA(0) {}

    void inspectAssertion(Assertion * a) override {
        if (a->getKind() == Assertion::Kind::LookAhead) {
            auto r = getLengthRange(a->getAsserted(), mLengthAlphabet);
            mMaxLA = std::max(mMaxLA, static_cast<unsigned>(r.second));
        }
    }

    void inspectPropertyExpression(PropertyExpression * pe) override {
        if (pe->getKind() == PropertyExpression::Kind::Boundary) {
            if (pe->getPropertyIdentifier() == "w") {
                // Level 2 word boundaries have lookahead up to 2 Unicode cps. 
                if (mLengthAlphabet == &cc::UTF8) {
                    mMaxLA = std::max(mMaxLA, 8U);
                } else {
                    mMaxLA = std::max(mMaxLA, 2U);
                }
            } else {
                if (mLengthAlphabet == &cc::UTF8) {
                    mMaxLA = std::max(mMaxLA, 4U);
                } else {
                    mMaxLA = std::max(mMaxLA, 1U);
                }
            }
        }
    }

    const cc::Alphabet * mLengthAlphabet;
    unsigned mMaxLA;
};

unsigned maxLookaheadLength(const RE * re, const cc::Alphabet * lengthAlpha) {
    LookaheadLengthInspector visitor(lengthAlpha);
    visitor.inspectRE(const_cast<RE *>(re));
    return visitor.mMaxLA;
}

CC * resolveToCC(RE * r) {
    if (r == nullptr) return nullptr;
    if (CC * cc = dyn_cast<CC>(r)) {
        return cc;
    } else if (PropertyExpression * pe = dyn_cast<PropertyExpression>(r)) {
        return resolveToCC(pe->getResolvedRE());
    } else if (Name * n = dyn_cast<Name>(r)) {
        return resolveToCC(n->getDefinition());
    } else if (Capture * c = dyn_cast<Capture>(r)) {
        return resolveToCC(c->getCapturedRE());
    } else if (Reference * ref = dyn_cast<Reference>(r)) {
        // (A property reference matches other characters than its capture.)
        return (ref->getReferencedProperty() == UCD::identity) ? resolveToCC(ref->getCapture()) : nullptr;
    }
    return nullptr;
}

// The Seq of the items of r, with the singleton Unicode CCs of a String (or
// of the Strings of a Seq) in place of the String; nullptr if r has none.
static Seq * expandStrings(RE * r) {
    if (const String * s = dyn_cast<String>(r)) {
        std::vector<RE *> ccs;
        for (const char32_t c : *s) {
            ccs.push_back(makeCC(c));
        }
        return Seq::Create(ccs.begin(), ccs.end());
    } else if (const Seq * seq = dyn_cast<Seq>(r)) {
        if (std::none_of(seq->begin(), seq->end(), [](RE * e) {return isa<String>(e);})) return nullptr;
        std::vector<RE *> items;
        for (RE * e : *seq) {
            if (const String * s = dyn_cast<String>(e)) {
                for (const char32_t c : *s) {
                    items.push_back(makeCC(c));
                }
            } else {
                items.push_back(e);
            }
        }
        return Seq::Create(items.begin(), items.end());
    }
    return nullptr;
}

std::pair<RE *, RE *> ParseUniquePrefix(RE * r) {
    if (Seq * expanded = expandStrings(r)) {
        auto parse = ParseUniquePrefix(expanded);
        if (isEmptySeq(parse.first)) return std::make_pair(parse.first, r);
        return parse;
    }
    if (Seq * seq = dyn_cast<Seq>(r)) {
        if (seq->size() < 2) {
            // No parse possible.
            return std::make_pair(makeSeq(), r);
        }
        // A start symbol (^) is always an unambiguous prefix.
        if (isa<Start>(seq->front())) {
            return std::make_pair(seq->front(),
                                  makeSeq(seq->begin()+1, seq->end()));
        }
        // For ambiguity testing, we need to know if an initial
        // CC sequence can be matched other than at the beginning
        // of the RE, i.e., by any suffix.
        RE * suffix1 = makeSeq(seq->begin()+1, seq->end());
        // Extend the prefix one CC at a time until it cannot occur
        // anywhere within the suffix (leaving a nonempty suffix).
        std::vector<CC *> prefixCCs;
        for (unsigned i = 0; i < seq->size() - 1; ++i) {
            RE * item = (*seq)[i];
            if (CC * cc1 = resolveToCC(item)) {
                prefixCCs.push_back(cc1);
                if (CC_Sequence_Search(prefixCCs, suffix1) == 0) {
                    // Unambiguous prefix found!
                    return std::make_pair(makeSeq(seq->begin(), seq->begin()+i+1),
                                          makeSeq(seq->begin()+i+1, seq->end()));
                }
                continue;
            }
            //  We don't have an expression resolving to a CC.
            //  But if we have a zerowidth item, we can simply
            //  skip it and continue to look for a CC sequence.
            if (isa<Assertion>(item)) {
                continue;
            } else if (PropertyExpression * pe = dyn_cast<PropertyExpression>(item)) {
                if (pe->getKind() == PropertyExpression::Kind::Boundary) {
                    continue;
                }
            }
            //  Otherwise we report that a unique CC sequence prefix cannot be found.
            return std::make_pair(makeSeq(), r);
        }
    }
    return std::make_pair(makeSeq(), r);
}


int minMatchLength(const RE * re) {
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        int minAltLength = INT_MAX;
        for (RE * re : *alt) {
            minAltLength = std::min(minAltLength, minMatchLength(re));
        }
        return minAltLength;
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        int minSeqLength = 0;
        for (RE * re : *seq) {
            minSeqLength += minMatchLength(re);
        }
        return minSeqLength;
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        if (rep->getLB() == 0) return 0;
        else return (rep->getLB()) * minMatchLength(rep->getRE());
    } else if (isa<Assertion>(re)) {
        return 0;
    } else if (const Diff * diff = dyn_cast<Diff>(re)) {
        return minMatchLength(diff->getLH());
    } else if (const Intersect * e = dyn_cast<Intersect>(re)) {
        return std::min(minMatchLength(e->getLH()), minMatchLength(e->getRH()));
    } else if (isa<Any>(re)) {
        return 1;
    } else if (isa<CC>(re)) {
        return 1;
    } else if (const String * s = dyn_cast<String>(re)) {
        return s->size();
    } else if (const Name * n = dyn_cast<Name>(re)) {
        // An undefined (external) name has an unknown length.
        const RE * const defn = n->getDefinition();
        return defn ? minMatchLength(defn) : 0;
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        return minMatchLength(c->getCapturedRE());
    } else if (const Reference * r = dyn_cast<Reference>(re)) {
        return minMatchLength(r->getCapture());
    } else if (const Group * g = dyn_cast<Group>(re)) {
        return minMatchLength(g->getRE());
    } else if (isa<Range>(re)) {
        return 1;
    } else if (const PropertyExpression * pe = dyn_cast<PropertyExpression>(re)) {
        return (pe->getKind() == PropertyExpression::Kind::Codepoint) ? 1 : 0;
    } else if (const Permute * p = dyn_cast<Permute>(re)) {
        int minLength = 0;
        for (RE * term : *p) {
            minLength += minMatchLength(term);
        }
        return minLength;
    } else if (const Interleavable * s = dyn_cast<Interleavable>(re)) {
        int minLength = 0;
        for (RE * term : *s) {
            minLength += minMatchLength(term);
        }
        return minLength;
    } else if (isa<Start, End>(re)) {
        return 0;
    }
    UnexpectedRE("minMatchLength", re);
}


struct FixedUTF8Validator : public RE_Validator {
    FixedUTF8Validator() : RE_Validator("FixedUTF8Validator") {}

    bool validateCC(const CC * cc) override {
        auto alphabet = cc->getAlphabet();
        if (const cc::MultiplexedAlphabet * a = dyn_cast<cc::MultiplexedAlphabet>(alphabet)) {
            alphabet = a->getSourceAlphabet();
        }
        if (alphabet == &cc::Unicode) {
            UTF_Encoder UTF8_Encoder(8);
            auto min_lgth = UTF8_Encoder.encoded_length(lo_codepoint(cc->front()));
            auto max_lgth = UTF8_Encoder.encoded_length(hi_codepoint(cc->back()));
            return min_lgth == max_lgth;
        }
        return (alphabet == &cc::UTF8) || (alphabet == &cc::Byte);
    }

    bool validateAny(const Any * a) override {
        return a->getAlphabet() == &cc::UTF8;
    }

    bool validateName(const Name * name) override {
        return false;
    }

    bool validatePropertyExpression(const PropertyExpression * pe) override {
        return false;
    }
};

bool validateFixedUTF8(const RE * r) {
    return FixedUTF8Validator().validateRE(r);
}

struct ReferenceFree : public RE_Validator {
    ReferenceFree() : RE_Validator("ReferenceFree") {}

    bool validateReference(const Reference * ref) override {
        return false;
    }
    // (A property reference, \p{script=\1}, is resolved to its Reference.)
    bool validatePropertyExpression(const PropertyExpression * pe) override {
        return !isa_and_nonnull<Reference>(pe->getResolvedRE());
    }
};

bool hasReference(const RE * r) {
    return !ReferenceFree().validateRE(r);
}

struct AssertionFree : public RE_Validator {
    AssertionFree() : RE_Validator("AssertionFree") {}

    bool validateAssertion(const Assertion * a) override {
        return false;
    }
};

bool hasAssertion(const RE * r) {
    return !AssertionFree().validateRE(r);
}

struct PropertyReferenceFree : public RE_Validator {
    PropertyReferenceFree() : RE_Validator("PropertyReferenceFree") {}

    bool validateReference(const Reference * ref) override {
        return ref->getReferencedProperty() == UCD::identity;
    }
    bool validatePropertyExpression(const PropertyExpression * pe) override {
        return !isa_and_nonnull<Reference>(pe->getResolvedRE());
    }
};

bool hasPropertyReference(const RE * r) {
    return !PropertyReferenceFree().validateRE(r);
}

struct ByteTestComplexity {

    void gatherTests(RE * re);

    UCD::UnicodeSet equalityTests;
    UCD::UnicodeSet lessThanTests;
    unsigned testCount;
    unsigned testLimit;
};

void ByteTestComplexity::gatherTests(RE * re) {
    if (const CC * cc = dyn_cast<CC>(re)) {
        for (const auto range : *cc) {
            const auto lo = re::lo_codepoint(range);
            const auto hi = re::hi_codepoint(range);
            if (lo == hi) {
                if (!equalityTests.contains(lo)) {
                    equalityTests.insert(lo);
                    testCount++;
                }
            } else {
                if (lo > 0) {
                    if (!lessThanTests.contains(lo)) {
                        lessThanTests.insert(lo);
                        testCount++;
                    }
                }
                if (hi < 0xFF) {
                    if (!lessThanTests.contains(hi+1)) {
                        lessThanTests.insert(hi+1);
                        testCount++;
                    }
                }
            }
            if (testCount > testLimit) return;
        }
    } else if (const String * s = dyn_cast<String>(re)) {
        // Each singleton CC is an equality test.
        for (const char32_t c : *s) {
            if (!equalityTests.contains(c)) {
                equalityTests.insert(c);
                testCount++;
            }
            if (testCount > testLimit) return;
        }
    } else if (const Name * n = dyn_cast<Name>(re)) {
        if (RE * const defn = n->getDefinition()) {
            gatherTests(defn);
        }
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (RE * item : *alt) {
            gatherTests(item);
        }
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        for (RE * item : *seq) {
            gatherTests(item);
        }
    } else if (const Assertion * a = dyn_cast<Assertion>(re)) {
        gatherTests(a->getAsserted());
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        gatherTests(rep->getRE());
    } else if (const Diff * diff = dyn_cast<Diff>(re)) {
        gatherTests(diff->getLH());
        gatherTests(diff->getRH());
    } else if (const Intersect * e = dyn_cast<Intersect>(re)) {
        gatherTests(e->getLH());
        gatherTests(e->getRH());
    } else if (const Group * g = dyn_cast<Group>(re)) {
        gatherTests(g->getRE());
    } else if (const Range * rg = dyn_cast<Range>(re)) {
        gatherTests(rg->getLo());
        gatherTests(rg->getHi());
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        gatherTests(c->getCapturedRE());
    } else if (const Reference * r = dyn_cast<Reference>(re)) {
        gatherTests(r->getCapture());
    } else if (const PropertyExpression * pe = dyn_cast<PropertyExpression>(re)) {
        if (RE * resolved = pe->getResolvedRE()) {
            gatherTests(resolved);
        }
    } else if (const Permute * p = dyn_cast<Permute>(re)) {
        for (RE * term : *p) {
            gatherTests(term);
        }
    } else if (const Interleavable * s = dyn_cast<Interleavable>(re)) {
        for (RE * term : *s) {
            gatherTests(term);
        }
    } else if (!isa<Any, Start, End>(re)) {
        UnexpectedRE("ByteTestComplexity::gatherTests", re);
    }
}

bool byteTestsWithinLimit(RE * re, unsigned limit) {
    ByteTestComplexity btc_object;
    btc_object.testCount = 0;
    btc_object.testLimit = limit;
    btc_object.gatherTests(re);
    return btc_object.testCount <= btc_object.testLimit;
}

bool hasEndAnchor(const RE * re) {
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * re : *alt) {
            if (!hasEndAnchor(re)) {
                return false;
            }
        }
        return true;
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        // (Empty Strings have no items: the last item precedes them.)
        auto last = seq->rbegin();
        while ((last != seq->rend()) && isa<String>(*last) && cast<String>(*last)->empty()) ++last;
        return (last != seq->rend()) && hasEndAnchor(*last);
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        // (With no repetition, the match ends where it is.)
        return (rep->getLB() > 0) && hasEndAnchor(rep->getRE());
    } else if (const Diff * diff = dyn_cast<Diff>(re)) {
        return hasEndAnchor(diff->getLH());
    } else if (const Intersect * e = dyn_cast<Intersect>(re)) {
        return hasEndAnchor(e->getLH()) && hasEndAnchor(e->getRH());
    } else if (isa<End>(re)) {
        return true;
    } else if (isa<Any, Assertion, CC, Name, PropertyExpression, Capture, Reference,
                   Group, Start, Range, Permute, Interleavable, String>(re)) {
        return false;
    }
    UnexpectedRE("hasEndAnchor", re);
}

class EndFreeValidator : public RE_Validator {
public:
    EndFreeValidator() : RE_Validator("EndFreeValidator", NameProcessingMode::ProcessDefinition) {}
    bool validateEnd(const End * e) override {return false;}
};

// Does the RE have Start or End anchors anywhere (including within
// assertions and the definitions of names)?
bool hasAnchorAnywhere(const RE * re) {
    if (isa<Start>(re) || isa<End>(re)) return true;
    if (const Seq * seq = dyn_cast<Seq>(re)) {
        for (const RE * e : *seq) if (hasAnchorAnywhere(e)) return true;
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * e : *alt) if (hasAnchorAnywhere(e)) return true;
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        return hasAnchorAnywhere(rep->getRE());
    } else if (const Assertion * a = dyn_cast<Assertion>(re)) {
        return hasAnchorAnywhere(a->getAsserted());
    } else if (const Diff * d = dyn_cast<Diff>(re)) {
        return hasAnchorAnywhere(d->getLH()) || hasAnchorAnywhere(d->getRH());
    } else if (const Intersect * x = dyn_cast<Intersect>(re)) {
        return hasAnchorAnywhere(x->getLH()) || hasAnchorAnywhere(x->getRH());
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        return hasAnchorAnywhere(c->getCapturedRE());
    } else if (const Group * g = dyn_cast<Group>(re)) {
        return hasAnchorAnywhere(g->getRE());
    } else if (const Name * n = dyn_cast<Name>(re)) {
        return n->getDefinition() && hasAnchorAnywhere(n->getDefinition());
    }
    return false;
}

bool anyEndAnchor(const RE * re) {
    return !EndFreeValidator().validateRE(re);
}



//  Track the UTF-8 decoding state through re: pending is the number of
//  continuation bytes still expected, and chars counts completed characters.
//  Every string matched by re must drive the state identically; otherwise
//  (or for anything other than UTF-8 code unit CCs) return false.
static bool trackUTF8Characters(const RE * re, unsigned & pending, unsigned & chars) {
    if (const CC * cc = dyn_cast<CC>(re)) {
        if ((cc->getAlphabet() != &cc::UTF8) || cc->empty()) return false;
        const auto lo = lo_codepoint(cc->front());
        const auto hi = hi_codepoint(cc->back());
        if (pending > 0) {
            if ((lo < 0x80) || (hi > 0xBF)) return false;
            if (--pending == 0) ++chars;
        } else if (hi <= 0x7F) {
            ++chars;
        } else if ((lo >= 0xC0) && (hi <= 0xDF)) {
            pending = 1;
        } else if ((lo >= 0xE0) && (hi <= 0xEF)) {
            pending = 2;
        } else if ((lo >= 0xF0) && (hi <= 0xF7)) {
            pending = 3;
        } else {
            return false;
        }
        return true;
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        for (const RE * e : *seq) {
            if (!trackUTF8Characters(e, pending, chars)) return false;
        }
        return true;
    } else if (const String * s = dyn_cast<String>(re)) {
        // Its CCs are Unicode CCs, not UTF-8 code units.
        return s->empty();
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        if (alt->empty()) return false;
        bool first = true;
        unsigned altPending = 0, altChars = 0;
        for (const RE * e : *alt) {
            unsigned p = pending, c = chars;
            if (!trackUTF8Characters(e, p, c)) return false;
            if (first) {
                altPending = p; altChars = c; first = false;
            } else if ((p != altPending) || (c != altChars)) {
                return false;
            }
        }
        pending = altPending;
        chars = altChars;
        return true;
    }
    return false;
}

//  Does every string matched by re encode exactly one character in UTF-8?
bool isUTF8EncodedCharacter(const RE * re) {
    unsigned pending = 0, chars = 0;
    return trackUTF8Characters(re, pending, chars) && (pending == 0) && (chars == 1);
}

//  The offset of the match marker after re (0: at the last code unit of the
//  match; 1: at the next character), given the offset of the marker before
//  it, following RE_Block_Compiler: a sequence folds the marker through its
//  items, an alternation aligns its branches to the furthest (AlignMarkers),
//  and zero-width assertions leave the marker where it is, other than a
//  lookahead of one character, which is compiled in place and leaves the
//  marker on the following position (for a negative lookahead, possibly past
//  the end of the data).  Longer lookaheads are named externals (LookAheadNamer,
//  using the same measure), which leave the marker in place.
static unsigned offsetFrom(const RE * re, unsigned in, bool indexedUTF8) {
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        if (alt->empty()) return 0;     // (matching nothing: the marker is cleared)
        unsigned altOffset = 0;
        for (const RE * a : *alt) {
            altOffset = std::max(altOffset, offsetFrom(a, in, indexedUTF8));
        }
        return altOffset;
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        unsigned offset = in;
        for (const RE * e : *seq) {
            offset = offsetFrom(e, offset, indexedUTF8);
        }
        return offset;
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        if (rep->getUB() == Rep::UNBOUNDED_REP) return 1;
        if (rep->getUB() == 0) return in;
        const unsigned body = offsetFrom(rep->getRE(), in, indexedUTF8);
        return rep->getLB() == 0 ? std::max(in, body) : body;
    } else if (isa<Start>(re)) {
        return 1;
    } else if (isa<End>(re)) {
        //  End is compiled with a lookahead, leaving the marker in place.
        return in;
    } else if (const Assertion * a = dyn_cast<Assertion>(re)) {
        const RE * asserted = a->getAsserted();
        if (a->getKind() == Assertion::Kind::LookBehind) {
            //  The lookbehind is compiled from everywhere (at the next code unit).
            return std::max(in, offsetFrom(asserted, 1, indexedUTF8));
        }
        if (isa<End>(asserted)) return in;
        //  With UTF-8 indexing, a lookahead of one UTF-8 encoded character is
        //  also compiled in place (and not named by LookAheadNamer).
        if (indexedUTF8 && isUTF8EncodedCharacter(asserted)) return 1;
        const auto range = getLengthRange(asserted, &cc::Unicode);
        if (range.second == 0) return std::max(in, offsetFrom(asserted, 1, indexedUTF8));
        if (range.second == 1) return 1;
        return in;
    } else if (const Diff * diff = dyn_cast<Diff>(re)) {
        //  The difference of an empty sequence and a zero-width assertion (e.g. not
        //  a grapheme boundary) is compiled at the next character.
        if (isEmptySeq(diff->getLH())) return 1;
        return offsetFrom(diff->getLH(), in, indexedUTF8);
    } else if (const Intersect * e = dyn_cast<Intersect>(re)) {
        if (isEmptySeq(e->getLH()) || isEmptySeq(e->getRH())) return 1;
        return std::min(offsetFrom(e->getLH(), in, indexedUTF8), offsetFrom(e->getRH(), in, indexedUTF8));
    } else if (isa<Any>(re)) {
        return 0;
    } else if (isa<CC>(re)) {
        return 0;
    } else if (const String * s = dyn_cast<String>(re)) {
        return s->empty() ? in : 0;
    } else if (const PropertyExpression * pe = dyn_cast<PropertyExpression>(re)) {
        if (pe->getKind() == PropertyExpression::Kind::Boundary) {
            return 1;
        }
        return 0;
    } else if (const Group * g = dyn_cast<Group>(re)) {
        return offsetFrom(g->getRE(), in, indexedUTF8);
    } else if (const Name * n = dyn_cast<Name>(re)) {
        //  An End anchor that is named is a zero-width external (that of a
        //  reversed region), which is matched at the next character.
        if (n->getDefinition() && isa<End>(n->getDefinition())) return 1;
        return n->getDefinition() ? offsetFrom(n->getDefinition(), in, indexedUTF8) : 0;
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        return offsetFrom(c->getCapturedRE(), in, indexedUTF8);
    } else if (isa<Range, Reference, Permute, Interleavable>(re)) {
        return 0;
    }
    UnexpectedRE("grepOffset", re);
}

//  The offset of the final match marker: the compiler begins with the marker
//  at the next character of every position.
unsigned grepOffset(const RE * re, bool indexedUTF8) {
    return offsetFrom(re, 1, indexedUTF8);
}

CC * exactCharClass(RE * r) {
    if (r == nullptr) return nullptr;
    if (CC * cc = dyn_cast<CC>(r)) return cc;
    if (const Any * a = dyn_cast<Any>(r)) return makeCC(0, UCD::UNICODE_MAX, a->getAlphabet());
    if (PropertyExpression * pe = dyn_cast<PropertyExpression>(r)) {
        return (pe->getKind() == PropertyExpression::Kind::Codepoint) ? exactCharClass(pe->getResolvedRE()) : nullptr;
    }
    if (Name * n = dyn_cast<Name>(r)) return exactCharClass(n->getDefinition());
    // Two classes in one alphabet, if they can be.
    auto alike = [](CC * & a, CC * & b) {
        if ((a == nullptr) || (b == nullptr)) return false;
        if (a->getAlphabet() == b->getAlphabet()) return true;
        for (CC ** c : {&a, &b}) {
            if ((*c)->getAlphabet() == &cc::Unicode) continue;
            if (((*c)->getAlphabet() != &cc::UTF8) || (*c)->empty() || ((*c)->max_codepoint() > 0x7F)) return false;
            *c = makeCC(static_cast<const UCD::UnicodeSet &>(**c), &cc::Unicode);
        }
        return true;
    };
    if (Alt * alt = dyn_cast<Alt>(r)) {
        CC * u = nullptr;
        for (RE * e : *alt) {
            CC * c = exactCharClass(e);
            if (u == nullptr) {
                u = c;
                if (u == nullptr) return nullptr;
            } else {
                if (!alike(u, c)) return nullptr;
                u = makeCC(u, c);
            }
        }
        return u;
    }
    RE * lh = nullptr;
    RE * rh = nullptr;
    if (Diff * d = dyn_cast<Diff>(r)) {
        lh = d->getLH();
        rh = d->getRH();
    } else if (Intersect * x = dyn_cast<Intersect>(r)) {
        lh = x->getLH();
        rh = x->getRH();
    } else {
        return nullptr;
    }
    CC * a = exactCharClass(lh);
    CC * b = exactCharClass(rh);
    if (!alike(a, b)) return nullptr;
    return isa<Diff>(r) ? subtractCC(a, b) : intersectCC(a, b);
}

// Is the RE a back reference (named, perhaps), which does not match every
// character of the class of its capture?
static bool isReference(const RE * r) {
    while (const Name * n = dyn_cast<Name>(r)) {
        r = n->getDefinition();
        if (r == nullptr) return false;
    }
    return isa<Reference>(r);
}

CC * resolveCharClass(RE * r) {
    if (isReference(r)) return nullptr;
    if (CC * cc = resolveToCC(r)) return cc;
    if (const Any * a = dyn_cast<Any>(r)) {
        return makeCC(0, UCD::UNICODE_MAX, a->getAlphabet());
    } else if (const Alt * alt = dyn_cast<Alt>(r)) {
        CC * u = nullptr;
        for (RE * e : *alt) {
            CC * cc = resolveCharClass(e);
            if ((cc == nullptr) || (u && (u->getAlphabet() != cc->getAlphabet()))) return nullptr;
            u = u ? makeCC(u, cc) : cc;
        }
        return u;
    } else if (const Diff * d = dyn_cast<Diff>(r)) {
        CC * lh = resolveCharClass(d->getLH());
        CC * rh = resolveCharClass(d->getRH());
        if (lh && rh && (lh->getAlphabet() == rh->getAlphabet())) return subtractCC(lh, rh);
    } else if (const Intersect * x = dyn_cast<Intersect>(r)) {
        CC * lh = resolveCharClass(x->getLH());
        CC * rh = resolveCharClass(x->getRH());
        if (lh && rh && (lh->getAlphabet() == rh->getAlphabet())) return intersectCC(lh, rh);
    }
    return nullptr;
}

CC * firstCharClass(RE * r) {
    if (CC * cc = resolveCharClass(r)) return cc;
    if (const Seq * seq = dyn_cast<Seq>(r)) {
        // (Empty Strings have no items, and a lookbehind consumes no
        // character: the first item follows them.)
        auto first = seq->begin();
        while ((first != seq->end()) &&
               ((isa<String>(*first) && cast<String>(*first)->empty()) ||
                (isa<Assertion>(*first) && (cast<Assertion>(*first)->getKind() == Assertion::Kind::LookBehind)))) ++first;
        if ((first == seq->end()) || (getLengthRange(*first, &cc::Unicode).first == 0)) return nullptr;
        return firstCharClass(*first);
    } else if (const String * s = dyn_cast<String>(r)) {
        if (s->empty()) return nullptr;
        return makeCC((*s)[0]);
    } else if (const Rep * rep = dyn_cast<Rep>(r)) {
        if (rep->getLB() == 0) return nullptr;
        return firstCharClass(rep->getRE());
    } else if (const Alt * alt = dyn_cast<Alt>(r)) {
        CC * u = nullptr;
        for (RE * e : *alt) {
            CC * cc = firstCharClass(e);
            if ((cc == nullptr) || (u && (u->getAlphabet() != cc->getAlphabet()))) return nullptr;
            u = u ? makeCC(u, cc) : cc;
        }
        return u;
    } else if (const Name * n = dyn_cast<Name>(r)) {
        if (n->getDefinition()) return firstCharClass(n->getDefinition());
    } else if (const Capture * c = dyn_cast<Capture>(r)) {
        return firstCharClass(c->getCapturedRE());
    } else if (const Group * g = dyn_cast<Group>(r)) {
        return firstCharClass(g->getRE());
    }
    return nullptr;
}

//  The elements of r as a sequence, seeing through nested sequences, Strings
//  (sequences of singleton CCs) and single alternatives (which unsimplified
//  REs may contain).
static void flattenSeq(RE * r, std::vector<RE *> & elems) {
    if (const Alt * alt = dyn_cast<Alt>(r)) {
        if (alt->size() == 1) {
            flattenSeq(alt->front(), elems);
            return;
        }
    } else if (const Seq * seq = dyn_cast<Seq>(r)) {
        for (RE * e : *seq) {
            flattenSeq(e, elems);
        }
        return;
    } else if (const String * s = dyn_cast<String>(r)) {
        for (const char32_t c : *s) {
            elems.push_back(makeCC(c));
        }
        return;
    }
    elems.push_back(r);
}

bool parseStringClass(RE * r, std::vector<std::vector<CC *>> & strings) {
    std::vector<RE *> alternatives;
    std::vector<RE *> pending{r};
    while (!pending.empty()) {
        RE * a = pending.back();
        pending.pop_back();
        if (const Name * n = dyn_cast<Name>(a)) {
            if (n->getDefinition() == nullptr) return false;
            pending.push_back(n->getDefinition());
        } else if (const Alt * alt = dyn_cast<Alt>(a)) {
            for (RE * e : *alt) pending.push_back(e);
        } else {
            alternatives.push_back(a);
        }
    }
    bool multi = false;
    for (RE * a : alternatives) {
        std::vector<RE *> items;
        flattenSeq(a, items);
        std::vector<CC *> str;
        for (RE * item : items) {
            CC * const cc = resolveCharClass(item);
            if ((cc == nullptr) || cc->empty()) return false;
            str.push_back(cc);
        }
        if (str.empty()) return false;
        multi |= (str.size() > 1);
        strings.push_back(std::move(str));
    }
    return multi;
}

bool parseGuardedStringClass(RE * r, std::vector<std::vector<CC *>> & strings,
                             std::vector<std::vector<std::vector<CC *>>> & guards) {
    std::vector<RE *> alternatives;
    std::vector<RE *> pending{r};
    while (!pending.empty()) {
        RE * a = pending.back();
        pending.pop_back();
        if (const Name * n = dyn_cast<Name>(a)) {
            if (n->getDefinition() == nullptr) return false;
            pending.push_back(n->getDefinition());
        } else if (const Alt * alt = dyn_cast<Alt>(a)) {
            for (RE * e : *alt) pending.push_back(e);
        } else {
            alternatives.push_back(a);
        }
    }
    // A sequence of character classes.
    auto literal = [](RE * e, std::vector<CC *> & str) {
        std::vector<RE *> items;
        flattenSeq(e, items);
        for (RE * item : items) {
            CC * const cc = resolveCharClass(item);
            if ((cc == nullptr) || cc->empty()) return false;
            str.push_back(cc);
        }
        return !str.empty();
    };
    bool multi = false;
    for (RE * a : alternatives) {
        std::vector<RE *> items;
        flattenSeq(a, items);
        std::vector<std::vector<CC *>> g;
        if (!items.empty()) {
            RE * last = items.back();
            while (const Name * n = dyn_cast<Name>(last)) {
                if (n->getDefinition() == nullptr) break;
                last = n->getDefinition();
            }
            const Assertion * const la = dyn_cast<Assertion>(last);
            if (la && (la->getKind() == Assertion::Kind::LookAhead) && (la->getSense() == Assertion::Sense::Negative)) {
                std::vector<RE *> gs;
                if (const Alt * alt = dyn_cast<Alt>(la->getAsserted())) {
                    gs.assign(alt->begin(), alt->end());
                } else {
                    gs.push_back(la->getAsserted());
                }
                for (RE * e : gs) {
                    g.emplace_back();
                    if (!literal(e, g.back())) return false;
                }
                items.pop_back();
            }
        }
        std::vector<CC *> str;
        if (!literal(makeSeq(items.begin(), items.end()), str)) return false;
        multi |= (str.size() > 1) || !g.empty();
        strings.push_back(std::move(str));
        guards.push_back(std::move(g));
    }
    return multi;
}

// Can the strings s (at offset i) and t (at offset 0) match the same text
// over the k positions starting at offset i of s and 0 of t?
static bool overlaps(const std::vector<CC *> & s, size_t i, const std::vector<CC *> & t, size_t k) {
    for (size_t j = 0; j < k; ++j) {
        if (!s[i + j]->intersects(*t[j])) return false;
    }
    return true;
}

bool isRepeatableStringClass(const std::vector<std::vector<CC *>> & strings) {
    for (const auto & s : strings) {
        for (const auto & t : strings) {
            // (A) No proper suffix of s matches a proper prefix of t.
            const size_t m = std::min(s.size(), t.size());
            for (size_t k = 1; k < m; ++k) {
                if (overlaps(s, s.size() - k, t, k)) return false;
            }
            // (B) No occurrence of t lies strictly within s.
            for (size_t i = 1; i + t.size() < s.size(); ++i) {
                if (overlaps(s, i, t, t.size())) return false;
            }
        }
    }
    return true;
}

bool isPrimitiveString(const std::vector<CC *> & s) {
    const size_t n = s.size();
    for (size_t d = 1; d < n; ++d) {
        bool occurs = true;
        for (size_t k = 0; occurs && (k < n); ++k) {
            occurs = s[(d + k) % n]->intersects(*s[k]);
        }
        if (occurs) return false;
    }
    return n > 0;
}

unsigned firstCharacterLength(const std::vector<CC *> & s) {
    if (s.empty() || s.front()->empty()) return 0;
    if (s.front()->getAlphabet() != &cc::UTF8) return 1;
    auto length = [](codepoint_t lead) -> unsigned {
        if (lead < 0x80) return 1;
        if (lead < 0xC0) return 0;
        return (lead < 0xE0) ? 2 : ((lead < 0xF0) ? 3 : 4);
    };
    const unsigned first = length(lo_codepoint(s.front()->front()));
    return (first == length(hi_codepoint(s.front()->back()))) ? first : 0;
}

bool isEndLookahead(RE * r) {
    while (const Name * n = dyn_cast<Name>(r)) {
        if (n->getDefinition() == nullptr) return false;
        r = n->getDefinition();
    }
    const Assertion * const a = dyn_cast<Assertion>(r);
    return a && (a->getKind() == Assertion::Kind::LookAhead) && (a->getSense() == Assertion::Sense::Positive)
           && isa<End>(a->getAsserted());
}

// Does the zero-width assertion r (through names, alternations and sequences
// of assertions) hold at the end of the text?  A negative lookahead of an RE
// that matches at least one character does.
static bool holdsAtEnd(RE * r) {
    if (const Name * n = dyn_cast<Name>(r)) {
        return n->getDefinition() && holdsAtEnd(n->getDefinition());
    } else if (const Alt * alt = dyn_cast<Alt>(r)) {
        for (RE * a : *alt) {
            if (holdsAtEnd(a)) return true;
        }
        return false;
    } else if (const Seq * seq = dyn_cast<Seq>(r)) {
        for (RE * a : *seq) {
            if (!holdsAtEnd(a)) return false;
        }
        return true;
    } else if (const Assertion * a = dyn_cast<Assertion>(r)) {
        return (a->getKind() == Assertion::Kind::LookAhead) && (a->getSense() == Assertion::Sense::Negative)
               && (getLengthRange(a->getAsserted(), &cc::Unicode).first > 0);
    }
    return false;
}

static std::pair<int, int> addLengths(std::pair<int, int> a, std::pair<int, int> b) {
    a.first = (b.first < (INT_MAX - a.first)) ? a.first + b.first : INT_MAX;
    a.second = (b.second < (INT_MAX - a.second)) ? a.second + b.second : INT_MAX;
    return a;
}

std::pair<int, int> getCharacterLengthRange(const RE * re) {
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        std::pair<int, int> range = std::make_pair(INT_MAX, 0);
        for (const RE * a : *alt) {
            const auto r = getCharacterLengthRange(a);
            range.first = std::min(range.first, r.first);
            range.second = std::max(range.second, r.second);
        }
        return range;
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        std::pair<int, int> range = std::make_pair(0, 0);
        for (const RE * e : *seq) range = addLengths(range, getCharacterLengthRange(e));
        return range;
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        auto range = getCharacterLengthRange(rep->getRE());
        const auto times = [](int n, int k) {
            if (k == 0) return 0;
            return ((k == Rep::UNBOUNDED_REP) || (n == INT_MAX) || (n > INT_MAX / k)) ? INT_MAX : n * k;
        };
        return std::make_pair(times(range.first, rep->getLB()), times(range.second, rep->getUB()));
    } else if (const CC * cc = dyn_cast<CC>(re)) {
        if (cc->getAlphabet() != &cc::UTF8) return getLengthRange(cc, &cc::Unicode);
        if (cc->empty()) return std::make_pair(1, 1);
        // (A class of code units: of continuation bytes, of others, or of both.)
        const bool continuation = cc->intersects(UCD::UnicodeSet(0x80, 0xBF));
        const bool other = cc->intersects(UCD::UnicodeSet(0x00, 0x7F)) || cc->intersects(UCD::UnicodeSet(0xC0, 0xFF));
        return std::make_pair(other && !continuation ? 1 : 0, other ? 1 : 0);
    } else if (const Name * n = dyn_cast<Name>(re)) {
        if (n->getDefinition()) return getCharacterLengthRange(n->getDefinition());
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        return getCharacterLengthRange(c->getCapturedRE());
    } else if (const Diff * diff = dyn_cast<Diff>(re)) {
        return getCharacterLengthRange(diff->getLH());
    } else if (const Intersect * x = dyn_cast<Intersect>(re)) {
        const auto r1 = getCharacterLengthRange(x->getLH());
        const auto r2 = getCharacterLengthRange(x->getRH());
        return std::make_pair(std::max(r1.first, r2.first), std::min(r1.second, r2.second));
    }
    return getLengthRange(re, &cc::Unicode);
}

template <typename Length>
static bool lengthClassesBy(RE * re, const Length & length, unsigned limit, LengthClasses & classes);

bool lengthClasses(RE * re, const cc::Alphabet * alphabet, unsigned limit, LengthClasses & classes) {
    return lengthClassesBy(re, [alphabet](const RE * r) {return getLengthRange(r, alphabet);}, limit, classes);
}

bool characterLengthClasses(RE * re, unsigned limit, LengthClasses & classes) {
    return lengthClassesBy(re, [](const RE * r) {return getCharacterLengthRange(r);}, limit, classes);
}

template <typename Length>
static bool lengthClassesBy(RE * re, const Length & length, unsigned limit, LengthClasses & classes) {
    classes.clear();
    const auto range = length(re);
    if (range.first == range.second) {
        if (range.first == INT_MAX) return false;
        classes.emplace(range.first, re);
        return true;
    }
    if (range.second == INT_MAX) return false;
    auto add = [](LengthClasses & C, int k, RE * r) {
        auto f = C.find(k);
        if (f == C.end()) {
            C.emplace(k, r);
        } else {
            f->second = makeAlt({f->second, r});
        }
    };
    if (Alt * const alt = dyn_cast<Alt>(re)) {
        for (RE * e : *alt) {
            LengthClasses E;
            if (!lengthClassesBy(e, length, limit, E)) return false;
            for (const auto & c : E) add(classes, c.first, c.second);
        }
    } else if (Seq * const seq = dyn_cast<Seq>(re)) {
        classes.emplace(0, makeSeq());
        for (RE * e : *seq) {
            LengthClasses E;
            if (!lengthClassesBy(e, length, limit, E)) return false;
            LengthClasses next;
            for (const auto & a : classes) {
                for (const auto & b : E) add(next, a.first + b.first, makeSeq({a.second, b.second}));
            }
            if (next.size() > limit) return false;
            classes = std::move(next);
        }
    } else if (Rep * const rep = dyn_cast<Rep>(re)) {
        if ((rep->getLB() != 0) || (rep->getUB() != 1)) return false;
        if (!lengthClassesBy(rep->getRE(), length, limit, classes)) return false;
        add(classes, 0, makeSeq());
    } else if (Name * const n = dyn_cast<Name>(re)) {
        if (n->getDefinition() == nullptr) return false;
        return lengthClassesBy(n->getDefinition(), length, limit, classes);
    } else {
        return false;
    }
    return classes.size() <= limit;
}

bool parseLookaheadChain(RE * body, const cc::Alphabet * lengthAlpha, std::vector<LookaheadSegment> & segments,
                         bool requireStar, bool boundedFixed) {
    segments.clear();
    std::vector<RE *> elems;
    flattenSeq(body, elems);
    // A final lookahead of the end of the text, (?=$), is the end of the text.
    if (!elems.empty() && isEndLookahead(elems.back())) elems.back() = makeEnd();
    // Assertions just before the end of the text that hold there (as after a
    // possessive repetition X{lb,}+ (?!X) $) are dropped.
    if (!elems.empty() && isa<End>(elems.back())) {
        size_t n = elems.size() - 1;
        while ((n > 0) && holdsAtEnd(elems[n - 1])) n--;
        elems.erase(elems.begin() + n, elems.end() - 1);
    }
    // Group the elements into star segments and maximal fixed segments.
    std::vector<RE *> fixed;
    auto closeFixed = [&]() -> bool {
        if (fixed.empty()) return true;
        RE * const F = makeSeq(fixed.begin(), fixed.end());
        fixed.clear();
        const auto range = getLengthRange(F, lengthAlpha);
        if ((range.first < 1) || (grepOffset(F) != 0)) return false;
        if (range.first == range.second) {
            segments.push_back(LookaheadSegment{false, false, nullptr, F, 0, range.first});
            return true;
        }
        // Several lengths: the length classes, each of fixed length.
        LengthClasses classes;
        if (!boundedFixed || !lengthClasses(F, lengthAlpha, LengthClassLimit, classes)) return false;
        LookaheadSegment seg{false, false, nullptr, F, 0, range.first};
        for (const auto & c : classes) {
            if ((c.first < 1) || (grepOffset(c.second) != 0)) return false;
            seg.lengths.emplace_back(c.first, c.second);
        }
        segments.push_back(std::move(seg));
        return true;
    };
    bool hasStar = false;
    for (unsigned i = 0; i < elems.size(); ++i) {
        RE * const e = elems[i];
        if (const Rep * rep = dyn_cast<Rep>(e)) {
            if (rep->getUB() == Rep::UNBOUNDED_REP) {
                CC * const X = resolveCharClass(rep->getRE());
                std::vector<std::vector<CC *>> strings;
                std::vector<std::vector<std::vector<CC *>>> guards;
                if (X == nullptr && rep->getLB() <= 1 && parseGuardedStringClass(rep->getRE(), strings, guards)) {
                    // A string class (see isRepeatableStringClass), possibly with guards:
                    // the occurrences of its guarded strings, where no guard follows,
                    // are those of the alternatives (the guards do not change where
                    // occurrences may overlap).
                    if (!isRepeatableStringClass(strings) || !closeFixed()) return false;
                    bool guarded = false;
                    for (const auto & g : guards) guarded |= !g.empty();
                    if (!guarded) guards.clear();
                    CC * first = makeCC();
                    CC * later = makeCC();
                    for (const auto & str : strings) {
                        first = makeCC(first, str[0]);
                        for (size_t k = 1; k < str.size(); ++k) later = makeCC(later, str[k]);
                    }
                    LookaheadSegment seg{true, false, makeCC(first, later), rep->getRE(), rep->getLB(), 0};
                    seg.strings = std::move(strings);
                    seg.guards = std::move(guards);
                    seg.first = first;
                    segments.push_back(std::move(seg));
                    hasStar = true;
                    continue;
                }
                if ((X == nullptr) || !closeFixed()) return false;
                segments.push_back(LookaheadSegment{true, false, X, rep->getRE(), rep->getLB(), 0});
                hasStar = true;
                continue;
            }
        }
        // A lookbehind belongs to the fixed segment it is in: the ends of a
        // fixed segment are compiled over the whole text, where the lookbehind
        // tests the text before it as in the RE (with no regard to where the
        // match starts).  A fixed segment must still have a character.
        if (isa<Assertion>(e) && (cast<Assertion>(e)->getKind() == Assertion::Kind::LookBehind)) {
            fixed.push_back(e);
            continue;
        }
        // One-character lookaheads (?=Y) or (?!Y), which must all hold: a
        // zero-width assertion segment, within the chain or at its end.
        if (isa<Assertion>(e)) {
            if ((fixed.empty() && segments.empty()) || !closeFixed()) return false;
            CC * holds = nullptr;
            bool negated = true;
            std::vector<Assertion *> assertions;
            unsigned j = i;
            for (; j < elems.size() && isa<Assertion>(elems[j]); ++j) {
                Assertion * const la = cast<Assertion>(elems[j]);
                // (A lookbehind ends the run: it begins a fixed segment.)
                if (la->getKind() == Assertion::Kind::LookBehind) break;
                if (la->getKind() != Assertion::Kind::LookAhead) return false;
                CC * const Y = resolveCharClass(la->getAsserted());
                if (Y == nullptr) return false;
                const bool neg = la->getSense() == Assertion::Sense::Negative;
                CC * const h = neg ? subtractCC(makeCC(0, 0x10FFFF, Y->getAlphabet()), Y) : Y;
                if (holds && (holds->getAlphabet() != h->getAlphabet())) return false;
                holds = holds ? intersectCC(holds, h) : h;
                negated &= neg;
                assertions.push_back(la);
            }
            const bool final = (j == elems.size());
            LookaheadSegment seg{false, final, holds, e, 0, 0};
            seg.assertion = true;
            seg.negated = negated;
            seg.assertions = std::move(assertions);
            segments.push_back(std::move(seg));
            if (final) break;
            i = j - 1;
            continue;
        }
        // The end of the text directly after a star or an assertion segment
        // (with no fixed segment to include it) is a segment of its own, which
        // must be the last.
        if (isa<End>(e) && fixed.empty() && !segments.empty() && (segments.back().star || segments.back().assertion)) {
            if (i != elems.size() - 1) return false;
            segments.push_back(LookaheadSegment{false, true, nullptr, e, 0, 0});
            continue;
        }
        fixed.push_back(e);
    }
    if (!closeFixed() || (requireStar && !hasStar) || segments.back().star) return false;
    // From the right, each star class is disjoint from the characters that
    // can begin the rest of the body, so that its runs are maximal.  (Runs end
    // before the end of the text anyway, so the end segment allows any star
    // class.)  A star of a class X that is not disjoint is a star of the
    // string class of the one-character strings of X, which requires no
    // disjointness (the rest may hold at any end of an occurrence): X{lb,} is
    // then X{lb-1} X+ for lb > 1.
    CC * restFirst = nullptr;
    std::vector<size_t> extended;   // the converted stars with lb > 1
    for (auto i = segments.rbegin(); i != segments.rend(); ++i) {
        if (i->end) {
            restFirst = i->cc ? i->cc : makeCC();
        } else if (i->assertion) {
            // The rest begins with a character at which the assertions hold.
            if (i->cc->getAlphabet() != restFirst->getAlphabet()) return false;
            restFirst = intersectCC(restFirst, i->cc);
        } else if (i->star) {
            if (i->cc->getAlphabet() != restFirst->getAlphabet()) return false;
            if (i->strings.empty() && !intersectCC(i->cc, restFirst)->empty()) {
                i->strings = {{i->cc}};
                i->first = i->cc;
                if (i->lb > 1) extended.push_back(segments.rend() - i - 1);
            }
            if (i->lb == 0) {
                restFirst = makeCC(i->first ? i->first : i->cc, restFirst);
            } else {
                restFirst = i->first ? i->first : i->cc;
            }
        } else if (i->lengths.empty()) {
            restFirst = firstCharClass(i->re);
            if (restFirst == nullptr) return false;
        } else {
            // Several lengths: the first characters of each length class.
            restFirst = nullptr;
            for (const auto & c : i->lengths) {
                CC * const first = firstCharClass(c.second);
                if ((first == nullptr) || (restFirst && (restFirst->getAlphabet() != first->getAlphabet()))) return false;
                restFirst = restFirst ? makeCC(restFirst, first) : first;
            }
        }
    }
    // Insert the fixed X{lb-1} before each converted X{lb,} (from the right,
    // so that the recorded positions remain valid).
    for (size_t k : extended) {
        LookaheadSegment & seg = segments[k];
        RE * const fixedRE = makeRep(seg.re, seg.lb - 1, seg.lb - 1);
        const auto range = getLengthRange(fixedRE, lengthAlpha);
        if (range.first != range.second) return false;
        LookaheadSegment fixedSeg{false, false, nullptr, fixedRE, 0, range.first};
        seg.lb = 1;
        segments.insert(segments.begin() + k, fixedSeg);
    }
    return true;
}

bool hasUniquePrefix(RE * body) {
    std::vector<RE *> elems;
    flattenSeq(body, elems);
    RE * prefix, * suffix;
    std::tie(prefix, suffix) = ParseUniquePrefix(makeSeq(elems.begin(), elems.end()));
    return !isEmptySeq(prefix) && !isEmptySeq(suffix);
}

struct LookaheadChainFree : public RE_Validator {
    LookaheadChainFree() : RE_Validator("LookaheadChainFree") {}

    bool validateAssertion(const Assertion * a) override {
        if (a->getKind() == Assertion::Kind::LookAhead) {
            std::vector<LookaheadSegment> segments;
            if (!hasUniquePrefix(a->getAsserted()) &&
                    parseLookaheadChain(a->getAsserted(), &cc::Unicode, segments)) return false;
        }
        return validate(a->getAsserted());
    }
};

bool hasLookaheadChain(const RE * r) {
    return !LookaheadChainFree().validateRE(r);
}


namespace {

// The characters of a character class item (CC, Any or a combination), or
// false if r is not one.
bool classChars(const RE * r, UCD::UnicodeSet & chars) {
    if (const CC * const cc = dyn_cast<CC>(r)) {
        if (!cc::isCharacterAlphabet(cc->getAlphabet())) return false;
        chars = chars + *cc;
        return true;
    } else if (isa<Any>(r)) {
        chars = chars + UCD::UnicodeSet(0, UCD::UNICODE_MAX);
        return true;
    } else if (isa<Diff>(r) || isa<Intersect>(r) || isa<Name>(r) ||
               (isa<PropertyExpression>(r) && (cast<PropertyExpression>(r)->getKind() == PropertyExpression::Kind::Codepoint))) {
        // (Properties as resolved, and names of classes.)
        CC * const cc = resolveCharClass(const_cast<RE *>(r));
        if ((cc == nullptr) || !cc::isCharacterAlphabet(cc->getAlphabet())) return false;
        chars = chars + *cc;
        return true;
    }
    return false;
}

bool zeroWidth(const RE * r);

// The strings matched by r, as sequences of character classes, ignoring its
// assertions (so possibly more strings than it matches), at most limit of
// them; false if r is not bounded or has too many.
using ClassSequences = std::vector<std::vector<UCD::UnicodeSet>>;

bool classSequences(const RE * r, ClassSequences & out, size_t limit) {
    out.clear();
    UCD::UnicodeSet chars;
    if (classChars(r, chars)) {
        out.push_back({chars});
        return true;
    }
    if (zeroWidth(r)) {
        out.push_back({});
        return true;
    }
    auto product = [&](const ClassSequences & a, const ClassSequences & b, ClassSequences & ab) {
        ab.clear();
        if (a.size() * b.size() > limit) return false;
        for (const auto & x : a) {
            for (const auto & y : b) {
                ab.push_back(x);
                ab.back().insert(ab.back().end(), y.begin(), y.end());
            }
        }
        return true;
    };
    if (const String * s = dyn_cast<String>(r)) {
        // One sequence, of its singleton classes.
        out.push_back({});
        for (const char32_t c : *s) {
            out.back().push_back(UCD::UnicodeSet(c));
        }
        return true;
    }
    if (const Seq * seq = dyn_cast<Seq>(r)) {
        out.push_back({});
        for (const RE * e : *seq) {
            ClassSequences es, next;
            if (!classSequences(e, es, limit) || !product(out, es, next)) return false;
            out = std::move(next);
        }
        return true;
    } else if (const Alt * alt = dyn_cast<Alt>(r)) {
        for (const RE * e : *alt) {
            ClassSequences es;
            if (!classSequences(e, es, limit)) return false;
            out.insert(out.end(), es.begin(), es.end());
            if (out.size() > limit) return false;
        }
        return true;
    } else if (const Rep * rep = dyn_cast<Rep>(r)) {
        if (rep->getUB() == Rep::UNBOUNDED_REP) return false;
        ClassSequences body, k_copies{{}};
        if ((rep->getUB() > 0) && !classSequences(rep->getRE(), body, limit)) return false;
        for (int k = 0; k <= rep->getUB(); k++) {
            if (k >= rep->getLB()) {
                out.insert(out.end(), k_copies.begin(), k_copies.end());
                if (out.size() > limit) return false;
            }
            if (k < rep->getUB()) {
                ClassSequences next;
                if (!product(k_copies, body, next)) return false;
                k_copies = std::move(next);
            }
        }
        return true;
    } else if (const Capture * c = dyn_cast<Capture>(r)) {
        return classSequences(c->getCapturedRE(), out, limit);
    } else if (const Group * g = dyn_cast<Group>(r)) {
        return classSequences(g->getRE(), out, limit);
    }
    return false;
}

// For the strings of a bounded RE: can a match end at a position of another
// match other than its last (aligning the last class of a with each class of
// b before its last, and the classes of a before it with those of b)?
bool classSequencesEndWithin(const ClassSequences & strings) {
    for (const auto & a : strings) {
        if (a.empty()) continue;
        for (const auto & b : strings) {
            for (size_t j = 0; j + 1 < b.size(); j++) {
                bool overlap = true;
                for (size_t t = 0; overlap && (t < a.size()) && (t <= j); t++) {
                    overlap = a[a.size() - 1 - t].intersects(b[j - t]);
                }
                if (overlap) return true;
            }
        }
    }
    return false;
}

// Is r zero-width (an assertion, Start or End)?
bool zeroWidth(const RE * r) {
    if (isa<Assertion>(r) || isa<Start>(r) || isa<End>(r)) return true;
    if (const PropertyExpression * pe = dyn_cast<PropertyExpression>(r)) {
        return pe->getKind() == PropertyExpression::Kind::Boundary;
    }
    return false;
}

// Can r match a nonempty string?
bool consumes(const RE * r) {
    return getLengthRange(r, &cc::Unicode).second > 0;
}

// The characters at the positions of the matches of r (the characters of its
// assertions are not matched).  False if unknown.
bool matchedChars(const RE * r, UCD::UnicodeSet & chars) {
    if (classChars(r, chars)) return true;
    if (zeroWidth(r)) return true;
    if (const Seq * seq = dyn_cast<Seq>(r)) {
        for (const RE * e : *seq) if (!matchedChars(e, chars)) return false;
        return true;
    } else if (const String * s = dyn_cast<String>(r)) {
        for (const char32_t c : *s) chars.insert(c);
        return true;
    } else if (const Alt * alt = dyn_cast<Alt>(r)) {
        for (const RE * e : *alt) if (!matchedChars(e, chars)) return false;
        return true;
    } else if (const Rep * rep = dyn_cast<Rep>(r)) {
        return (rep->getUB() == 0) || matchedChars(rep->getRE(), chars);
    } else if (const Capture * c = dyn_cast<Capture>(r)) {
        return matchedChars(c->getCapturedRE(), chars);
    } else if (const Group * g = dyn_cast<Group>(r)) {
        return matchedChars(g->getRE(), chars);
    } else if (const Name * n = dyn_cast<Name>(r)) {
        return n->getDefinition() && matchedChars(n->getDefinition(), chars);
    }
    return false;
}

// The characters that can be at the last position of a match of r, and
// whether r can match the empty string (so that what precedes it can be last).
bool lastChars(const RE * r, UCD::UnicodeSet & chars, bool & empty) {
    empty = false;
    if (classChars(r, chars)) return true;
    if (zeroWidth(r)) {
        empty = true;
        return true;
    }
    if (const Seq * seq = dyn_cast<Seq>(r)) {
        empty = true;
        for (auto i = seq->rbegin(); empty && (i != seq->rend()); ++i) {
            if (!lastChars(*i, chars, empty)) return false;
        }
        return true;
    } else if (const String * s = dyn_cast<String>(r)) {
        empty = s->empty();
        if (!empty) chars.insert((*s)[s->size() - 1]);
        return true;
    } else if (const Alt * alt = dyn_cast<Alt>(r)) {
        for (const RE * e : *alt) {
            bool e_empty;
            if (!lastChars(e, chars, e_empty)) return false;
            empty |= e_empty;
        }
        return true;
    } else if (const Rep * rep = dyn_cast<Rep>(r)) {
        if (rep->getUB() == 0) {
            empty = true;
            return true;
        }
        if (!lastChars(rep->getRE(), chars, empty)) return false;
        empty |= (rep->getLB() == 0);
        return true;
    } else if (const Capture * c = dyn_cast<Capture>(r)) {
        return lastChars(c->getCapturedRE(), chars, empty);
    } else if (const Group * g = dyn_cast<Group>(r)) {
        return lastChars(g->getRE(), chars, empty);
    } else if (const Name * n = dyn_cast<Name>(r)) {
        return n->getDefinition() && lastChars(n->getDefinition(), chars, empty);
    }
    return false;
}

// The characters that can be at a position of a match of r followed by
// another position of the match (beforeLast), or preceded by one (after its
// first).
bool innerChars(const RE * r, UCD::UnicodeSet & chars, bool beforeLast) {
    // A single character is both the first and the last position.
    UCD::UnicodeSet single;
    if (classChars(r, single) || zeroWidth(r)) return true;
    if (const Seq * seq = dyn_cast<Seq>(r)) {
        std::vector<const RE *> items(seq->begin(), seq->end());
        if (!beforeLast) std::reverse(items.begin(), items.end());
        for (size_t i = 0; i < items.size(); ++i) {
            // An item followed (or preceded) by an item that can consume a
            // character: all its characters; otherwise, its own inner ones.
            bool later = false;
            for (size_t j = i + 1; !later && (j < items.size()); ++j) later = consumes(items[j]);
            if (later ? !matchedChars(items[i], chars) : !innerChars(items[i], chars, beforeLast)) return false;
        }
        return true;
    } else if (const String * s = dyn_cast<String>(r)) {
        // Each singleton class other than the last (or the first) is inner.
        for (size_t i = 1; i < s->size(); ++i) {
            chars.insert((*s)[beforeLast ? (i - 1) : i]);
        }
        return true;
    } else if (const Alt * alt = dyn_cast<Alt>(r)) {
        for (const RE * e : *alt) if (!innerChars(e, chars, beforeLast)) return false;
        return true;
    } else if (const Rep * rep = dyn_cast<Rep>(r)) {
        if (rep->getUB() == 0) return true;
        // (A repetition that may repeat: an earlier copy is followed by a later one.)
        if ((rep->getUB() == Rep::UNBOUNDED_REP) || (rep->getUB() > 1)) return matchedChars(rep->getRE(), chars);
        return innerChars(rep->getRE(), chars, beforeLast);
    } else if (const Capture * c = dyn_cast<Capture>(r)) {
        return innerChars(c->getCapturedRE(), chars, beforeLast);
    } else if (const Group * g = dyn_cast<Group>(r)) {
        return innerChars(g->getRE(), chars, beforeLast);
    } else if (const Name * n = dyn_cast<Name>(r)) {
        return n->getDefinition() && innerChars(n->getDefinition(), chars, beforeLast);
    }
    return false;
}

}

bool matchEndsUnique(const RE * re) {
    // A bounded RE: the precise test on its strings (with its assertions
    // ignored, a superset of its matches).
    ClassSequences strings;
    if (classSequences(re, strings, 64)) {
        return !classSequencesEndWithin(strings);
    }
    UCD::UnicodeSet beforeLast, afterFirst;
    if (!innerChars(re, beforeLast, true) || !innerChars(re, afterFirst, false)) return false;
    std::vector<const RE *> alts;
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        alts.assign(alt->begin(), alt->end());
    } else {
        alts.push_back(re);
    }
    for (const RE * a : alts) {
        const RE * last = a;
        if (const Seq * seq = dyn_cast<Seq>(a)) {
            // (Empty Strings have no items: the last item precedes them.)
            auto i = seq->rbegin();
            while ((i != seq->rend()) && isa<String>(*i) && cast<String>(*i)->empty()) ++i;
            if (i == seq->rend()) return false;
            last = *i;
        } else if (const String * s = dyn_cast<String>(a)) {
            if (s->empty()) return false;
        }
        if (isa<End>(last)) continue;
        if (const Assertion * as = dyn_cast<Assertion>(last)) {
            if ((as->getKind() == Assertion::Kind::LookAhead) && isa<End>(as->getAsserted()) &&
                    (as->getSense() == Assertion::Sense::Positive)) {
                continue;
            }
            UCD::UnicodeSet Y;
            if ((as->getKind() == Assertion::Kind::LookAhead) && (as->getSense() == Assertion::Sense::Negative) &&
                    classChars(as->getAsserted(), Y) && afterFirst.subset(Y)) {
                continue;
            }
        }
        UCD::UnicodeSet lasts;
        bool empty;
        if (!lastChars(a, lasts, empty) || empty || lasts.intersects(beforeLast)) return false;
    }
    return true;
}


bool parsePrefixBeforeSuffix(RE * re, const cc::Alphabet * codeUnitAlphabet, const bool indexed, const bool fixedUnits,
                             unsigned & prefixEnd, unsigned & suffixStart, std::string * why) {
    auto fail = [&](const char * reason) {
        if (why) *why = reason;
        return false;
    };
    Seq * const seq = dyn_cast<Seq>(re);
    if ((seq == nullptr) || (seq->size() < 2)) return fail("not a sequence");
    const unsigned size = seq->size();
    // The longest bounded suffix: from item first on.
    unsigned first = size;
    while (first > 1) {
        LengthClasses c;
        if (!lengthClasses(makeSeq(seq->begin() + first - 1, seq->end()), codeUnitAlphabet, LengthClassLimit, c)) break;
        first--;
    }
    std::vector<CC *> prefixCCs;
    for (unsigned i = 1; i < size; i++) {
        CC * const cc = resolveCharClass((*seq)[i - 1]);
        if (cc == nullptr) {
            return fail(prefixCCs.empty() ? "it does not begin with a class" : "no prefix of classes is unique before the suffix");
        }
        prefixCCs.push_back(cc);
        const auto pfxUnits = getLengthRange(makeSeq(seq->begin(), seq->begin() + i), codeUnitAlphabet);
        if ((pfxUnits.first != pfxUnits.second) && !(indexed && !fixedUnits && (i == 1))) {
            return fail("no prefix of classes of a fixed length in code units is unique before the suffix");
        }
        // The shortest nonempty Y after the prefix with a bounded suffix.
        unsigned j = std::max(first, i + 1);
        while ((j < size) && (getLengthRange(makeSeq(seq->begin() + i, seq->begin() + j), codeUnitAlphabet).first == 0)) j++;
        RE * const Y = makeSeq(seq->begin() + i, seq->begin() + j);
        if (getLengthRange(Y, codeUnitAlphabet).first == 0) continue;
        if (indexed) {
            // In the UTF-8 indexed mode (an RE of UTF-8 code units), the
            // prefix ends with a character: Y begins with no continuation byte.
            CC * const yFirst = firstCharClass(Y);
            if ((yFirst == nullptr) ||
                ((yFirst->getAlphabet() == &cc::UTF8) && !intersectCC(yFirst, makeCC(0x80, 0xBF, &cc::UTF8))->empty())) {
                continue;
            }
        }
        if (CC_Sequence_Search(prefixCCs, makeSeq(seq->begin() + 1, seq->begin() + j)) != 0) continue;
        LengthClasses suffixClasses;
        if (!lengthClasses(makeSeq(seq->begin() + j, seq->end()), codeUnitAlphabet, LengthClassLimit, suffixClasses)) continue;
        for (const auto & c : suffixClasses) {
            std::vector<RE *> items(seq->begin(), seq->begin() + j);
            items.push_back(c.second);
            if (grepOffset(makeSeq(items.begin(), items.end()), false) != 0) {
                return fail("the end of a match is marked after it (a trailing lookahead)");
            }
        }
        prefixEnd = i;
        suffixStart = j;
        return true;
    }
    return fail("no prefix of classes is unique before the suffix");
}

}
