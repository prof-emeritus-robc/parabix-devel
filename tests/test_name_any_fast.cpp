/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  The fast paths of Name-Any (kernel::NameAnyFastPaths): escapes of the
//  ASCII letters, of the algorithmic names with hexadecimal codepoints and
//  the code point labels, and of the Hangul syllables, decoded in place on
//  the UTF-8 code units and the rest of each escape deleted (NameAnyKeep and
//  FilterByMask).  The names are spelled loosely (case, whitespace and '_'
//  between words, trailing whitespace), and the escapes the fast paths leave
//  to the Name lookup are unchanged.  The texts are generated with their
//  expected results, with escapes across block boundaries.

#include <testing/testing.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/streamutils/run_replace.h>
#include <kernel/unicode/names/name_any.h>
#include <ucd/algo/name_algorithms.h>
#include <cstdio>
#include <string>
#include <vector>

using namespace kernel;
using namespace testing;

namespace {

std::string utf8(unsigned cp) {
    std::string s;
    if (cp < 0x80) {
        s += static_cast<char>(cp);
    } else if (cp < 0x800) {
        s += static_cast<char>(0xC0 | (cp >> 6));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else if (cp < 0x10000) {
        s += static_cast<char>(0xE0 | (cp >> 12));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    } else {
        s += static_cast<char>(0xF0 | (cp >> 18));
        s += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
        s += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
        s += static_cast<char>(0x80 | (cp & 0x3F));
    }
    return s;
}

struct Generator {
    unsigned seed;
    std::string text, expected;

    explicit Generator(unsigned s) : seed(s) {}

    unsigned next(unsigned n) {
        seed = seed * 1103515245 + 12345;
        return ((seed >> 16) & 0x7FFF) % n;
    }
    //  A name phrase spelled loosely: random case, words separated by
    //  whitespace or '_'.
    std::string loose(const std::string & phrase) {
        static const char * const seps[] = {" ", "  ", "_", "\t", "_ ", " \n "};
        std::string s;
        for (char c : phrase) {
            if (c == ' ') {
                s += seps[next(6)];
            } else if (next(3) == 0) {
                s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            } else {
                s += c;
            }
        }
        return s;
    }
    std::string hex(unsigned cp, unsigned digits) {
        char buf[16];
        snprintf(buf, sizeof(buf), next(2) ? "%0*X" : "%0*x", digits, cp);
        return buf;
    }
    //  An escape of a name, with up to FastPathTrailingSpace (or, if too, more)
    //  whitespace characters around the name.
    std::string escape(const std::string & name, bool tooMuchSpace = false) {
        const unsigned trail = tooMuchSpace ? FastPathTrailingSpace + 1 + next(4) : next(FastPathTrailingSpace + 1);
        return "\\N" + std::string(next(3) == 0 ? " " : "") + "{" + std::string(next(3), ' ') + name + std::string(trail, ' ') + "}";
    }
    void decoded(const std::string & esc, unsigned cp) {
        text += esc;
        expected += utf8(cp);
    }
    void unchanged(const std::string & s) {
        text += s;
        expected += s;
    }
    void letter() {
        const bool capital = next(2);
        const char c = static_cast<char>('A' + next(26));
        std::string name = loose(capital ? "LATIN CAPITAL LETTER " : "LATIN SMALL LETTER ");
        name += next(2) ? c : static_cast<char>(std::tolower(c));
        decoded(escape(name), capital ? c : std::tolower(c));
    }
    void hexName() {
        const std::vector<unsigned> & kinds = HexFastPathKinds();
        const auto k = static_cast<UnicodeNames::NameKind>(kinds[next(kinds.size())]);
        const UCD::UnicodeSet & set = UnicodeNames::AlgorithmicCodepointSet(k);
        std::vector<UCD::interval_t> ranges(set.begin(), set.end());
        if (ranges.empty()) return;
        const UCD::interval_t r = ranges[next(ranges.size())];
        unsigned cp = r.first + next(r.second - r.first + 1);
        if (cp >= 0xD800 && cp <= 0xDFFF) {
            //  A surrogate label: not decoded.
            const std::string & prefix = UnicodeNames::NamePrefix(k);
            unchanged(escape(prefix + hex(cp, 4) + ">"));
            return;
        }
        const unsigned minimal = cp < 0x10000 ? 4 : cp < 0x100000 ? 5 : 6;
        const unsigned digits = minimal + next(7 - minimal);     // leading zeros, loosely
        const std::string & prefix = UnicodeNames::NamePrefix(k);
        const std::string name = (prefix[0] == '<') ? prefix + hex(cp, digits) + ">"
                                                    : loose(prefix.substr(0, prefix.size() - 1)) + "-" + hex(cp, digits);
        decoded(escape(name), cp);
    }
    void hangul() {
        const unsigned s = next(11172);
        const std::string name = loose("HANGUL SYLLABLE ") + UnicodeNames::Hangul_L_suffix(s / (21 * 28)) +
                                 UnicodeNames::Hangul_V_suffix((s % (21 * 28)) / 28) + UnicodeNames::Hangul_T_suffix(s % 28);
        decoded(escape(name), 0xAC00 + s);
    }
    void other() {
        static const char * const others[] = {
            //  Left to the lookup (generic prefixes, LM2 forms, the Egyptian
            //  hieroglyphs), or not names.
            "\\N{FOO-0041}", "\\N{LATINCAPITALLETTERA}", "\\N{EGYPTIAN HIEROGLYPH-13460}",
            "\\N{CJK UNIFIED IDEOGRAPH-D800}", "\\N{CJK UNIFIED IDEOGRAPH-110000}", "\\N{CJK UNIFIED IDEOGRAPH-4E0}",
            "\\N{CJK UNIFIED IDEOGRAPH-0004E00}", "\\N{LATIN CAPITAL LETTER AB}", "\\N{HANGUL SYLLABLE GX}",
            "\\N{HANGUL SYLLABLE}", "\\N{CJK UNIFIED IDEOGRAPH-4E00 X}", "\\N{LATIN SMALL LETTER A.",
            "\\N{<control-0009}", "\\N{LATIN SMALL LETTER SHARP S}", "\\N{DIGIT ZERO}", "\\N{SPACE}",
            //  Other text.
            "abc ", "caf\xC3\xA9 \xE4\xB8\xAD ", "} \\ {", "\\N", "N{A}", "\\\\N{X}", "\n",
        };
        unchanged(others[next(sizeof(others) / sizeof(others[0]))]);
    }
    void tooMuchSpace() {
        unchanged(escape(loose("LATIN CAPITAL LETTER ") + "Q", true));
    }
    void generate(size_t size) {
        while (text.size() < size) {
            switch (next(6)) {
                case 0: letter(); break;
                case 1: hexName(); break;
                case 2: hangul(); break;
                case 3: other(); break;
                case 4: if (next(4) == 0) tooMuchSpace(); else other(); break;
                default: hexName(); break;
            }
        }
    }
};

struct Case {
    std::string text, expected;
    Case(unsigned seed, size_t size) {
        Generator g(seed);
        g.generate(size);
        text = g.text;
        expected = g.expected;
    }
    Case(std::string t, std::string e) : text(std::move(t)), expected(std::move(e)) {}
};

const Case Short("x\\N{LATIN SMALL LETTER A}y\\N{latin capital_letter b }\\N{CJK UNIFIED IDEOGRAPH-4e00}"
                 "\\N {HANGUL SYLLABLE GAG}\\N{<control-0009>}\\N{TANGUT IDEOGRAPH-17000}\\N{FOO-0041}"
                 "\\N{CJK UNIFIED IDEOGRAPH-0041}z",
                 "xay" "B" "\xE4\xB8\x80" "\xEA\xB0\x81" "\t" "\xF0\x97\x80\x80" "\\N{FOO-0041}" "Az");
const Case Long(2024, 20000);


}

auto short_text = TextStream(Short.text.c_str());
auto short_expected = TextStream(Short.expected.c_str());
auto long_text = TextStream(Long.text.c_str());
auto long_expected = TextStream(Long.expected.c_str());

static StreamSet * fastPaths(kernel::ProgramBuilder & P, StreamSet * text) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    StreamSet * const starts = P.CreateStreamSet(1);
    StreamSet * const ends = P.CreateStreamSet(1);
    StreamSet * const spans = P.CreateStreamSet(1);
    NameEscapeCandidates(P, basis, starts, ends, spans);
    StreamSet * const decodedBasis = P.CreateStreamSet(8, 1);
    StreamSet * const decodedStarts = P.CreateStreamSet(1);
    StreamSet * const windows = P.CreateStreamSet(1);
    NameAnyFastPaths(P, basis, ends, decodedBasis, decodedStarts, windows);
    StreamSet * const keep = P.CreateStreamSet(1);
    P.CreateKernelCall<NameAnyKeep>(decodedStarts, ends, windows, keep);
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(decodedBasis, bytes);
    StreamSet * const out = P.CreateStreamSet(1, 8);
    RunFilter(P, keep, bytes, out);
    return out;
}

TEST_CASE(name_any_fast_short, short_text, short_expected) {
    AssertEQ(P, fastPaths(P, Input<0>(T)), Input<1>(T));
}

TEST_CASE(name_any_fast_long, long_text, long_expected) {
    AssertEQ(P, fastPaths(P, Input<0>(T)), Input<1>(T));
}

RUN_TESTS(
    CASE(name_any_fast_short),
    CASE(name_any_fast_long),
)
