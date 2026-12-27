#include <pablo/passes/codemotionpass.h>

#include <pablo/compiler/pablo_kernel.h>
#include <pablo/ast/codegenstate.h>
#include <pablo/ast/branch.h>
#include <pablo/ast/ps_assign.h>
#include <pablo/ast/pe_var.h>
#include <pablo/ast/pablo_intrinsic.h>
#include <boost/container/flat_set.hpp>
#include <unordered_map>
#ifndef NDEBUG
#include <pablo/compiler/pabloverifier.hpp>
#endif
#include <pablo/compiler/printer_pablos.h>

#define BEGIN_SCOPED_REGION {
#define END_SCOPED_REGION }

using namespace llvm;

namespace pablo {

using TypeId = PabloAST::ClassTypeId;

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief isCarryGeneratingStatement
 *
 * A statement whose carries flow from one block to the next.  Moved into a nested If, it would be computed only in
 * the blocks where the If is entered, and its carry out of a block where the If is skipped would be lost (an If is
 * entered only where its condition or its pending carries are nonzero).
 ** ------------------------------------------------------------------------------------------------------------- */
inline static bool isCarryGeneratingStatement(const Statement * const stmt) {
    if (const IntrinsicCall * const call = dyn_cast<IntrinsicCall>(stmt)) {
        return call->isCarryProducing();
    }
    return isa<CarryProducingStatement>(stmt);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief ScopeSet
 ** ------------------------------------------------------------------------------------------------------------- */
template <typename T, unsigned n>
struct SetQueue : public SmallVector<T, n> {
    using Base = SmallVector<T, n>;
    inline void insert(T const item) {
        const auto i = std::lower_bound(Base::begin(), Base::end(), item);
        if (i == Base::end() || *i != item) {
            Base::insert(i, item);
        }
    }
    inline bool count(T const item) const {
        const auto i = std::lower_bound(Base::begin(), Base::end(), item);
        return (i != Base::end() && *i == item);
    }
};

using ScopeSet = SetQueue<PabloBlock *, 32>;

using UserSet = SetQueue<Statement *, 256>;

using LoopVariants = boost::container::flat_set<const PabloAST *>;

using VarSet = boost::container::flat_set<const Var *>;

struct CodeMotionPassContainer {

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief depthOf
     ** ------------------------------------------------------------------------------------------------------------- */
    static int depthOf(const PabloBlock * scope) {
        int depth = 0;
        while (scope) {
            ++depth;
            scope = scope->getPredecessor();
        }
        return depth;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief findLCA
     ** ------------------------------------------------------------------------------------------------------------- */
    PabloBlock * getLCA(PabloBlock * scope1, PabloBlock * scope2) {
        int depth1 = depthOf(scope1);
        int depth2 = depthOf(scope2);
        // If one of these scopes is nested deeper than the other, scan upwards through
        // the scope tree until both scopes are at the same depth.
        while (depth1 > depth2) {
            scope1 = scope1->getPredecessor();
            --depth1;
        }
        while (depth1 < depth2) {
            scope2 = scope2->getPredecessor();
            --depth2;
        }
        // Then iteratively step backwards until we find a matching set of scopes; this
        // must be the LCA of our original scopes.
        while (scope1 != scope2) {
            assert (scope1 && scope2);
            scope1 = scope1->getPredecessor();
            scope2 = scope2->getPredecessor();
        }
        return scope1;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief getScopesOfAllUsers
     ** ------------------------------------------------------------------------------------------------------------- */
    void getScopesOfAllUsers(PabloAST * expr) {
        for (PabloAST * use : expr->users()) {
            if (LLVM_LIKELY(isa<Statement>(use))) {
                mScopes.insert(cast<Statement>(use)->getParent());
            } else if (LLVM_UNLIKELY(isa<PabloKernel>(use))) {
                mScopes.insert(cast<PabloKernel>(use)->getEntryScope());
            }
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief getInScopeDominatorsOfAllUsers
     ** ------------------------------------------------------------------------------------------------------------- */
    void getInScopeDominatorsOfAllUsers(PabloAST * expr, PabloBlock * const block) {
        for (PabloAST * use : expr->users()) {
            if (LLVM_LIKELY(isa<Statement>(use))) {
                Statement * user = cast<Statement>(use);
                PabloBlock * parent = user->getParent();
                while (parent != block) {
                    assert (parent);
                    user = parent->getBranch();
                    parent = parent->getPredecessor();
                }
                mUsers.insert(user);
            }
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief mayAlias
     *
     * Whether an assignment to one Var may change the value of the other. Extracts name elements of an array: two of
     * them, not necessarily the same object, name the same element unless their indices are different constants.
     ** ------------------------------------------------------------------------------------------------------------- */
    static bool mayAlias(const Var * const a, const Var * const b) {
        if (a == b) {
            return true;
        }
        if (isa<Extract>(a) && isa<Extract>(b)) {
            const Extract * const e1 = cast<Extract>(a);
            const Extract * const e2 = cast<Extract>(b);
            if (e1->getArray() == e2->getArray()) {
                return !(isa<Integer>(e1->getIndex()) && isa<Integer>(e2->getIndex()))
                    || cast<Integer>(e1->getIndex())->value() == cast<Integer>(e2->getIndex())->value();
            }
        }
        const Var * root1 = a;
        while (isa<Extract>(root1)) {
            root1 = cast<Extract>(root1)->getArray();
        }
        const Var * root2 = b;
        while (isa<Extract>(root2)) {
            root2 = cast<Extract>(root2)->getArray();
        }
        return root1 == root2;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief getVarsRead
     *
     * Collect the Vars that may be assigned and whose values are read by the statement, or by any within its body.
     ** ------------------------------------------------------------------------------------------------------------- */
    static void getVarsRead(const Statement * const stmt, VarSet & reads) {
        // (The first operand of an Assign is the Var that it writes.)
        for (unsigned i = isa<Assign>(stmt) ? 1 : 0; i < stmt->getNumOperands(); ++i) {
            if (const Var * const var = dyn_cast<Var>(stmt->getOperand(i))) {
                if (!var->isReadOnly()) {
                    reads.insert(var);
                }
            }
        }
        if (isa<Branch>(stmt)) {
            for (const Statement * nested : *cast<Branch>(stmt)->getBody()) {
                getVarsRead(nested, reads);
            }
        }
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief getVarsAssigned
     *
     * The Vars assigned in the body of the branch, at any depth. This pass never moves an Assign or a Branch to
     * another scope, so each set is computed only once.
     ** ------------------------------------------------------------------------------------------------------------- */
    const VarSet & getVarsAssigned(const Branch * const br) {
        const auto f = mAssigned.find(br);
        if (f != mAssigned.end()) {
            return f->second;
        }
        VarSet assigned;
        for (const Statement * stmt : *br->getBody()) {
            if (isa<Assign>(stmt)) {
                assigned.insert(cast<Assign>(stmt)->getVariable());
            } else if (isa<Branch>(stmt)) {
                const VarSet & nested = getVarsAssigned(cast<Branch>(stmt));
                assigned.insert(nested.begin(), nested.end());
            }
        }
        return mAssigned.emplace(br, std::move(assigned)).first->second;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief assignsAnyOf
     *
     * Whether the statement, or any within its body, assigns one of the given Vars. A statement that reads the Vars
     * has another value if it is moved past this one.
     ** ------------------------------------------------------------------------------------------------------------- */
    bool assignsAnyOf(const Statement * const stmt, const VarSet & reads) {
        auto isRead = [&](const Var * const assigned) {
            return std::any_of(reads.begin(), reads.end(), [&](const Var * const var) {
                return mayAlias(var, assigned);
            });
        };
        if (LLVM_LIKELY(reads.empty())) {
            return false;
        }
        if (isa<Assign>(stmt)) {
            return isRead(cast<Assign>(stmt)->getVariable());
        }
        if (isa<Branch>(stmt)) {
            const VarSet & assigned = getVarsAssigned(cast<Branch>(stmt));
            return std::any_of(assigned.begin(), assigned.end(), isRead);
        }
        return false;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief canMoveIntoScope
     *
     * Whether a statement of this block that reads the given Vars has the same value at the start of a nested scope:
     * none of them may be assigned on the way there, nor anywhere within a loop on the way, since the statement would
     * be evaluated again in each iteration.
     ** ------------------------------------------------------------------------------------------------------------- */
    bool canMoveIntoScope(const Statement * const stmt, const PabloBlock * const block, const PabloBlock * scope, const VarSet & reads) {
        if (LLVM_LIKELY(reads.empty())) {
            return true;
        }
        while (scope != block) {
            const Branch * const br = scope->getBranch();
            if (isa<While>(br) && assignsAnyOf(br, reads)) {
                return false;
            }
            scope = br->getParent();
            const Statement * prior = br->getPrevNode();
            while (prior && prior != stmt) {
                if (assignsAnyOf(prior, reads)) {
                    return false;
                }
                prior = prior->getPrevNode();
            }
        }
        return true;
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief sinkIfAcceptableTarget
     *
     * Scan through this statement's users to see whether they're all in a nested scope. If not, check whether the
     * statement can be moved past a branch statement within the same scope. In either case, the statement must not be
     * moved past an assignment to a Var that it reads.
     ** ------------------------------------------------------------------------------------------------------------- */
    void sinkIfAcceptableTarget(Statement * const stmt, PabloBlock * const block) {
        assert (mScopes.empty() && mUsers.empty());
        if (LLVM_UNLIKELY(isa<Branch>(stmt))) {
            for (Var * def : cast<Branch>(stmt)->getEscaped()) {
                getScopesOfAllUsers(def);
            }
        } else {
            PabloAST * expr = stmt;
            if (isa<Assign>(stmt)) {
                expr = cast<Assign>(stmt)->getVariable();
            }
            getScopesOfAllUsers(expr);
        }
        if (LLVM_UNLIKELY(mScopes.empty())) {
            return;
        }
        while (mScopes.size() > 1) {
            PabloBlock * scope1 = mScopes.back(); mScopes.pop_back();
            PabloBlock * scope2 = mScopes.back(); mScopes.pop_back();
            mScopes.insert(getLCA(scope1, scope2));
        }
        PabloBlock * const scope = mScopes.back(); mScopes.clear();
        if (LLVM_LIKELY(scope == block)) {
            assert (mUsers.empty());
            if (LLVM_UNLIKELY(isa<Branch>(stmt))) {
                for (Var * def : cast<Branch>(stmt)->getEscaped()) {
                    getInScopeDominatorsOfAllUsers(def, block);
                }
            } else {

                PabloAST * expr = stmt;
                if (isa<Assign>(stmt)) {
                    expr = cast<Assign>(stmt)->getVariable();
                }

                getInScopeDominatorsOfAllUsers(expr, block);
            }
            VarSet reads;
            getVarsRead(stmt, reads);
            Branch * branch = nullptr;
            Statement * temp = stmt;
            for (;;) {
                temp = temp->getNextNode();
                if (temp == nullptr || mUsers.count(temp) || assignsAnyOf(temp, reads)) {
                    if (branch) {
                        // we can move the statement past a branch within its current scope
                        stmt->insertAfter(branch);
                    }
                    break;
                }
                if (isa<Branch>(temp)) {
                    branch = cast<Branch>(temp);
                }
            }
            mUsers.clear();
        } else if (!isCarryGeneratingStatement(stmt)) { // test whether the LCA scope is nested within this scope.
            //  (Not a statement with carries: in the blocks where the nested scope is not
            //  entered, its carries would not be computed; see isCarryGeneratingStatement.)
            PabloBlock * temp = scope; assert (scope);
            for (;;) {
                temp = temp->getPredecessor();
                if (temp == nullptr) {
                    break;
                } else if (temp == block) {
                    // we can move the statement into a nested scope
                    VarSet reads;
                    getVarsRead(stmt, reads);
                    if (LLVM_LIKELY(canMoveIntoScope(stmt, block, scope, reads))) {
                        stmt->insertBefore(scope->front());
                    }
                    break;
                }
            }
        }
    }

#if 0

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief hoistPostDominatedExpensiveOperations
     ** ------------------------------------------------------------------------------------------------------------- */
    void hoistPostDominatedExpensiveOperations(If * const conditional) {

        auto isExpensiveOp = [](const Statement * stmt) -> bool {
            switch (stmt->getClassTypeId()) {
                case TypeId::Advance:
                case TypeId::IndexedAdvance:
                case TypeId::ScanThru:
                case TypeId::AdvanceThenScanThru:
                case TypeId::ScanTo:
                case TypeId::AdvanceThenScanTo:
                case TypeId::Lookahead:
                case TypeId::MatchStar:
                case TypeId::EveryNth:
                    return true;
                default:
                    return false;
            }
        };


        SmallVector<Statement *, 8> hoistable;

        PabloBlock * const nestedBody = conditional->getBody();
        const auto currentScopeDepth = depthOf(nestedBody);
        for (Statement * stmt : *nestedBody) {
            if (isExpensiveOp(stmt)) {
                assert (stmt->getNumOperands() == 2);
                const PabloAST * const expr = stmt->getOperand(0);
                for (const PabloAST * other : expr->users()) {
                    if (other->getClassTypeId() == stmt->getClassTypeId()) {
                        if (other == stmt) {
                            continue;
                        }
                        if (cast<Statement>(other)->getOperand(0) != expr) {
                            continue;
                        }
                        if (cast<Statement>(other)->getOperand(1) != stmt->getOperand(1)) {
                            continue;
                        }
                        // We've now found two equivalent expensive statements. At this stage of the
                        // optimization process, neither should dominate the other. Although they're
                        // likely to be in independent nested branches, if one post-dominates the other,
                        // we can safely hoist the post-dominated statement above current if statement.
                        // This might not be desirable if the distance is too great, however,

                        const PabloBlock * scope = cast<Statement>(other)->getParent();
                        const auto otherScopeDepth = depthOf(scope);
                        if (currentScopeDepth < otherScopeDepth) {
                            auto depth = otherScopeDepth;
                            while (depth > currentScopeDepth) {
                                assert (scope != nestedBody);
                                scope = scope->getPredecessor();
                                --depth;
                            }
                            // is post dominated
                            if (scope == nestedBody) {
                                hoistable.push_back(stmt);
                            }
                        }
                    }
                }
            }
        }
    }

#endif

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief hoistLoopInvariants
     ** ------------------------------------------------------------------------------------------------------------- */
    void hoistLoopInvariants(While * const loop) {

        assert ("Loop variants were not cleared correctly." && mVariants.empty());

        // Every Var assigned in the loop is a variant, wherever it is assigned (in the
        // loop body, or in a branch nested in it) and whatever the value: a statement of
        // the body that reads it sees its value before the loop in the first iteration,
        // and the value assigned in the later ones. (Marking only the Vars assigned a
        // tainted value at the top level of the body hoisted the readers of a Var
        // assigned only within a nested If out of the loop, with the Var's value before
        // the loop.) Then iterate through the loop body and mark any statement that uses
        // a tainted expression as tainted itself.

        for (const Var * var : loop->getEscaped()) {
            mTainted.insert(var);
            mVariants.insert(var);
        }

        PabloBlock * const nestedBody = loop->getBody();
        for (const Statement * stmt : *nestedBody) {
            if (LLVM_UNLIKELY(isa<Branch>(stmt))) {
                // Any escaped value of an inner branch is a variant.
                for (const Var * var : cast<Branch>(stmt)->getEscaped()) {
                    mTainted.insert(var);
                    mVariants.insert(var);
                }
            } else if (LLVM_UNLIKELY(isa<Assign>(stmt))) {
                const Var * const var = cast<Assign>(stmt)->getVariable();
                mVariants.insert(var);
                mTainted.insert(var);
            } else {
                for (unsigned i = 0; i != stmt->getNumOperands(); ++i) {
                    const PabloAST * const op = stmt->getOperand(i);
                    if (mTainted.count(op)) {
                        mTainted.insert(stmt);
                        break;
                    }
                }
            }
        }

        mVariants.reserve(mTainted.size());
        mTainted.clear();

        // Iterate over the loop again but this time move any invariants out of the loop.
        // An invariant is any statement whose operands are also invariant.

        Statement * ip = loop->getPrevNode();
        Statement * stmt = nestedBody->front();
        while (stmt) {
            Statement * const next = stmt->getNextNode();
            if (LLVM_UNLIKELY(isa<Branch>(stmt))) {
                stmt = next;
            } else {
                bool invariant = true;
                const auto n = stmt->getNumOperands();
                for (unsigned i = 0; i != n; ++i) {
                    const PabloAST * const op = stmt->getOperand(i);
                    if (mVariants.count(op)) {
                        invariant = false;
                        break;
                    }
                }
                if (LLVM_UNLIKELY(invariant)) {
                    stmt->insertAfter(ip);
                    ip = stmt;
                } else {
                    mVariants.insert(stmt);
                }
                stmt = next;
            }
        }
        mVariants.clear();
    }

    /** ------------------------------------------------------------------------------------------------------------- *
     * @brief doCodeMovement
     ** ------------------------------------------------------------------------------------------------------------- */
    void doCodeMovement(PabloBlock * const block) {

        SmallVector<Branch *, 8> branches;

        Statement * stmt = block->back(); // note: reverse AST traversal
        while (stmt) {
            Statement * const prevNode = stmt->getPrevNode();
            sinkIfAcceptableTarget(stmt, block);
            if (LLVM_UNLIKELY(isa<Branch>(stmt))) {
                branches.push_back(cast<Branch>(stmt));
            }
            stmt = prevNode;
        }

        while (!branches.empty()) {
            Branch * const br = branches.back();
            branches.pop_back();
            doCodeMovement(br->getBody());
            if (isa<While>(br)) {
                hoistLoopInvariants(cast<While>(br));
            }
        }

    }

private:
    ScopeSet        mScopes;
    UserSet         mUsers;
    LoopVariants    mVariants;
    LoopVariants    mTainted;
    std::unordered_map<const Branch *, VarSet> mAssigned;
};

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief optimize
 ** ------------------------------------------------------------------------------------------------------------- */
bool CodeMotionPass::optimize(PabloKernel * kernel) {
    CodeMotionPassContainer C;
    C.doCodeMovement(kernel->getEntryScope());
    return true;
}


}
