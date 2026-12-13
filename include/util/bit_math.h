/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

// Integer base-2 logarithms and powers of two, with the meanings of the
// Boost.Intrusive functions of the same names (boost/intrusive/detail/math.hpp,
// a private Boost header) that Parabix used before.  (llvm/Support/MathExtras.h
// differs: isPowerOf2_64(0) is false.)

#include <cassert>
#include <cstddef>
#include <llvm/ADT/bit.h>

namespace util {

static_assert(sizeof(std::size_t) == sizeof(uint64_t), "Parabix targets 64-bit systems");

// Whether x is a power of two; also true of 0 (as Boost's is_pow2).
inline bool is_pow2(const std::size_t x) {
    return (x & (x - 1)) == 0;
}

// The position of the highest bit of x: floor(log2(x)), for x > 0.  (In a
// release build, 0 gives SIZE_MAX, as Boost's did on arm64.)
inline std::size_t floor_log2(const std::size_t x) {
    assert (x > 0 && "floor_log2(0) is undefined");
    return std::size_t{63} - static_cast<std::size_t>(llvm::countl_zero(static_cast<uint64_t>(x)));
}

// ceil(log2(x)), for x > 0.
inline std::size_t ceil_log2(const std::size_t x) {
    return floor_log2(x) + (is_pow2(x) ? 0 : 1);
}

// The least power of two >= x, for x > 0.
inline std::size_t ceil_pow2(const std::size_t x) {
    return std::size_t{1} << ceil_log2(x);
}

} // namespace util
