/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/adt/re_rep.h>

#include <re/adt/adt.h>
#include <algorithm>
#include <climits>

using namespace llvm;

namespace re {

inline int64_t ubCombine(const int h1, const int h2) {
    if ((h1 == Rep::UNBOUNDED_REP) || (h2 == Rep::UNBOUNDED_REP)) {
        return Rep::UNBOUNDED_REP;
    }
    else {
        return static_cast<int64_t>(h1) * h2;
    }
}

//  Whether a repetition is compiled as one operation (MatchStar), whatever its bounds.
static bool isCharacterClass(const RE * const re) {
    return isa<CC, Any, Range, PropertyExpression>(re);
}

//  Whether every match of an RE is of length zero, by its form (a name not resolved is not
//  known to be).
static bool isZeroLength(const RE * const re) {
    if (isa<Start, End, Assertion>(re)) return true;
    if (const PropertyExpression * const pe = dyn_cast<PropertyExpression>(re)) {
        return pe->getKind() == PropertyExpression::Kind::Boundary;
    }
    if (const Seq * const seq = dyn_cast<Seq>(re)) {
        return std::all_of(seq->begin(), seq->end(), isZeroLength);
    }
    if (const Alt * const alt = dyn_cast<Alt>(re)) {
        return std::all_of(alt->begin(), alt->end(), isZeroLength);
    }
    if (const Rep * const rep = dyn_cast<Rep>(re)) return isZeroLength(rep->getRE());
    if (const Group * const g = dyn_cast<Group>(re)) return isZeroLength(g->getRE());
    if (const Capture * const c = dyn_cast<Capture>(re)) return isZeroLength(c->getCapturedRE());
    if (const Name * const n = dyn_cast<Name>(re)) return n->getDefinition() && isZeroLength(n->getDefinition());
    if (const Diff * const d = dyn_cast<Diff>(re)) return isZeroLength(d->getLH());
    if (const Intersect * const x = dyn_cast<Intersect>(re)) return isZeroLength(x->getLH()) || isZeroLength(x->getRH());
    return false;
}

RE * makeRep(RE * re, int lb, const int ub, Rep::Kind k) {
    if (LLVM_UNLIKELY(lb == Rep::UNBOUNDED_REP)) {
        report_fatal_error("repetition lower bound must be finite!");
    }
    if (LLVM_UNLIKELY(ub != Rep::UNBOUNDED_REP && ub < lb)) {
        report_fatal_error("lower bound cannot exceed upper bound");
    }
    if (ub == 0) {
        // No repetitions, whatever is repeated.
        return makeSeq();
    }
    if (isEmptySet(re)) {
        // Match failure, unless no repetition is required.
        return (lb == 0) ? makeSeq() : re;
    }
    if (isEmptySeq(re)) {
        // Repeated match of empty string: just match once.
        return re;
    }
    if (isZeroLength(re)) {
        //  Repeated, it holds at the same position: once, or not at all.  (Compiled as a
        //  repetition, it would be a loop that does not advance.)
        return (lb == 0) ? makeSeq() : re;
    }
    //  Nested repetitions are combined only if both are standard: e.g., (a*+)? is
    //  not a* (a possessive repetition takes all the repetitions it can).
    Rep * const nested = (k == Rep::Kind::Standard) ? dyn_cast<Rep>(re) : nullptr;
    if (Rep * rep = (nested && nested->getKind() == Rep::Kind::Standard) ? nested : nullptr) {
        const int l = rep->getLB();
        const int u = rep->getUB();
        const int64_t lower = static_cast<int64_t>(l) * lb;
        const int64_t upper = ubCombine(u, ub);
        if ((lower > INT_MAX) || (upper > INT_MAX)) {
            report_fatal_error("the bounds of nested repetitions are too large when combined");
        }
        if (lb == ub) {
            return Rep::Create(rep->getRE(), lower, upper);
        }
        else if (u == Rep::UNBOUNDED_REP) {
            if (l == 0) {
                /*  R{0,}{lb, ub} = R{0,} */
                return rep;
            } else if (l == 1) {
                /*  R{1,}{lb, ub} = R{lb,} */
                return Rep::Create(rep->getRE(), lb, Rep::UNBOUNDED_REP);
            } else if (lb == 0) {
                /*  R{l,}{0, ub} = R{l,}? */
                return Rep::Create(rep, 0, 1);
            } else {
                /* R{l,}{lb, ub} = R{l * lb,} */
                return Rep::Create(rep->getRE(), lower, Rep::UNBOUNDED_REP);
            }
        }
        else if (u > l) {
            // Calculate the smallest number of repetitions n such that n * u + 1 >= (n + 1) * l
            const int n = (u - 2)/(u-l);
            if (lb >= n) {
                return Rep::Create(rep->getRE(), lower, upper);
            }
            // The repetitions from n on are combined, and those of fewer are an alternative.
            // Unless a class is repeated, this is done only for n = 1, for which n * l <= u.
            // Otherwise more copies of the body could be compiled than for the nested
            // repetitions: X{4,5}* would be X{12,}|(X{4,5}){0,2}.
            const int64_t first = static_cast<int64_t>(n) * l;
            if (((ub == Rep::UNBOUNDED_REP) || (ub >= n)) && ((n == 1) || isCharacterClass(rep->getRE())) && (first <= INT_MAX)) {
                RE * r1 = Rep::Create(rep->getRE(), first, upper);
                RE * r2 = makeRep(rep, lb, n - 1);  // makeRep recursive simplifies.
                return makeAlt({r1, r2});
            }
        }
    }
    else {
        if (Seq * seq = dyn_cast<Seq>(re)) {
            if (seq->empty()) {
                return seq;
            }
        }
        if ((lb == 1) && (ub == 1)) {
            return re;
        }
    }
    return Rep::Create(re, lb, ub, k);
}

}
