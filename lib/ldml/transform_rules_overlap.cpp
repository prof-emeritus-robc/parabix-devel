/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Overlap analysis of conversion rules.
//
//  The patterns of rules are translated to nondeterministic finite automata
//  whose transitions are labelled by sets of codepoints (with Unicode
//  properties resolved), by the empty string, or by the text boundary, a
//  zero-width transition possible only at the end of the text (for the
//  patterns following a position) or at the start of the text (for the
//  patterns preceding a position, whose automata are reversed).  As in ICU,
//  the text boundary [$] matches beyond the start of the text in before
//  contexts and beyond the end of the text in after contexts, and ^ at the
//  start of the text to replace is a condition on the preceding text.
//
//  Two patterns are compatible if some text begins with a match of each;
//  this is decided by a search of the product of their automata, in which
//  a pattern that has been completely matched accepts any continuation.

#include <ldml/transform_rules.h>
#include "charset_analysis.h"
#include "set_index.h"
#include "nfa_arena.h"
#include <re/adt/adt.h>
#include <ucd/core/unicode_set.h>
#include <deque>
#include <map>
#include <set>
#include <tuple>

using namespace llvm;
using namespace re;

namespace ldml {

namespace {

//  Where a character edge may be matched: anywhere, within a run of a global
//  filter (an item of the text to replace, which ends with the run), or only
//  outside the filter (a set of an after context with FilterRunOutsideMark).
//  Edges within the run and outside it never match the same character.
enum class Place {Any, Within, Outside};

//  The automata are allocated in arenas (nfa_arena.h): those of the rules in
//  the arena of the analysis, until it ends; those built to test a pair of
//  rules (and the states of the searches of compatible) in a scratch arena,
//  released all at once when the test ends (ScratchScope).  Their edges refer
//  to their sets of characters (owned by the analysis, or AllCodepoints), so
//  that copies of automata copy no sets.  A copy names its arena:
//  NFA(other, arena).
struct NFA {
    enum class Kind {Epsilon, Chars, Boundary};
    struct Edge {
        unsigned to;
        Kind kind;
        Place place;
        const UCD::UnicodeSet * chars;  // (nullptr unless kind is Chars)
    };
    using EdgeList = std::vector<Edge, ArenaAllocator<Edge>>;
    std::vector<EdgeList, ArenaAllocator<EdgeList>> out;
    unsigned start = 0;
    unsigned accept = 0;
    explicit NFA(NFAArena & arena) : out(ArenaAllocator<EdgeList>(arena)) {}
    NFA(const NFA & other, NFAArena & arena) : NFA(arena) {
        append(other);
        start = other.start;
        accept = other.accept;
    }
    NFA(const NFA &) = delete;
    NFA & operator=(const NFA &) = delete;
    NFA(NFA &&) = default;
    NFA & operator=(NFA &&) = default;
    unsigned addState() {
        out.emplace_back(ArenaAllocator<Edge>(out.get_allocator()));
        return static_cast<unsigned>(out.size() - 1);
    }
    void addEdge(unsigned from, unsigned to, Kind k, const UCD::UnicodeSet * chars = nullptr, Place place = Place::Any) {
        out[from].push_back(Edge{to, k, place, chars});
    }
    // Append the states of another automaton, returning the offset of its states.
    unsigned append(const NFA & other) {
        const unsigned offset = static_cast<unsigned>(out.size());
        out.reserve(out.size() + other.out.size());
        for (const auto & edges : other.out) {
            addState();
            EdgeList & copy = out.back();
            copy.reserve(edges.size());
            for (const Edge & e : edges) {
                copy.push_back(Edge{e.to + offset, e.kind, e.place, e.chars});
            }
        }
        return offset;
    }
};

NFA concat(const NFA & a, const NFA & b, NFAArena & arena) {
    NFA n(arena);
    n.append(a);
    const unsigned offset = n.append(b);
    n.start = a.start;
    n.addEdge(a.accept, b.start + offset, NFA::Kind::Epsilon);
    n.accept = b.accept + offset;
    return n;
}

NFA reverse(const NFA & a, NFAArena & arena) {
    NFA n(arena);
    n.out.reserve(a.out.size());
    for (size_t i = 0; i < a.out.size(); i++) n.addState();
    for (unsigned q = 0; q < a.out.size(); q++) {
        for (const NFA::Edge & e : a.out[q]) {
            n.addEdge(e.to, q, e.kind, e.chars, e.place);
        }
    }
    n.start = a.accept;
    n.accept = a.start;
    return n;
}

// Is there a text that begins with a match of each automaton?  (The states of
// the search are allocated in the scratch arena.)
bool compatible(const NFA & a, const NFA & b, NFAArena & scratch) {
    using State = std::tuple<unsigned, unsigned, bool>;  // (a state, b state, at end of text)
    std::set<State, std::less<State>, ArenaAllocator<State>> visited{std::less<State>(), ArenaAllocator<State>(scratch)};
    std::vector<State, ArenaAllocator<State>> pending{ArenaAllocator<State>(scratch)};
    pending.push_back(State{a.start, b.start, false});
    auto visit = [&](State s) {
        if (visited.insert(s).second) pending.push_back(s);
    };
    while (!pending.empty()) {
        const State s = pending.back();
        pending.pop_back();
        const unsigned qa = std::get<0>(s);
        const unsigned qb = std::get<1>(s);
        const bool ended = std::get<2>(s);
        const bool acceptA = qa == a.accept;
        const bool acceptB = qb == b.accept;
        if (acceptA && acceptB) return true;
        for (const NFA::Edge & e : a.out[qa]) {
            if (e.kind == NFA::Kind::Epsilon) visit(State{e.to, qb, ended});
            else if (e.kind == NFA::Kind::Boundary) visit(State{e.to, qb, true});
        }
        for (const NFA::Edge & e : b.out[qb]) {
            if (e.kind == NFA::Kind::Epsilon) visit(State{qa, e.to, ended});
            else if (e.kind == NFA::Kind::Boundary) visit(State{qa, e.to, true});
        }
        if (ended) continue;
        // A character matched by both; a completed match accepts any character.
        if (acceptA) {
            for (const NFA::Edge & e : b.out[qb]) {
                if (e.kind == NFA::Kind::Chars && !e.chars->empty()) visit(State{qa, e.to, false});
            }
        } else if (acceptB) {
            for (const NFA::Edge & e : a.out[qa]) {
                if (e.kind == NFA::Kind::Chars && !e.chars->empty()) visit(State{e.to, qb, false});
            }
        } else {
            for (const NFA::Edge & ea : a.out[qa]) {
                if (ea.kind != NFA::Kind::Chars) continue;
                for (const NFA::Edge & eb : b.out[qb]) {
                    const bool apart = (ea.place == Place::Within && eb.place == Place::Outside)
                                       || (ea.place == Place::Outside && eb.place == Place::Within);
                    if (eb.kind == NFA::Kind::Chars && !apart && ea.chars->intersects(*eb.chars)) {
                        visit(State{ea.to, eb.to, false});
                    }
                }
            }
        }
    }
    return false;
}

// Which side of a position a pattern is matched on: the text before the
// position, where ^ and [$] match at the start of the text, or the text
// after it, where $ and [$] match at the end of the text.
enum class Side {Before, After};

class NFABuilder {
public:
    NFABuilder(CharSetAnalysis & sets, NFAArena & arena, std::deque<UCD::UnicodeSet> & store)
    : mSets(sets), mArena(arena), mStore(store) {}
    // An automaton for the pattern in the forward direction (nullptr: empty);
    // with key, of a text to replace (its edges within a run).
    NFA build(const RE * re, Side side, bool key = false) {
        mKey = key;
        NFA n(mArena);
        n.start = n.addState();
        n.accept = n.addState();
        if (re) {
            build(n, re, n.start, n.accept, side);
        } else {
            n.addEdge(n.start, n.accept, NFA::Kind::Epsilon);
        }
        return n;
    }
private:
    void build(NFA & n, const RE * re, unsigned from, unsigned to, Side side);
    void anyString(NFA & n, unsigned from, unsigned to) {
        n.addEdge(from, to, NFA::Kind::Epsilon);
        n.addEdge(to, to, NFA::Kind::Chars, &AllCodepoints);
    }
    CharSetAnalysis & mSets;
    NFAArena & mArena;                      // (the automata)
    std::deque<UCD::UnicodeSet> & mStore;   // (the sets of their edges)
    bool mKey = false;
};

// Large bounded repetitions are treated as unbounded.
constexpr int MaxExpandedRepetitions = 16;

void NFABuilder::build(NFA & n, const RE * re, unsigned from, unsigned to, Side side) {
    if (CharSetAnalysis::isSetExpression(re)) {
        UCD::UnicodeSet chars = mSets.setOf(re);
        const Place place = mKey ? Place::Within : marksFilterRunOutside(chars) ? Place::Outside : Place::Any;
        //  (The mark, not a character of the text, as the edge records it.)
        if (place == Place::Outside) chars = chars - UCD::UnicodeSet(FilterRunOutsideMark);
        mStore.push_back(std::move(chars));
        n.addEdge(from, to, NFA::Kind::Chars, &mStore.back(), place);
    } else if (isa<Start>(re)) {
        // The start of the text, which cannot follow a position.
        if (side == Side::Before) n.addEdge(from, to, NFA::Kind::Boundary);
    } else if (isa<End>(re)) {
        // The end of the text, which cannot precede a position.
        if (side == Side::After) n.addEdge(from, to, NFA::Kind::Boundary);
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        unsigned cur = from;
        for (size_t i = 0; i < seq->size(); i++) {
            const unsigned next = (i + 1 == seq->size()) ? to : n.addState();
            build(n, (*seq)[i], cur, next, side);
            cur = next;
        }
        if (seq->empty()) n.addEdge(from, to, NFA::Kind::Epsilon);
    } else if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * a : *alt) build(n, a, from, to, side);
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        const int lb = rep->getLB();
        int ub = rep->getUB();
        if (ub != Rep::UNBOUNDED_REP && ub - lb > MaxExpandedRepetitions) ub = Rep::UNBOUNDED_REP;
        unsigned cur = from;
        for (int i = 0; i < lb; i++) {
            const unsigned next = n.addState();
            build(n, rep->getRE(), cur, next, side);
            cur = next;
        }
        if (ub == Rep::UNBOUNDED_REP) {
            const unsigned loop = n.addState();
            n.addEdge(cur, loop, NFA::Kind::Epsilon);
            build(n, rep->getRE(), loop, loop, side);
            n.addEdge(loop, to, NFA::Kind::Epsilon);
        } else {
            for (int i = lb; i < ub; i++) {
                const unsigned next = n.addState();
                build(n, rep->getRE(), cur, next, side);
                n.addEdge(cur, next, NFA::Kind::Epsilon);
                cur = next;
            }
            n.addEdge(cur, to, NFA::Kind::Epsilon);
        }
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        build(n, c->getCapturedRE(), from, to, side);
    } else if (const Name * nm = dyn_cast<Name>(re)) {
        if (nm->getDefinition() && !isFunctionCall(nm)) {
            build(n, nm->getDefinition(), from, to, side);
        } else {
            anyString(n, from, to);
        }
    } else {
        // References and anything else: any string.
        anyString(n, from, to);
    }
}

} // end anonymous namespace

struct RuleOverlapAnalysis::Impl {
    CharSetAnalysis sets;
    //  (The arenas and sets are declared before the automata, which are
    //  destroyed first.)
    NFAArena arena;                         // the automata of the rules
    NFAArena scratch;                       // those of a test (ScratchScope)
    std::deque<UCD::UnicodeSet> edgeSets;   // the sets of their edges
    NFABuilder builder{sets, arena, edgeSets};
    struct RuleAutomata {
        NFA before;     // the reversed before context
        NFA after;      // the text to replace followed by the after context
        NFA key;        // the text to replace
        NFA afterContext;
        NFA beforeContext;  // the before context, not reversed
    };
    std::map<const ConversionRule *, RuleAutomata> automata;

    const RuleAutomata & get(const ConversionRule * r) {
        auto f = automata.find(r);
        if (f != automata.end()) return f->second;
        const RuleSide * src = r->getLeftSide();
        RE * before = src->getBeforeContext();
        RE * text = src->getText();
        // ^ at the start of the text to replace (^ x → y) is a before context.
        if (before == nullptr) {
            if (isa<Start>(text)) {
                before = text;
                text = makeSeq();
            } else if (const Seq * seq = dyn_cast<Seq>(text)) {
                if (!seq->empty() && isa<Start>(seq->front())) {
                    before = seq->front();
                    text = makeSeq(seq->begin() + 1, seq->end());
                }
            }
        }
        NFA beforeContext = builder.build(before, Side::Before);
        NFA reversed = reverse(beforeContext, arena);
        NFA key = builder.build(text, Side::After, true);
        NFA afterContext = builder.build(src->getAfterContext(), Side::After);
        NFA after = concat(key, afterContext, arena);
        RuleAutomata a{std::move(reversed), std::move(after), std::move(key), std::move(afterContext), std::move(beforeContext)};
        return automata.emplace(r, std::move(a)).first->second;
    }
};

//  The states reached from the states of from by edges other than characters
//  (epsilon edges and text boundaries).
static std::set<unsigned> closure(const NFA & n, std::vector<unsigned> from) {
    std::set<unsigned> reached(from.begin(), from.end());
    while (!from.empty()) {
        const unsigned q = from.back();
        from.pop_back();
        for (const NFA::Edge & e : n.out[q]) {
            if ((e.kind != NFA::Kind::Chars) && reached.insert(e.to).second) from.push_back(e.to);
        }
    }
    return reached;
}

//  (compatible(a, b) requires an accepting state of a or b reached without
//  characters, or a first character step of both, from the closures of their
//  starts.)
RuleOverlapAnalysis::Leading RuleOverlapAnalysis::leading(const ConversionRule * r) {
    const NFA & after = mImpl->get(r).after;
    Leading l;
    for (const unsigned q : closure(after, {after.start})) {
        if (q == after.accept) l.mayBeEmpty = true;
        for (const NFA::Edge & e : after.out[q]) {
            if (e.kind == NFA::Kind::Chars) l.chars = l.chars + *e.chars;
        }
    }
    return l;
}

//  (mayMatchWithin(s, r) requires the text after the position, a nonempty
//  path of the key of r from the target of a character edge, to be
//  compatible with the text and after context of s.)
UCD::UnicodeSet RuleOverlapAnalysis::within(const ConversionRule * r) {
    const NFA & key = mImpl->get(r).key;
    std::vector<unsigned> targets;
    for (unsigned q = 0; q < key.out.size(); q++) {
        for (const NFA::Edge & e : key.out[q]) {
            if ((e.kind == NFA::Kind::Chars) && !e.chars->empty()) targets.push_back(e.to);
        }
    }
    UCD::UnicodeSet chars;
    for (const unsigned q : closure(key, targets)) {
        for (const NFA::Edge & e : key.out[q]) {
            if (e.kind == NFA::Kind::Chars) chars = chars + *e.chars;
        }
    }
    return chars;
}

RuleOverlapAnalysis::RuleOverlapAnalysis() : mImpl(new Impl()) {}

RuleOverlapAnalysis::~RuleOverlapAnalysis() = default;

bool RuleOverlapAnalysis::mayOverlap(const ConversionRule * r1, const ConversionRule * r2) {
    const auto & a1 = mImpl->get(r1);
    const auto & a2 = mImpl->get(r2);
    NFAArena & scratch = mImpl->scratch;
    ScratchScope scope{scratch};
    return compatible(a1.after, a2.after, scratch) && compatible(a1.before, a2.before, scratch);
}

bool RuleOverlapAnalysis::mayMatchWithin(const ConversionRule * s, const ConversionRule * r) {
    const auto & as = mImpl->get(s);
    const auto & ar = mImpl->get(r);
    const NFA & key = ar.key;
    NFAArena & scratch = mImpl->scratch;
    // A position within a match of the text to replace of r follows a
    // character edge e of its automaton and precedes at least one character.
    // The text before the position ends with a match of the before context
    // followed by a path of the key ending with e; the text after it begins
    // with a nonempty path of the key from the target of e, followed by the
    // after context.
    for (unsigned q = 0; q < key.out.size(); q++) {
        for (const NFA::Edge & e : key.out[q]) {
            if (e.kind != NFA::Kind::Chars || e.chars->empty()) continue;
            //  (The automata of this edge are released at the end of the
            //  iteration.)
            ScratchScope scope{scratch};
            // The prefix: the key with its accepting state replaced by one
            // reached only by e.
            NFA prefix(key, scratch);
            const unsigned end = prefix.addState();
            prefix.addEdge(q, end, NFA::Kind::Chars, e.chars, e.place);
            prefix.accept = end;
            const NFA behind = reverse(concat(ar.beforeContext, prefix, scratch), scratch);
            if (!compatible(as.before, behind, scratch)) continue;
            // The suffix: paths of the key from e.to with at least one
            // character, using two copies of the states (before and after
            // a character has been matched).
            NFA suffix(scratch);
            const unsigned states = static_cast<unsigned>(key.out.size());
            for (unsigned i = 0; i < 2 * states; i++) suffix.addState();
            for (unsigned p = 0; p < states; p++) {
                for (const NFA::Edge & k : key.out[p]) {
                    if (k.kind == NFA::Kind::Chars) {
                        suffix.addEdge(p, k.to + states, k.kind, k.chars, k.place);
                        suffix.addEdge(p + states, k.to + states, k.kind, k.chars, k.place);
                    } else {
                        suffix.addEdge(p, k.to, k.kind, k.chars, k.place);
                        suffix.addEdge(p + states, k.to + states, k.kind, k.chars, k.place);
                    }
                }
            }
            suffix.start = e.to;
            suffix.accept = key.accept + states;
            const NFA ahead = concat(suffix, ar.afterContext, scratch);
            if (compatible(as.after, ahead, scratch)) return true;
        }
    }
    return false;
}

std::vector<RuleOverlap> findRuleOverlaps(const std::vector<Rule *> & rules) {
    std::vector<RuleOverlap> overlaps;
    RuleOverlapAnalysis analysis;
    //  Each group (the rules between transform rules), its pairs of an earlier
    //  and a later rule.  Two rules may overlap only if their leading
    //  characters meet (RuleOverlapAnalysis::Leading: compatible requires a
    //  first character of both, or a match without characters of either):
    //  the earlier rules are found by an index of their leading characters,
    //  not by testing every pair.  (Hans-Hant's groups have over a thousand
    //  rules, nearly all beginning with characters of their own.)
    auto group = [&](size_t start, size_t end) {
        std::vector<size_t> forward;
        for (size_t i = start; i < end; i++) {
            const ConversionRule * r = dyn_cast<ConversionRule>(rules[i]);
            if (r && appliesForward(r->getDirection())) forward.push_back(i);
        }
        std::vector<RuleOverlapAnalysis::Leading> leading;
        SetIndex index;
        for (size_t i : forward) {
            leading.push_back(analysis.leading(cast<ConversionRule>(rules[i])));
            index.add(leading.back().chars, leading.back().mayBeEmpty);
        }
        index.build();
        for (size_t k = 0; k < forward.size(); k++) {
            const ConversionRule * later = cast<ConversionRule>(rules[forward[k]]);
            //  (The items meeting it, in order: the earlier ones first.)
            for (size_t m : index.meeting(leading[k].chars, leading[k].mayBeEmpty)) {
                if (m >= k) break;
                const ConversionRule * earlier = cast<ConversionRule>(rules[forward[m]]);
                if (analysis.mayOverlap(earlier, later)) overlaps.push_back(RuleOverlap{forward[m], forward[k]});
            }
        }
    };
    size_t groupStart = 0;
    for (size_t i = 0; i < rules.size(); i++) {
        if (isa<TransformRule>(rules[i])) {
            group(groupStart, i);
            groupStart = i + 1;
        }
    }
    group(groupStart, rules.size());
    return overlaps;
}

}
