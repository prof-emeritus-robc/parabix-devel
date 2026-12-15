#include <re/analysis/permute_overlap.h>
#include <re/adt/adt.h>
#include <re/printer/re_printer.h>
#include <llvm/Support/raw_ostream.h>
#include <set>
#include <vector>

namespace re {

namespace {

// Permutation elements are restricted to fixed strings: resolves r to the
// single, fixed sequence of codepoints it matches, or returns false if r
// can match more than one string (a character class of more than one
// codepoint, an alternation, Any, ...) or isn't resolvable at all
// (an Assertion, a Reference, a nested Permute/Interleavable, an
// unresolved Name, an unbounded or variable Rep, ...).
bool resolveFixedString(const RE * r, std::vector<char32_t> & out) {
    if (const Seq * seq = llvm::dyn_cast<Seq>(r)) {
        for (const RE * e : *seq) {
            if (!resolveFixedString(e, out)) return false;
        }
        return true;
    } else if (const String * s = llvm::dyn_cast<String>(r)) {
        for (const char32_t c : *s) out.push_back(c);
        return true;
    } else if (const CC * cc = llvm::dyn_cast<CC>(r)) {
        if (cc->count() != 1) return false;
        out.push_back(cc->at(0));
        return true;
    } else if (const Rep * rep = llvm::dyn_cast<Rep>(r)) {
        if ((rep->getLB() < 0) || (rep->getLB() != rep->getUB())) return false;
        std::vector<char32_t> one;
        if (!resolveFixedString(rep->getRE(), one)) return false;
        for (int i = 0; i < rep->getLB(); i++) {
            out.insert(out.end(), one.begin(), one.end());
        }
        return true;
    } else if (const Alt * alt = llvm::dyn_cast<Alt>(r)) {
        if (alt->size() == 1) return resolveFixedString(alt->front(), out);
        return false;
    } else if (const Name * n = llvm::dyn_cast<Name>(r)) {
        return n->getDefinition() && resolveFixedString(n->getDefinition(), out);
    } else if (const Capture * c = llvm::dyn_cast<Capture>(r)) {
        return resolveFixedString(c->getCapturedRE(), out);
    } else if (const Group * g = llvm::dyn_cast<Group>(r)) {
        return resolveFixedString(g->getRE(), out);
    }
    return false;
}

// Does pattern occur as a contiguous subsequence of text, at any offset?
bool containsInfix(const std::vector<char32_t> & text, const std::vector<char32_t> & pattern) {
    if (pattern.size() > text.size()) return false;
    const auto last = text.size() - pattern.size();
    for (size_t off = 0; off <= last; off++) {
        bool match = true;
        for (size_t i = 0; i < pattern.size(); i++) {
            if (text[off + i] != pattern[i]) { match = false; break; }
        }
        if (match) return true;
    }
    return false;
}

constexpr size_t PERMUTE_OVERLAP_SEARCH_CAP = 20000;

// Can elems[target]'s string occur (as a whole, or as a substring) within
// some concatenation of up to elems.size() picks (with repetition) of the
// *other* elements?  Implements "Round 2" of the overlap search: the
// bounded Sardinas-Patterson-style concatenation closure described in the
// design (expand_permutes.cpp's compiled (t1|...|tk){k} can pick any of
// the k elements, with repetition, k times).
bool overlapsSomeConcatenationOfOthers(const std::vector<std::vector<char32_t>> & strings,
                                        size_t target) {
    const std::vector<char32_t> & pattern = strings[target];
    if (pattern.empty()) return true; // a degenerate empty element is always "found"
    std::vector<std::vector<char32_t>> others;
    for (size_t j = 0; j < strings.size(); j++) {
        if (j != target) others.push_back(strings[j]);
    }
    if (others.empty()) return false;
    std::set<std::vector<char32_t>> seen{{}};
    std::vector<std::vector<char32_t>> frontier{{}};
    const size_t picks = strings.size();
    for (size_t step = 0; step < picks; step++) {
        std::vector<std::vector<char32_t>> next;
        for (const auto & f : frontier) {
            for (const auto & o : others) {
                std::vector<char32_t> cat = f;
                cat.insert(cat.end(), o.begin(), o.end());
                if (!seen.insert(cat).second) continue; // already explored
                if (containsInfix(cat, pattern)) return true;
                if (seen.size() > PERMUTE_OVERLAP_SEARCH_CAP) return true; // too complex: reject conservatively
                next.push_back(std::move(cat));
            }
        }
        if (next.empty()) break;
        frontier = std::move(next);
    }
    return false;
}

}

std::string findPermuteOverlap(const std::vector<RE *> & elems, bool slotAligned) {
    std::vector<std::vector<char32_t>> strings(elems.size());
    for (size_t i = 0; i < elems.size(); i++) {
        if (!resolveFixedString(elems[i], strings[i])) {
            return "Permutation term '" + Printer_RE::PrintRE(elems[i]) +
                   "' is not a fixed string: permutation terms are restricted to fixed strings.";
        }
    }
    // Fast path: several pairwise-distinct single characters can never
    // overlap or be confused with a concatenation of one another.
    bool allSingleDistinct = true;
    for (size_t i = 0; allSingleDistinct && (i < strings.size()); i++) {
        if (strings[i].size() != 1) { allSingleDistinct = false; break; }
        for (size_t j = 0; j < i; j++) {
            if (strings[i][0] == strings[j][0]) { allSingleDistinct = false; break; }
        }
    }
    if (allSingleDistinct) return "";

    // Round 1: does one element's string occur, as a whole, inside another
    // single element's string (catches duplicate/identical terms and plain
    // substring containment)?
    for (size_t i = 0; i < strings.size(); i++) {
        for (size_t j = 0; j < strings.size(); j++) {
            if ((i != j) && containsInfix(strings[j], strings[i])) {
                return "Permutation terms '" + Printer_RE::PrintRE(elems[i]) + "' and '" +
                       Printer_RE::PrintRE(elems[j]) +
                       "' overlap: permutation terms must be non-overlapping.";
            }
        }
    }
    // Round 2: does one element's string occur inside a concatenation of
    // two or more of the other elements (catches concatenation ambiguity
    // such as "ab" vs "a" then "b")? Not needed when every element will be
    // matched by a slot-aligned lookbehind (see the header comment).
    if (!slotAligned) {
        for (size_t i = 0; i < strings.size(); i++) {
            if (overlapsSomeConcatenationOfOthers(strings, i)) {
                return "Permutation term '" + Printer_RE::PrintRE(elems[i]) +
                       "' overlaps a concatenation of the other terms: "
                       "permutation terms must be non-overlapping.";
            }
        }
    }
    return "";
}

}
