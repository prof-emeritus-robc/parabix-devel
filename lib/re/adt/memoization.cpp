/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/adt/memoization.h>

#include <functional>
#include <llvm/Support/Casting.h>
#include <llvm/Support/ErrorHandling.h>
#include <re/adt/adt.h>

using namespace llvm;

namespace re {

// A total order of REs by their structure. The comparisons are three-way (negative, zero
// or positive): with a less-than predicate, each pair of equal items would need two
// comparisons, and so REs with n nested levels 2^n.
static int compare(const RE * const lh, const RE * const rh);

template <typename T>
static int compareValues(const T & a, const T & b) {
    return (a < b) ? -1 : ((b < a) ? 1 : 0);
}

// Of two REs either of which may be null: null is first.
static int compareOptional(const RE * const lh, const RE * const rh) {
    if ((lh == nullptr) || (rh == nullptr)) {
        return compareValues(lh != nullptr, rh != nullptr);
    }
    return compare(lh, rh);
}

// Seq, Alt, Permute, Interleavable: by size, then by the items in order.
template <typename List>
static int compareItems(const List * const lh, const List * const rh) {
    if (const int c = compareValues(lh->size(), rh->size())) return c;
    for (auto i = lh->begin(), j = rh->begin(); i != lh->end(); ++i, ++j) {
        assert (*i && *j);
        if (const int c = compare(*i, *j)) return c;
    }
    return 0;
}

static int compareNames(const Name * const lh, const Name * const rh) {
    if (lh->hasNamespace() != rh->hasNamespace()) {
        // A Name with a namespace is first.
        return lh->hasNamespace() ? -1 : 1;
    }
    if (lh->hasNamespace()) {
        if (const int c = compareValues(lh->getNamespace(), rh->getNamespace())) return c;
    }
    if (const int c = compareValues(lh->getName(), rh->getName())) return c;
    return compareOptional(lh->getDefinition(), rh->getDefinition());
}

static int compareCaptures(const Capture * const lh, const Capture * const rh) {
    if (const int c = compareValues(lh->getName(), rh->getName())) return c;
    return compareOptional(lh->getCapturedRE(), rh->getCapturedRE());
}

static int compareReferences(const Reference * const lh, const Reference * const rh) {
    if (const int c = compareValues(lh->getName(), rh->getName())) return c;
    if (const int c = compareValues(lh->getInstance(), rh->getInstance())) return c;
    return compareOptional(lh->getCapture(), rh->getCapture());
}

static int compareAssertions(const Assertion * const lh, const Assertion * const rh) {
    if (const int c = compareValues(lh->getKind(), rh->getKind())) return c;
    if (const int c = compareValues(lh->getSense(), rh->getSense())) return c;
    return compare(lh->getAsserted(), rh->getAsserted());
}

static int compareReps(const Rep * const lh, const Rep * const rh) {
    if (const int c = compareValues(lh->getLB(), rh->getLB())) return c;
    if (const int c = compareValues(lh->getUB(), rh->getUB())) return c;
    if (const int c = compareValues(lh->getKind(), rh->getKind())) return c;
    return compare(lh->getRE(), rh->getRE());
}

static int compareGroups(const Group * const lh, const Group * const rh) {
    if (const int c = compareValues(lh->getMode(), rh->getMode())) return c;
    if (const int c = compareValues(lh->getSense(), rh->getSense())) return c;
    return compare(lh->getRE(), rh->getRE());
}

static int comparePairs(const RE * const l1, const RE * const l2, const RE * const r1, const RE * const r2) {
    if (const int c = compare(l1, r1)) return c;
    return compare(l2, r2);
}

static int comparePropertyExpressions(const PropertyExpression * const lh, const PropertyExpression * const rh) {
    if (const int c = compareValues(lh->getKind(), rh->getKind())) return c;
    if (const int c = compareValues(lh->getPropertyIdentifier(), rh->getPropertyIdentifier())) return c;
    if (const int c = compareValues(lh->getOperator(), rh->getOperator())) return c;
    return compareValues(lh->getValueString(), rh->getValueString());
}

// Alphabets by name, then (alphabets of one name) by identity.
static int compareAlphabets(const cc::Alphabet * const lh, const cc::Alphabet * const rh) {
    if (lh == rh) return 0;
    if (const int c = compareValues(lh->getName(), rh->getName())) return c;
    return std::less<const cc::Alphabet *>()(lh, rh) ? -1 : 1;
}

static int compare(const RE * const lh, const RE * const rh) {
    using Type = RE::ClassTypeId;
    assert (lh && rh);
    if (lh == rh) return 0;
    const auto typeL = lh->getClassTypeId();
    if (const int c = compareValues(typeL, rh->getClassTypeId())) return c;
    switch (typeL) {
        case Type::Alt:
            if (const int c = compareValues(cast<Alt>(lh)->isOrdered(), cast<Alt>(rh)->isOrdered())) return c;
            return compareItems(cast<Alt>(lh), cast<Alt>(rh));
        case Type::Seq:
            return compareItems(cast<Seq>(lh), cast<Seq>(rh));
        case Type::Any:
            return compareAlphabets(cast<Any>(lh)->getAlphabet(), cast<Any>(rh)->getAlphabet());
        case Type::End: case Type::Start:
            return 0;
        case Type::Assertion:
            return compareAssertions(cast<Assertion>(lh), cast<Assertion>(rh));
        case Type::CC:
            if (const int c = cast<CC>(lh)->compare(*cast<CC>(rh))) return c;
            return compareAlphabets(cast<CC>(lh)->getAlphabet(), cast<CC>(rh)->getAlphabet());
        case Type::Name:
            return compareNames(cast<Name>(lh), cast<Name>(rh));
        case Type::Capture:
            return compareCaptures(cast<Capture>(lh), cast<Capture>(rh));
        case Type::Reference:
            return compareReferences(cast<Reference>(lh), cast<Reference>(rh));
        case Type::Group:
            return compareGroups(cast<Group>(lh), cast<Group>(rh));
        case Type::Range:
            return comparePairs(cast<Range>(lh)->getLo(), cast<Range>(lh)->getHi(),
                                cast<Range>(rh)->getLo(), cast<Range>(rh)->getHi());
        case Type::Diff:
            return comparePairs(cast<Diff>(lh)->getLH(), cast<Diff>(lh)->getRH(),
                                cast<Diff>(rh)->getLH(), cast<Diff>(rh)->getRH());
        case Type::Intersect:
            return comparePairs(cast<Intersect>(lh)->getLH(), cast<Intersect>(lh)->getRH(),
                                cast<Intersect>(rh)->getLH(), cast<Intersect>(rh)->getRH());
        case Type::Rep:
            return compareReps(cast<Rep>(lh), cast<Rep>(rh));
        case Type::Permute:
            return compareItems(cast<Permute>(lh), cast<Permute>(rh));
        case Type::Interleavable:
            return compareItems(cast<Interleavable>(lh), cast<Interleavable>(rh));
        case Type::PropertyExpression:
            return comparePropertyExpressions(cast<PropertyExpression>(lh), cast<PropertyExpression>(rh));
        case Type::String:
            return compareValues(cast<String>(lh)->getString(), cast<String>(rh)->getString());
        // No default: -Wswitch flags any RE type missing here.
    }
    llvm_unreachable("RE object of unknown type given to Memoizer");
}

bool MemoizerComparator::operator()(const RE * const lh, const RE * const rh) const {
    return compare(lh, rh) < 0;
}

} // namespace re
