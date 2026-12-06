/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Internal to the ldml library: a slab allocator for the automata of the
//  analyses of rules (transform_rules_overlap.cpp,
//  transform_rules_disambiguate.cpp), whose objects are never freed one by
//  one.  An arena is released all at once, when the automata allocated in it
//  are no longer used (ScratchScope).

#pragma once

#include <llvm/Support/Allocator.h>
#include <cstddef>
#include <type_traits>

namespace ldml {

using NFAArena = llvm::BumpPtrAllocatorImpl<llvm::MallocAllocator, 64 * 1024>;

//  A standard allocator over an arena: deallocation does nothing.  Copies of
//  containers use the arena of the original; moves take it along.
template <typename T>
struct ArenaAllocator {
    using value_type = T;
    using propagate_on_container_move_assignment = std::true_type;
    NFAArena * arena;
    explicit ArenaAllocator(NFAArena & a) noexcept : arena(&a) {}
    template <typename U> ArenaAllocator(const ArenaAllocator<U> & other) noexcept : arena(other.arena) {}
    T * allocate(std::size_t n) {return static_cast<T *>(arena->Allocate(n * sizeof(T), llvm::Align(alignof(T))));}
    void deallocate(T *, std::size_t) noexcept {}
    template <typename U> bool operator==(const ArenaAllocator<U> & other) const noexcept {return arena == other.arena;}
    template <typename U> bool operator!=(const ArenaAllocator<U> & other) const noexcept {return arena != other.arena;}
};

//  Releases an arena at the end of a scope.  It is declared before the
//  objects of the scope that use the arena, so that it is destroyed after
//  them.
struct ScratchScope {
    NFAArena & arena;
    ~ScratchScope() {arena.Reset();}
};

}
