/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  The recursion analysis of an ABNF grammar (the header comment of
//  re/abnf/abnf_grammar.h states what it gives).

#include <re/abnf/abnf_grammar.h>

#include <re/adt/adt.h>
#include <llvm/Support/Casting.h>
#include <algorithm>
#include <deque>
#include <functional>
#include <set>

using namespace llvm;

namespace re {
namespace abnf {

namespace {

//  Calls f on each Name of re that can be part of a match: not within a
//  repetition of at most 0 times, and not within the definition of a Name.
void forEachName(RE * re, const std::function<void (Name *)> & f) {
    if (Name * n = dyn_cast<Name>(re)) {
        f(n);
    } else if (const Seq * s = dyn_cast<Seq>(re)) {
        for (RE * item : *s) forEachName(item, f);
    } else if (const Alt * a = dyn_cast<Alt>(re)) {
        for (RE * item : *a) forEachName(item, f);
    } else if (const Rep * r = dyn_cast<Rep>(re)) {
        if (r->getUB() != 0) forEachName(r->getRE(), f);
    }
}

//  Building REs as the elimination needs them, raw as the parser builds them,
//  but without empty sequences, one-item Seqs and Alts, or nested Seqs and
//  Alts.  nullptr stands for the empty set.

bool isEpsilon(const RE * re) {
    return isa<Seq>(re) && cast<Seq>(re)->empty();
}

RE * concat(RE * a, RE * b) {
    if (a == nullptr || b == nullptr) return nullptr;
    if (isEpsilon(a)) return b;
    if (isEpsilon(b)) return a;
    std::vector<RE *> items;
    for (RE * x : {a, b}) {
        if (const Seq * s = dyn_cast<Seq>(x)) items.insert(items.end(), s->begin(), s->end());
        else items.push_back(x);
    }
    return Seq::Create(items.begin(), items.end());
}

RE * alternate(RE * a, RE * b) {
    if (a == nullptr) return b;
    if (b == nullptr) return a;
    std::vector<RE *> items;
    for (RE * x : {a, b}) {
        if (const Alt * s = dyn_cast<Alt>(x)) items.insert(items.end(), s->begin(), s->end());
        else items.push_back(x);
    }
    return Alt::Create(items.begin(), items.end());
}

RE * star(RE * a) {
    if (a == nullptr || isEpsilon(a)) return Seq::Create();
    return Rep::Create(a, 0, Rep::UNBOUNDED_REP);
}

enum class Linearity {Right, Left};

//  The equation of a rule of a cycle: X = Σ coefficient[j] X_j + constant
//  (right-linear) or X = Σ X_j coefficient[j] + constant (left-linear), the
//  X_j the rules of the cycle (by index in the cycle).
struct Equation {
    std::map<unsigned, RE *> coefficient;
    RE * constant = nullptr;
};

class Decomposer {
public:
    Decomposer(const std::map<const Name *, unsigned> & members, Linearity l) : mMembers(members), mLinearity(l) {}
    // false if re is not linear in the direction.
    bool decompose(RE * re, Equation & e) const;
private:
    bool refersToMember(RE * re) const {
        bool found = false;
        forEachName(re, [&](Name * n) {if (mMembers.count(n)) found = true;});
        return found;
    }
    const std::map<const Name *, unsigned> & mMembers;
    const Linearity mLinearity;
};

bool Decomposer::decompose(RE * re, Equation & e) const {
    if (!refersToMember(re)) {
        e.constant = re;
        return true;
    }
    if (Name * n = dyn_cast<Name>(re)) {
        e.coefficient[mMembers.at(n)] = Seq::Create();
        return true;
    }
    if (const Alt * a = dyn_cast<Alt>(re)) {
        for (RE * item : *a) {
            Equation ei;
            if (!decompose(item, ei)) return false;
            for (const auto & c : ei.coefficient) {
                RE *& slot = e.coefficient[c.first];
                slot = alternate(slot, c.second);
            }
            e.constant = alternate(e.constant, ei.constant);
        }
        return true;
    }
    if (const Seq * s = dyn_cast<Seq>(re)) {
        //  Only the last item (right-linear) or the first (left-linear) may refer to the cycle.
        const bool right = mLinearity == Linearity::Right;
        RE * const end = right ? s->back() : s->front();
        std::vector<RE *> rest(right ? s->begin() : s->begin() + 1, right ? s->end() - 1 : s->end());
        for (RE * item : rest) {
            if (refersToMember(item)) return false;
        }
        RE * const others = (rest.size() == 1) ? rest.front() : Seq::Create(rest.begin(), rest.end());
        Equation ee;
        if (!decompose(end, ee)) return false;
        for (const auto & c : ee.coefficient) {
            e.coefficient[c.first] = right ? concat(others, c.second) : concat(c.second, others);
        }
        e.constant = right ? concat(others, ee.constant) : concat(ee.constant, others);
        return true;
    }
    if (const Rep * r = dyn_cast<Rep>(re)) {
        //  An optional item: [X] is X | ε.
        if (r->getUB() != 1) return false;
        if (!decompose(r->getRE(), e)) return false;
        if (r->getLB() == 0) e.constant = alternate(e.constant, Seq::Create());
        return true;
    }
    return false;
}

//  Solves the equations of a cycle: forward elimination (each equation then
//  refers only to the rules after it), then each rule is defined in terms of
//  the Names of the rules after it.
std::vector<RE *> solve(std::vector<Equation> eqs, const std::vector<Name *> & names, const Linearity l) {
    const bool right = l == Linearity::Right;
    // The coefficient c applied to x: c x (right-linear) or x c (left-linear).
    auto apply = [right](RE * c, RE * x) {return right ? concat(c, x) : concat(x, c);};
    const unsigned n = eqs.size();
    for (unsigned i = 0; i < n; ++i) {
        Equation & e = eqs[i];
        //  Arden's lemma: X = A X + B gives X = A* B.
        const auto self = e.coefficient.find(i);
        if (self != e.coefficient.end()) {
            RE * const s = star(self->second);
            e.coefficient.erase(self);
            for (auto & c : e.coefficient) c.second = apply(s, c.second);
            e.constant = apply(s, e.constant);
        }
        //  Substituted in the equations after it.
        for (unsigned k = i + 1; k < n; ++k) {
            const auto f = eqs[k].coefficient.find(i);
            if (f == eqs[k].coefficient.end()) continue;
            RE * const c = f->second;
            eqs[k].coefficient.erase(f);
            for (const auto & ci : e.coefficient) {
                RE *& slot = eqs[k].coefficient[ci.first];
                slot = alternate(slot, apply(c, ci.second));
            }
            eqs[k].constant = alternate(eqs[k].constant, apply(c, e.constant));
        }
    }
    std::vector<RE *> solutions(n);
    for (unsigned i = n; i-- > 0; ) {
        RE * def = eqs[i].constant;
        for (const auto & c : eqs[i].coefficient) {
            def = alternate(def, apply(c.second, names[c.first]));
        }
        solutions[i] = def ? def : Alt::Create();
    }
    return solutions;
}

}

void Grammar::analyze() {
    const unsigned n = mRules.size();
    std::map<const Name *, unsigned> index;
    for (unsigned i = 0; i < n; ++i) index.emplace(mRules[i]->name, i);
    const std::set<const Name *> prose(mProse.begin(), mProse.end());
    std::map<const Name *, std::string> undefined;
    for (const auto & u : mUndefined) undefined.emplace(u.second, u.second->getName());

    //  The references of each rule: to rules of the grammar, and the first
    //  undefined name or prose value used.
    std::vector<std::vector<unsigned>> refs(n);
    std::vector<std::string> ownCause(n);
    for (unsigned i = 0; i < n; ++i) {
        forEachName(mRules[i]->body, [&](Name * name) {
            const auto f = index.find(name);
            if (f != index.end()) {
                if (std::find(refs[i].begin(), refs[i].end(), f->second) == refs[i].end()) refs[i].push_back(f->second);
            } else if (ownCause[i].empty() && mImported.count(name)) {
                const Import & im = mImported.at(name);
                if (im.rule->status == Rule::Status::Unavailable) {
                    ownCause[i] = "depends on " + im.grammar->fullName(*im.rule) + ": " + im.rule->reason;
                }
            } else if (ownCause[i].empty() && prose.count(name)) {
                ownCause[i] = "defined in prose: " + name->getName();
            } else if (ownCause[i].empty() && undefined.count(name)) {
                ownCause[i] = "uses the undefined rule " + name->getName();
            }
        });
    }

    //  The root cause of each unavailable rule: the rule and its reason.
    std::vector<int> rootOf(n, -1);
    std::vector<std::string> rootReason(n);
    auto setUnavailable = [&](unsigned i, int root, const std::string & reason) {
        Rule & r = *mRules[i];
        r.status = Rule::Status::Unavailable;
        rootOf[i] = root;
        if (root == static_cast<int>(i)) {
            r.reason = reason;
            rootReason[i] = reason;
        } else {
            rootReason[i] = rootReason[root];
        }
    };
    auto dependencyReason = [&](unsigned dep) {
        const unsigned root = rootOf[dep];
        std::string reason = "depends on " + fullName(*mRules[dep]);
        if (root != dep) reason += ", unavailable through " + fullName(*mRules[root]);
        return reason + ": " + rootReason[root];
    };

    //  Tarjan's algorithm: the strongly connected components, each after the
    //  components it refers to.
    std::vector<int> order(n, -1), low(n, 0);
    std::vector<bool> onStack(n, false);
    std::vector<unsigned> stack;
    std::vector<std::vector<unsigned>> components;
    int counter = 0;
    std::function<void (unsigned)> connect = [&](unsigned v) {
        order[v] = low[v] = counter++;
        stack.push_back(v);
        onStack[v] = true;
        for (unsigned w : refs[v]) {
            if (order[w] < 0) {
                connect(w);
                low[v] = std::min(low[v], low[w]);
            } else if (onStack[w]) {
                low[v] = std::min(low[v], order[w]);
            }
        }
        if (low[v] == order[v]) {
            std::vector<unsigned> component;
            unsigned w;
            do {
                w = stack.back();
                stack.pop_back();
                onStack[w] = false;
                component.push_back(w);
            } while (w != v);
            std::sort(component.begin(), component.end());
            components.push_back(std::move(component));
        }
    };
    for (unsigned v = 0; v < n; ++v) {
        if (order[v] < 0) connect(v);
    }

    for (const std::vector<unsigned> & component : components) {
        const std::set<unsigned> members(component.begin(), component.end());
        const bool cyclic = component.size() > 1 ||
            std::find(refs[component[0]].begin(), refs[component[0]].end(), component[0]) != refs[component[0]].end();
        //  An undefined name, a prose value, or an unavailable rule outside the
        //  component makes the whole component unavailable.
        int cause = -1;
        std::string reason;
        for (unsigned i : component) {
            if (!ownCause[i].empty()) {
                cause = i;
                reason = ownCause[i];
                break;
            }
        }
        if (cause >= 0) {
            setUnavailable(cause, cause, reason);
            for (unsigned i : component) {
                if (static_cast<int>(i) != cause) {
                    setUnavailable(i, cause, "");
                    mRules[i]->reason = dependencyReason(cause);
                }
            }
            continue;
        }
        int unavailableDep = -1;
        for (unsigned i : component) {
            for (unsigned w : refs[i]) {
                if (!members.count(w) && rootOf[w] >= 0) {
                    unavailableDep = w;
                    break;
                }
            }
            if (unavailableDep >= 0) break;
        }
        if (unavailableDep >= 0) {
            for (unsigned i : component) {
                setUnavailable(i, rootOf[unavailableDep], "");
                mRules[i]->reason = dependencyReason(unavailableDep);
            }
            continue;
        }
        if (!cyclic) {
            Rule & r = *mRules[component[0]];
            r.name->setDefinition(r.body);
            r.status = Rule::Status::Direct;
            continue;
        }
        //  A cycle: right-linear, else left-linear, else unavailable.
        std::map<const Name *, unsigned> position;
        std::vector<Name *> names;
        for (unsigned k = 0; k < component.size(); ++k) {
            position.emplace(mRules[component[k]]->name, k);
            names.push_back(mRules[component[k]]->name);
        }
        bool solved = false;
        for (const Linearity l : {Linearity::Right, Linearity::Left}) {
            const Decomposer d(position, l);
            std::vector<Equation> eqs(component.size());
            bool linear = true;
            for (unsigned k = 0; linear && k < component.size(); ++k) {
                linear = d.decompose(mRules[component[k]]->body, eqs[k]);
            }
            if (!linear) continue;
            const std::vector<RE *> solutions = solve(std::move(eqs), names, l);
            for (unsigned k = 0; k < component.size(); ++k) {
                Rule & r = *mRules[component[k]];
                r.name->setDefinition(solutions[k]);
                r.status = (l == Linearity::Right) ? Rule::Status::RightLinear : Rule::Status::LeftLinear;
            }
            solved = true;
            break;
        }
        if (solved) continue;
        //  The reason: a shortest cycle from the first rule of the component.
        const unsigned first = component[0];
        std::map<unsigned, unsigned> parent;
        std::deque<unsigned> queue{first};
        bool closed = false;
        unsigned last = first;
        while (!queue.empty() && !closed) {
            const unsigned v = queue.front();
            queue.pop_front();
            for (unsigned w : refs[v]) {
                if (!members.count(w)) continue;
                if (w == first) {
                    closed = true;
                    last = v;
                    break;
                }
                if (!parent.count(w)) {
                    parent.emplace(w, v);
                    queue.push_back(w);
                }
            }
        }
        std::vector<unsigned> path{first};
        for (unsigned v = last; v != first; v = parent.at(v)) path.insert(path.begin() + 1, v);
        std::string cycle;
        for (unsigned v : path) cycle += mRules[v]->spelling + " → ";
        cycle += mRules[first]->spelling;
        const std::string why = "recursion " + cycle + " is neither left- nor right-linear";
        for (unsigned i : component) {
            if (i == first) {
                setUnavailable(i, i, why);
            } else {
                setUnavailable(i, first, "");
                mRules[i]->reason = dependencyReason(first);
            }
        }
    }
}

}
}
