/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <testing/testing.h>
#include <kernel/scan/span_replace.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/pipeline/program_builder.h>
#include <string>
#include <vector>

using namespace kernel;
using namespace testing;

//  A case for ScanSpanReplaceKernel: a text with spans (of 1 to 3 bytes) at
//  places chosen by a generator, the starts and ends streams marking them, and
//  the expected output, the text with each span replaced.
struct SpanCase {
    std::string text, starts, ends, expected;
    //  density: about one span in every `gap` bytes (0: none); also a span at the
    //  very beginning and one ending at the very end of the text.
    SpanCase(const size_t length, const unsigned gap, const std::string & replacement, const unsigned seed = 1,
             const bool spanAtEnd = true, const unsigned maxLen = 3) {
        uint64_t state = seed * 0x9E3779B97F4A7C15ull + 12345;
        auto next = [&]() { state = state * 6364136223846793005ull + 1442695040888963407ull; return unsigned(state >> 33); };
        for (size_t i = 0; i < length; i++) text += char('a' + next() % 26);
        std::vector<unsigned> spanLength(length, 0);   // at the start of each span
        if (gap > 0) {
            size_t i = 0;
            while (i < length) {
                const size_t len = 1 + next() % maxLen;
                const bool atStart = (i == 0);
                if (i + len <= length && (atStart || next() % gap == 0)) {
                    spanLength[i] = len;
                    i += len;
                } else {
                    i++;
                }
            }
            if (spanAtEnd && length >= 3) {
                // The last span ends at the very end of the text: a span reaching into its last 3 bytes is shortened.
                for (size_t k = (length >= 6 ? length - 6 : 0); k < length - 3; k++) {
                    if (spanLength[k] > 0 && k + spanLength[k] > length - 3) spanLength[k] = length - 3 - k;
                }
                for (size_t k = length - 3; k < length; k++) spanLength[k] = 0;
                spanLength[length - 3] = std::min(3u, maxLen);
                for (size_t k = length - 3 + spanLength[length - 3]; k < length; k++) spanLength[k] = 1;
            }
        }
        starts.assign(length, '.');
        ends.assign(length, '.');
        for (size_t i = 0; i < length; ) {
            if (spanLength[i] > 0) {
                starts[i] = '1';
                ends[i + spanLength[i] - 1] = '1';
                expected += replacement;
                i += spanLength[i];
            } else {
                expected += text[i];
                i++;
            }
        }
    }
};

#define SPAN_INPUTS(R) \
auto R##_starts_i = BinaryStream(R.starts.c_str()); \
auto R##_ends_i = BinaryStream(R.ends.c_str()); \
auto R##_text_i = TextStream(R.text.c_str()); \
auto R##_e = TextStream(R.expected.c_str());

static const SpanCase cleanText(30000, 0, "");
static const SpanCase sparseDrop(100000, 2000, "", 2);
static const SpanCase denseDrop(20000, 2, "", 3);
static const SpanCase everySpan(5000, 1, "", 4);
static const SpanCase sparseReplace(100000, 2000, "###", 5);
static const SpanCase denseReplace(20000, 2, "###", 6);
static const SpanCase everyReplace(5000, 1, "###", 7);
static const SpanCase oneByteReplace(30000, 5, "?", 8);
static const SpanCase shortText(7, 2, "###", 9);
static const SpanCase shortDrop(7, 2, "", 10);
static const SpanCase oddLength(4097, 30, "###", 11);
static const SpanCase manySegments(400000, 700, "###", 12);
//  single-byte spans replaced by one byte: the output stays aligned with the input
//  (the whole blocks between spans are copied by one memcpy in basis bits mode)
static const SpanCase alignedSparse(300000, 3000, "?", 13, true, 1);
static const SpanCase alignedDense(20000, 4, "?", 14, true, 1);
//  and spans whose replacement takes the output out of step, back in step after n bytes
static const SpanCase shiftedLong(300000, 5000, "##", 15, true, 2);

SPAN_INPUTS(cleanText)
SPAN_INPUTS(sparseDrop)
SPAN_INPUTS(denseDrop)
SPAN_INPUTS(everySpan)
SPAN_INPUTS(sparseReplace)
SPAN_INPUTS(denseReplace)
SPAN_INPUTS(everyReplace)
SPAN_INPUTS(oneByteReplace)
SPAN_INPUTS(shortText)
SPAN_INPUTS(shortDrop)
SPAN_INPUTS(oddLength)
SPAN_INPUTS(manySegments)
SPAN_INPUTS(alignedSparse)
SPAN_INPUTS(alignedDense)
SPAN_INPUTS(shiftedLong)

#define SPAN_CASE(NAME, R, REPLACEMENT) \
TEST_CASE(NAME, R##_starts_i, R##_ends_i, R##_text_i, R##_e) { \
    auto Result = P.CreateStreamSet(1, 8); \
    P.CreateKernelCall<ScanSpanReplaceKernel>(Input<0>(T), Input<1>(T), Input<2>(T), Result, \
                                              std::vector<uint8_t>(REPLACEMENT.begin(), REPLACEMENT.end())); \
    AssertEQ(P, Result, Input<3>(T)); \
}

static const std::string none = "";
static const std::string hashes = "###";
static const std::string query = "?";
static const std::string pair = "##";

SPAN_CASE(span_clean, cleanText, none)
SPAN_CASE(span_sparse_drop, sparseDrop, none)
SPAN_CASE(span_dense_drop, denseDrop, none)
SPAN_CASE(span_every_drop, everySpan, none)
SPAN_CASE(span_sparse_replace, sparseReplace, hashes)
SPAN_CASE(span_dense_replace, denseReplace, hashes)
SPAN_CASE(span_every_replace, everyReplace, hashes)
SPAN_CASE(span_one_byte_replace, oneByteReplace, query)
SPAN_CASE(span_short_replace, shortText, hashes)
SPAN_CASE(span_short_drop, shortDrop, none)
SPAN_CASE(span_odd_length, oddLength, hashes)
SPAN_CASE(span_many_segments, manySegments, hashes)

//  The same in basis bits mode: the text and the expected output transposed, and
//  all 8 basis streams compared.
#define SPAN_BITS_CASE(NAME, R, REPLACEMENT) \
TEST_CASE(NAME, R##_starts_i, R##_ends_i, R##_text_i, R##_e) { \
    auto Basis = P.CreateStreamSet(8, 1); \
    P.CreateKernelCall<S2PKernel>(Input<2>(T), Basis); \
    auto Expected = P.CreateStreamSet(8, 1); \
    P.CreateKernelCall<S2PKernel>(Input<3>(T), Expected); \
    auto Result = P.CreateStreamSet(8, 1); \
    P.CreateKernelCall<ScanSpanReplaceKernel>(Input<0>(T), Input<1>(T), Basis, Result, \
                                              std::vector<uint8_t>(REPLACEMENT.begin(), REPLACEMENT.end())); \
    AssertEQ(P, Result, Expected); \
}

SPAN_CASE(span_aligned_sparse, alignedSparse, query)
SPAN_CASE(span_aligned_dense, alignedDense, query)
SPAN_CASE(span_shifted_long, shiftedLong, pair)

SPAN_BITS_CASE(bits_clean, cleanText, none)
SPAN_BITS_CASE(bits_sparse_drop, sparseDrop, none)
SPAN_BITS_CASE(bits_dense_drop, denseDrop, none)
SPAN_BITS_CASE(bits_every_drop, everySpan, none)
SPAN_BITS_CASE(bits_sparse_replace, sparseReplace, hashes)
SPAN_BITS_CASE(bits_dense_replace, denseReplace, hashes)
SPAN_BITS_CASE(bits_every_replace, everyReplace, hashes)
SPAN_BITS_CASE(bits_one_byte_replace, oneByteReplace, query)
SPAN_BITS_CASE(bits_short_replace, shortText, hashes)
SPAN_BITS_CASE(bits_short_drop, shortDrop, none)
SPAN_BITS_CASE(bits_odd_length, oddLength, hashes)
SPAN_BITS_CASE(bits_many_segments, manySegments, hashes)
SPAN_BITS_CASE(bits_aligned_sparse, alignedSparse, query)
SPAN_BITS_CASE(bits_aligned_dense, alignedDense, query)
SPAN_BITS_CASE(bits_shifted_long, shiftedLong, pair)

RUN_TESTS(
    CASE(span_clean),
    CASE(span_sparse_drop),
    CASE(span_dense_drop),
    CASE(span_every_drop),
    CASE(span_sparse_replace),
    CASE(span_dense_replace),
    CASE(span_every_replace),
    CASE(span_one_byte_replace),
    CASE(span_short_replace),
    CASE(span_short_drop),
    CASE(span_odd_length),
    CASE(span_many_segments),
    CASE(span_aligned_sparse),
    CASE(span_aligned_dense),
    CASE(span_shifted_long),
    CASE(bits_clean),
    CASE(bits_sparse_drop),
    CASE(bits_dense_drop),
    CASE(bits_every_drop),
    CASE(bits_sparse_replace),
    CASE(bits_dense_replace),
    CASE(bits_every_replace),
    CASE(bits_one_byte_replace),
    CASE(bits_short_replace),
    CASE(bits_short_drop),
    CASE(bits_odd_length),
    CASE(bits_many_segments),
    CASE(bits_aligned_sparse),
    CASE(bits_aligned_dense),
    CASE(bits_shifted_long)
)
