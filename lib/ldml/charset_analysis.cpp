/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include "charset_analysis.h"
#include <ldml/transform_rules.h>
#include <re/adt/adt.h>
#include <re/unicode/resolve_properties.h>

using namespace llvm;
using namespace re;

namespace ldml {

const UCD::UnicodeSet AllCodepoints(0, UCD::UNICODE_MAX);

bool CharSetAnalysis::isSetExpression(const RE * re) {
    return isa<CC>(re) || isa<PropertyExpression>(re) || isa<Any>(re) || isa<Diff>(re) || isa<Intersect>(re);
}

bool CharSetAnalysis::isSet(const RE * re) {
    if (isSetExpression(re)) return true;
    if (const Name * n = dyn_cast<Name>(re)) {
        return !isFunctionCall(n) && n->getDefinition() && isSet(n->getDefinition());
    }
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        // Unions, possibly with strings and the text boundary.
        for (const RE * a : *alt) {
            if (isBoundary(a)) continue;
            if (const Seq * seq = dyn_cast<Seq>(a)) {
                for (const RE * e : *seq) {
                    if (!isa<CC>(e)) return false;
                }
                continue;
            }
            if (!isSet(a)) return false;
        }
        return true;
    }
    return false;
}

UCD::UnicodeSet CharSetAnalysis::propertySet(const PropertyExpression * pe) {
    auto f = mPropertySets.find(pe);
    if (f != mPropertySets.end()) return f->second;
    // Resolve a copy, as linking modifies property expressions.
    PropertyExpression * copy = makePropertyExpression(pe->getKind(), pe->getPropertyIdentifier(),
                                                       pe->getOperator(), pe->getValueString());
    UCD::UnicodeSet result = AllCodepoints;  // unknown properties: any character
    RE * linked = UCD::linkProperties(copy);
    if (!isa<Any>(linked) && pe->getKind() == PropertyExpression::Kind::Codepoint && copy->getPropertyCode() >= 0) {
        UCD::resolveProperties(UCD::standardizeProperties(copy));
        if (const CC * cc = dyn_cast_or_null<CC>(copy->getResolvedRE())) {
            result = *cc;
        }
    }
    mPropertySets.emplace(pe, result);
    return result;
}

//  The node types re::evaluateSet takes.
static bool setNode(const RE * re) {
    return isa<CC>(re) || isa<Range>(re) || isa<Any>(re) || isa<Alt>(re) || isa<Seq>(re) ||
           isa<Diff>(re) || isa<Intersect>(re) || isa<Name>(re);
}

bool CharSetAnalysis::valueOf(const RE * re, SetWithStrings & value) {
    return evaluateSet(re, value, [this](const RE * e, SetWithStrings & v) {
        if (isBoundary(e)) {
            v = SetWithStrings();
            return true;
        } else if (const PropertyExpression * pe = dyn_cast<PropertyExpression>(e)) {
            v = SetWithStrings(propertySet(pe));
            return true;
        } else if (const Name * n = dyn_cast<Name>(e)) {
            if (isFunctionCall(n) || (n->getDefinition() == nullptr)) {
                v = SetWithStrings(AllCodepoints);
                return true;
            }
            return false;
        } else if (!setNode(e)) {
            v = SetWithStrings(AllCodepoints);
            return true;
        }
        return false;
    });
}

std::set<std::u32string> CharSetAnalysis::stringsOf(const RE * re) {
    // Properties, the text boundary, and whatever is not a set have no strings;
    // nor has a sequence that is not one string (of single characters,
    // through variables), within a set.
    std::function<bool (const RE *, SetWithStrings &)> leaf;
    leaf = [&leaf](const RE * e, SetWithStrings & v) {
        if (isBoundary(e) || isa<PropertyExpression>(e)) {
            v = SetWithStrings();
            return true;
        } else if (const Name * n = dyn_cast<Name>(e)) {
            if (isFunctionCall(n) || (n->getDefinition() == nullptr)) {
                v = SetWithStrings();
                return true;
            }
            return false;
        } else if (const Seq * seq = dyn_cast<Seq>(e)) {
            std::u32string str;
            for (const RE * item : *seq) {
                SetWithStrings m;
                const bool single = evaluateSet(item, m, leaf) &&
                    (((m.chars.count() == 1) && m.strings.empty()) || (m.chars.empty() && (m.strings.size() == 1)));
                if (!single) {
                    v = SetWithStrings();
                    return true;
                }
                if (m.strings.empty()) str.push_back(static_cast<char32_t>(m.chars.front().first));
                else str += *m.strings.begin();
            }
            v = SetWithStrings();
            v.insert(str);
            return true;
        } else if (!setNode(e)) {
            v = SetWithStrings();
            return true;
        }
        return false;
    };
    SetWithStrings value;
    if (!evaluateSet(re, value, leaf)) return {};
    return value.strings;
}

UCD::UnicodeSet CharSetAnalysis::setOf(const RE * re, bool stringChars) {
    // Exact, with the strings of sets (a sequence alone is not a set).
    if (!isa<Seq>(re)) {
        SetWithStrings v;
        if (valueOf(re, v)) return stringChars ? v.involvedChars() : v.chars;
    }
    if (const CC * cc = dyn_cast<CC>(re)) return *cc;
    if (const PropertyExpression * pe = dyn_cast<PropertyExpression>(re)) return propertySet(pe);
    if (isa<Any>(re)) return AllCodepoints;
    if (const Diff * d = dyn_cast<Diff>(re)) return setOf(d->getLH(), stringChars) - setOf(d->getRH(), stringChars);
    if (const Intersect * x = dyn_cast<Intersect>(re)) return setOf(x->getLH(), stringChars) & setOf(x->getRH(), stringChars);
    if (const Name * n = dyn_cast<Name>(re)) return n->getDefinition() ? setOf(n->getDefinition(), stringChars) : AllCodepoints;
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        UCD::UnicodeSet s;
        for (const RE * a : *alt) {
            if (isBoundary(a)) continue;
            if (const Seq * seq = dyn_cast<Seq>(a)) {
                if (stringChars) {
                    for (const RE * e : *seq) s = s + setOf(e, stringChars);
                }
            } else {
                s = s + setOf(a, stringChars);
            }
        }
        return s;
    }
    return AllCodepoints;
}

}
