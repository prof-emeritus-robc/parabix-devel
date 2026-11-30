/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Tests of HangulNameWriter, CodepointNameWriter and NameLookupWriter with ExtendLength.
//
//  The text is pseudo-random UTF-8: ASCII letters, 2- and 3-byte filler characters,
//  and characters of one NameKind, drawn from AlgorithmicCodepointSet(kind), or
//  individually named characters (Lookup), drawn from NameLookupWriter::IndividuallyNamed()
//  (an interval at random, then a codepoint in it).  Each character of the kind has the
//  output length of its name; every other byte has output length 1.  The test
//  computes, in C++, the scan stream (marking the first or last byte of each character
//  of the kind) and the cumulative output lengths (output ends); ExtendLength makes a
//  zero-filled byte stream of that length, and the name writer fills in the names.  The
//  expected output is 0 except for the names, "\N{" + AlgorithmicName(cp) + "}" from
//  ucd/algo/name_algorithms, or "\N{" + the Name property of cp + "}" for Lookup.
//
//  Cases: the three basis modes (UTF-8 with the first byte marked, LookAhead, or the
//  last, Advance; and a 21-bit basis, UTF8_Decoder output at the first byte of each
//  character), several kinds (1- to 4-byte characters; 4, 5 and 6 hexadecimal
//  digits; names and <...> labels), and items with 100000-byte outputs (buffer
//  expansion).  Surrogates are not tested: they cannot be encoded in UTF-8.

#include <testing/testing.h>
#include <kernel/unicode/naming.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/streamutils/extend_length.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/streamutils/stream_select.h>
#include <kernel/streamutils/deletion.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/pipeline/program_builder.h>
#include <ucd/algo/name_algorithms.h>
#include <ucd/data/PropertyAliases.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>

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

// The characters named by lookup in the Name property, as a pseudo NameKind.
static const int Lookup = -1;

static const UCD::UnicodeSet & namedSet(int kind) {
    return (kind == Lookup) ? NameLookupWriter::IndividuallyNamed() : AlgorithmicCodepointSet(static_cast<NameKind>(kind));
}

static std::string nameOf(int kind, UCD::codepoint_t cp) {
    if (kind == Lookup) {
        auto names = llvm::cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::na));
        return "\\N{" + names->GetStringValue(cp) + "}";
    }
    return "\\N{" + AlgorithmicName(cp) + "}";
}

// gapEvery > 0: every gapEvery-th character, if not of the kind, has an output of
// gapLength zero bytes, so that one item extends the output far past a segment.
static NameData makeData(int kind, size_t chars, uint64_t seed, bool markLast,
                         size_t gapEvery = 0, size_t gapLength = 0) {
    std::vector<UCD::interval_t> intervals;
    for (const auto & range : namedSet(kind)) {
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
        const std::string name = named ? nameOf(kind, cp) : "";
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
static StreamSet * writeNames(kernel::ProgramBuilder & P, int kind, BasisMode mode,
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
    if (kind == Lookup) {
        P.CreateKernelCall<NameLookupWriter>(scan, basis, outEnd, zeroes, named, movement);
    } else if (kind == Hangul) {
        P.CreateKernelCall<HangulNameWriter>(scan, basis, outEnd, zeroes, named, movement);
    } else if (kind == ASCII_Small_Letter || kind == ASCII_Capital_Letter || kind == ASCII_Digit) {
        P.CreateKernelCall<AsciiCharNameWriter>(static_cast<NameKind>(kind), scan, basis, outEnd, zeroes, named, movement);
    } else {
        P.CreateKernelCall<CodepointNameWriter>(static_cast<NameKind>(kind), scan, basis, outEnd, zeroes, named, movement);
    }
    return named;
}

static const size_t Chars = 6007;

// GAP_EVERY, GAP_LENGTH: as for makeData (0, 0: no gaps).
#define NAME_CASE(NAME, KIND, MODE, SEED, GAP_EVERY, GAP_LENGTH)                                                       \
static NameData NAME##_data = makeData(KIND, Chars, SEED, MODE == BasisMode::U8Advance, GAP_EVERY, GAP_LENGTH); \
auto NAME##_text = IntStream<uint8_t>(std::vector<uint8_t>(NAME##_data.text));                       \
auto NAME##_scan = IntStream<uint8_t>(std::vector<uint8_t>(NAME##_data.scan));                       \
auto NAME##_end = IntStream<uint64_t>(std::vector<uint64_t>(NAME##_data.outEnd));                    \
auto NAME##_expected = IntStream<uint8_t>(std::vector<uint8_t>(NAME##_data.expected));               \
TEST_CASE(NAME, NAME##_text, NAME##_scan, NAME##_end, NAME##_expected) {                             \
    AssertEQ(P, writeNames(P, KIND, MODE, Input<0>(T), Input<1>(T), Input<2>(T)), Input<3>(T));      \
}

NAME_CASE(hangul_u8_lookahead, Hangul, BasisMode::U8LookAhead, 7, 0, 0)
NAME_CASE(hangul_u8_advance, Hangul, BasisMode::U8Advance, 11, 0, 0)
NAME_CASE(hangul_u21, Hangul, BasisMode::U21, 7, 0, 0)
NAME_CASE(hangul_large_gaps, Hangul, BasisMode::U8LookAhead, 13, 500, 100000)
NAME_CASE(ascii_small_letter_u8_lookahead, ASCII_Small_Letter, BasisMode::U8LookAhead, 73, 0, 0)
NAME_CASE(ascii_small_letter_u8_advance, ASCII_Small_Letter, BasisMode::U8Advance, 79, 0, 0)
NAME_CASE(ascii_small_letter_u21, ASCII_Small_Letter, BasisMode::U21, 83, 0, 0)
NAME_CASE(ascii_capital_letter_u8_lookahead, ASCII_Capital_Letter, BasisMode::U8LookAhead, 89, 0, 0)
NAME_CASE(ascii_capital_letter_u8_advance, ASCII_Capital_Letter, BasisMode::U8Advance, 97, 0, 0)
NAME_CASE(ascii_capital_letter_u21, ASCII_Capital_Letter, BasisMode::U21, 101, 0, 0)
NAME_CASE(ascii_digit_u8_lookahead, ASCII_Digit, BasisMode::U8LookAhead, 103, 0, 0)
NAME_CASE(ascii_digit_u8_advance, ASCII_Digit, BasisMode::U8Advance, 107, 0, 0)
NAME_CASE(ascii_digit_u21, ASCII_Digit, BasisMode::U21, 109, 0, 0)
NAME_CASE(cjk_u8_lookahead, CJK_Unified, BasisMode::U8LookAhead, 17, 0, 0)
NAME_CASE(cjk_compat_u8_advance, CJK_Compat, BasisMode::U8Advance, 19, 0, 0)
NAME_CASE(control_u8_advance, Control, BasisMode::U8Advance, 23, 0, 0)
NAME_CASE(control_u8_lookahead, Control, BasisMode::U8LookAhead, 29, 0, 0)
NAME_CASE(private_use_u21, PrivateUse, BasisMode::U21, 31, 0, 0)
NAME_CASE(noncharacter_u8_advance, Noncharacter, BasisMode::U8Advance, 37, 0, 0)
NAME_CASE(reserved_u8_lookahead, Reserved, BasisMode::U8LookAhead, 41, 0, 0)
NAME_CASE(tangut_u21, Tangut, BasisMode::U21, 43, 0, 0)
NAME_CASE(jurchen_u8_advance, Jurchen, BasisMode::U8Advance, 67, 0, 0)
NAME_CASE(small_seal_u8_lookahead, SmallSeal, BasisMode::U8LookAhead, 71, 0, 0)
NAME_CASE(lookup_u8_lookahead, Lookup, BasisMode::U8LookAhead, 47, 0, 0)
NAME_CASE(lookup_u8_advance, Lookup, BasisMode::U8Advance, 53, 0, 0)
NAME_CASE(lookup_u21, Lookup, BasisMode::U21, 59, 0, 0)
NAME_CASE(lookup_large_gaps, Lookup, BasisMode::U8Advance, 61, 500, 100000)

// UnicodeNamePipeline: the name of every character of a text, through the 21-bit basis
// of one position per character (as in xlit's Unicode mode).
static std::string fullName(UCD::codepoint_t cp) {
    std::string name = AlgorithmicName(cp);
    if (name.empty()) {
        name = llvm::cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::na))->GetStringValue(cp);
    }
    return "\\N{" + name + "}";
}

static std::vector<uint8_t> namesOf(const std::vector<uint32_t> & cps) {
    std::vector<uint8_t> out;
    for (auto cp : cps) {
        const std::string n = fullName(cp);
        out.insert(out.end(), n.begin(), n.end());
    }
    return out;
}

static std::vector<uint8_t> utf8Of(const std::vector<uint32_t> & cps) {
    std::vector<uint8_t> out;
    for (auto cp : cps) appendUTF8(out, cp);
    return out;
}

static std::vector<uint32_t> pipelineASCII(1000, 'a');
static std::vector<uint32_t> pipelineMixed = [] {
    std::vector<uint32_t> cps;
    uint64_t x = 97;
    for (unsigned i = 0; i < 20000; i++) {
        x = x * 6364136223846793005ULL + 1442695040888963407ULL;
        uint32_t cp = (x >> 24) % 0x110000;
        if (cp >= 0xD800 && cp <= 0xDFFF) cp = 'z';
        cps.push_back(((x >> 60) & 1) ? cp : 'a' + (x >> 40) % 26);
    }
    return cps;
}();

static StreamSet * namePipeline(kernel::ProgramBuilder & P, StreamSet * text) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    StreamSet * const u21indexed = P.CreateStreamSet(21, 1);
    P.CreateKernelCall<UTF8_Decoder>(basis, u21indexed);
    StreamSet * const u8index = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<UTF8_index>(basis, u8index);
    StreamSet * const u21 = P.CreateStreamSet(21, 1);
    FilterByMask(P, u8index, u21indexed, u21);
    StreamSet * const names = P.CreateStreamSet(1, 8);
    UnicodeNamePipeline(P, u21, names);
    return names;
}

auto pipeline_ascii_text = IntStream<uint8_t>(utf8Of(pipelineASCII));
auto pipeline_ascii_expected = IntStream<uint8_t>(namesOf(pipelineASCII));
TEST_CASE(pipeline_ascii, pipeline_ascii_text, pipeline_ascii_expected) {
    AssertEQ(P, namePipeline(P, Input<0>(T)), Input<1>(T));
}

auto pipeline_mixed_text = IntStream<uint8_t>(utf8Of(pipelineMixed));
auto pipeline_mixed_expected = IntStream<uint8_t>(namesOf(pipelineMixed));
TEST_CASE(pipeline_mixed, pipeline_mixed_text, pipeline_mixed_expected) {
    AssertEQ(P, namePipeline(P, Input<0>(T)), Input<1>(T));
}

RUN_TESTS(
    CASE(hangul_u8_lookahead),
    CASE(hangul_u8_advance),
    CASE(hangul_u21),
    CASE(hangul_large_gaps),
    CASE(ascii_small_letter_u8_lookahead),
    CASE(ascii_small_letter_u8_advance),
    CASE(ascii_small_letter_u21),
    CASE(ascii_capital_letter_u8_lookahead),
    CASE(ascii_capital_letter_u8_advance),
    CASE(ascii_capital_letter_u21),
    CASE(ascii_digit_u8_lookahead),
    CASE(ascii_digit_u8_advance),
    CASE(ascii_digit_u21),
    CASE(cjk_u8_lookahead),
    CASE(cjk_compat_u8_advance),
    CASE(control_u8_advance),
    CASE(control_u8_lookahead),
    CASE(private_use_u21),
    CASE(noncharacter_u8_advance),
    CASE(reserved_u8_lookahead),
    CASE(tangut_u21),
    CASE(jurchen_u8_advance),
    CASE(small_seal_u8_lookahead),
    CASE(lookup_u8_lookahead),
    CASE(lookup_u8_advance),
    CASE(lookup_u21),
    CASE(lookup_large_gaps),
    CASE(pipeline_ascii),
    CASE(pipeline_mixed),
)
