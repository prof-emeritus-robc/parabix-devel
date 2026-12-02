/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  The candidate escapes of Name-Any (kernel::NameEscapeCandidates): their
//  starts, ends and spans in a UTF-8 text, compared with a reference scanner.
//  The long case puts escapes, broken escapes and long whitespace runs across
//  block boundaries.

#include <testing/testing.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/unicode/names/name_any.h>
#include <string>
#include <vector>

using namespace kernel;
using namespace testing;

namespace {

bool isSpace(char c) {return c == ' ' || (c >= '\t' && c <= '\r');}

bool isNameChar(char c) {
    return isSpace(c) || c == '-' || c == '_' || c == '<' || c == '>' ||
           (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9');
}

//  The expected marks, as binary stream strings ('.' for 0).
struct Expected {
    std::string text, starts, ends, spans;
    explicit Expected(std::string t) : text(std::move(t)) {
        const size_t n = text.size();
        starts.assign(n, '.'); ends.assign(n, '.'); spans.assign(n, '.');
        for (size_t i = 0; i + 1 < n; i++) {
            if (text[i] != '\\' || text[i + 1] != 'N') continue;
            size_t j = i + 2;
            while (j < n && isSpace(text[j])) j++;
            if (j >= n || text[j] != '{') continue;
            size_t k = j + 1;
            while (k < n && isNameChar(text[k])) k++;
            if (k == j + 1 || k >= n || text[k] != '}') continue;
            starts[i] = '1';
            ends[k] = '1';
            for (size_t p = i; p <= k; p++) spans[p] = '1';
        }
    }
};

//  Pieces of the long text: escapes, broken escapes, other text.
const char * const Pieces[] = {
    "\\N{LATIN SMALL LETTER A}", "\\N {latin\tsmall_letter b}", "\\N{CJK UNIFIED IDEOGRAPH-4E00}",
    "\\N{<control-0009>}", "\\N{FOO\\N{BAR}", "\\N{}", "\\N{A}}", "\\N{X", "\\N", "\\\\N{Y}", "N{Z}",
    "\\N{HANGUL SYLLABLE GAG}", "\\N{caf\xC3\xA9}", "abc ", "\xC3\xA9\xE4\xB8\xAD ", "{}", "\\",
    "\\N\n\n{MULTI\nLINE}",
};

std::string longText() {
    std::string t;
    unsigned seed = 12345;
    const size_t count = sizeof(Pieces) / sizeof(Pieces[0]);
    while (t.size() < 4000) {
        seed = seed * 1103515245 + 12345;
        const unsigned r = (seed >> 16) & 0x7FFF;
        if (r % 23 == 0) {
            //  A long run of whitespace within an escape (across blocks).
            t += "\\N" + std::string(r % 200, ' ') + "{SPACE" + std::string(r % 300, ' ') + "}";
        } else {
            t += Pieces[r % count];
        }
    }
    return t;
}

const Expected Short("x\\N{LATIN SMALL LETTER A}y \\N {latin\tsmall_letter b} \\N{FOO\\N{BAR} \\N{} \\N{A}}\\N{X");
const Expected Long(longText());

}

auto short_text = TextStream(Short.text.c_str());
auto short_starts = BinaryStream(Short.starts.c_str());
auto short_ends = BinaryStream(Short.ends.c_str());
auto short_spans = BinaryStream(Short.spans.c_str());

auto long_text = TextStream(Long.text.c_str());
auto long_starts = BinaryStream(Long.starts.c_str());
auto long_ends = BinaryStream(Long.ends.c_str());
auto long_spans = BinaryStream(Long.spans.c_str());

static void checkCandidates(kernel::ProgramBuilder & P, StreamSet * text,
                            StreamSet * starts, StreamSet * ends, StreamSet * spans) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    StreamSet * const s = P.CreateStreamSet(1);
    StreamSet * const e = P.CreateStreamSet(1);
    StreamSet * const sp = P.CreateStreamSet(1);
    NameEscapeCandidates(P, basis, s, e, sp);
    AssertEQ(P, s, starts);
    AssertEQ(P, e, ends);
    AssertEQ(P, sp, spans);
}

TEST_CASE(name_escapes_short, short_text, short_starts, short_ends, short_spans) {
    checkCandidates(P, Input<0>(T), Input<1>(T), Input<2>(T), Input<3>(T));
}

TEST_CASE(name_escapes_long, long_text, long_starts, long_ends, long_spans) {
    checkCandidates(P, Input<0>(T), Input<1>(T), Input<2>(T), Input<3>(T));
}

RUN_TESTS(
    CASE(name_escapes_short),
    CASE(name_escapes_long),
)
