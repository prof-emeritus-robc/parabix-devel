/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Tests of CumulativeSumKernel: exclusive prefix sums of N x iW streams into
//  N x i64 streams, for W = 8, 16, 32 and 64.  The data is pseudo-random, with
//  lengths that are not multiples of the block width and that span several
//  blocks and segments; the 64-bit case includes large values, so the sums wrap
//  modulo 2^64.

#include <testing/testing.h>
#include <kernel/streamutils/cumulative_sum.h>

using namespace kernel;
using namespace testing;

template<typename I>
static std::vector<I> randomValues(size_t length, uint64_t seed, unsigned shift) {
    std::vector<I> v(length);
    uint64_t x = seed;
    for (auto & e : v) {
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        e = static_cast<I>(x >> shift);
    }
    return v;
}

template<typename I>
static std::vector<uint64_t> exclusiveSums(const std::vector<I> & v) {
    std::vector<uint64_t> r(v.size());
    uint64_t total = 0;
    for (size_t i = 0; i < v.size(); ++i) {
        r[i] = total;
        total += static_cast<uint64_t>(v[i]);
    }
    return r;
}

#define CUMULATIVE_SUM_CASE(NAME, TYPE, LEN, SHIFT)                                                     \
static const std::vector<TYPE> NAME##_in[2] = {                                                         \
    randomValues<TYPE>(LEN, 1, SHIFT), randomValues<TYPE>(LEN, 2, SHIFT)};                               \
static const std::vector<uint64_t> NAME##_out[2] = {                                                    \
    exclusiveSums(NAME##_in[0]), exclusiveSums(NAME##_in[1])};                                           \
auto NAME##_i = IntStreamSet<TYPE>(NAME##_in);                                                          \
auto NAME##_e = IntStreamSet<uint64_t>(NAME##_out);                                                     \
TEST_CASE(NAME, NAME##_i, NAME##_e) {                                                                   \
    StreamSet * const sums = P.CreateStreamSet(2, 64);                                                  \
    P.CreateKernelCall<CumulativeSumKernel>(Input<0>(T), sums);                                         \
    AssertEQ(P, sums, Input<1>(T));                                                                     \
}

CUMULATIVE_SUM_CASE(sum_short_i8, uint8_t, 7, 56)
CUMULATIVE_SUM_CASE(sum_i8, uint8_t, 20011, 56)
CUMULATIVE_SUM_CASE(sum_i16, uint16_t, 20011, 48)
CUMULATIVE_SUM_CASE(sum_i32, uint32_t, 20011, 32)
CUMULATIVE_SUM_CASE(sum_i64, uint64_t, 20011, 0)

RUN_TESTS(
    CASE(sum_short_i8),
    CASE(sum_i8),
    CASE(sum_i16),
    CASE(sum_i32),
    CASE(sum_i64),
)
