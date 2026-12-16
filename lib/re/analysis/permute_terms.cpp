#include <re/analysis/permute_terms.h>
#include <re/adt/adt.h>
#include <re/analysis/re_analysis.h>
#include <re/printer/re_printer.h>

using namespace llvm;

namespace re {

namespace {

// The sequence of character classes that r is, appended to out, or false.
bool resolveCCSequence(RE * r, std::vector<CC *> & out) {
    if (CC * cc = resolveCharClass(r)) {
        out.push_back(cc);
        return true;
    } else if (Seq * seq = dyn_cast<Seq>(r)) {
        for (RE * e : *seq) {
            if (!resolveCCSequence(e, out)) return false;
        }
        return true;
    } else if (String * s = dyn_cast<String>(r)) {
        for (const char32_t c : *s) out.push_back(makeCC(static_cast<UCD::codepoint_t>(c)));
        return true;
    } else if (Rep * rep = dyn_cast<Rep>(r)) {
        if ((rep->getLB() < 0) || (rep->getLB() != rep->getUB())) return false;
        std::vector<CC *> one;
        if (!resolveCCSequence(rep->getRE(), one)) return false;
        for (int i = 0; i < rep->getLB(); i++) {
            out.insert(out.end(), one.begin(), one.end());
        }
        return true;
    } else if (Alt * alt = dyn_cast<Alt>(r)) {
        return (alt->size() == 1) && resolveCCSequence(alt->front(), out);
    } else if (Name * n = dyn_cast<Name>(r)) {
        return n->getDefinition() && resolveCCSequence(n->getDefinition(), out);
    } else if (Capture * c = dyn_cast<Capture>(r)) {
        return resolveCCSequence(c->getCapturedRE(), out);
    } else if (Group * g = dyn_cast<Group>(r)) {
        return resolveCCSequence(g->getRE(), out);
    }
    return false;
}

// Does some string match the shorter of t and u and also the end of the longer?
bool endsCompatible(const std::vector<CC *> & t, const std::vector<CC *> & u) {
    const std::vector<CC *> & s = (t.size() <= u.size()) ? t : u;
    const std::vector<CC *> & l = (t.size() <= u.size()) ? u : t;
    const size_t offset = l.size() - s.size();
    for (size_t i = 0; i < s.size(); i++) {
        if (s[i]->getAlphabet() != l[offset + i]->getAlphabet()) return true;
        if (intersectCC(s[i], l[offset + i])->empty()) return false;
    }
    return true;
}

}

std::string checkPermuteTerms(const std::vector<RE *> & elems, std::vector<std::vector<CC *>> & terms) {
    terms.assign(elems.size(), {});
    for (size_t i = 0; i < elems.size(); i++) {
        if (!resolveCCSequence(elems[i], terms[i])) {
            return "Permutation term '" + Printer_RE::PrintRE(elems[i]) +
                   "' is not a concatenation of character classes.";
        }
        if (terms[i].empty()) {
            return "Permutation term '" + Printer_RE::PrintRE(elems[i]) + "' is empty.";
        }
        for (CC * cc : terms[i]) {
            if (cc->empty()) {
                return "Permutation term '" + Printer_RE::PrintRE(elems[i]) + "' matches no string.";
            }
        }
    }
    for (size_t i = 0; i < elems.size(); i++) {
        for (size_t j = 0; j < i; j++) {
            if (endsCompatible(terms[i], terms[j])) {
                const bool same = terms[i].size() == terms[j].size();
                return "Permutation terms '" + Printer_RE::PrintRE(elems[j]) + "' and '" +
                       Printer_RE::PrintRE(elems[i]) + "' are not suffix-disjoint: some string matches " +
                       (same ? std::string("both") : std::string("one and ends a match of the other")) + ".";
            }
        }
    }
    return "";
}

}
