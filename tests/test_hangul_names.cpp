/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Tests of HangulNameWriter with ExtendLength.  The text is pseudo-random UTF-8:
//  ASCII letters, Hangul syllables (all of U+AC00..U+D7A3 can occur), and 2- and
//  3-byte non-Hangul characters.  Each Hangul syllable has the output length of its
//  name, \N{HANGUL SYLLABLE ...}; every other byte has output length 1.  The test
//  computes, in C++, the scan stream and the cumulative output lengths (output ends);
//  ExtendLength makes a zero-filled byte stream of that length, and HangulNameWriter
//  fills in the names.  The expected output is 0 except for the names, which come
//  from ucd/algo/name_algorithms.
//
//  Cases: a UTF-8 basis with the first byte marked (LookAhead) or the last (Advance),
//  and a 21-bit basis (UTF8_Decoder output, at the first byte of each character).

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
namespace su = kernel::streamutils;

struct HangulData {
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
    } else {
        s.push_back(0xE0 | (cp >> 12));
        s.push_back(0x80 | ((cp >> 6) & 0x3F));
        s.push_back(0x80 | (cp & 0x3F));
    }
}

// gapEvery > 0: every gapEvery-th character, if not a Hangul syllable, has an output
// of gapLength zero bytes, so that one item extends the output far past a segment.
static HangulData makeData(size_t chars, uint64_t seed, bool markLast, size_t gapEvery = 0, size_t gapLength = 0) {
    HangulData d;
    uint64_t x = seed;
    uint64_t end = 0;
    for (size_t i = 0; i < chars; ++i) {
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        const unsigned kind = (x >> 33) % 10;
        const unsigned r = (x >> 40);
        uint32_t cp;
        if (kind < 5) {
            cp = 'a' + r % 26;
        } else if (kind < 8) {
            cp = 0xAC00 + r % 11172;
        } else if (kind == 8) {
            cp = 0xE9;
        } else {
            cp = 0x4E2D;
        }
        std::vector<uint8_t> u8;
        appendUTF8(u8, cp);
        const bool hangul = cp >= 0xAC00 && cp <= 0xD7A3;
        const std::string name = hangul ? "\\N{" + UnicodeNames::AlgorithmicName(cp) + "}" : "";
        for (size_t j = 0; j < u8.size(); ++j) {
            d.text.push_back(u8[j]);
            const bool marked = hangul && (markLast ? j + 1 == u8.size() : j == 0);
            d.scan.push_back(marked ? 1 : 0);
            if (!hangul) {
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

static const size_t Chars = 6007;

static HangulData firstMarked = makeData(Chars, 7, false);
static HangulData lastMarked = makeData(Chars, 11, true);
static HangulData largeGaps = makeData(Chars, 13, false, 500, 100000);

static StreamSet * scanStream(kernel::ProgramBuilder & P, StreamSet * scanBytes) {
    StreamSet * const scanBasis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(scanBytes, scanBasis);
    return su::Select(P, scanBasis, 0);
}

// The names of the Hangul syllables of the text, in a zero-filled byte stream of the
// output length.
static StreamSet * writeNames(kernel::ProgramBuilder & P, StreamSet * scanBytes, StreamSet * basis,
                              StreamSet * outEnd, pablo::BitMovementMode mode) {
    StreamSet * const zeroes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ExtendLength>(outEnd, zeroes);
    StreamSet * const named = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<HangulNameWriter>(scanStream(P, scanBytes), basis, outEnd, zeroes, named, mode);
    return named;
}

auto u8_lookahead_text = IntStream<uint8_t>(std::vector<uint8_t>(firstMarked.text));
auto u8_lookahead_scan = IntStream<uint8_t>(std::vector<uint8_t>(firstMarked.scan));
auto u8_lookahead_end = IntStream<uint64_t>(std::vector<uint64_t>(firstMarked.outEnd));
auto u8_lookahead_expected = IntStream<uint8_t>(std::vector<uint8_t>(firstMarked.expected));

TEST_CASE(u8_lookahead, u8_lookahead_text, u8_lookahead_scan, u8_lookahead_end, u8_lookahead_expected) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(Input<0>(T), basis);
    AssertEQ(P, writeNames(P, Input<1>(T), basis, Input<2>(T), pablo::BitMovementMode::LookAhead), Input<3>(T));
}

auto u8_advance_text = IntStream<uint8_t>(std::vector<uint8_t>(lastMarked.text));
auto u8_advance_scan = IntStream<uint8_t>(std::vector<uint8_t>(lastMarked.scan));
auto u8_advance_end = IntStream<uint64_t>(std::vector<uint64_t>(lastMarked.outEnd));
auto u8_advance_expected = IntStream<uint8_t>(std::vector<uint8_t>(lastMarked.expected));

TEST_CASE(u8_advance, u8_advance_text, u8_advance_scan, u8_advance_end, u8_advance_expected) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(Input<0>(T), basis);
    AssertEQ(P, writeNames(P, Input<1>(T), basis, Input<2>(T), pablo::BitMovementMode::Advance), Input<3>(T));
}

auto u21_text = IntStream<uint8_t>(std::vector<uint8_t>(firstMarked.text));
auto u21_scan = IntStream<uint8_t>(std::vector<uint8_t>(firstMarked.scan));
auto u21_end = IntStream<uint64_t>(std::vector<uint64_t>(firstMarked.outEnd));
auto u21_expected = IntStream<uint8_t>(std::vector<uint8_t>(firstMarked.expected));

TEST_CASE(u21, u21_text, u21_scan, u21_end, u21_expected) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(Input<0>(T), basis);
    StreamSet * const u21 = P.CreateStreamSet(21, 1);
    P.CreateKernelCall<UTF8_Decoder>(basis, u21, pablo::BitMovementMode::LookAhead);
    AssertEQ(P, writeNames(P, Input<1>(T), u21, Input<2>(T), pablo::BitMovementMode::LookAhead), Input<3>(T));
}

auto large_gaps_text = IntStream<uint8_t>(std::vector<uint8_t>(largeGaps.text));
auto large_gaps_scan = IntStream<uint8_t>(std::vector<uint8_t>(largeGaps.scan));
auto large_gaps_end = IntStream<uint64_t>(std::vector<uint64_t>(largeGaps.outEnd));
auto large_gaps_expected = IntStream<uint8_t>(std::vector<uint8_t>(largeGaps.expected));

// Items whose output (100000 bytes) is far longer than a segment of the buffer.
TEST_CASE(large_gaps, large_gaps_text, large_gaps_scan, large_gaps_end, large_gaps_expected) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(Input<0>(T), basis);
    AssertEQ(P, writeNames(P, Input<1>(T), basis, Input<2>(T), pablo::BitMovementMode::LookAhead), Input<3>(T));
}

RUN_TESTS(
    CASE(u8_lookahead),
    CASE(u8_advance),
    CASE(u21),
    CASE(large_gaps),
)
