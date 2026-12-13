/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  unicode_set: UnicodeSet's insertions and set operations on random sets,
//  compared with a bit-vector reference.  Ranges are short (within a quad of 32
//  codepoints), long (across many quads), whole quads, or at the top of the
//  codepoint space, so that insertions meet Empty, Mixed and Full runs.
//  (A range spanning several quads inserted into a nonempty set once took
//  the quad after the last one: case-insensitive [а-я] lost Р-Я.)

#include <ucd/core/unicode_set.h>
#include <cstdio>
#include <random>
#include <vector>

using namespace UCD;

using Bits = std::vector<bool>;

static Bits bits(const UnicodeSet & s) {
    Bits b(UNICODE_MAX + 1, false);
    for (const auto & i : s) {
        for (codepoint_t c = i.first; c <= i.second; ++c) b[c] = true;
    }
    return b;
}

static void randomRange(std::mt19937 & g, codepoint_t & lo, codepoint_t & hi) {
    const codepoint_t N = 0x2000;
    switch (g() % 4) {
        case 0: lo = g() % N; hi = lo + g() % 40; break;
        case 1: lo = g() % N; hi = lo + g() % 2000; break;
        case 2: lo = (g() % (N / 32)) * 32; hi = lo + 32 * (1 + g() % 10) - 1; break;
        default: lo = UNICODE_MAX - g() % 3000; hi = UNICODE_MAX - g() % 3; if (lo > hi) std::swap(lo, hi);
    }
    if (hi > UNICODE_MAX) hi = UNICODE_MAX;
}

static UnicodeSet randomSet(std::mt19937 & g, Bits & ref) {
    UnicodeSet s;
    ref.assign(UNICODE_MAX + 1, false);
    const unsigned n = 1 + g() % 10;
    for (unsigned k = 0; k < n; ++k) {
        codepoint_t lo, hi;
        randomRange(g, lo, hi);
        if (lo == hi && (g() % 2)) s.insert(lo); else s.insert_range(lo, hi);
        for (codepoint_t c = lo; c <= hi; ++c) ref[c] = true;
    }
    return s;
}

int main() {
    std::mt19937 g(20261212);
    unsigned failures = 0;
    auto check = [&](const char * what, unsigned t, const Bits & got, const Bits & expected) {
        if (got != expected) {
            if (failures < 10) std::printf("FAIL: %s, case %u\n", what, t);
            ++failures;
        }
    };
    const unsigned cases = 400;
    for (unsigned t = 0; t < cases; ++t) {
        Bits a, b;
        UnicodeSet A = randomSet(g, a);
        UnicodeSet B = randomSet(g, b);
        check("insert_range", t, bits(A), a);
        Bits u(a.size()), i(a.size()), d(a.size()), x(a.size()), n(a.size());
        for (size_t c = 0; c < a.size(); ++c) {
            u[c] = a[c] || b[c]; i[c] = a[c] && b[c]; d[c] = a[c] && !b[c]; x[c] = a[c] != b[c]; n[c] = !a[c];
        }
        check("operator+", t, bits(A + B), u);
        check("operator&", t, bits(A & B), i);
        check("operator-", t, bits(A - B), d);
        check("operator^", t, bits(A ^ B), x);
        check("operator~", t, bits(~A), n);
        UnicodeSet C(A);
        C.insert(B);
        check("insert(UnicodeSet)", t, bits(C), u);
    }
    std::printf("unicode_set: %u cases, %u failures\n", cases, failures);
    return failures ? 1 : 0;
}
