#include <re/alphabet/cluster_alphabet.h>
#include <re/transforms/resolve_possessive.h>
#include <re/transforms/re_transformer.h>
#include <re/transforms/resolve_atomic.h>
#include <re/transforms/remove_nullable.h>
#include <re/adt/adt.h>
#include <re/analysis/nullable.h>
#include <re/analysis/re_analysis.h>
#include <re/alphabet/alphabet.h>
#include <re/printer/re_syntax_printer.h>
#include <llvm/Support/ErrorHandling.h>
#include <algorithm>
#include <functional>
#include <map>

using namespace llvm;

namespace re {

//
//  A possessive repetition e{lb,ub}+ takes as many repetitions as it can (up
//  to ub), without backtracking.  In general, it is resolved with a negative
//  lookahead: e{lb,}+ is e{lb,} (?!e), and e{lb,ub}+ is e{lb,ub-1} (?!e) | e{ub}.
//
//  Where possible, the repetitions of a character class S are resolved without
//  assertions, which the lookahead implementation does not support everywhere:
//  - at the end of a lookahead body, S{lb,ub}+ matches where S{lb,ub} does (only
//    whether the lookahead holds matters);
//  - followed by $, or by items whose first characters are not in S, S{lb,ub}+
//    is S{lb,ub};
//  - followed by a character class B, S{lb,}+ B is S{lb,} (B - S), and
//    S{lb,ub}+ B is S{lb,ub-1} (B - S) | S{ub} B.
//  The repetitions of a class of strings X (sequences of character classes) are
//  likewise resolved without assertions at the end of a lookahead body, before
//  $, and before items whose first characters are not among the characters of
//  the strings (at any position, not only the first): X{lb,ub}+ is then
//  X{lb,ub}.  (Wherever the following items can begin, no string of X begins,
//  so (?!X) holds; and no occurrence of a string of X can extend over that
//  position, as ICU's matching of the longest string of a set might.)
//  The end of a top-level RE or of a lookbehind body is not treated as such:
//  there, a possessive repetition determines the match end or must reach the
//  position of the lookbehind.
//
//  The engine accepts a text where any choice of the alternatives of the
//  repeated item matches; a possessive repetition chooses one at each
//  repetition (the longest that matches, as ICU does, or the first, as PCRE
//  does; see PossessiveChoice).  A repeated item that is a class of literal
//  strings (with sets of single characters) is therefore first made
//  unambiguous (see unambiguousStrings): at each position, at most one of its
//  alternatives matches, the one the possessive repetition chooses, so that
//  the repetitions reach the same positions whatever the engine chooses, and
//  the forms above are exact (e{n}+ as e{n}, before $ or at the end of a
//  lookahead as e{lb,ub}, before items that cannot begin with a first character
//  of e as e{lb,ub}, and otherwise with the assertion).
//
//  Another item whose matches from one position may end at several is replaced by
//  one that matches only the longest way (see longestMatch), if this can be found:
//  (?:ab?)*+ repeats a (b | (?!b)).  Where an item matched the longest way may
//  leave no match for the next, of those required, (?:a+b?){2}+, each of these but
//  the last is the longest that leaves one (see firstWayBefore).
//
//  It is an error if the longest way is not found, as the assertion alone is exact
//  only for items whose matches from one position all end at one.
//
//  A repeated item that may match the empty string is replaced by its nonempty
//  matches: (?:a?)*+ is a*+.
//

//  The longest match of an RE from each position.
struct LongestMatch {
    RE * re = nullptr;          // matches in this way only; null: not found
    UCD::UnicodeSet more;       // the characters that may follow a shorter match,
                                // where there is a longer one (or more)
    RE * ways = nullptr;        // all matches, where an atomic group tries the longer first
};

class ResolvePossessive final : public RE_Transformer {
public:
    ResolvePossessive(PossessiveChoice choice) : RE_Transformer("ResolvePossessive"), mChoice(choice) {}
protected:
    RE * transformRep(Rep * rep) override;
    RE * transformSeq(Seq * seq) override;
    RE * transformAssertion(Assertion * a) override;
private:
    //  known: the longest match of the item, if found already.
    //  original: the item before its own possessive repetitions were resolved.
    RE * resolve(Rep * rep, RE * original, const std::vector<RE *> & rest, bool atLookaheadEnd, const LongestMatch * known = nullptr);
    //  The longest match of an item, e once transformed.
    LongestMatch longestOf(RE * e, RE * original);
    [[noreturn]] void reportNotFound() const;
    Rep * mWritten = nullptr;       // the repetition being resolved, as it was given
    // Is the RE being transformed at the end of a lookahead body?
    bool mAtLookaheadEnd = false;
    const PossessiveChoice mChoice;
};

//  The alternatives of a class of strings, in order (through alternations and
//  names), each a sequence of character classes, or false.
static bool orderedStrings(RE * r, std::vector<std::vector<CC *>> & strings) {
    if (Name * n = dyn_cast<Name>(r)) {
        return n->getDefinition() && orderedStrings(n->getDefinition(), strings);
    } else if (Alt * alt = dyn_cast<Alt>(r)) {
        for (RE * a : *alt) {
            if (!orderedStrings(a, strings)) return false;
        }
        return true;
    }
    std::vector<RE *> items;
    //  (A sequence of character classes, strings or names of them.)
    std::function<bool (RE *)> flatten = [&](RE * e) -> bool {
        if (Seq * seq = dyn_cast<Seq>(e)) {
            for (RE * x : *seq) {
                if (!flatten(x)) return false;
            }
            return true;
        } else if (String * str = dyn_cast<String>(e)) {
            for (const char32_t c : *str) items.push_back(makeCC(c));
            return true;
        }
        items.push_back(e);
        return true;
    };
    flatten(r);
    std::vector<CC *> str;
    for (RE * item : items) {
        CC * const cc = resolveCharClass(item);
        if (cc == nullptr || cc->empty()) return false;
        str.push_back(cc);
    }
    if (str.empty()) return false;
    strings.push_back(std::move(str));
    return true;
}

//  A class of strings made unambiguous for a possessive repetition, or nullptr
//  (with firsts, the characters with which its matches begin).  The strings
//  of several characters must be literal; the alternatives of one character
//  may be sets.  The alternative chosen where several match (the preferred:
//  the longer one, or the earlier one) is the only one left to match there:
//    - a string w with a preferred string t as a proper prefix is never chosen,
//      and is dropped (with First, as (a|ab): ab is never taken);
//    - a string w that is a proper prefix of preferred strings w t' is taken
//      only where none of them matches: w (?!t'...);
//    - the characters of a set of one character that begin longer strings are
//      such strings w (the others have no conflict).
//  At each position, at most one alternative then matches.  Backward (matched
//  from the right, as the repetitions of an ICU before context; see
//  unambiguousAlternatives), the same with the ends of the strings: a string
//  w that is a proper suffix of preferred strings t' w is taken only where none
//  of them matches, (?<!t'...) w, and with firsts the characters with which
//  the matches end; at each end position, at most one alternative matches.
bool unambiguousStringClass(RE * e, PossessiveChoice choice, bool backward, UnambiguousStrings & out,
                            size_t maxInvolved) {
    std::vector<std::vector<CC *>> alternatives;
    if (!orderedStrings(e, alternatives)) return false;
    const cc::Alphabet * alphabet = nullptr;
    bool multi = false;
    UCD::UnicodeSet starts;                     // the first (backward: last) characters of the strings of several characters
    for (const auto & a : alternatives) {
        for (CC * cc : a) {
            if (alphabet && cc->getAlphabet() != alphabet) return false;
            alphabet = cc->getAlphabet();
        }
        if (a.size() > 1) {
            multi = true;
            for (CC * cc : a) {
                if (cc->count() != 1) return false;
            }
            starts.insert(lo_codepoint((backward ? a.back() : a.front())->front()));
        }
    }
    if (!multi) return false;
    struct Literal {
        std::u32string text;
        size_t order;
    };
    std::vector<Literal> literals;
    UCD::UnicodeSet others;                     // the characters of sets of one character, without conflicts
    for (size_t i = 0; i < alternatives.size(); i++) {
        const auto & a = alternatives[i];
        if (a.size() == 1) {
            const UCD::UnicodeSet chars = *a.front();
            others = others + (chars - starts);
            const UCD::UnicodeSet involved = chars & starts;
            if (involved.count() > maxInvolved) return false;
            for (const auto & range : involved) {
                for (UCD::codepoint_t c = lo_codepoint(range); c <= hi_codepoint(range); c++) {
                    literals.push_back(Literal{std::u32string(1, static_cast<char32_t>(c)), i});
                }
            }
        } else {
            std::u32string text;
            for (CC * cc : a) text.push_back(static_cast<char32_t>(lo_codepoint(cc->front())));
            literals.push_back(Literal{text, i});
        }
    }
    //  (The same string twice: the earlier.)
    std::vector<Literal> distinct;
    for (const Literal & l : literals) {
        bool seen = false;
        for (const Literal & d : distinct) seen |= d.text == l.text;
        if (!seen) distinct.push_back(l);
    }
    auto preferred = [&](const Literal & t, const Literal & w) {
        return choice == PossessiveChoice::Longest ? t.text.size() > w.text.size() : t.order < w.order;
    };
    //  Whether t begins (backward: ends) with w.
    auto extends = [&](const std::u32string & t, const std::u32string & w) {
        return backward ? t.compare(t.size() - w.size(), w.size(), w) == 0 : t.compare(0, w.size(), w) == 0;
    };
    out = UnambiguousStrings();
    out.alphabet = alphabet;
    out.others = others;
    out.firsts = others;
    out.singles = others;
    for (const Literal & w : distinct) {
        bool dropped = false;
        std::vector<std::u32string> guards;
        for (const Literal & t : distinct) {
            if (&t == &w || !preferred(t, w)) continue;
            if (t.text.size() < w.text.size() && extends(w.text, t.text)) {
                dropped = true;
            } else if (t.text.size() > w.text.size() && extends(t.text, w.text)) {
                //  The rest of t, beyond w.
                const size_t n = t.text.size() - w.text.size();
                guards.push_back(backward ? t.text.substr(0, n) : t.text.substr(w.text.size()));
            }
        }
        if (dropped) continue;
        out.firsts.insert(static_cast<UCD::codepoint_t>(backward ? w.text.back() : w.text.front()));
        //  (The first characters that are alternatives of their own, guarded
        //  only by the rest of the longer alternatives they begin, which are
        //  alternatives too: at such a character, an alternative always matches.)
        if (w.text.size() == 1) out.singles.insert(static_cast<UCD::codepoint_t>(w.text.front()));
        out.literals.push_back(UnambiguousStrings::Literal{w.text, std::move(guards)});
    }
    return true;
}

static RE * unambiguousStrings(RE * e, PossessiveChoice choice, CC *& firsts, bool backward = false,
                               CC ** singles = nullptr) {
    UnambiguousStrings u;
    if (!unambiguousStringClass(e, choice, backward, u)) return nullptr;
    const cc::Alphabet * const alphabet = u.alphabet;
    auto literal = [&](const std::u32string & text) {
        std::vector<RE *> items;
        for (char32_t c : text) items.push_back(makeCC(static_cast<UCD::codepoint_t>(c), alphabet));
        return makeSeq(items.begin(), items.end());
    };
    std::vector<RE *> alts;
    if (!u.others.empty()) alts.push_back(makeCC(UCD::UnicodeSet(u.others), alphabet));
    for (const UnambiguousStrings::Literal & w : u.literals) {
        RE * const text = literal(w.text);
        std::vector<RE *> guards;
        for (const std::u32string & g : w.guards) guards.push_back(literal(g));
        if (guards.empty()) {
            alts.push_back(text);
        } else if (backward) {
            alts.push_back(makeSeq({makeNegativeLookBehindAssertion(makeAlt(guards.begin(), guards.end())), text}));
        } else {
            alts.push_back(makeSeq({text, makeNegativeLookAheadAssertion(makeAlt(guards.begin(), guards.end()))}));
        }
    }
    if (singles) *singles = makeCC(std::move(u.singles), alphabet);
    firsts = makeCC(std::move(u.firsts), alphabet);
    return makeAlt(alts.begin(), alts.end());
}

//  The general resolution of e{lb,ub}+; item: what matches where e does.
static RE * withAssertion(RE * e, RE * item, const int lb, const int ub) {
    RE * const notE = makeNegativeLookAheadAssertion(item);
    if (ub == Rep::UNBOUNDED_REP) {
        return makeSeq({makeRep(e, lb, ub), notE});
    }
    return makeAlt({makeSeq({makeRep(e, lb, ub - 1), notE}), makeRep(e, ub, ub)});
}

//  The characters that can begin the items rest (the items following a
//  repetition in a sequence), or nullptr if they cannot be determined: an item
//  that may be empty (a repetition with no lower bound) adds the first
//  characters of its body, and those of the items after it; assertions are
//  passed over (which can only add characters); $ ends the items.  Items that
//  may all be empty, up to the end of the sequence, are followed by whatever
//  follows it, which is not known here.  (The items may include sequences, such
//  as resolved repetitions with their following items, which are seen through,
//  and Strings, which are the sequences of their singleton CCs.)
static void flattenItems(const std::vector<RE *> & items, std::vector<RE *> & flat) {
    for (RE * item : items) {
        if (Seq * const seq = dyn_cast<Seq>(item)) {
            flattenItems(std::vector<RE *>(seq->begin(), seq->end()), flat);
        } else if (String * const s = dyn_cast<String>(item)) {
            for (const char32_t c : *s) {
                flat.push_back(makeCC(c));
            }
        } else {
            flat.push_back(item);
        }
    }
}

static CC * firstCharClassOfItems(const std::vector<RE *> & items) {
    std::vector<RE *> rest;
    flattenItems(items, rest);
    CC * first = nullptr;
    auto add = [&](CC * cc) -> bool {
        if (cc == nullptr || (first && first->getAlphabet() != cc->getAlphabet())) return false;
        first = first ? makeCC(first, cc) : cc;
        return true;
    };
    for (RE * item : rest) {
        if (isa<End>(item)) {
            return first ? first : makeCC();
        } else if (isa<Assertion>(item)) {
            continue;
        } else if (Rep * const rep = dyn_cast<Rep>(item)) {
            if (rep->getLB() == 0) {
                if (!add(firstCharClass(rep->getRE()))) return nullptr;
                continue;
            }
        }
        if (!add(firstCharClass(item))) return nullptr;
        return first;
    }
    return nullptr;
}

namespace {
//  The characters with which the matches of an RE begin (or more), and whether it
//  may match the empty string; not known if there are other alphabets.
struct FirstChars {
    UCD::UnicodeSet chars;
    bool nullable = false;
    bool known = true;
    bool apartFrom(const UCD::UnicodeSet & other) const {return known && (chars & other).empty();}
};
}

static FirstChars firstChars(RE * e) {
    FirstChars f;
    auto add = [&f](RE * item) {
        const FirstChars g = firstChars(item);
        f.chars = f.chars + g.chars;
        f.known &= g.known;
        return g.nullable;
    };
    if (CC * const cc = resolveCharClass(e)) {
        f.known = cc::isCharacterAlphabet(cc->getAlphabet());
        f.chars = *cc;
    } else if (String * str = dyn_cast<String>(e)) {
        f.nullable = str->empty();
        if (!str->empty()) f.chars.insert(static_cast<UCD::codepoint_t>((*str)[0]));
    } else if (Seq * seq = dyn_cast<Seq>(e)) {
        f.nullable = true;
        for (auto i = seq->begin(); f.nullable && (i != seq->end()); ++i) f.nullable = add(*i);
    } else if (Alt * alt = dyn_cast<Alt>(e)) {
        for (RE * a : *alt) f.nullable |= add(a);
    } else if (Rep * rep = dyn_cast<Rep>(e)) {
        f.nullable = add(rep->getRE()) || (rep->getLB() == 0);
    } else if (Capture * c = dyn_cast<Capture>(e)) {
        f.nullable = add(c->getCapturedRE());
    } else if (isa<Name>(e) && cast<Name>(e)->getDefinition()) {
        f.nullable = add(cast<Name>(e)->getDefinition());
    } else if (isa<Assertion, Start, End>(e)) {
        f.nullable = true;
    } else {
        f.known = false;
    }
    return f;
}

//  A match of e that is not the longest from its position is followed by a
//  character of more.  So where the items after e cannot begin with one, they can
//  match (other than as the empty string) only after the longest match of e.  Not
//  found are items followed by an assertion that might hold only after a shorter
//  match (a+(?=a)), repetitions of which one may have to be shorter for the next
//  ((?:a+b?)*), and alternatives of variable length that can begin with the same
//  character.  A possessive repetition has one match.  The result is made of parts
//  of e, each by resolved (with their possessive repetitions resolved, if any).
using Resolved = std::function<RE * (RE *)>;

static LongestMatch longestMatch(RE * e, const PossessiveChoice choice, const Resolved & resolved) {
    LongestMatch m;
    const auto range = getLengthRange(e, &cc::Unicode);
    if ((range.first == range.second) || (isa<Rep>(e) && (cast<Rep>(e)->getKind() == Rep::Kind::Possessive))) {
        m.re = resolved(e);
        return m;
    }
    if (Capture * c = dyn_cast<Capture>(e)) {
        m = longestMatch(c->getCapturedRE(), choice, resolved);
        if (m.re) m.re = makeCapture(c->getName(), m.re);
    } else if (isa<Name>(e) && cast<Name>(e)->getDefinition()) {
        return longestMatch(cast<Name>(e)->getDefinition(), choice, resolved);
    } else if (Rep * rep = dyn_cast<Rep>(e)) {
        RE * const item = rep->getRE();
        const FirstChars first = firstChars(item);
        const LongestMatch one = longestMatch(item, choice, resolved);
        if (!one.re || first.nullable || !first.known) return m;
        if (!first.apartFrom(one.more) && ((rep->getLB() != 0) || (rep->getUB() != 1))) return m;
        m.re = withAssertion(one.re, resolved(item), rep->getLB(), rep->getUB());
        m.more = one.more + first.chars;
    } else if (Seq * seq = dyn_cast<Seq>(e)) {
        //  From the last item: the longest match of the items from it.
        std::vector<RE *> items;
        UCD::UnicodeSet more;
        for (size_t i = seq->size(); i-- > 0; ) {
            const LongestMatch one = longestMatch((*seq)[i], choice, resolved);
            if (!one.re) return m;
            items.insert(items.begin(), one.re);
            if (one.more.empty()) continue;
            if (i + 1 < seq->size()) {
                //  a+(?!a), a possessive repetition resolved: it has one end.
                Assertion * const a = dyn_cast<Assertion>((*seq)[i + 1]);
                CC * const C = (a && (a->getKind() == Assertion::Kind::LookAhead) && (a->getSense() == Assertion::Sense::Negative))
                               ? exactCharClass(a->getAsserted()) : nullptr;
                if (C && cc::isCharacterAlphabet(C->getAlphabet()) && one.more.subset(*C)) continue;
            }
            RE * const following = makeSeq(seq->begin() + i + 1, seq->end());
            const FirstChars after = firstChars(following);
            if (!after.apartFrom(one.more)) return m;
            //  (After a shorter match, those that are not empty cannot match.)
            if (!after.nullable) continue;
            if (!isNullable(following)) return m;
            more = more + one.more;
        }
        m.re = makeSeq(items.begin(), items.end());
        m.more = more;
    } else if (Alt * alt = dyn_cast<Alt>(e)) {
        std::vector<RE *> alts;
        UCD::UnicodeSet before, more;
        bool apart = true;
        for (RE * a : *alt) {
            const FirstChars first = firstChars(a);
            const LongestMatch one = longestMatch(a, choice, resolved);
            if (!one.re || first.nullable || !first.apartFrom(before)) {
                apart = false;
                break;
            }
            alts.push_back(one.re);
            before = before + first.chars;
            more = more + one.more;
        }
        if (apart) {
            m.re = makeAlt(alts.begin(), alts.end());
            m.more = more;
            return m;
        }
        if (choice != PossessiveChoice::Longest) return m;
        //  Alternatives of fixed length: each where no longer one matches.
        std::map<int, std::vector<RE *>, std::greater<int>> byLength;
        for (RE * a : *alt) {
            const auto r = getLengthRange(a, &cc::Unicode);
            if ((r.first != r.second) || !longestMatch(a, choice, resolved).re) return m;
            byLength[r.first].push_back(resolved(a));
        }
        alts.clear();
        std::vector<RE *> longer;
        for (const auto & l : byLength) {
            RE * const same = makeAlt(l.second.begin(), l.second.end());
            alts.push_back(longer.empty() ? same :
                           makeSeq({makeNegativeLookAheadAssertion(makeAlt(longer.begin(), longer.end())), same}));
            longer.insert(longer.end(), l.second.begin(), l.second.end());
        }
        m.re = makeAlt(alts.begin(), alts.end());
        std::vector<std::vector<CC *>> strings;
        if (!orderedStrings(alt, strings)) {
            m.more = UCD::UnicodeSet(0, UCD::UNICODE_MAX);
            return m;
        }
        for (const auto & shorter : strings) {
            for (const auto & t : strings) {
                if (t.size() > shorter.size()) m.more = m.more + *t[shorter.size()];
            }
        }
    }
    return m;
}

//  Whether the ways in which e matches, in the order that an atomic group tries
//  them, never get longer: those of a sequence, if only one of its items varies in
//  length; of repetitions of an item of fixed length; and of alternatives, if
//  none may be longer than one before it, or they begin with different characters.
static bool longerWaysFirst(RE * e) {
    const auto range = getLengthRange(e, &cc::Unicode);
    if (range.first == range.second) return true;
    if (Capture * c = dyn_cast<Capture>(e)) return longerWaysFirst(c->getCapturedRE());
    if (isa<Name>(e) && cast<Name>(e)->getDefinition()) return longerWaysFirst(cast<Name>(e)->getDefinition());
    if (Rep * rep = dyn_cast<Rep>(e)) {
        if (rep->getKind() == Rep::Kind::Possessive) return true;
        const auto item = getLengthRange(rep->getRE(), &cc::Unicode);
        if (rep->getKind() == Rep::Kind::Lazy) return false;
        return (item.first > 0) && ((item.first == item.second) || ((rep->getUB() == 1) && longerWaysFirst(rep->getRE())));
    } else if (Seq * seq = dyn_cast<Seq>(e)) {
        RE * varying = nullptr;
        for (RE * item : *seq) {
            const auto r = getLengthRange(item, &cc::Unicode);
            if (r.first == r.second) continue;
            if (varying) return false;
            varying = item;
        }
        return longerWaysFirst(varying);
    } else if (Alt * alt = dyn_cast<Alt>(e)) {
        std::vector<RE *> before;
        for (RE * a : *alt) {
            if (!longerWaysFirst(a)) return false;
            const FirstChars first = firstChars(a);
            const int most = getLengthRange(a, &cc::Unicode).second;
            for (RE * b : before) {
                const FirstChars other = firstChars(b);
                const bool apart = !first.nullable && !other.nullable && other.known && first.apartFrom(other.chars);
                if (!apart && (getLengthRange(b, &cc::Unicode).first < most)) return false;
            }
            before.push_back(a);
        }
        return true;
    }
    return false;
}

//  The matches of e that have a length of n characters, or null if there are none
//  (or this is not known).  size counts the parts made, up to a limit.
constexpr int MaxSplitLength = 8;
constexpr unsigned MaxSplitSize = 100;

static RE * ofLength(RE * e, const int n, unsigned & size) {
    const auto range = getLengthRange(e, &cc::Unicode);
    if ((n < range.first) || (n > range.second) || (++size > MaxSplitSize)) return nullptr;
    if (range.first == range.second) return e;
    if (Capture * c = dyn_cast<Capture>(e)) {
        RE * const r = ofLength(c->getCapturedRE(), n, size);
        return r ? makeCapture(c->getName(), r) : nullptr;
    } else if (isa<Name>(e) && cast<Name>(e)->getDefinition()) {
        return ofLength(cast<Name>(e)->getDefinition(), n, size);
    }
    std::vector<RE *> alts;
    auto alternatives = [&]() -> RE * {return alts.empty() ? nullptr : makeAlt(alts.begin(), alts.end());};
    if (Alt * alt = dyn_cast<Alt>(e)) {
        for (RE * a : *alt) {
            if (RE * const r = ofLength(a, n, size)) alts.push_back(r);
        }
        return alternatives();
    }
    //  A first part of k characters, and the rest.
    auto split = [&](RE * first, RE * rest) {
        for (int k = 0; k <= n; k++) {
            RE * const a = ofLength(first, k, size);
            RE * const b = a ? ofLength(rest, n - k, size) : nullptr;
            if (b) alts.push_back(makeSeq({a, b}));
        }
    };
    if (Seq * seq = dyn_cast<Seq>(e)) {
        split(seq->front(), makeSeq(seq->begin() + 1, seq->end()));
        return alternatives();
    } else if (Rep * rep = dyn_cast<Rep>(e)) {
        const int lb = rep->getLB(), ub = rep->getUB();
        if ((rep->getKind() == Rep::Kind::Possessive) || (ub == Rep::UNBOUNDED_REP)) {
            size = MaxSplitSize + 1;
            return nullptr;
        }
        if ((lb == 0) && (n == 0)) return makeSeq();
        split(rep->getRE(), makeRep(rep->getRE(), std::max(lb - 1, 0), ub - 1));
        return alternatives();
    }
    size = MaxSplitSize + 1;
    return nullptr;
}

//  The longest match of an item of a few characters: that of each length, where
//  there is none of a greater one.  Null if it gets too large.
static RE * longestByLength(RE * e, RE *& ways) {
    const auto range = getLengthRange(e, &cc::Unicode);
    if (range.second > MaxSplitLength) return nullptr;
    std::vector<RE *> alts, longer;
    unsigned size = 0;
    for (int n = range.second; n >= range.first; n--) {
        RE * const r = ofLength(e, n, size);
        if (size > MaxSplitSize) return nullptr;
        if (r == nullptr) continue;
        alts.push_back(longer.empty() ? r : makeSeq({makeNegativeLookAheadAssertion(makeAlt(longer.begin(), longer.end())), r}));
        longer.push_back(r);
    }
    ways = makeAlt(longer.begin(), longer.end());
    return makeAlt(alts.begin(), alts.end());
}

LongestMatch ResolvePossessive::longestOf(RE * e, RE * original) {
    LongestMatch m = longestMatch(e, mChoice, [](RE * r) {return r;});
    m.ways = e;
    if (m.re) return m;
    if (e != original) {
        //  (The one match of a possessive repetition is no longer seen in e.)
        m = longestMatch(original, mChoice, [this](RE * r) {return transform(r);});
        m.ways = original;
        if (m.re) return m;
    }
    LongestMatch other;
    if (longerWaysFirst(original)) {
        other.re = transform(firstWayBefore(original, makeSeq()));
        other.ways = original;
    } else if (mChoice == PossessiveChoice::Longest) {
        other.re = longestByLength(e, other.ways);
    }
    other.more = UCD::UnicodeSet(0, UCD::UNICODE_MAX);
    return other;
}

//  Whether re has a lookaround within another (within: re is in one).
static bool hasNestedAssertion(const RE * re, const bool within = false) {
    auto nested = [within](const RE * e) {return hasNestedAssertion(e, within);};
    if (const Seq * seq = dyn_cast<Seq>(re)) {
        return std::any_of(seq->begin(), seq->end(), nested);
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        return std::any_of(alt->begin(), alt->end(), nested);
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        return nested(rep->getRE());
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        return nested(c->getCapturedRE());
    } else if (const Assertion * a = dyn_cast<Assertion>(re)) {
        return within || hasNestedAssertion(a->getAsserted(), true);
    }
    return false;
}

void ResolvePossessive::reportNotFound() const {
    report_fatal_error(Twine("the possessive repetition ") + printRegexSyntax(mWritten) + " is not supported, as the longest match of "
                       "the repeated item is not found (e.g., where it has alternatives of variable length that begin with the same "
                       "character); an atomic group, (?>...), takes the first way instead", false);
}

//  e, if it is a class repeated from once up to most times, or null.
static CC * repeatedClass(RE * e, int & most) {
    while ((isa<Seq>(e) && (cast<Seq>(e)->size() == 1)) || (isa<Alt>(e) && (cast<Alt>(e)->size() == 1))) {
        e = isa<Seq>(e) ? cast<Seq>(e)->front() : cast<Alt>(e)->front();
    }
    Rep * const rep = dyn_cast<Rep>(e);
    if (!rep || (rep->getLB() != 1)) return nullptr;
    most = rep->getUB();
    return resolveCharClass(rep->getRE());
}

//  The possessive repetition rep (with its body transformed), followed by the
//  items rest (transformed), within the same sequence; returns the items of the
//  sequence that replace rep and rest.
RE * ResolvePossessive::resolve(Rep * rep, RE * original, const std::vector<RE *> & rest, bool atLookaheadEnd, const LongestMatch * known) {
    RE * const e = rep->getRE();
    const int lb = rep->getLB();
    const int ub = rep->getUB();
    if (getLengthRange(e, &cc::Unicode).first == 0) {
        //  An item that may match the empty string: (?!e) would never hold.  Its
        //  empty matches add nothing, but to reach lb (which they always can if e
        //  is nullable), so the longest repetition is that of its nonempty matches.
        RE * const nonempty = emptyMatchElimination(e);
        if (isEmptySet(nonempty) || (getLengthRange(nonempty, &cc::Unicode).first > 0)) {
            //  (After its possessive repetitions are resolved, a*(?!a), that is not seen.)
            const int least = (isNullable(e) || isNullable(original)) ? 0 : lb;
            const int others = (ub == Rep::UNBOUNDED_REP) ? ub : ub - least;
            RE * const required = makeRep(e, least, least);
            if (isEmptySet(nonempty) || (others == 0)) return makeSeq({required, makeSeq(rest.begin(), rest.end())});
            Rep * const longest = cast<Rep>(Rep::Create(nonempty, 0, others, Rep::Kind::Possessive));
            //  (The longest match of a*b? is found more easily than that of
            //  its nonempty matches, a+b?|a*b.)
            LongestMatch item = longestOf(e, original);
            //  (The required ones may not be empty everywhere: (?:(?=a)a?){2}+.)
            if ((least > 0) && (!item.re || !item.more.empty()) && !(rest.empty() && atLookaheadEnd)) reportNotFound();
            if (item.re) item.re = emptyMatchElimination(item.re);
            return makeSeq({required, resolve(longest, nonempty, rest, atLookaheadEnd, item.re ? &item : nullptr)});
        }
    }
    CC * const S = resolveCharClass(e);
    //  A class of strings, made unambiguous: its repetitions reach the same
    //  positions however they are matched.
    CC * firsts = nullptr;
    CC * singles = nullptr;
    if (RE * const d = S ? nullptr : unambiguousStrings(e, mChoice, firsts, false, &singles)) {
        RE * const following = makeSeq(rest.begin(), rest.end());
        if (lb == ub || (rest.empty() && atLookaheadEnd) || (!rest.empty() && isa<End>(rest.front()))) {
            return makeSeq({makeRep(d, lb, ub), following});
        }
        if (!rest.empty()) {
            CC * const first = firstCharClassOfItems(rest);
            if (first && first->getAlphabet() == firsts->getAlphabet() && intersectCC(first, firsts)->empty()) {
                return makeSeq({makeRep(d, lb, ub), following});
            }
        }
        //  Where every first character is an alternative of its own, (?!d) holds
        //  exactly where the next character is not a first character: a
        //  one-character lookahead (as a lookahead chain allows).
        if (singles && firsts->getAlphabet() == singles->getAlphabet() && subtractCC(firsts, singles)->empty()) {
            RE * const notFirst = makeNegativeLookAheadAssertion(firsts);
            if (ub == Rep::UNBOUNDED_REP) return makeSeq({makeRep(d, lb, ub), notFirst, following});
            return makeSeq({makeAlt({makeSeq({makeRep(d, lb, ub - 1), notFirst}), makeRep(d, ub, ub)}), following});
        }
        return makeSeq({withAssertion(d, d, lb, ub), following});
    }
    if (!S) {
        int most = 0;
        CC * const C = repeatedClass(e, most);
        const bool unbounded = (ub == Rep::UNBOUNDED_REP) || (most == Rep::UNBOUNDED_REP);
        if (C && (unbounded || (static_cast<int64_t>(ub) * most <= INT32_MAX))) {
            //  (?:a+)?+ is a*+, and (?:a{1,3}){2}+ is a{2,6}+.
            const int bound = (ub == 0) ? 0 : (unbounded ? Rep::UNBOUNDED_REP : ub * most);
            return resolve(cast<Rep>(Rep::Create(C, lb, bound, Rep::Kind::Possessive)), C, rest, atLookaheadEnd);
        }
        const LongestMatch longest = known ? *known : longestOf(e, original);
        const FirstChars first = firstChars(e);
        //  Whether a repetition can follow another only if that is the longest.
        const bool apart = first.apartFrom(longest.more);
        //  (Otherwise the first of several required may have to be shorter.)
        if (longest.re && !longest.more.empty() && (apart || (lb <= 1))) {
            RE * const following = makeSeq(rest.begin(), rest.end());
            if (rest.empty() && atLookaheadEnd) return makeRep(e, lb, lb);
            if (apart && !rest.empty()) {
                const FirstChars after = firstChars(following);
                if (isa<End>(rest.front()) || (!after.nullable && after.apartFrom(longest.more + first.chars))) {
                    return makeSeq({makeRep(e, lb, ub), following});
                }
            }
            if (lb == ub) return makeSeq({makeRep(longest.re, lb, ub), following});
            return makeSeq({withAssertion(longest.re, e, lb, ub), following});
        }
        if (!longest.re || !longest.more.empty()) {
            //  (Only whether the repetition matches is of interest.)
            if (rest.empty() && atLookaheadEnd) return makeRep(e, lb, lb);
        }
        if (!longest.re) {
            reportNotFound();
        }
        if (!longest.more.empty()) {
            //  Each of the first lb - 1 is the longest that the others required can
            //  follow: in an item whose longest match is found, longer ways come first.
            RE * const others = transform(firstWayBefore(Rep::Create(longest.ways, lb - 1, lb - 1, Rep::Kind::Greedy), longest.ways));
            //  (As in atomic groups, where the lookaheads within the item are not made
            //  yet: each copy has them, and compiling takes up to a minute.  The ways
            //  of an item by length have more copies of its own.)
            const bool byLength = (longest.ways != original) && (longest.ways != e);
            if (((lb > 2) || byLength) && hasNestedAssertion(others)) {
                report_fatal_error(Twine("the possessive repetition ") + printRegexSyntax(mWritten) + " is not supported, as it has too "
                                   "many required repetitions, of which the first may have to be shorter for the next, of an item "
                                   "with a possessive repetition or a lookaround", false);
            }
            const int most = (ub == Rep::UNBOUNDED_REP) ? ub : ub - lb + 1;
            return makeSeq({others, resolve(cast<Rep>(Rep::Create(e, 1, most, Rep::Kind::Possessive)), original, rest,
                                            atLookaheadEnd, &longest)});
        }
    }
    if (lb == ub) {
        return makeSeq({makeRep(e, lb, ub), makeSeq(rest.begin(), rest.end())});
    }
    if (S) {
        if (rest.empty()) {
            if (atLookaheadEnd) return makeRep(e, lb, ub);
        } else if (isa<End>(rest.front())) {
            return makeSeq({makeRep(e, lb, ub), makeSeq(rest.begin(), rest.end())});
        } else {
            RE * const following = makeSeq(rest.begin(), rest.end());
            CC * const first = firstCharClassOfItems(rest);
            if (first && first->getAlphabet() == S->getAlphabet()) {
                if (intersectCC(first, S)->empty()) {
                    return makeSeq({makeRep(e, lb, ub), following});
                }
                //  A String (not empty, see transformSeq) is the sequence of
                //  its singleton CCs: its first CC begins the items.
                RE * front = rest.front();
                RE * after = makeSeq(rest.begin() + 1, rest.end());
                if (String * const s = dyn_cast<String>(front)) {
                    front = makeCC((*s)[0]);
                    if (s->size() > 1) {
                        after = makeSeq({makeString(std::u32string(s->begin() + 1, s->end())), after});
                    }
                }
                if (CC * const B = resolveCharClass(front)) {
                    RE * const notS = makeSeq({subtractCC(B, S), after});
                    if (ub == Rep::UNBOUNDED_REP) {
                        return makeSeq({makeRep(e, lb, ub), notS});
                    }
                    return makeAlt({makeSeq({makeRep(e, lb, ub - 1), notS}),
                                    makeSeq({makeRep(e, ub, ub), B, after})});
                }
            }
        }
    }
    std::vector<std::vector<CC *>> strings;
    if (!S && parseStringClass(e, strings)) {
        CC * chars = nullptr;
        for (const auto & str : strings) {
            for (CC * cc : str) {
                if (chars && chars->getAlphabet() != cc->getAlphabet()) goto general;
                chars = chars ? makeCC(chars, cc) : cc;
            }
        }
        if (rest.empty()) {
            if (atLookaheadEnd) return makeRep(e, lb, ub);
        } else if (isa<End>(rest.front())) {
            return makeSeq({makeRep(e, lb, ub), makeSeq(rest.begin(), rest.end())});
        } else {
            RE * const following = makeSeq(rest.begin(), rest.end());
            CC * const first = firstCharClassOfItems(rest);
            if (first && (first->getAlphabet() == chars->getAlphabet()) && intersectCC(first, chars)->empty()) {
                return makeSeq({makeRep(e, lb, ub), following});
            }
        }
    }
general:
    return makeSeq({withAssertion(e, e, lb, ub), makeSeq(rest.begin(), rest.end())});
}

RE * ResolvePossessive::transformRep(Rep * rep) {
    const bool atEnd = mAtLookaheadEnd;
    mAtLookaheadEnd = false;
    RE * const e = transform(rep->getRE());
    mAtLookaheadEnd = atEnd;
    if (rep->getKind() == Rep::Kind::Possessive) {
        mWritten = rep;
        return resolve(cast<Rep>(Rep::Create(e, rep->getLB(), rep->getUB(), Rep::Kind::Possessive)), rep->getRE(), {}, atEnd);
    }
    if (e == rep->getRE()) return rep;
    return makeRep(e, rep->getLB(), rep->getUB());
}

RE * ResolvePossessive::transformSeq(Seq * seq) {
    const bool atEnd = mAtLookaheadEnd;
    std::vector<RE *> items(seq->begin(), seq->end());
    //  Transform the items from the last, so that each possessive repetition is
    //  resolved with the transformed items following it.
    std::vector<RE *> rest;
    for (size_t i = items.size(); i-- > 0; ) {
        mAtLookaheadEnd = atEnd && rest.empty();
        Rep * const rep = dyn_cast<Rep>(items[i]);
        if (rep && rep->getKind() == Rep::Kind::Possessive) {
            mAtLookaheadEnd = false;
            RE * const e = transform(rep->getRE());
            Rep * const resolvedBody = cast<Rep>(Rep::Create(e, rep->getLB(), rep->getUB(), Rep::Kind::Possessive));
            mWritten = rep;
            RE * const replaced = resolve(resolvedBody, rep->getRE(), rest, atEnd && rest.empty());
            rest.clear();
            rest.push_back(replaced);
        } else {
            RE * const t = transform(items[i]);
            //  An empty String, the empty sequence, has no items.
            if (isa<String>(t) && cast<String>(t)->empty()) continue;
            rest.insert(rest.begin(), t);
        }
    }
    mAtLookaheadEnd = atEnd;
    return makeSeq(rest.begin(), rest.end());
}

RE * ResolvePossessive::transformAssertion(Assertion * a) {
    const bool atEnd = mAtLookaheadEnd;
    mAtLookaheadEnd = (a->getKind() == Assertion::Kind::LookAhead);
    RE * const asserted = transform(a->getAsserted());
    mAtLookaheadEnd = atEnd;
    if (asserted == a->getAsserted()) return a;
    return makeAssertion(asserted, a->getKind(), a->getSense());
}

RE * resolvePossessiveQuantifiers(RE * re, PossessiveChoice choice) {
    return ResolvePossessive(choice).transformRE(re);
}

RE * unambiguousAlternatives(RE * e, PossessiveChoice choice, bool backward) {
    CC * ends = nullptr;
    return unambiguousStrings(e, choice, ends, backward);
}

}
