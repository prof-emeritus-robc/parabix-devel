/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 *
 *  Normalization interaction of the normalization steps of a transform (see
 *  AnalyzeNormalizationSteps in include/ldml/transform_rules.h).
 */

#include <ldml/transform_rules.h>
#include <ldml/transform_rules_printer.h>
#include <ldml/transform_rules_parser.h>
#include <ldml/transform_registry.h>
#include <ldml/transform_plan.h>
#include "charset_analysis.h"
#include <algorithm>
#include <cctype>
#include <fstream>
#include <map>
#include <set>
#include <sstream>
#include <llvm/Support/Casting.h>
#include <re/adt/adt.h>
#include <ucd/algo/normalization.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>

using namespace llvm;
using namespace re;
using UCD::UnicodeSet;
using UCD::codepoint_t;

namespace ldml {

namespace {

std::string lower(std::string s) {
    for (char & c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

//  The built-in transform a transform rule applies ("nfd", "lower", ...), or
//  "" if it is not one of the built-ins of interest here.
std::string builtIn(const TransformID & id) {
    const std::string source = lower(id.getSource());
    if (!source.empty() && source != "any") return "";
    const std::string target = lower(id.getTarget());
    static const char * const names[] = {"nfd", "nfc", "nfkd", "nfkc", "fcd", "fcc", "null", "remove",
                                         "lower", "upper", "title", "casefold", "hex", "name", "breakinternal"};
    for (const char * n : names) if (target == n) return target;
    if (target.compare(0, 4, "hex/") == 0) return "hex";
    return "";
}

//  A built-in that writes each character of its filter as a text of its own
//  (an escape or a name), so that a character and its NFD give texts that are
//  not canonically equivalent.
bool writesCharacters(const std::string & b) {
    return b == "hex" || b == "name";
}

bool isNormalization(const std::string & b) {
    return b == "nfd" || b == "nfc" || b == "nfkd" || b == "nfkc" || b == "fcd" || b == "fcc";
}

//  The canonical decompositions: for each character with one, the characters
//  of its NFD; and for each character, the characters with a decomposition
//  that contain it, other than as their first character.
struct Decompositions {
    std::map<codepoint_t, std::u32string> nfd;
    std::map<codepoint_t, std::vector<codepoint_t>> containedIn;    // (not as the first character)
    std::map<codepoint_t, std::vector<codepoint_t>> containing;     // (anywhere)
    std::map<std::u32string, std::vector<codepoint_t>> byNFD;
    UnicodeSet decomposable, nfdChanged, nfcChanged, nfcNever, marks;

    Decompositions() {
        auto * const nfdQC = cast<UCD::EnumeratedPropertyObject>(UCD::getPropertyObject(UCD::NFD_QC));
        auto * const nfcQC = cast<UCD::EnumeratedPropertyObject>(UCD::getPropertyObject(UCD::NFC_QC));
        auto * const ccc = cast<UCD::EnumeratedPropertyObject>(UCD::getPropertyObject(UCD::ccc));
        nfdChanged = nfdQC->GetCodepointSet(UCD::NFD_QC_ns::N);
        nfcNever = nfcQC->GetCodepointSet(UCD::NFC_QC_ns::N);
        nfcChanged = nfcNever + nfcQC->GetCodepointSet(UCD::NFC_QC_ns::M);
        for (unsigned v = 0; v < std::size(UCD::CCC_ns::enum_val); v++) {
            if (UCD::CCC_ns::enum_val[v] != 0) marks = marks + ccc->GetCodepointSet(v);
        }
        decomposable = nfdChanged;
        UCD::NFD_Engine engine(UCD::NFD);
        for (const auto & range : decomposable) {
            for (codepoint_t cp = range.first; cp <= range.second; cp++) {
                std::u32string d;
                engine.NFD_append1(d, cp);
                if (d == std::u32string(1, cp)) continue;
                for (size_t i = 0; i < d.size(); i++) {
                    auto & all = containing[d[i]];
                    if (all.empty() || all.back() != cp) all.push_back(cp);
                    if (i == 0) continue;
                    auto & v = containedIn[d[i]];
                    if (v.empty() || v.back() != cp) v.push_back(cp);
                }
                byNFD[d].push_back(cp);
                nfd.emplace(cp, std::move(d));
            }
        }
    }
    static const Decompositions & get() {
        static const Decompositions d;
        return d;
    }
};

//  The set of the code points of cps (in any order, with repetitions).  Sets
//  of many characters are built this way: inserting them one at a time costs
//  time in the number of the set's ranges for each.
UnicodeSet setOfCodepoints(std::vector<codepoint_t> & cps) {
    std::sort(cps.begin(), cps.end());
    cps.erase(std::unique(cps.begin(), cps.end()), cps.end());
    UnicodeSet result;
    for (size_t i = 0; i < cps.size(); ) {
        size_t j = i + 1;
        while (j < cps.size() && cps[j] == cps[j - 1] + 1) j++;
        result.insert_range(cps[i], cps[j - 1]);
        i = j;
    }
    return result;
}

//  The characters a set separates.
UnicodeSet separated(const UnicodeSet & s, const Decompositions & dc) {
    std::vector<codepoint_t> result;
    if (s.empty()) return UnicodeSet();
    if (s.count() == 1) {
        //  {a} separates a itself (if decomposable) and the characters whose
        //  NFD contains a.
        const codepoint_t a = (*s.begin()).first;
        if (dc.nfd.count(a)) result.push_back(a);
        const auto in = dc.containing.find(a);
        if (in != dc.containing.end()) result.insert(result.end(), in->second.begin(), in->second.end());
        return setOfCodepoints(result);
    }
    for (const auto & e : dc.nfd) {
        const bool in = s.contains(e.first);
        for (char32_t c : e.second) {
            if (s.contains(c) != in) {
                result.push_back(e.first);
                break;
            }
        }
    }
    return setOfCodepoints(result);
}

//  The characters with a decomposition that a set touches: those in the set
//  or with a character of their NFD in it (a superset of those it separates).
//  At several positions of a pattern, a set that contains a character and
//  every character of its NFD still matches differently: one position
//  against several.
UnicodeSet touched(const UnicodeSet & s, const Decompositions & dc) {
    std::vector<codepoint_t> result;
    if (s.empty()) return UnicodeSet();
    if (s.count() <= 1024) {
        //  The decomposable characters of s and those whose NFD contains one
        //  of its characters.
        for (const auto & range : s) {
            for (codepoint_t a = range.first; a <= range.second; a++) {
                if (dc.nfd.count(a)) result.push_back(a);
                const auto in = dc.containing.find(a);
                if (in != dc.containing.end()) result.insert(result.end(), in->second.begin(), in->second.end());
            }
        }
        return setOfCodepoints(result);
    }
    for (const auto & e : dc.nfd) {
        bool in = s.contains(e.first);
        for (size_t i = 0; !in && i < e.second.size(); i++) in = s.contains(e.second[i]);
        if (in) result.push_back(e.first);
    }
    return setOfCodepoints(result);
}

//  A set as an ordered key: its intervals (UnicodeSet's operator< is the
//  subset order, not a total order).
using Intervals = std::vector<std::pair<codepoint_t, codepoint_t>>;
Intervals intervals(const UnicodeSet & s) {
    Intervals v;
    for (const auto & range : s) v.emplace_back(range.first, range.second);
    return v;
}

//  A set of the consumers: its printed form and its characters (sets printed
//  alike may differ, as variables of different transforms).
using SetKey = std::pair<std::string, Intervals>;

enum class Ending {Continues, Normalization, Stopped};

//  How the consumers use a set: in a context, and at several positions (see
//  NormalizationSetCheck::severalPositions).
struct SetUse {
    bool context = false;
    bool severalPositions = false;
    void add(const SetUse & u) {
        context = context || u.context;
        severalPositions = severalPositions || u.severalPositions;
    }
};

//  A pattern that is a single set (through the variables naming it), matched
//  at one position.
bool isSingleSet(const RE * re) {
    while (const Name * n = dyn_cast_or_null<Name>(re)) {
        if (CharSetAnalysis::isSet(n)) return true;
        if (isFunctionCall(n) || n->getDefinition() == nullptr) return false;
        re = n->getDefinition();
    }
    return re != nullptr && CharSetAnalysis::isSet(re);
}

//  The consumers found in a list of rules (from a position), with the
//  transforms they invoke.
struct ConsumerSummary {
    unsigned groups = 0;
    unsigned rules = 0;
    std::vector<std::string> filteredTransforms;
    std::vector<std::string> invoked;
    std::string stoppedAt;
    Ending ending = Ending::Continues;
    std::map<SetKey, SetUse> sets;

    void merge(const ConsumerSummary & s) {
        groups += s.groups;
        rules += s.rules;
        filteredTransforms.insert(filteredTransforms.end(), s.filteredTransforms.begin(), s.filteredTransforms.end());
        invoked.insert(invoked.end(), s.invoked.begin(), s.invoked.end());
        for (const auto & e : s.sets) sets[e.first].add(e.second);
    }
};

}

struct NormalizationStepAnalyzer::Impl {
    explicit Impl(const TransformRegistry * registry) : registry(registry) {}
    const TransformRegistry * const registry;
    CharSetAnalysis charSets;
    std::map<const TransformEntry *, ConsumerSummary> invokedCache;
    std::set<const TransformEntry *> active;
    std::map<Intervals, UnicodeSet> separatedCache, touchedCache;

    const UnicodeSet & separatedBy(const UnicodeSet & s) {
        Intervals key = intervals(s);
        auto i = separatedCache.find(key);
        if (i == separatedCache.end()) i = separatedCache.emplace(std::move(key), separated(s, Decompositions::get())).first;
        return i->second;
    }
    const UnicodeSet & touchedBy(const UnicodeSet & s) {
        Intervals key = intervals(s);
        auto i = touchedCache.find(key);
        if (i == touchedCache.end()) i = touchedCache.emplace(std::move(key), touched(s, Decompositions::get())).first;
        return i->second;
    }

    void addSet(ConsumerSummary & s, const RE * re, bool context, bool severalPositions) {
        addSet(s, printUnicodeSet(re), charSets.setOf(re, true), context, severalPositions);
    }
    void addSet(ConsumerSummary & s, const std::string & printed, const UnicodeSet & set, bool context, bool severalPositions) {
        SetUse u;
        u.context = context;
        u.severalPositions = severalPositions;
        s.sets[SetKey(printed, intervals(set))].add(u);
    }
    //  A context: a single set is matched at the one position next to the
    //  text; the sets of any other context, at several.
    void collectContext(ConsumerSummary & s, const RE * re) {
        if (isSingleSet(re)) addSet(s, re, true, false);
        else collect(s, re, true);
    }
    //  The sets of a pattern, matched at several positions.
    void collect(ConsumerSummary & s, const RE * re, bool context) {
        if (re == nullptr) return;
        if (isa<Start>(re) || isa<End>(re) || isTextBoundary(re)) return;
        if (const Name * n = dyn_cast<Name>(re)) {
            if (isFunctionCall(n) || n->getDefinition() == nullptr) return;
            if (!CharSetAnalysis::isSet(n)) {
                collect(s, n->getDefinition(), context);
                return;
            }
        }
        if (CharSetAnalysis::isSet(re)) {
            addSet(s, re, context, true);
            return;
        }
        if (const Seq * seq = dyn_cast<Seq>(re)) {
            for (const RE * item : *seq) collect(s, item, context);
        } else if (const Alt * alt = dyn_cast<Alt>(re)) {
            for (const RE * item : *alt) collect(s, item, context);
        } else if (const Rep * rep = dyn_cast<Rep>(re)) {
            collect(s, rep->getRE(), context);
        } else if (const Capture * c = dyn_cast<Capture>(re)) {
            collect(s, c->getCapturedRE(), context);
        } else if (const Assertion * a = dyn_cast<Assertion>(re)) {
            collect(s, a->getAsserted(), context);
        }
    }

    //  The consumers among rules[from...].
    void walk(const std::vector<Rule *> & rules, size_t from, ConsumerSummary & s) {
        bool inGroup = false;
        for (size_t j = from; j < rules.size(); j++) {
            const Rule * const rule = rules[j];
            if (const ConversionRule * c = dyn_cast<ConversionRule>(rule)) {
                if (!inGroup) s.groups++;
                inGroup = true;
                s.rules++;
                const RuleSide * const side = c->getSourceSide(Direction::Forward);
                collectContext(s, side->getBeforeContext());
                collect(s, side->getText(), false);
                collectContext(s, side->getAfterContext());
                continue;
            }
            const TransformRule * const u = dyn_cast<TransformRule>(rule);
            if (u == nullptr) continue;     // (variable definitions, the filter rule)
            inGroup = false;
            if (!u->hasForward()) continue;
            const std::string ub = builtIn(u->getForwardID());
            if (isNormalization(ub)) {
                s.ending = Ending::Normalization;
                return;
            }
            if (!ub.empty()) {
                //  A filtered built-in applies to the characters of its filter,
                //  one at a time (the filter separates them), except that Hex
                //  and Name write a character and its NFD differently (they
                //  touch them), filtered or not.
                const RE * const filter = u->getForwardFilter();
                if (filter) {
                    s.filteredTransforms.push_back(printRule(u));
                    addSet(s, filter, false, writesCharacters(ub));
                } else if (writesCharacters(ub)) {
                    s.filteredTransforms.push_back(printRule(u));
                    UnicodeSet all;
                    all.insert_range(0, 0x10FFFF);
                    addSet(s, "[\\u0000-\\U0010FFFF]", all, false, true);
                }
                continue;
            }
            const TransformEntry * const entry = registry ? registry->lookup(u->getForwardID().getText()) : nullptr;
            const ConsumerSummary * const inv = entry && !entry->isBuiltIn() ? invoked(entry) : nullptr;
            if (inv == nullptr) {
                s.stoppedAt = printRule(u);
                s.ending = Ending::Stopped;
                return;
            }
            s.invoked.push_back(entry->canonicalName);
            s.merge(*inv);
            if (inv->ending != Ending::Continues) {
                s.stoppedAt = inv->stoppedAt;
                s.ending = inv->ending;
                return;
            }
        }
    }

    //  The consumers of an invoked transform (memoized); nullptr if its rules
    //  cannot be read or it is being analyzed (invoked within itself).
    const ConsumerSummary * invoked(const TransformEntry * entry) {
        const auto c = invokedCache.find(entry);
        if (c != invokedCache.end()) return &c->second;
        if (active.count(entry)) return nullptr;
        std::vector<Rule *> rules;
        try {
            std::ifstream in(entry->file, std::ios::binary);
            std::ostringstream text;
            text << in.rdbuf();
            const std::vector<Rule *> parsed = parseTransformRules(extractTRules(text.str()));
            rules = entry->direction == TransformDirection::Forward ? ExtractForwardRules(parsed)
                                                                    : ExtractReverseBackwardRules(parsed);
        } catch (const std::exception &) {
            return nullptr;
        }
        active.insert(entry);
        ConsumerSummary s;
        walk(rules, 0, s);
        active.erase(entry);
        return &invokedCache.emplace(entry, std::move(s)).first->second;
    }
};

NormalizationStepAnalyzer::NormalizationStepAnalyzer(const TransformRegistry * registry)
: mImpl(std::make_unique<Impl>(registry)) {}

NormalizationStepAnalyzer::~NormalizationStepAnalyzer() = default;

std::vector<NormalizationInteraction> AnalyzeNormalizationSteps(const std::vector<Rule *> & forwardRules,
                                                                const TransformRegistry * registry) {
    return NormalizationStepAnalyzer(registry).Analyze(forwardRules);
}

std::vector<NormalizationInteraction> NormalizationStepAnalyzer::Analyze(const std::vector<Rule *> & forwardRules) {
    const Decompositions & dc = Decompositions::get();
    std::vector<NormalizationInteraction> results;
    for (size_t k = 0; k < forwardRules.size(); k++) {
        const TransformRule * const t = dyn_cast<TransformRule>(forwardRules[k]);
        if (t == nullptr || !t->hasForward()) continue;
        const std::string b = builtIn(t->getForwardID());
        if (b != "nfd" && b != "nfc") continue;
        NormalizationInteraction r;
        r.step = t;
        r.form = b == "nfd" ? "NFD" : "NFC";
        ConsumerSummary s;
        mImpl->walk(forwardRules, k + 1, s);
        r.groups = s.groups;
        r.rules = s.rules;
        r.filteredTransforms = std::move(s.filteredTransforms);
        r.invoked = std::move(s.invoked);
        r.stoppedAt = std::move(s.stoppedAt);
        r.endsAtNormalization = s.ending == Ending::Normalization;
        r.noConsumers = r.rules == 0 && r.filteredTransforms.empty() && r.stoppedAt.empty() && r.invoked.empty();
        const UnicodeSet & changed = r.form == "NFD" ? dc.nfdChanged : dc.nfcChanged;
        const UnicodeSet & never = r.form == "NFD" ? dc.nfdChanged : dc.nfcNever;
        UnicodeSet affectedAll;
        for (const auto & f : s.sets) {
            UnicodeSet set;
            for (const auto & range : f.first.second) set.insert_range(range.first, range.second);
            NormalizationSetCheck check;
            check.set = f.first.first;
            check.context = f.second.context;
            check.severalPositions = f.second.severalPositions;
            check.affected = check.severalPositions ? mImpl->touchedBy(set) : mImpl->separatedBy(set);
            affectedAll = affectedAll + check.affected;
            if (set.count() <= 64) r.unreachable = r.unreachable + (set & never);
            //  Marks in a different order: a set at one position sees another
            //  mark if it has some marks but not all; at several positions, the
            //  marks it matches are in another order if it has any.
            const UnicodeSet m = set & dc.marks;
            if (!m.empty() && (check.severalPositions || !(m == dc.marks))) r.markOrderSensitive = true;
            r.sets.push_back(std::move(check));
        }
        if (r.form == "NFD") {
            r.D = affectedAll & changed;
        } else {
            std::vector<codepoint_t> d;
            std::set<codepoint_t> marksDone;    // (each mark's characters once)
            for (const auto & range : affectedAll) {
                for (codepoint_t x = range.first; x <= range.second; x++) {
                    d.push_back(x);
                    const std::u32string & nx = dc.nfd.at(x);
                    const auto same = dc.byNFD.find(nx);
                    if (same != dc.byNFD.end()) d.insert(d.end(), same->second.begin(), same->second.end());
                    for (size_t i = 1; i < nx.size(); i++) {
                        if (!marksDone.insert(nx[i]).second) continue;
                        d.push_back(nx[i]);    // (a mark composing into x)
                        const auto in = dc.containedIn.find(nx[i]);
                        if (in != dc.containedIn.end()) d.insert(d.end(), in->second.begin(), in->second.end());
                    }
                }
            }
            r.D = setOfCodepoints(d) & changed;
        }
        //  The scope: the characters the step normalizes and its consumers see
        //  (the global filter, and the step's filter).
        r.scope = AllCodepoints;
        for (const Rule * f : forwardRules) {
            if (const FilterRule * g = dyn_cast<FilterRule>(f)) r.scope = r.scope & mImpl->charSets.setOf(g->getFilterSet(), true);
        }
        if (t->getForwardFilter()) r.scope = r.scope & mImpl->charSets.setOf(t->getForwardFilter(), true);
        r.D = r.D & r.scope;
        results.push_back(std::move(r));
    }
    return results;
}

namespace {

//  Whether a set expression may match the text boundary.
bool hasBoundary(const RE * re) {
    if (re == nullptr) return false;
    if (isBoundary(re)) return true;
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * item : *alt) if (hasBoundary(item)) return true;
        return false;
    }
    if (const Name * n = dyn_cast<Name>(re)) return !isFunctionCall(n) && hasBoundary(n->getDefinition());
    if (const Diff * d = dyn_cast<Diff>(re)) return hasBoundary(d->getLH());
    if (const Intersect * i = dyn_cast<Intersect>(re)) return hasBoundary(i->getLH()) && hasBoundary(i->getRH());
    return false;
}

//  Whether a pattern may match without the characters of dead.
bool canMatch(const RE * re, const UnicodeSet & dead, CharSetAnalysis & sets) {
    if (re == nullptr || isBoundary(re)) return true;
    if (CharSetAnalysis::isSet(re)) {
        if (hasBoundary(re)) return true;
        const UnicodeSet s = sets.setOf(re, true);
        return s.empty() || !(s - dead).empty();    // (an empty set is not this analysis's to judge)
    }
    if (const Name * n = dyn_cast<Name>(re)) {
        if (isFunctionCall(n) || n->getDefinition() == nullptr) return true;
        return canMatch(n->getDefinition(), dead, sets);
    }
    if (const Seq * seq = dyn_cast<Seq>(re)) {
        for (const RE * item : *seq) if (!canMatch(item, dead, sets)) return false;
        return true;
    }
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * item : *alt) if (canMatch(item, dead, sets)) return true;
        return alt->empty();
    }
    if (const Rep * rep = dyn_cast<Rep>(re)) return rep->getLB() == 0 || canMatch(rep->getRE(), dead, sets);
    if (const Capture * c = dyn_cast<Capture>(re)) return canMatch(c->getCapturedRE(), dead, sets);
    return true;    // (references, assertions)
}

bool hasFunctionCall(const RE * re) {
    if (re == nullptr) return false;
    if (const Name * n = dyn_cast<Name>(re)) return isFunctionCall(n) || hasFunctionCall(n->getDefinition());
    if (const Seq * seq = dyn_cast<Seq>(re)) {
        for (const RE * item : *seq) if (hasFunctionCall(item)) return true;
        return false;
    }
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        for (const RE * item : *alt) if (hasFunctionCall(item)) return true;
        return false;
    }
    if (const Rep * rep = dyn_cast<Rep>(re)) return hasFunctionCall(rep->getRE());
    if (const Capture * c = dyn_cast<Capture>(re)) return hasFunctionCall(c->getCapturedRE());
    return false;
}

//  The characters a conversion rule may write (not those it copies).
UnicodeSet written(const ConversionRule * rule) {
    const RuleSide * const result = rule->getResultSide(Direction::Forward);
    RE * const out = result ? result->getText() : nullptr;
    if (out == nullptr) return UnicodeSet();
    if (hasFunctionCall(out)) return AllCodepoints;
    return patternCharacters(out);
}

}

std::vector<Rule *> RemoveUnreachableRules(const std::vector<Rule *> & forwardRules, std::vector<UnreachableRule> * removed) {
    const Decompositions & dc = Decompositions::get();
    CharSetAnalysis sets;
    std::set<const Rule *> unreachable;
    for (size_t k = 0; k < forwardRules.size(); k++) {
        const TransformRule * const t = dyn_cast<TransformRule>(forwardRules[k]);
        if (t == nullptr || !t->hasForward()) continue;
        const std::string b = builtIn(t->getForwardID());
        if (b != "nfd" && b != "nfc") continue;
        UnicodeSet never = b == "nfd" ? dc.nfdChanged : dc.nfcNever;
        if (t->getForwardFilter()) never = never & sets.setOf(t->getForwardFilter(), true);
        //  The groups up to the next transform rule other than Null.
        size_t j = k + 1;
        while (j < forwardRules.size()) {
            size_t end = j;
            UnicodeSet writes;
            for (; end < forwardRules.size(); end++) {
                const Rule * const r = forwardRules[end];
                if (isa<TransformRule>(r)) break;
                if (const ConversionRule * c = dyn_cast<ConversionRule>(r)) {
                    if (appliesInDirection(c, Direction::Forward)) writes = writes + written(c);
                }
            }
            never = never - writes;
            for (size_t i = j; i < end; i++) {
                const ConversionRule * const c = dyn_cast<ConversionRule>(forwardRules[i]);
                if (c == nullptr || !appliesInDirection(c, Direction::Forward) || unreachable.count(c)) continue;
                const RuleSide * const side = c->getSourceSide(Direction::Forward);
                if (canMatch(side->getText(), never, sets) && canMatch(side->getBeforeContext(), never, sets)
                        && canMatch(side->getAfterContext(), never, sets)) continue;
                unreachable.insert(c);
                if (removed) {
                    UnreachableRule u;
                    u.rule = c;
                    u.step = t;
                    u.never = never;
                    removed->push_back(u);
                }
            }
            if (end == forwardRules.size()) break;
            const TransformRule * const next = cast<TransformRule>(forwardRules[end]);
            if (!next->hasForward() || builtIn(next->getForwardID()) != "null" || next->getForwardFilter()) break;
            j = end + 1;
        }
    }
    if (unreachable.empty()) return forwardRules;
    std::vector<Rule *> result;
    for (Rule * r : forwardRules) if (!unreachable.count(r)) result.push_back(r);
    return result;
}

}
