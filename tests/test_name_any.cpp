/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Name-Any (kernel::NameAnyPipeline): the fast paths and the Name lookup,
//  with the decoded escapes deleted but for their characters (RunFilter).
//  Short cases: loose matching (UAX #44 LM2), the precedence of the Name
//  property over a reading of a name in algorithmic form, code point labels,
//  the limits.  Long case: names of individually named characters chosen at
//  random and spelled loosely (keeping their loose keys), and names of the
//  fast paths, with escapes across strides (whose windows may continue in
//  the next stride).

#include <testing/testing.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/run_replace.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/unicode/utf8gen.h>
#include <kernel/unicode/names/name_any.h>
#include <kernel/unicode/naming.h>
#include <ucd/algo/name_algorithms.h>
#include <ucd/data/PropertyAliases.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <llvm/Support/Casting.h>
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

struct Case {
    std::string text, expected;
    void decoded(const std::string & escape, unsigned cp) {
        text += escape;
        expected += utf8(cp);
    }
    void unchanged(const std::string & s) {
        text += s;
        expected += s;
    }
};

Case shortCase() {
    Case c;
    c.unchanged("<");
    c.decoded("\\N{FOO-0041}", 'A');                                 // a name in algorithmic form
    c.decoded("\\N{LATINCAPITALLETTERA}", 'A');                      // LM2: no spaces
    c.decoded("\\N{latin-small_letter-sharp s}", 0xDF);              // LM2: case, medial hyphens, '_'
    c.decoded("\\N{EGYPTIAN HIEROGLYPH-13460}", 0x13460);            // algorithmic, by the lookup
    c.decoded("\\N{EGYPTIAN HIEROGLYPH-A001}", 0x13000);             // the Name property first
    c.decoded("\\N{WHITE SMILING-FACE}", 0x263A);                    // (not U+FACE)
    c.decoded("\\N{BRAILLE PATTERN DOTS-1234}", 0x280F);             // (not U+1234)
    c.decoded("\\N{HANGUL JUNGSEONG O-E}", 0x1180);                  // the LM2 exception
    c.decoded("\\N{HANGUL JUNGSEONG OE}", 0x116C);
    c.decoded("\\N{HANGULSYLLABLEGAG}", 0xAC01);
    c.decoded("\\N{cjkunifiedideograph4e00}", 0x4E00);
    c.decoded("\\N{< Control - 0009 >}", '\t');                      // a label, spaced
    c.decoded("\\N{LATIN CAPITAL LETTER Q            }", 'Q');       // beyond the fast paths' trailing space
    c.decoded("\\N{DIGIT ZERO}", '0');
    c.decoded("\\N{SPACE}", ' ');
    c.decoded("\\N{LINE FEED}", '\n');                              // name aliases: all of a codepoint's
    c.decoded("\\N{LF}", '\n');
    c.decoded("\\N{end of line}", '\n');
    c.decoded("\\N{BYTE ORDER MARK}", 0xFEFF);
    c.decoded("\\N{BOM}", 0xFEFF);
    c.decoded("\\N{zwnbsp}", 0xFEFF);
    c.decoded("\\N{TIBETAN MARK BKA- SHOG GI MGO RGYAN}", 0x0FD0);   // a correction
    c.decoded("\\N{<CONTROL-007f>}", 0x7F);                       // (TextStream ends at a NUL)
    c.unchanged("\\N{NO SUCH NAME}");
    c.unchanged("\\N{FOO-D800}");                                    // a surrogate
    c.unchanged("\\N{FOO-110000}");
    c.unchanged("\\N{FOO-0041X}");
    c.unchanged("\\N{" + std::string(NameLookupLimit, ' ') + "SPACE}");   // too long
    c.unchanged(">");
    return c;
}

struct Generator {
    unsigned seed;
    Case c;
    std::vector<UCD::codepoint_t> named;

    explicit Generator(unsigned s) : seed(s) {
        auto * const names = llvm::cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::na));
        for (const UCD::interval_t range : NameLookupWriter::IndividuallyNamed()) {
            for (UCD::codepoint_t cp = range.first; cp <= range.second; cp++) {
                const std::string name = names->GetStringValue(cp);
                if (!name.empty() && name.find("O-E") == std::string::npos) named.push_back(cp);
            }
        }
    }
    unsigned next(unsigned n) {
        seed = seed * 1103515245 + 12345;
        return ((seed >> 8) & 0xFFFFFF) % n;
    }
    //  A name spelled loosely, with the same loose key: random case, spaces
    //  as other whitespace, '_' or (between letters or digits) nothing, and
    //  medial hyphens as spaces.
    std::string loose(const std::string & name) {
        auto alnum = [](char ch) {return std::isalnum(static_cast<unsigned char>(ch)) != 0;};
        std::string s;
        for (size_t i = 0; i < name.size(); i++) {
            const char ch = name[i];
            const bool medial = i > 0 && i + 1 < name.size() && alnum(name[i - 1]) && alnum(name[i + 1]);
            if (ch == ' ') {
                static const char * const seps[] = {" ", "_", "  ", "\t", ""};
                s += seps[next(medial ? 5 : 4)];
            } else if (ch == '-' && medial && next(2)) {
                s += " ";
            } else if (next(3) == 0) {
                s += static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
            } else {
                s += ch;
            }
        }
        return s;
    }
    void generate(size_t size) {
        auto * const names = llvm::cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::na));
        while (c.text.size() < size) {
            switch (next(8)) {
                case 0: {
                    const unsigned s = next(11172);
                    c.decoded("\\N{" + loose("HANGUL SYLLABLE " + UnicodeNames::Hangul_L_suffix(s / 588) +
                                             UnicodeNames::Hangul_V_suffix((s % 588) / 28) +
                                             UnicodeNames::Hangul_T_suffix(s % 28)) + "}", 0xAC00 + s);
                    break;
                }
                case 1: {
                    const char l = static_cast<char>('A' + next(26));
                    c.decoded("\\N{" + loose("LATIN SMALL LETTER ") + l + "}", std::tolower(l));
                    break;
                }
                case 2: c.decoded("\\N{CJK UNIFIED IDEOGRAPH-" + std::string("4E") + "0" + "0" + "}", 0x4E00); break;
                case 3: c.unchanged(next(2) ? "abc \xC3\xA9 " : "\\N{NO SUCH NAME} } {"); break;
                default: {
                    const UCD::codepoint_t cp = named[next(named.size())];
                    c.decoded("\\N{" + loose(names->GetStringValue(cp)) + "}", cp);
                    break;
                }
            }
        }
    }
};

const Case Short = shortCase();
const Case Long = [] {
    Generator g(4321);
    g.generate(60000);
    return g.c;
}();

}

auto short_text = TextStream(Short.text.c_str());
auto short_expected = TextStream(Short.expected.c_str());
auto long_text = TextStream(Long.text.c_str());
auto long_expected = TextStream(Long.expected.c_str());

static StreamSet * nameAny(kernel::ProgramBuilder & P, StreamSet * text) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    StreamSet * const decoded = P.CreateStreamSet(8, 1);
    StreamSet * const keep = P.CreateStreamSet(1);
    NameAnyPipeline(P, basis, decoded, keep);
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(decoded, bytes);
    StreamSet * const out = P.CreateStreamSet(1, 8);
    RunFilter(P, keep, bytes, out);
    return out;
}

//  On codepoints: the text decoded (one position per character), the escapes
//  decoded and deleted, and the text encoded in UTF-8 again.
static StreamSet * nameAnyU21(kernel::ProgramBuilder & P, StreamSet * text) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    StreamSet * const u21indexed = P.CreateStreamSet(21, 1);
    P.CreateKernelCall<UTF8_Decoder>(basis, u21indexed);
    StreamSet * const index = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<UTF8_index>(basis, index);
    StreamSet * const u21 = P.CreateStreamSet(21, 1);
    FilterByMask(P, index, u21indexed, u21);
    StreamSet * const decoded = P.CreateStreamSet(21, 1);
    StreamSet * const keep = P.CreateStreamSet(1);
    NameAnyPipeline(P, u21, decoded, keep);
    StreamSet * const kept = P.CreateStreamSet(21, 1);
    FilterByMask(P, keep, decoded, kept);
    StreamSet * const u8 = P.CreateStreamSet(8, 1);
    U21_to_UTF8(P, kept, u8);
    StreamSet * const out = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(u8, out);
    return out;
}

TEST_CASE(name_any_short, short_text, short_expected) {
    AssertEQ(P, nameAny(P, Input<0>(T)), Input<1>(T));
}

TEST_CASE(name_any_long, long_text, long_expected) {
    AssertEQ(P, nameAny(P, Input<0>(T)), Input<1>(T));
}

TEST_CASE(name_any_u21_short, short_text, short_expected) {
    AssertEQ(P, nameAnyU21(P, Input<0>(T)), Input<1>(T));
}

TEST_CASE(name_any_u21_long, long_text, long_expected) {
    AssertEQ(P, nameAnyU21(P, Input<0>(T)), Input<1>(T));
}

RUN_TESTS(
    CASE(name_any_short),
    CASE(name_any_long),
    CASE(name_any_u21_short),
    CASE(name_any_u21_long),
)
