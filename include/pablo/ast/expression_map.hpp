#pragma once

#include <pablo/ast/pabloAST.h>
#include <pablo/ast/pablo_intrinsic.h>
#include <pablo/ast/pe_var.h>
#include <allocator/threadsafe_slaballocator.h>
#include <llvm/ADT/ArrayRef.h>
#include <type_traits>
#include <boost/functional/hash.hpp>
#include <unordered_map>
#include <map>
#include <vector>

namespace pablo {

#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(21, 0, 0)
template<typename T>
inline bool operator < (const llvm::ArrayRef<T> & A, const llvm::ArrayRef<T> & B) noexcept {
    return std::lexicographical_compare(A.begin(), A.end(), B.begin(), B.end());
}
#endif

namespace {

template <typename T>
inline void __byval(llvm::ArrayRef<T> & t) noexcept {
    StdSlabAllocatorProxy<T> A;
    t = t.copy(A);
}

template <typename T>
inline void __byval(T &) noexcept { }

template<unsigned I, typename Tuple>
struct __make_byval_impl {
    static void doit(Tuple & t) noexcept {
        __make_byval_impl<I - 1, Tuple>::doit(t);
        __byval(std::get<I>(t));
    }
};

template<typename Tuple>
struct __make_byval_impl<0, Tuple> {
    static void doit(Tuple & t) noexcept {
        __byval(std::get<0>(t));
    }
};

template <typename T, typename = typename std::enable_if<!std::is_same<T, PabloAST *>::value, T>::type>
inline bool __is_var(const T) noexcept {
    return false;
}

template <typename T, typename = T>
inline bool __is_var(const llvm::ArrayRef<T> & A) noexcept {
    for (const T & a : A) {
        if (__is_var<T, T>(a)) return true;
    }
    return false;
}

template <typename = PabloAST *>
inline bool __is_var(const PabloAST * const expr) noexcept {
    return expr->getClassTypeId() == PabloAST::ClassTypeId::Var;
}

template<unsigned I, typename Tuple>
struct __contains_var_impl {
    static bool doit(const Tuple & t) noexcept {
        return __contains_var_impl<I - 1, Tuple>::doit(t) || __is_var(std::get<I>(t));
    }
};

template<typename Tuple>
struct __contains_var_impl<0, Tuple> {
    static bool doit(const Tuple & t) noexcept {
        return __is_var(std::get<0>(t));
    }
};

// The Var that is assigned when var is: an Extract is an element of its array.
inline const Var * __root_var(const Var * var) noexcept {
    while (const Extract * const e = llvm::dyn_cast<Extract>(var)) {
        var = e->getArray();
    }
    return var;
}

// Call f with the root Var of each Var (or Extract) among the operands that can be assigned.
template <typename Functor, typename T>
inline void __for_each_var(Functor &, const T &) noexcept { }

template <typename Functor>
inline void __for_each_var(Functor & f, PabloAST * const & expr) noexcept {
    if (const Var * const var = llvm::dyn_cast<Var>(expr)) {
        if (!var->isReadOnly()) {
            f(__root_var(var));
        }
    }
}

template <typename Functor>
inline void __for_each_var(Functor & f, const llvm::ArrayRef<PabloAST *> & A) noexcept {
    for (PabloAST * const & a : A) {
        __for_each_var(f, a);
    }
}

} // end of anonymous namespace

class ExpressionTable {

    template<typename... Args>
    struct FixedArgMap {
        enum {N = sizeof...(Args)};
        friend class ExpressionTable;

        using Type = FixedArgMap<Args...>;
        using TypeId = PabloAST::ClassTypeId;
        using Key = std::tuple<TypeId, Args...>;
        using MapAllocator = StdSlabAllocatorProxy<typename std::pair<const Key, PabloAST *>>;
        using Map = std::map<Key, PabloAST *, std::less<Key>, MapAllocator>;

        explicit FixedArgMap(const Type * predecessor = nullptr) noexcept
        : mPredecessor(predecessor)
        , mMap() {

        }

        explicit FixedArgMap(Type && other) noexcept
        : mPredecessor(other.mPredecessor)
        , mMap() {
            // This is called due to RVO when returning a new nested builder.
            // If the map is not empty, it's an error.
            assert (other.mMap.empty());
        }

        FixedArgMap & operator=(Type && other) noexcept = delete;

        template <class Functor, typename... Params>
        PabloAST * findOrCall(Functor && functor, const TypeId typeId, Args... args, Params... params) noexcept {
            Key key = std::make_tuple(typeId, args...);
            PabloAST * const f = find(key);
            if (f) {
                return f;
            }
            PabloAST * const object = functor(std::forward<Args>(args)..., std::forward<Params>(params)...);
            insert(std::move(key), object);
            return object;
        }

        std::pair<PabloAST *, bool> findOrAdd(PabloAST * object, const TypeId typeId, Args... args) noexcept {
            Key key = std::make_tuple(typeId, args...);
            PabloAST * const entry = find(key);
            if (entry) {
                return std::make_pair(entry, false);
            }
            insert(std::move(key), object);
            return std::make_pair(object, true);
        }

        void clear() {
            mKeysOfVar.clear();
            mMap.clear();
        }

        // Forget the expressions of this map (not of its predecessors) with the given root
        // Var, or an element of it, as an operand.
        void invalidate(const Var * const root) noexcept {
            const auto f = mKeysOfVar.find(root);
            if (f != mKeysOfVar.end()) {
                for (const Key & key : f->second) {
                    mMap.erase(key);
                }
                mKeysOfVar.erase(f);
            }
        }

    private:

        void insert(Key && key, PabloAST * const object) noexcept {
            __make_byval_impl<std::tuple_size<Key>::value - 1, Key>::doit(key);
            // (An Extract names an element, whatever its value, so it is not recorded.)
            if (LLVM_LIKELY(std::get<0>(key) != TypeId::Extract)) {
                auto record = [&](const Var * const root) {
                    mKeysOfVar[root].push_back(key);
                };
                std::apply([&](const TypeId, const Args &... args) {
                    (__for_each_var(record, args), ...);
                }, key);
            }
            mMap.insert(std::make_pair(std::move(key), object));
        }

        PabloAST * find(const Key & key) const noexcept {
            // check this map to see if we have it
            auto itr = mMap.find(key);
            if (itr != mMap.end()) {
                return itr->second;
            } else if (LLVM_LIKELY(allow_recursion(key))) {
                // check any previous maps to see if it exists
                auto * pred = mPredecessor;
                while (pred) {
                    itr = pred->mMap.find(key);
                    if (itr == pred->mMap.end()) {
                        pred = pred->mPredecessor;
                        continue;
                    }
                    return itr->second;
                }
            }
            return nullptr;
        }

        // TODO: if this map was aware of its "loop depth" (instead of just knowing whether
        // it has any outer scope) we could still safely reuse some Vars so long as we do not
        // go outside of the current loop nest
        static bool allow_recursion(const Key & key) noexcept {
            return !__contains_var_impl<std::tuple_size<Key>::value - 1, Key>::doit(key);
        }

    private:
        const Type * const mPredecessor;
        Map                mMap;
        std::unordered_map<const Var *, std::vector<Key>> mKeysOfVar;
    };

    using UnaryT = FixedArgMap<PabloAST *>;
    using BinaryT = FixedArgMap<PabloAST *, PabloAST *>;
    using TernaryT = FixedArgMap<PabloAST *, PabloAST *, PabloAST *>;
    using QuaternaryT = FixedArgMap<PabloAST *, PabloAST *, PabloAST *, PabloAST *>;
    using IntrinsicT = FixedArgMap<Intrinsic, llvm::ArrayRef<PabloAST *>>;
    using TypeId = PabloAST::ClassTypeId;

public:

    #define INIT(Type) m##Type(predecessor ? &(predecessor->m##Type) : nullptr)
    explicit ExpressionTable(ExpressionTable * predecessor = nullptr) noexcept
    : INIT(Unary)
    , INIT(Binary)
    , INIT(Ternary)
    , INIT(Quaternary)
    , INIT(Intrinsic) {

    }
    #undef INIT

    ExpressionTable(ExpressionTable & other) = delete;

    #define MOVE(Type) m##Type(std::move(other.m##Type))
    ExpressionTable(ExpressionTable && other)
    : MOVE(Unary)
    , MOVE(Binary)
    , MOVE(Ternary)
    , MOVE(Quaternary)
    , MOVE(Intrinsic) {

    }
    #undef MOVE

    ExpressionTable & operator=(ExpressionTable && other) = delete;

    // NOTE: this destructor is *required* to ensure the correct order of "deleting"
    // the internal maps before releasing the slab(s).
    ~ExpressionTable() noexcept { clear(); }

    template <class Functor, typename... Params>
    PabloAST * findUnaryOrCall(Functor && functor, const TypeId typeId, PabloAST * expr, Params... params) noexcept {
        return mUnary.findOrCall(std::move(functor), typeId, expr, std::forward<Params>(params)...);
    }

    template <class Functor, typename... Params>
    PabloAST * findBinaryOrCall(Functor && functor, const TypeId typeId, PabloAST * expr1, PabloAST * expr2, Params... params) noexcept {
        return mBinary.findOrCall(std::move(functor), typeId, expr1, expr2, std::forward<Params>(params)...);
    }

    template <class Functor, typename... Params>
    PabloAST * findTernaryOrCall(Functor && functor, const TypeId typeId, PabloAST * expr1, PabloAST * expr2, PabloAST * expr3, Params... params) noexcept {
        return mTernary.findOrCall(std::move(functor), typeId, expr1, expr2, expr3, std::forward<Params>(params)...);
    }

    template <class Functor, typename... Params>
    PabloAST * findQuaternaryOrCall(Functor && functor, const TypeId typeId, PabloAST * expr1, PabloAST * expr2, PabloAST * expr3, PabloAST * expr4, Params... params) noexcept {
        return mQuaternary.findOrCall(std::move(functor), typeId, expr1, expr2, expr3, expr4, std::forward<Params>(params)...);
    }

    template<class Functor, typename... Params>
    PabloAST * findIntrinsicOrCall(Functor && functor, const TypeId typeId, const Intrinsic intrinsic, llvm::ArrayRef<PabloAST *> argv, Params... params) noexcept {
        return mIntrinsic.findOrCall(std::move(functor), typeId, intrinsic, std::move(argv), std::forward<Params>(params)...);
    }

    std::pair<PabloAST *, bool> findOrAdd(Statement * stmt) noexcept {
        const auto typeId = stmt->getClassTypeId();
        switch (typeId) {
            case TypeId::Var:
            case TypeId::Not:
            case TypeId::Count: {
                    PabloAST * const expr1 = stmt->getOperand(0);
                    return mUnary.findOrAdd(stmt, typeId, expr1);
                }
            case TypeId::And:
            case TypeId::Or:
            case TypeId::Xor:
            case TypeId::Advance:
            case TypeId::ScanThru:
            case TypeId::Lookahead:
            case TypeId::MatchStar:
            case TypeId::Assign:
            case TypeId::PackL:
            case TypeId::PackH:
            case TypeId::Extract:
            case TypeId::Repeat: {
                PabloAST * const expr1 = stmt->getOperand(0);
                PabloAST * const expr2 = stmt->getOperand(1);
                return mBinary.findOrAdd(stmt, typeId, expr1, expr2);
            }
            case TypeId::Sel:
            case TypeId::IndexedAdvance: {
                PabloAST * const expr1 = stmt->getOperand(0);
                PabloAST * const expr2 = stmt->getOperand(1);
                PabloAST * const expr3 = stmt->getOperand(2);
                return mTernary.findOrAdd(stmt, typeId, expr1, expr2, expr3);
            }
            case TypeId::Ternary: {
                PabloAST * const expr1 = stmt->getOperand(0);
                PabloAST * const expr2 = stmt->getOperand(1);
                PabloAST * const expr3 = stmt->getOperand(2);
                PabloAST * const expr4 = stmt->getOperand(3);
                return mQuaternary.findOrAdd(stmt, typeId, expr1, expr2, expr3, expr4);
            }
            case TypeId::IntrinsicCall: {
                const auto args = llvm::cast<IntrinsicCall>(stmt)->getArgv();
                const auto intrinsicId = llvm::cast<IntrinsicCall>(stmt)->getIntrinsic();
                return mIntrinsic.findOrAdd(stmt, typeId, intrinsicId, args);
            }
            default:
                return std::make_pair(stmt, true);
        }
    }

    // An expression with a Var as an operand has the value of the Var where it was written.
    // Once the Var is assigned another, in this scope or in the body of a branch of it, the
    // expression is not equal to a later one with the same operands and must not be reused.
    //
    // NOTE: only this table forgets them. Expressions of Vars are never taken from the table
    // of an outer scope (see allow_recursion), but those of an Extract are: a nested scope
    // should not assign an element of an array and then repeat an outer expression of it.
    void invalidate(const Var * const var) noexcept {
        const Var * const root = __root_var(var);
        mUnary.invalidate(root);
        mBinary.invalidate(root);
        mTernary.invalidate(root);
        mQuaternary.invalidate(root);
        mIntrinsic.invalidate(root);
    }

    void clear() noexcept {
         mUnary.clear();
         mBinary.clear();
         mTernary.clear();
         mQuaternary.clear();
         mIntrinsic.clear();
     }

private:

    UnaryT          mUnary;
    BinaryT         mBinary;
    TernaryT        mTernary;
    QuaternaryT     mQuaternary;
    IntrinsicT      mIntrinsic;
};

}

