/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/adt/re_rep.h>

#include <re/adt/adt.h>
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
    else if (isa<Assertion>(re)) {
        if (lb > 0) return re;
        else return makeSeq();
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
