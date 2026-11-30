/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Tests of HangulNameWriter with ExtendLength.
//
//  The text is pseudo-random UTF-8: ASCII letters, 2- and 3-byte filler characters,
//  and characters of one NameKind, drawn from AlgorithmicCodepointSet(kind) (an
//  interval at random, then a codepoint in it).  Each character of the kind has the
//  output length of its name; every other byte has output length 1.  The test
//  computes, in C++, the scan stream (marking the first or last byte of each character
//  of the kind) and the cumulative output lengths (output ends); ExtendLength makes a
//  zero-filled byte stream of that length, and the name writer fills in the names.  The
//  expected output is 0 except for the names, "\N{" + AlgorithmicName(cp) + "}" from
//  ucd/algo/name_algorithms.
//
//  Cases: the three basis modes (UTF-8 with the first byte marked, LookAhead, or the
//  last, Advance; and a 21-bit basis, UTF8_Decoder output at the first byte of each
//  character), and items with 100000-byte outputs (buffer expansion).

#include <testing/testing.h>
#include <kernel/unicode/naming.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/streamutils/extend_length.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/streamutils/stream_select.h>
#include <kernel/pipeline/program_builder.h>
#include <ucd/algo/name_algorithms.h>

using namespace kernel;
using namespace testing;
using namespace UnicodeNames;
namespace su = kernel::streamutils;

struct NameData {
    std::vector<uint8_t> text;
    std::vector<uint8_t> scan;       // 0 or 1 per byte
    std::vector<uint64_t> outEnd;
    std::vector<uint8_t> expected;
};

static void appendUTF8(std::vector<uint8_t> & s, uint32_t cp) {
    if (cp < 0x80) {
        s.push_back(cp);
    } else if (cp < 0x800) {
        s.push_back(0xC0 | (cp >> 6));
        s.push_back(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        s.push_back(0xE0 | (cp >> 12));
        s.push_back(0x80 | ((cp >> 6) & 0x3F));
        s.push_back(0x80 | (cp & 0x3F));
    } else {
        s.push_back(0xF0 | (cp >> 18));
        s.push_back(0x80 | ((cp >> 12) & 0x3F));
        s.push_back(0x80 | ((cp >> 6) & 0x3F));
        s.push_back(0x80 | (cp & 0x3F));
    }
}

// gapEvery > 0: every gapEvery-th character, if not of the kind, has an output of
// gapLength zero bytes, so that one item extends the output far past a segment.
static NameData makeData(NameKind kind, size_t chars, uint64_t seed, bool markLast,
                         size_t gapEvery = 0, size_t gapLength = 0) {
    std::vector<UCD::interval_t> intervals;
    for (const auto & range : AlgorithmicCodepointSet(kind)) {
        intervals.push_back(range);
    }
    NameData d;
    uint64_t x = seed;
    uint64_t end = 0;
    for (size_t i = 0; i < chars; ++i) {
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        const unsigned choice = (x >> 33) % 10;
        const uint64_t r = (x >> 20);
        uint32_t cp;
        bool named = false;
        if (choice < 5) {
            cp = 'a' + r % 26;
        } else if (choice < 8) {
            const auto & range = intervals[r % intervals.size()];
            cp = range.first + (r >> 16) % (range.second - range.first + 1);
            named = true;
        } else if (choice == 8) {
            cp = 0xE9;
        } else {
            cp = 0x4E2D;
        }
        std::vector<uint8_t> u8;
        appendUTF8(u8, cp);
        const std::string name = named ? "\\N{" + AlgorithmicName(cp) + "}" : "";
        for (size_t j = 0; j < u8.size(); ++j) {
            d.text.push_back(u8[j]);
            const bool marked = named && (markLast ? j + 1 == u8.size() : j == 0);
            d.scan.push_back(marked ? 1 : 0);
            if (!named) {
                const size_t length = (gapEvery && i % gapEvery == 0) ? gapLength : 1;
                end += length;
                d.expected.insert(d.expected.end(), length, 0);
            } else if (marked) {
                end += name.size();
                d.expected.insert(d.expected.end(), name.begin(), name.end());
            }
            d.outEnd.push_back(end);
        }
    }
    return d;
}

static StreamSet * scanStream(kernel::ProgramBuilder & P, StreamSet * scanBytes) {
    StreamSet * const scanBasis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(scanBytes, scanBasis);
    return su::Select(P, scanBasis, 0);
}

enum class BasisMode { U8LookAhead, U8Advance, U21 };

// The names of the characters of the kind, in a zero-filled byte stream of the output
// length.
static StreamSet * writeNames(kernel::ProgramBuilder & P, NameKind kind, BasisMode mode,
                              StreamSet * text, StreamSet * scanBytes, StreamSet * outEnd) {
    StreamSet * basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    if (mode == BasisMode::U21) {
        StreamSet * const u21 = P.CreateStreamSet(21, 1);
        P.CreateKernelCall<UTF8_Decoder>(basis, u21, pablo::BitMovementMode::LookAhead);
        basis = u21;
    }
    const auto movement = (mode == BasisMode::U8Advance) ? pablo::BitMovementMode::Advance
                                                         : pablo::BitMovementMode::LookAhead;
    StreamSet * const zeroes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ExtendLength>(outEnd, zeroes);
    StreamSet * const named = P.CreateStreamSet(1, 8);
    StreamSet * const scan = scanStream(P, scanBytes);
    assert (kind == Hangul);
    P.CreateKernelCall<HangulNameWriter>(scan, basis, outEnd, zeroes, named, movement);
    return named;
}

static const size_t Chars = 6007;

#define NAME_CASE(NAME, KIND, MODE, SEED, ...)                                                       \
static NameData NAME##_data = makeData(KIND, Chars, SEED, MODE == BasisMode::U8Advance, ##__VA_ARGS__); \
auto NAME##_text = IntStream<uint8_t>(std::vector<uint8_t>(NAME##_data.text));                       \
auto NAME##_scan = IntStream<uint8_t>(std::vector<uint8_t>(NAME##_data.scan));                       \
auto NAME##_end = IntStream<uint64_t>(std::vector<uint64_t>(NAME##_data.outEnd));                    \
auto NAME##_expected = IntStream<uint8_t>(std::vector<uint8_t>(NAME##_data.expected));               \
TEST_CASE(NAME, NAME##_text, NAME##_scan, NAME##_end, NAME##_expected) {                             \
    AssertEQ(P, writeNames(P, KIND, MODE, Input<0>(T), Input<1>(T), Input<2>(T)), Input<3>(T));      \
}

NAME_CASE(hangul_u8_lookahead, Hangul, BasisMode::U8LookAhead, 7)
NAME_CASE(hangul_u8_advance, Hangul, BasisMode::U8Advance, 11)
NAME_CASE(hangul_u21, Hangul, BasisMode::U21, 7)
NAME_CASE(hangul_large_gaps, Hangul, BasisMode::U8LookAhead, 13, 500, 100000)

RUN_TESTS(
    CASE(hangul_u8_lookahead),
    CASE(hangul_u8_advance),
    CASE(hangul_u21),
    CASE(hangul_large_gaps),
)
