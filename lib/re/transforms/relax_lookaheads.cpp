/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/alphabet/cluster_alphabet.h>
#include <re/transforms/relax_lookaheads.h>

#include <re/adt/adt.h>
#include <re/alphabet/alphabet.h>
#include <re/analysis/nullable.h>
#include <re/analysis/re_analysis.h>
#include <re/analysis/re_inspector.h>
#include <re/transforms/name_lookaheads.h>
#include <re/transforms/re_transformer.h>
#include <ucd/core/unicode_set.h>
#include <climits>

using namespace llvm;

namespace re {

namespace {

bool isHardLookahead(const Name * n) {
    return n->getFullName().compare(0, ReversedLookaheadPrefix.size(), ReversedLookaheadPrefix) == 0;
}

// Whether an RE has a hard lookahead (of the name given, or any), including
// those within the definitions of its other names.
struct HardLookaheadFinder final : public RE_Inspector {
    HardLookaheadFinder(const std::string & name) : RE_Inspector(NameProcessingMode::None), mName(name) {}
    void inspectName(Name * n) override {
        if (isHardLookahead(n)) {
            if (mName.empty() || (n->getFullName() == mName)) mFound = true;
        } else if (n->getDefinition()) {
            inspect(n->getDefinition());
        }
    }
    const std::string & mName;
    bool mFound = false;
};

bool hasHardLookahead(RE * re, const std::string & name = "") {
    HardLookaheadFinder finder(name);
    finder.inspectRE(re);
    return finder.mFound;
}

// The RE without its captures and assertions: every match of the RE is a
// match of it.
struct AssertionRemover final : public RE_Transformer {
    AssertionRemover() : RE_Transformer("") {}
    RE * transformAssertion(Assertion *) override { return makeSeq(); }
    RE * transformStart(Start *) override { return makeSeq(); }
    RE * transformEnd(End *) override { return makeSeq(); }
    RE * transformCapture(Capture * c) override { return transform(c->getCapturedRE()); }
    RE * transformDiff(Diff * d) override {
        // (An assertion of the RE subtracted cannot be dropped.)
        if (hasAssertion(d->getRH()) || hasAnchorAnywhere(d->getRH())) return transform(d->getLH());
        return RE_Transformer::transformDiff(d);
    }
};

// The characters that can begin a match of an RE without assertions; nullable:
// whether it can match the empty string.  False if they are not known, or not of one
// alphabet (null until there is a CC).
bool firstCharacters(RE * re, UCD::UnicodeSet & chars, const cc::Alphabet * & alphabet, bool & nullable) {
    nullable = false;
    if (CC * const cc = dyn_cast<CC>(re)) {
        if (!cc::isCharacterAlphabet(cc->getAlphabet()) || (alphabet && (alphabet != cc->getAlphabet()))) return false;
        alphabet = cc->getAlphabet();
        chars = chars + *cc;
        return true;
    } else if (isa<Any>(re)) {
        chars = UCD::UnicodeSet(0, UCD::UNICODE_MAX);
        return true;
    } else if (const String * const s = dyn_cast<String>(re)) {
        if (s->empty()) nullable = true; else chars.insert((*s)[0]);
        return true;
    } else if (Seq * const seq = dyn_cast<Seq>(re)) {
        nullable = true;
        for (RE * e : *seq) {
            if (!firstCharacters(e, chars, alphabet, nullable)) return false;
            if (!nullable) return true;
        }
        return true;
    } else if (Alt * const alt = dyn_cast<Alt>(re)) {
        bool any = false;
        for (RE * e : *alt) {
            if (!firstCharacters(e, chars, alphabet, nullable)) return false;
            any |= nullable;
        }
        nullable = any;
        return true;
    } else if (Rep * const rep = dyn_cast<Rep>(re)) {
        if (rep->getUB() == 0) {
            nullable = true;
            return true;
        }
        if (!firstCharacters(rep->getRE(), chars, alphabet, nullable)) return false;
        nullable |= (rep->getLB() == 0);
        return true;
    } else if (Diff * const d = dyn_cast<Diff>(re)) {
        return firstCharacters(d->getLH(), chars, alphabet, nullable);
    } else if (Intersect * const x = dyn_cast<Intersect>(re)) {
        return firstCharacters(x->getLH(), chars, alphabet, nullable);
    } else if (Group * const g = dyn_cast<Group>(re)) {
        return firstCharacters(g->getRE(), chars, alphabet, nullable);
    } else if (Name * const n = dyn_cast<Name>(re)) {
        if (n->getDefinition() == nullptr) return false;
        RE * const defn = AssertionRemover().transformRE(n->getDefinition());
        return firstCharacters(defn, chars, alphabet, nullable);
    }
    return false;
}

// (Longer prefixes select few more positions.)
const int MaxFixedPrefix = 16;

bool addPrefixes(RE * re, std::vector<FixedPrefix> & prefixes) {
    if (Alt * const alt = dyn_cast<Alt>(re)) {
        for (RE * e : *alt) if (!addPrefixes(e, prefixes)) return false;
        return true;
    }
    std::vector<RE *> items;
    int length = 0;
    auto take = [&](RE * e) {
        const auto r = getLengthRange(e, &cc::Unicode);
        if ((r.first != r.second) || (r.second > MaxFixedPrefix - length)) return false;
        items.push_back(e);
        length += r.first;
        return true;
    };
    if (Seq * const seq = dyn_cast<Seq>(re)) {
        if ((seq->size() == 1) && isa<Alt>(seq->front())) return addPrefixes(seq->front(), prefixes);
        for (RE * e : *seq) if (!take(e)) break;
    } else {
        take(re);
    }
    if (length > 0) {
        prefixes.push_back(FixedPrefix{makeSeq(items.begin(), items.end()), length});
        return true;
    }
    UCD::UnicodeSet chars;
    const cc::Alphabet * alphabet = nullptr;
    bool nullable = false;
    if (!firstCharacters(re, chars, alphabet, nullable) || nullable || chars.full()) return false;
    // (No characters: this alternative has no match.)
    if (!chars.empty()) prefixes.push_back(FixedPrefix{makeCC(std::move(chars), alphabet ? alphabet : &cc::Unicode), 1});
    return true;
}

RE * anyPrefix(const std::vector<FixedPrefix> & prefixes) {
    std::vector<RE *> alternatives;
    for (const FixedPrefix & p : prefixes) alternatives.push_back(p.re);
    return (alternatives.size() == 1) ? alternatives.front() : makeAlt(alternatives.begin(), alternatives.end());
}

// The top-level alternatives of an RE.
void alternativesOf(RE * re, std::vector<RE *> & alternatives) {
    if (Alt * const alt = dyn_cast<Alt>(re)) {
        for (RE * e : *alt) alternativesOf(e, alternatives);
    } else if (Capture * const c = dyn_cast<Capture>(re)) {
        alternativesOf(c->getCapturedRE(), alternatives);
    } else {
        alternatives.push_back(re);
    }
}

struct LookaheadRelaxer final : public RE_Transformer {
    LookaheadRelaxer(const std::function<bool(RE *)> & forward) : RE_Transformer("RelaxedLookaheads"), mForward(forward) {}
    RE * transformAssertion(Assertion * a) override {
        const bool negative = (a->getSense() == Assertion::Sense::Negative);
        mNegative ^= negative;
        RE * const x = transform(a->getAsserted());
        mNegative ^= negative;
        return (x == a->getAsserted()) ? a : makeAssertion(x, a->getKind(), a->getSense());
    }
    RE * transformDiff(Diff * d) override {
        RE * const x = transform(d->getLH());
        mNegative = !mNegative;
        RE * const y = transform(d->getRH());
        mNegative = !mNegative;
        return ((x == d->getLH()) && (y == d->getRH())) ? d : makeDiff(x, y);
    }
    RE * transformName(Name * n) override {
        if (!isHardLookahead(n)) {
            if (hasHardLookahead(n)) mFailed = true;
            return n;
        }
        Assertion * const a = cast<Assertion>(n->getDefinition());
        const bool negative = (a->getSense() == Assertion::Sense::Negative);
        RE * const body = a->getAsserted();
        auto lookahead = [&](RE * b) { return makeAssertion(b, Assertion::Kind::LookAhead, a->getSense()); };
        if (negative == mNegative) {
            // The body is over-approximated (else by anything: the lookahead
            // is true, or false if negative).
            const std::vector<FixedPrefix> prefixes = fixedPrefixes(body);
            if (!prefixes.empty()) {
                RE * const simple = lookahead(anyPrefix(prefixes));
                if (mForward(simple)) return simple;
            }
            return negative ? static_cast<RE *>(makeAlt()) : makeSeq();
        }
        // The body is under-approximated (else by nothing).
        std::vector<RE *> alternatives, kept;
        alternativesOf(body, alternatives);
        for (RE * e : alternatives) if (mForward(lookahead(e))) kept.push_back(e);
        if (!kept.empty()) {
            RE * const simple = lookahead((kept.size() == 1) ? kept.front() : makeAlt(kept.begin(), kept.end()));
            if (mForward(simple)) return simple;
            return lookahead(kept.front());
        }
        return negative ? static_cast<RE *>(makeSeq()) : makeAlt();
    }
    const std::function<bool(RE *)> & mForward;
    bool mNegative = false;
    bool mFailed = false;
};

// The RE with the zero-width parts that have hard lookaheads removed (they
// constrain its matches), and its captures; failed if another part has one.
struct HardLookaheadRemover final : public RE_Transformer {
    HardLookaheadRemover() : RE_Transformer("") {}
    RE * transformName(Name * n) override {
        if (isHardLookahead(n)) return makeSeq();
        if (!hasHardLookahead(n)) return n;
        if (isa<Assertion>(n->getDefinition())) return makeSeq();
        mFailed = true;
        return n;
    }
    RE * transformAssertion(Assertion * a) override { return hasHardLookahead(a) ? static_cast<RE *>(makeSeq()) : a; }
    RE * transformDiff(Diff * d) override {
        if (hasHardLookahead(d)) mFailed = true;
        return d;
    }
    RE * transformCapture(Capture * c) override { return transform(c->getCapturedRE()); }
    bool mFailed = false;
};

struct Reach {
    Reach(const std::string & name) : mName(name) {}
    const std::string & mName;
    std::vector<RE *> mReached;
    // The parts of re before the occurrences of the lookahead, after before.
    bool gather(RE * re, const std::vector<RE *> & before) {
        if (!hasHardLookahead(re, mName)) return true;
        if (Name * const n = dyn_cast<Name>(re)) {
            if (n->getFullName() != mName) return false;
            mReached.push_back(makeSeq(before.begin(), before.end()));
            return true;
        } else if (Seq * const seq = dyn_cast<Seq>(re)) {
            std::vector<RE *> prefix = before;
            for (RE * e : *seq) {
                if (!gather(e, prefix) || !append(e, prefix)) return false;
            }
            return true;
        } else if (Alt * const alt = dyn_cast<Alt>(re)) {
            for (RE * e : *alt) if (!gather(e, before)) return false;
            return true;
        } else if (Capture * const c = dyn_cast<Capture>(re)) {
            return gather(c->getCapturedRE(), before);
        } else if (Rep * const rep = dyn_cast<Rep>(re)) {
            std::vector<RE *> prefix = before;
            if (rep->getUB() != 1) {
                std::vector<RE *> repeated;
                if (!append(rep->getRE(), repeated)) return false;
                RE * const r = makeSeq(repeated.begin(), repeated.end());
                if (isNullable(r)) return false;
                prefix.push_back(makeRep(r, 0, Rep::UNBOUNDED_REP));
            }
            return gather(rep->getRE(), prefix);
        }
        return false;
    }
    bool append(RE * e, std::vector<RE *> & prefix) {
        HardLookaheadRemover remover;
        RE * const r = remover.transformRE(e);
        if (remover.mFailed) return false;
        prefix.push_back(r);
        return true;
    }
};

}

std::vector<FixedPrefix> fixedPrefixes(RE * B) {
    std::vector<FixedPrefix> prefixes;
    if (hasReference(B) || !addPrefixes(AssertionRemover().transformRE(B), prefixes)) prefixes.clear();
    return prefixes;
}

RE * relaxLookaheads(RE * re, const std::function<bool(RE *)> & forward) {
    LookaheadRelaxer relaxer(forward);
    RE * const relaxed = relaxer.transformRE(re);
    return relaxer.mFailed ? nullptr : relaxed;
}

RE * lookaheadReach(RE * re, const std::string & name) {
    if (hasReference(re)) return nullptr;
    Reach reach(name);
    if (!reach.gather(re, {}) || reach.mReached.empty()) return nullptr;
    for (RE * r : reach.mReached) {
        // (Empty matches at every position.)
        if ((getLengthRange(r, &cc::Unicode).first == 0) && !hasAssertion(r) && !hasAnchorAnywhere(r)) return nullptr;
    }
    if (reach.mReached.size() == 1) return reach.mReached.front();
    return makeAlt(reach.mReached.begin(), reach.mReached.end());
}

}
