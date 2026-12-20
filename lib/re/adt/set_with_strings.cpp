/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/adt/set_with_strings.h>

#include <re/adt/adt.h>
#include <algorithm>
#include <vector>

using namespace llvm;

namespace re {

void SetWithStrings::insert(const std::u32string & s) {
    if (s.size() == 1) {
        chars.insert(static_cast<UCD::codepoint_t>(s[0]));
    } else {
        strings.insert(s);
    }
}

UCD::UnicodeSet SetWithStrings::involvedChars() const {
    UCD::UnicodeSet s = chars;
    for (const std::u32string & str : strings) {
        for (const char32_t c : str) s.insert(static_cast<UCD::codepoint_t>(c));
    }
    return s;
}

SetWithStrings & SetWithStrings::operator|=(const SetWithStrings & other) {
    chars = chars + other.chars;
    strings.insert(other.strings.begin(), other.strings.end());
    return *this;
}

SetWithStrings & SetWithStrings::operator&=(const SetWithStrings & other) {
    chars = chars & other.chars;
    for (auto i = strings.begin(); i != strings.end(); ) {
        i = other.strings.count(*i) ? std::next(i) : strings.erase(i);
    }
    return *this;
}

SetWithStrings & SetWithStrings::operator-=(const SetWithStrings & other) {
    chars = chars - other.chars;
    for (const std::u32string & s : other.strings) strings.erase(s);
    return *this;
}

SetWithStrings SetWithStrings::complement() const {
    return SetWithStrings(UCD::UnicodeSet(0, UCD::UNICODE_MAX) - chars);
}

//  The code point of a CC of one code point.
static bool singleCodepoint(const RE * re, UCD::codepoint_t & cp) {
    const CC * const cc = dyn_cast<CC>(re);
    if ((cc == nullptr) || cc->empty() || (cc->min_codepoint() != cc->max_codepoint())) return false;
    cp = cc->min_codepoint();
    return true;
}

bool evaluateSet(const RE * re, SetWithStrings & value, const SetLeafResolver & leaf) {
    if (leaf && leaf(re, value)) return true;
    if (const CC * cc = dyn_cast<CC>(re)) {
        value = SetWithStrings(*cc);
        return true;
    } else if (const Range * rg = dyn_cast<Range>(re)) {
        UCD::codepoint_t lo, hi;
        if (!singleCodepoint(rg->getLo(), lo) || !singleCodepoint(rg->getHi(), hi) || (hi < lo)) return false;
        value = SetWithStrings(UCD::UnicodeSet(lo, hi));
        return true;
    } else if (isa<Any>(re)) {
        value = SetWithStrings(UCD::UnicodeSet(0, UCD::UNICODE_MAX));
        return true;
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        SetWithStrings u;
        for (const RE * a : *alt) {
            SetWithStrings v;
            if (!evaluateSet(a, v, leaf)) return false;
            u |= v;
        }
        value = std::move(u);
        return true;
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        // The concatenation of items of one member each (single code points,
        // or names of them).
        std::u32string s;
        for (const RE * e : *seq) {
            UCD::codepoint_t cp;
            if (singleCodepoint(e, cp)) {
                s.push_back(static_cast<char32_t>(cp));
                continue;
            }
            SetWithStrings m;
            if (!evaluateSet(e, m, leaf)) return false;
            if ((m.chars.count() == 1) && m.strings.empty()) {
                s.push_back(static_cast<char32_t>(m.chars.front().first));
            } else if (m.chars.empty() && (m.strings.size() == 1)) {
                s += *m.strings.begin();
            } else {
                return false;
            }
        }
        value = SetWithStrings();
        value.insert(s);
        return true;
    } else if (const Diff * d = dyn_cast<Diff>(re)) {
        SetWithStrings l, r;
        if (!evaluateSet(d->getLH(), l, leaf) || !evaluateSet(d->getRH(), r, leaf)) return false;
        l -= r;
        value = std::move(l);
        return true;
    } else if (const Intersect * x = dyn_cast<Intersect>(re)) {
        SetWithStrings l, r;
        if (!evaluateSet(x->getLH(), l, leaf) || !evaluateSet(x->getRH(), r, leaf)) return false;
        l &= r;
        value = std::move(l);
        return true;
    } else if (const Name * n = dyn_cast<Name>(re)) {
        if (n->getDefinition() == nullptr) return false;
        return evaluateSet(n->getDefinition(), value, leaf);
    }
    return false;
}

//  The string of a Seq of CCs of single code points.
static bool literalString(const RE * re, std::u32string & s) {
    const Seq * const seq = dyn_cast<Seq>(re);
    if (seq == nullptr) return false;
    for (const RE * e : *seq) {
        UCD::codepoint_t cp;
        if (!singleCodepoint(e, cp)) return false;
        s.push_back(static_cast<char32_t>(cp));
    }
    return true;
}

static bool isEmptyCC(const RE * re) {
    return isa<CC>(re) && cast<CC>(re)->empty();
}

RE * separateStrings(RE * re, std::set<std::u32string> & strings) {
    strings.clear();
    std::u32string s;
    if (literalString(re, s)) {
        if (s.size() == 1) return makeCC(static_cast<UCD::codepoint_t>(s[0]), &cc::Unicode);
        strings.insert(s);
        return makeCC(&cc::Unicode);
    } else if (Alt * alt = dyn_cast<Alt>(re)) {
        std::vector<RE *> chars;
        for (RE * a : *alt) {
            std::set<std::u32string> t;
            RE * const c = separateStrings(a, t);
            strings.insert(t.begin(), t.end());
            if (!isEmptyCC(c)) chars.push_back(c);
        }
        if (chars.empty()) return makeCC(&cc::Unicode);
        if (chars.size() == 1) return chars.front();
        return makeAlt(chars.begin(), chars.end());
    } else if (Diff * d = dyn_cast<Diff>(re)) {
        std::set<std::u32string> r;
        RE * const lc = separateStrings(d->getLH(), strings);
        RE * const rc = separateStrings(d->getRH(), r);
        for (const std::u32string & t : r) strings.erase(t);
        if (isEmptyCC(lc)) return lc;
        if (isEmptyCC(rc)) return lc;
        return makeDiff(lc, rc);
    } else if (Intersect * x = dyn_cast<Intersect>(re)) {
        std::set<std::u32string> l, r;
        RE * const lc = separateStrings(x->getLH(), l);
        RE * const rc = separateStrings(x->getRH(), r);
        for (const std::u32string & t : l) if (r.count(t)) strings.insert(t);
        if (isEmptyCC(lc)) return lc;
        if (isEmptyCC(rc)) return rc;
        return makeIntersect(lc, rc);
    }
    return re;
}

RE * makeStringsAlt(const std::set<std::u32string> & strings, RE * chars, const cc::Alphabet * alphabet) {
    if (alphabet == nullptr) alphabet = &cc::Unicode;
    std::vector<const std::u32string *> sorted;
    for (const std::u32string & s : strings) sorted.push_back(&s);
    std::stable_sort(sorted.begin(), sorted.end(),
                     [](const std::u32string * a, const std::u32string * b) {return a->size() > b->size();});
    std::vector<RE *> alts;
    for (const std::u32string * s : sorted) {
        std::vector<RE *> cs;
        for (const char32_t c : *s) cs.push_back(makeCC(static_cast<UCD::codepoint_t>(c), alphabet));
        alts.push_back(makeSeq(cs.begin(), cs.end()));
    }
    if (chars && (!isEmptyCC(chars) || alts.empty())) alts.push_back(chars);
    if (alts.empty()) return makeCC(alphabet);
    if (alts.size() == 1) return alts.front();
    return makeAlt(alts.begin(), alts.end());
}

RE * makeSetRE(const SetWithStrings & value, const cc::Alphabet * alphabet) {
    if (alphabet == nullptr) alphabet = &cc::Unicode;
    return makeStringsAlt(value.strings, value.chars.empty() ? nullptr : makeCC(value.chars, alphabet), alphabet);
}

bool holdsSetStrings(const RE * re) {
    std::u32string s;
    if (literalString(re, s)) return s.size() != 1;
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * a : *alt) if (holdsSetStrings(a)) return true;
    } else if (const Diff * d = dyn_cast<Diff>(re)) {
        return holdsSetStrings(d->getLH()) || holdsSetStrings(d->getRH());
    } else if (const Intersect * x = dyn_cast<Intersect>(re)) {
        return holdsSetStrings(x->getLH()) || holdsSetStrings(x->getRH());
    }
    return false;
}

}
