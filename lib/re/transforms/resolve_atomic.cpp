/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/alphabet/cluster_alphabet.h>
#include <re/transforms/resolve_atomic.h>

#include <re/adt/adt.h>
#include <re/adt/memoization.h>
#include <re/analysis/re_analysis.h>
#include <re/toolchain/toolchain.h>
#include <re/transforms/capture_removal.h>
#include <re/transforms/re_transformer.h>
#include <llvm/ADT/Twine.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <algorithm>
#include <map>
#include <set>
#include <vector>

using namespace llvm;

namespace re {

//
//  An atomic group matches the first way, in the order that a backtracking
//  matcher tries them, in which its whole body matches.  So at each choice within
//  the body, it takes the first alternative from which the rest K of the body
//  can still match.  Whether it can depends only on the position, not on where
//  the group began, so the choice is a lookahead, and markers from several
//  starts can be matched together:
//    (A|B) K     is  (A | (?!A K) B) K
//    R* K        is  R* (?!R+ K) K                 (greedy)
//    R*? K       is  ((?!K) R)* K                  (lazy)
//    R{0,m} K    is  (R{h} | (?!R{h,m} K)) R{0,m-h} K, h = ceil(m/2), and so on
//  The last, in about log2 m steps, is for an R with a single end, as is one of
//  fixed length.  Its repetitions are left to be matched in log2 steps too.
//  No lookahead is needed for the alternative taken: where its rest cannot match,
//  neither can what follows it here.  The choices within A, B and R are resolved
//  in the same way, with their own rest: K for A and B, and R* K for R.
//
//  The rest never includes what follows the group, which is what makes it atomic.
//
//  A subexpression with a single end (all its matches from a position end
//  together) needs no choice.  Nor is a lookahead needed where what it excludes
//  and what has to match here, up to the end of the group, begin with different
//  characters; and one that excludes a class of characters is subtracted from
//  the class that follows it.  At the end of a lookahead body, where only whether
//  the body matches is of interest, a group matches as its body does.
//
//  An alternative that can never be taken, as one before it matches wherever it
//  does (a before ab, at the end of the group), is dropped first: see reachable.
//
//  Copies.  Only a bounded repetition of what may end at several positions is
//  expanded, as each repetition chooses by the number of those left; R* and R+ are not.
//  The copies are few (--max-atomic-group-copies, in all), and never nested: it is an
//  error if what is to be copied, in an expansion or in a lookahead, has an expansion or
//  a lookahead made here within it.  The total size of the lookaheads and
//  copies is limited too (--max-atomic-group-size).
//
class AtomicGroupResolver final : public RE_Transformer {
public:
    AtomicGroupResolver() : RE_Transformer("ResolveAtomicGroups") {}
protected:
    RE * transform(RE * r) override;
    RE * transformSeq(Seq * seq) override;
    RE * transformAssertion(Assertion * a) override;
    void showProcessing() override;
    //  The transformation gives an RE that matches the same strings, with the
    //  groups within resolved and no record of the order of its choices.
    RE * transformGroup(Group * g) override;
    RE * transformAlt(Alt * alt) override;
    RE * transformRep(Rep * rep) override;
public:
    //  e, matching only the first way in which it can be followed by K.
    RE * first(RE * e, RE * K);
private:
    RE * firstOfAlt(Alt * alt, RE * K);
    RE * firstOfRep(Rep * rep, RE * K);
    //  The most repetitions of R, up to m, before K; R has a single end.
    RE * mostOf(RE * R, int m, RE * K);
    //  Up to n more repetitions of R, before K.
    RE * optional(RE * R, int n, bool lazy, RE * K);
    //  (?!excluded) e, where e is followed by K; plain is e transformed.  The
    //  lookahead has no captures, and is omitted if it is not needed.
    RE * unless(RE * excluded, RE * e, RE * plain, RE * K);
    //  Count what is made, up to the limit.
    void addSize(int64_t n);
    int64_t sizeOf(const RE * re);
    //  Count the copies that a repetition is expanded to, up to the limit.  To be
    //  called before they are made, with mExpanding set while they are.
    void addCopies(int64_t copies);
    //  Report an error if re, to be copied, has a lookahead made here.
    void checkNotNested(const RE * re);
    //  Report an error if the body of a repetition, transformed, has an expansion made
    //  here that the engine may have to copy, or (possessive) a lookahead that a
    //  further lookahead would copy.
    void checkRepeated(const Rep * rep, RE * body);
    bool hasMade(const RE * re, const std::set<const RE *> & made) const;
    bool mExpanding = false;
    int64_t mCopies = 0;
    std::set<const RE *> mLookaheads;       // made here
    std::set<const RE *> mExpanded;         // those of them within an expansion
    //  Is the RE being transformed at the end of a lookahead body?
    bool mAtLookaheadEnd = false;
    int64_t mSize = 0;
    std::map<const RE *, int64_t> mSizes;
    std::map<Group *, RE *> mResolved;
};

//  The characters with which matches of an RE begin (or more), and whether it
//  may match the empty string; not known if there are other alphabets.
struct FirstCharacters {
    UCD::UnicodeSet chars;
    bool nullable = false;
    bool known = true;
};

static FirstCharacters firstCharacters(RE * e) {
    FirstCharacters f;
    auto add = [&f](RE * item) {
        const FirstCharacters g = firstCharacters(item);
        f.chars = f.chars + g.chars;
        f.known &= g.known;
        return g.nullable;
    };
    if (CC * const cc = resolveCharClass(e)) {
        f.known = cc::isCharacterAlphabet(cc->getAlphabet());
        f.chars = *cc;
    } else if (String * s = dyn_cast<String>(e)) {
        f.nullable = s->empty();
        if (!s->empty()) f.chars.insert(static_cast<UCD::codepoint_t>((*s)[0]));
    } else if (Seq * seq = dyn_cast<Seq>(e)) {
        f.nullable = true;
        for (auto i = seq->begin(); f.nullable && (i != seq->end()); ++i) f.nullable = add(*i);
    } else if (Alt * alt = dyn_cast<Alt>(e)) {
        for (RE * a : *alt) f.nullable |= add(a);
    } else if (Rep * rep = dyn_cast<Rep>(e)) {
        f.nullable = add(rep->getRE()) || (rep->getLB() == 0);
    } else if (Capture * c = dyn_cast<Capture>(e)) {
        f.nullable = add(c->getCapturedRE());
    } else if (isa<Group>(e) && (cast<Group>(e)->getMode() == Group::Mode::Atomic)) {
        f.nullable = add(cast<Group>(e)->getRE());
    } else if (isa<Name>(e) && cast<Name>(e)->getDefinition()) {
        f.nullable = add(cast<Name>(e)->getDefinition());
    } else if (isa<Assertion, Start, End>(e)) {
        f.nullable = true;
    } else {
        f.known = false;
    }
    return f;
}

//  Whether no match of a begins where one of b does.
static bool beginApart(const FirstCharacters & a, const FirstCharacters & b) {
    return a.known && b.known && !a.nullable && !b.nullable && (a.chars & b.chars).empty();
}

static bool hasSingleEnd(RE * e);

//  e without the parentheses around it.
static RE * ungrouped(RE * e) {
    for (;;) {
        if (isa<Alt>(e) && (cast<Alt>(e)->size() == 1)) e = cast<Alt>(e)->front();
        else if (isa<Seq>(e) && (cast<Seq>(e)->size() == 1)) e = cast<Seq>(e)->front();
        else if (Capture * c = dyn_cast<Capture>(e)) e = c->getCapturedRE();
        else return e;
    }
}

//  Whether the items of a sequence have a single end.  An item with several,
//  a repetition, ends where the items after it begin, if they cannot begin where
//  another repetition does ([^,]* before a comma).
static bool haveSingleEnd(const Seq * seq) {
    FirstCharacters rest;
    rest.nullable = true;
    for (size_t i = seq->size(); i-- > 0; ) {
        RE * const item = (*seq)[i];
        if (!hasSingleEnd(item)) {
            Rep * const rep = dyn_cast<Rep>(ungrouped(item));
            if ((rep == nullptr) || !hasSingleEnd(rep->getRE()) || !beginApart(firstCharacters(rep->getRE()), rest)) return false;
        }
        FirstCharacters f = firstCharacters(item);
        if (f.nullable) {
            f.chars = f.chars + rest.chars;
            f.known &= rest.known;
            f.nullable = rest.nullable;
        }
        rest = f;
    }
    return true;
}

//  Whether all the matches of e from any one position end at the same position.
static bool hasSingleEnd(RE * e) {
    const auto range = getLengthRange(e, &cc::Unicode);
    if (range.first == range.second) return true;
    e = ungrouped(e);
    if (Group * g = dyn_cast<Group>(e)) {
        return (g->getMode() == Group::Mode::Atomic) || hasSingleEnd(g->getRE());
    } else if (Seq * seq = dyn_cast<Seq>(e)) {
        return haveSingleEnd(seq);
    } else if (Alt * alt = dyn_cast<Alt>(e)) {
        //  At most one alternative matches at any position.
        FirstCharacters before;
        for (RE * a : *alt) {
            const FirstCharacters f = firstCharacters(a);
            if (!hasSingleEnd(a) || !beginApart(f, before)) return false;
            before.chars = before.chars + f.chars;
        }
        return true;
    } else if (Rep * rep = dyn_cast<Rep>(e)) {
        return ((rep->getKind() == Rep::Kind::Possessive) || (rep->getLB() == rep->getUB())) && hasSingleEnd(rep->getRE());
    }
    return false;
}

//  Whether every match of B begins with a match of A.  Both are sequences, held
//  with the first item last.  They are compared from the front, item by item: a
//  class of B has to be within that of A, and items that are the same match the
//  same.  False if it is not found in the number of steps given.
static bool beginsWithMatch(std::vector<RE *> A, std::vector<RE *> B, unsigned & steps) {
    while (steps > 0) {
        --steps;
        if (A.empty()) return true;
        RE * const a = A.back();
        RE * const b = B.empty() ? nullptr : B.back();
        auto open = [](std::vector<RE *> & items, RE * e) {
            //  The parts of e, if it is a sequence of others.
            if (Seq * seq = dyn_cast<Seq>(e)) {
                items.pop_back();
                items.insert(items.end(), seq->rbegin(), seq->rend());
            } else if (String * str = dyn_cast<String>(e)) {
                items.pop_back();
                for (size_t i = str->size(); i-- > 0; ) items.push_back(makeCC((*str)[i], &cc::Unicode));
            } else if (Capture * c = dyn_cast<Capture>(e)) {
                items.back() = c->getCapturedRE();
            } else if (isa<Name>(e) && cast<Name>(e)->getDefinition() && !resolveCharClass(e)) {
                items.back() = cast<Name>(e)->getDefinition();
            } else {
                return false;
            }
            return true;
        };
        if (open(A, a) || (b && open(B, b))) continue;
        const MemoizerComparator less;
        if (b && !less(a, b) && !less(b, a)) {
            std::vector<RE *> restA(A.begin(), A.end() - 1), restB(B.begin(), B.end() - 1);
            if (beginsWithMatch(std::move(restA), std::move(restB), steps)) return true;
        }
        if (b && isa<Assertion, Start, End>(b)) {
            //  (It can only make fewer matches of B.)
            B.pop_back();
            continue;
        }
        if (b && isa<Group>(b) && (cast<Group>(b)->getMode() == Group::Mode::Atomic)) {
            //  (Its matches are among those of its body.)
            B.back() = cast<Group>(b)->getRE();
            continue;
        }
        if (Alt * alt = b ? dyn_cast<Alt>(b) : nullptr) {
            for (RE * alternative : *alt) {
                B.back() = alternative;
                if (!beginsWithMatch(A, B, steps)) return false;
            }
            return true;
        }
        if (Alt * alt = dyn_cast<Alt>(a)) {
            for (RE * alternative : *alt) {
                A.back() = alternative;
                if (beginsWithMatch(A, B, steps)) return true;
            }
            return false;
        }
        //  One repetition, and the others.
        auto unroll = [](std::vector<RE *> & items, Rep * rep) {
            const int lb = rep->getLB(), ub = rep->getUB();
            items.back() = Rep::Create(rep->getRE(), std::max(lb - 1, 0), (ub == Rep::UNBOUNDED_REP) ? ub : ub - 1, rep->getKind());
            items.push_back(rep->getRE());
        };
        Rep * const repB = b ? dyn_cast<Rep>(b) : nullptr;
        if (repB && (repB->getLB() > 0)) {
            unroll(B, repB);
            continue;
        }
        Rep * const repA = dyn_cast<Rep>(a);
        if (repA && (repA->getKind() == Rep::Kind::Possessive)) return false;
        if (repA && (repA->getLB() == 0)) {
            std::vector<RE *> without(A.begin(), A.end() - 1);
            if (beginsWithMatch(std::move(without), B, steps)) return true;
            if (repA->getUB() == 0) return false;
        }
        if (repB) {
            std::vector<RE *> without(B.begin(), B.end() - 1);
            if (!beginsWithMatch(A, std::move(without), steps)) return false;
            if (repB->getUB() == 0) return true;
            unroll(B, repB);
            continue;
        }
        if (repA) {
            unroll(A, repA);
            continue;
        }
        CC * const ccA = resolveCharClass(a);
        CC * const ccB = b ? resolveCharClass(b) : nullptr;
        if (!ccA || !ccB || (ccA->getAlphabet() != ccB->getAlphabet()) || !subset(ccB, ccA)) return false;
        A.pop_back();
        B.pop_back();
    }
    return false;
}

static bool beginsWithMatch(RE * A, RE * B) {
    //  (A reference in A may be to a capture that B sets otherwise.)
    if (hasReference(A)) return false;
    unsigned steps = 500;
    return beginsWithMatch(std::vector<RE *>{A}, std::vector<RE *>{B}, steps);
}

//  e, followed by K up to the end of the group, without the alternatives that are
//  never taken: B of A|B where A K matches wherever B K does, as every match of
//  B K begins with one of A K.  (a|ab at the end of a group is a, but not before
//  a c in the group.)  Whether e K matches at a position is as before.
static RE * reachable(RE * e, RE * K) {
    if (Seq * seq = dyn_cast<Seq>(e)) {
        std::vector<RE *> items(seq->size());
        for (size_t i = seq->size(); i-- > 0; ) {
            items[i] = reachable((*seq)[i], K);
            K = makeSeq({items[i], K});
        }
        return std::equal(items.begin(), items.end(), seq->begin()) ? e : makeSeq(items.begin(), items.end());
    } else if (Alt * alt = dyn_cast<Alt>(e)) {
        if (!alt->isOrdered()) return e;
        std::vector<RE *> alts;
        for (RE * a : *alt) {
            RE * const b = reachable(a, K);
            RE * const B = makeSeq({b, K});
            const bool never = std::any_of(alts.begin(), alts.end(), [&](RE * before) {
                return beginsWithMatch(makeSeq({before, K}), B);});
            if (!never) alts.push_back(b);
        }
        if (alts.size() == 1) return alts.front();
        if ((alts.size() == alt->size()) && std::equal(alts.begin(), alts.end(), alt->begin())) return e;
        return Alt::CreateOrdered(alts.begin(), alts.end());
    } else if (Capture * c = dyn_cast<Capture>(e)) {
        RE * const r = reachable(c->getCapturedRE(), K);
        return (r == c->getCapturedRE()) ? e : makeCapture(c->getName(), r);
    } else if (Rep * rep = dyn_cast<Rep>(e)) {
        //  What follows a repetition of R is more of them, whose number depends on
        //  those before, unless they are unbounded from 0 or need not match.
        if ((rep->getKind() == Rep::Kind::Possessive) || (rep->getLB() > 1)) return e;
        RE * const R = rep->getRE();
        RE * rest = K;
        if (beginsWithMatch(K, makeSeq())) {
            rest = makeSeq();
        } else if (rep->getUB() == Rep::UNBOUNDED_REP) {
            rest = makeSeq({Rep::Create(R, 0, Rep::UNBOUNDED_REP, rep->getKind()), K});
        } else if (rep->getUB() != 1) {
            return e;
        }
        RE * const r = reachable(R, rest);
        return (r == R) ? e : Rep::Create(r, rep->getLB(), rep->getUB(), rep->getKind());
    }
    return e;
}

static void reportNested() {
    report_fatal_error("an atomic group (or possessive repetition) with nested copies is not supported: a repetition with choices, "
                       "or an atomic group with choices, within a part of the group that has to be copied");
}

void AtomicGroupResolver::addCopies(const int64_t copies) {
    if (copies <= 1) return;
    if (mExpanding) reportNested();
    mCopies += copies;
    if ((MaxAtomicGroupCopies != 0) && (mCopies > static_cast<int64_t>(MaxAtomicGroupCopies))) {
        report_fatal_error(Twine("the repetitions with choices in the atomic groups (or possessive repetitions) have to be expanded to ") + Twine(mCopies) +
                           " copies, more than --max-atomic-group-copies=" + Twine(MaxAtomicGroupCopies));
    }
}

bool AtomicGroupResolver::hasMade(const RE * re, const std::set<const RE *> & made) const {
    if (made.empty()) return false;
    auto within = [&](const RE * e) {return hasMade(e, made);};
    if (const Seq * seq = dyn_cast<Seq>(re)) {
        return std::any_of(seq->begin(), seq->end(), within);
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        return std::any_of(alt->begin(), alt->end(), within);
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        return within(rep->getRE());
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        return within(c->getCapturedRE());
    } else if (const Group * g = dyn_cast<Group>(re)) {
        return within(g->getRE());
    } else if (const Assertion * a = dyn_cast<Assertion>(re)) {
        return (made.count(a) != 0) || within(a->getAsserted());
    }
    return false;
}

void AtomicGroupResolver::checkNotNested(const RE * re) {
    if (hasMade(re, mLookaheads)) reportNested();
}

void AtomicGroupResolver::checkRepeated(const Rep * rep, RE * body) {
    if (rep->getKind() == Rep::Kind::Possessive) checkNotNested(body);
    const int bound = (rep->getUB() == Rep::UNBOUNDED_REP) ? rep->getLB() : rep->getUB();
    const auto range = getLengthRange(body, &cc::Unicode);
    //  (One of a fixed length is not copied, but matched in log2 steps.)
    if ((bound > 1) && (range.first != range.second) && hasMade(body, mExpanded)) reportNested();
}

void AtomicGroupResolver::addSize(const int64_t n) {
    mSize += n;
    if ((MaxAtomicGroupSize != 0) && (mSize > static_cast<int64_t>(MaxAtomicGroupSize))) {
        report_fatal_error(Twine("the choices within the atomic groups (or possessive repetitions) need lookaheads and copies larger than "
                                 "--max-atomic-group-size=") + Twine(MaxAtomicGroupSize));
    }
}

//  The number of classes, strings and other elements of re, with those of the
//  parts that occur several times counted each time (up to a large number).
int64_t AtomicGroupResolver::sizeOf(const RE * re) {
    const auto f = mSizes.find(re);
    if (f != mSizes.end()) return f->second;
    int64_t n = 0;
    if (const Seq * seq = dyn_cast<Seq>(re)) {
        for (const RE * item : *seq) n += sizeOf(item);
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * a : *alt) n += sizeOf(a);
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        n = sizeOf(rep->getRE());
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        n = sizeOf(c->getCapturedRE());
    } else if (const Group * g = dyn_cast<Group>(re)) {
        n = sizeOf(g->getRE());
    } else if (const Assertion * a = dyn_cast<Assertion>(re)) {
        n = sizeOf(a->getAsserted());
    } else {
        n = 1;
    }
    n = std::min<int64_t>(n, INT32_MAX);
    mSizes.emplace(re, n);
    return n;
}

RE * AtomicGroupResolver::transform(RE * r) {
    const bool atEnd = mAtLookaheadEnd;
    //  (The last item of a sequence, and the parts of these, are at its end.)
    if (!isa<Seq, Alt, Capture, Group>(r)) mAtLookaheadEnd = false;
    RE * const t = RE_Transformer::transform(r);
    mAtLookaheadEnd = atEnd;
    return t;
}

RE * AtomicGroupResolver::transformSeq(Seq * seq) {
    const bool atEnd = mAtLookaheadEnd;
    std::vector<RE *> items;
    bool changed = false;
    for (size_t i = 0; i < seq->size(); i++) {
        mAtLookaheadEnd = atEnd && (i + 1 == seq->size());
        items.push_back(transform((*seq)[i]));
        changed |= items.back() != (*seq)[i];
    }
    mAtLookaheadEnd = atEnd;
    return changed ? makeSeq(items.begin(), items.end()) : seq;
}

RE * AtomicGroupResolver::transformAssertion(Assertion * a) {
    mAtLookaheadEnd = a->getKind() == Assertion::Kind::LookAhead;   // (restored by transform)
    return RE_Transformer::transformAssertion(a);
}

RE * AtomicGroupResolver::transformGroup(Group * g) {
    if (g->getMode() != Group::Mode::Atomic) return RE_Transformer::transformGroup(g);
    if (mAtLookaheadEnd) return transform(g->getRE());
    const auto f = mResolved.find(g);
    if (f != mResolved.end()) return f->second;
    RE * const r = first(reachable(g->getRE(), makeSeq()), makeSeq());
    mResolved.emplace(g, r);
    return r;
}

RE * AtomicGroupResolver::transformAlt(Alt * alt) {
    if (!alt->isOrdered()) return RE_Transformer::transformAlt(alt);
    std::vector<RE *> alts;
    for (RE * a : *alt) alts.push_back(transform(a));
    return makeAlt(alts.begin(), alts.end());
}

RE * AtomicGroupResolver::transformRep(Rep * rep) {
    RE * const body = transform(rep->getRE());
    checkRepeated(rep, body);
    if ((rep->getKind() != Rep::Kind::Greedy) && (rep->getKind() != Rep::Kind::Lazy)) {
        return RE_Transformer::transformRep(rep);
    }
    return makeRep(body, rep->getLB(), rep->getUB());
}

RE * AtomicGroupResolver::unless(RE * excluded, RE * e, RE * plain, RE * K) {
    if (beginApart(firstCharacters(excluded), firstCharacters(makeSeq({plain, K})))) return e;
    checkNotNested(excluded);
    addSize(sizeOf(excluded));
    if (hasReference(excluded)) {
        report_fatal_error("a back reference in an atomic group is not supported where the group has a choice before it");
    }
    CC * const C = exactCharClass(excluded);
    if (C && cc::isCharacterAlphabet(C->getAlphabet())) {
        std::vector<RE *> items{e};
        if (Seq * seq = dyn_cast<Seq>(e)) items.assign(seq->begin(), seq->end());
        CC * const B = items.empty() ? nullptr : exactCharClass(items.front());
        if (B && (B->getAlphabet() == C->getAlphabet())) {
            CC * const rest = subtractCC(B, C);
            if (rest->empty()) return makeAlt();
            items.front() = rest;
            return makeSeq(items.begin(), items.end());
        }
    }
    RE * const lookahead = makeNegativeLookAheadAssertion(removeUnneededCaptures(excluded));
    mLookaheads.insert(lookahead);
    if (mExpanding) mExpanded.insert(lookahead);
    return makeSeq({lookahead, e});
}

RE * AtomicGroupResolver::first(RE * e, RE * K) {
    if (hasSingleEnd(e)) return transform(e);
    if (Seq * seq = dyn_cast<Seq>(e)) {
        //  From the last item, whose rest is K.
        std::vector<RE *> items(seq->size());
        for (size_t i = seq->size(); i-- > 0; ) {
            items[i] = first((*seq)[i], K);
            K = makeSeq({transform((*seq)[i]), K});
        }
        return makeSeq(items.begin(), items.end());
    } else if (Alt * alt = dyn_cast<Alt>(e)) {
        return firstOfAlt(alt, K);
    } else if (Rep * rep = dyn_cast<Rep>(e)) {
        return firstOfRep(rep, K);
    } else if (Capture * c = dyn_cast<Capture>(e)) {
        return makeCapture(c->getName(), first(c->getCapturedRE(), K));
    } else if (Group * g = dyn_cast<Group>(e)) {
        return makeGroup(g->getMode(), first(g->getRE(), K), g->getSense());
    } else if (Name * n = dyn_cast<Name>(e)) {
        if (RE * const defn = n->getDefinition()) return first(defn, K);
    } else if (isa<Permute>(e) || isa<Interleavable>(e)) {
        report_fatal_error("a permutation of terms of variable length is not supported in an atomic group");
    }
    return transform(e);
}

RE * AtomicGroupResolver::firstOfAlt(Alt * alt, RE * K) {
    std::vector<RE *> alternatives(alt->begin(), alt->end());
    if (!alt->isOrdered()) {
        //  The strings of a set, or the alternatives of a grammar rule, have no
        //  order: the longest is taken, if their lengths are known.
        auto fixed = [](RE * a) {
            const auto range = getLengthRange(a, &cc::Unicode);
            return range.first == range.second;
        };
        if (std::all_of(alternatives.begin(), alternatives.end(), fixed)) {
            std::stable_sort(alternatives.begin(), alternatives.end(), [](RE * a, RE * b) {
                return getLengthRange(a, &cc::Unicode).first > getLengthRange(b, &cc::Unicode).first;});
        }
    }
    std::vector<RE *> alts;
    std::vector<RE *> before;
    for (RE * a : alternatives) {
        RE * const plain = transform(a);
        //  The alternatives before it that may match where it does.
        const FirstCharacters f = firstCharacters(makeSeq({plain, K}));
        std::vector<RE *> preferred;
        for (RE * b : before) {
            if (!beginApart(firstCharacters(makeSeq({b, K})), f)) preferred.push_back(b);
        }
        RE * chosen = first(a, K);
        if (!preferred.empty()) {
            chosen = unless(makeSeq({makeAlt(preferred.begin(), preferred.end()), K}), chosen, plain, K);
        }
        alts.push_back(chosen);
        before.push_back(plain);
    }
    return makeAlt(alts.begin(), alts.end());
}

RE * AtomicGroupResolver::mostOf(RE * R, int m, RE * K) {
    //  With h = ceil(m/2): h repetitions, unless none of h to m of them can be
    //  followed by K, and then the most up to m - h.  (If h to m can be, the first
    //  h are taken; if not, the number is at most h - 1 <= m - h.)
    std::vector<RE *> items;
    while (m > 0) {
        const int h = m - m / 2;
        items.push_back(makeAlt({makeRep(R, h, h), unless(makeSeq({makeRep(R, h, m), K}), makeSeq(), makeSeq(), K)}));
        m -= h;
    }
    return makeSeq(items.begin(), items.end());
}

RE * AtomicGroupResolver::optional(RE * R, const int n, const bool lazy, RE * K) {
    if (n == 0) return makeSeq();
    RE * const plain = transform(R);
    if (n > 1) addSize(sizeOf(plain));
    RE * const rest = makeSeq({makeRep(plain, 0, n - 1), K});
    RE * const more = makeSeq({first(R, rest), optional(R, n - 1, lazy, K)});
    if (lazy) return makeAlt({unless(K, more, makeSeq({plain, makeRep(plain, 0, n - 1)}), K), makeSeq()});
    return makeAlt({more, unless(makeSeq({plain, rest}), makeSeq(), makeSeq(), K)});
}

RE * AtomicGroupResolver::firstOfRep(Rep * rep, RE * K) {
    //  A possessive repetition makes its own choices.
    if (rep->getKind() == Rep::Kind::Possessive) return transform(rep);
    RE * const R = rep->getRE();
    const int lb = rep->getLB();
    const int ub = rep->getUB();
    const bool unbounded = ub == Rep::UNBOUNDED_REP;
    const bool lazy = rep->getKind() == Rep::Kind::Lazy;
    if (lazy && isEmptySeq(K) && (lb != ub)) {
        //  Nothing in the group asks for more than the least number.
        return first(Rep::Create(R, lb, lb, Rep::Kind::Greedy), K);
    }
    //  (Otherwise R* would go on for ever where R matches the empty string: there,
    //  (?!R) and (?!R+ K) never hold.)
    if (unbounded && (getLengthRange(R, &cc::Unicode).first == 0)) {
        report_fatal_error("an unbounded repetition of what may match the empty string is not supported in an atomic group");
    }
    RE * const plain = transform(R);
    const bool singleEnd = hasSingleEnd(R);
    if (singleEnd) checkRepeated(rep, plain);
    if (singleEnd && !lazy && isEmptySeq(K)) {
        checkNotNested(plain);
        return makeRep(plain, lb, ub, Rep::Kind::Possessive);
    }
    if (singleEnd && beginApart(firstCharacters(plain), firstCharacters(K))) {
        //  The repetitions end where K begins.
        return makeRep(plain, lb, ub);
    }
    std::vector<RE *> items;
    if (singleEnd) {
        items.push_back(makeRep(plain, lb, lb));
        if (lb == ub) return items.front();
        if (lazy) {
            items.push_back(makeRep(unless(K, plain, plain, K), 0, unbounded ? ub : ub - lb));
        } else if (!unbounded) {
            items.push_back(mostOf(plain, ub - lb, K));
        } else {
            items.push_back(makeRep(plain, 0, ub));
            items.push_back(unless(isEmptySeq(K) ? plain : makeSeq({makeRep(plain, 1, ub), K}), makeSeq(), makeSeq(), K));
        }
        return makeSeq(items.begin(), items.end());
    }
    //  Each repetition has a rest of its own, except that in a greedy R{lb,} the
    //  last one required has that of those after it: R+ is not expanded.
    const bool joined = unbounded && !lazy && (lb > 0);
    const int required = joined ? lb - 1 : lb;
    const int64_t copies = static_cast<int64_t>(required) + (unbounded ? 1 : ub - lb);
    if (copies > 1) checkNotNested(plain);
    addCopies(copies);
    const bool wasExpanding = mExpanding;
    mExpanding |= copies > 1;
    for (int i = 1; i <= required; i++) {
        if (i > 1) addSize(sizeOf(plain));
        items.push_back(first(R, makeSeq({makeRep(plain, lb - i, unbounded ? ub : ub - i), K})));
    }
    if (unbounded) {
        if (required > 0) addSize(sizeOf(plain));
        RE * const each = first(R, makeSeq({makeRep(plain, 0, ub), K}));
        if (lazy) {
            items.push_back(makeRep(unless(K, each, plain, K), 0, ub));
        } else {
            items.push_back(makeRep(each, joined ? 1 : 0, ub));
            items.push_back(unless(isEmptySeq(K) ? plain : makeSeq({makeRep(plain, 1, ub), K}), makeSeq(), makeSeq(), K));
        }
    } else {
        items.push_back(optional(R, ub - lb, lazy, K));
    }
    mExpanding = wasExpanding;
    return makeSeq(items.begin(), items.end());
}

void AtomicGroupResolver::showProcessing() {
    errs() << "size: " << mSize << ", copies: " << mCopies << '\n';
}

RE * resolveAtomicGroups(RE * re) {
    return AtomicGroupResolver().transformRE(re);
}

RE * firstWayBefore(RE * e, RE * K) {
    return AtomicGroupResolver().first(e, K);
}

}
