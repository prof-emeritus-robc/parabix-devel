/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Tests of HexAnyUTF8Decode: Hex-Any/C on the UTF-8 code units.  The ends of
//  the escapes \uXXXX and \UXXXXXXXX are found by the regular expression engine,
//  the escapes decoded to the bytes of their UTF-8 forms, and the other
//  positions deleted (FilterByMask on keep).  Short case: the forms of
//  escapes and the values at the limits of the lengths of the UTF-8 forms, the
//  texts that are not escapes, the escapes beyond 10FFFF (replaced by U+FFFD,
//  or deleted) and the surrogates (left as their 3 bytes).  Long cases:
//  random escapes among text, in the strides of every size (the escapes across
//  the ends of strides), and with a mask (an escape is decoded only if all its
//  positions are in it).

#include <testing/testing.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/streamutils/deletion.h>
#include <kernel/unicode/charclasses.h>
#include <kernel/util/hex_convert.h>
#include <re/adt/re_cc.h>
#include <re/parse/parser.h>
#include <toolchain/toolchain.h>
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

//  The text, its decoding with the bad escapes replaced (expectedReplace) or
//  deleted (expectedDrop), and the mask (a '1' for each position in it).
struct Case {
    std::string text, expectedReplace, expectedDrop, mask;
    //  (and without a mask: everything decoded)
    std::string allReplace, allDrop;
    //  An escape (or other text), in the mask or not (only its first part is
    //  in the mask if partial).
    void add(const std::string & source, const std::string & replace, const std::string & drop, bool inMask = true, bool partial = false) {
        text += source;
        const bool decoded = inMask && !partial;
        allReplace += replace;
        allDrop += drop;
        expectedReplace += decoded ? replace : source;
        expectedDrop += decoded ? drop : source;
        for (size_t i = 0; i < source.size(); i++) {
            mask += (inMask && !(partial && i + 1 == source.size())) ? '1' : '0';
        }
    }
    void unchanged(const std::string & s) {add(s, s, s);}
    void escape(const std::string & s, unsigned cp, bool inMask = true, bool partial = false) {
        add(s, utf8(cp), utf8(cp), inMask, partial);
    }
    void bad(const std::string & s, bool inMask = true, bool partial = false) {
        add(s, "\xEF\xBF\xBD", "", inMask, partial);
    }
};

std::string hex(unsigned cp, unsigned digits, bool upper) {
    static const char * const lower = "0123456789abcdef";
    static const char * const capital = "0123456789ABCDEF";
    std::string s(digits, '0');
    for (unsigned i = 0; i < digits; i++) s[digits - 1 - i] = (upper ? capital : lower)[(cp >> (4 * i)) & 0xF];
    return s;
}

Case shortCase() {
    Case c;
    c.unchanged("<");
    //  the limits of the lengths of the UTF-8 forms, in both kinds of escapes
    for (const unsigned cp : {0x01u, 0x41u, 0x7Fu, 0x80u, 0x7FFu, 0x800u, 0xD7FFu, 0xE000u, 0xFFFFu}) {
        c.escape("\\u" + hex(cp, 4, true), cp);
        c.escape("\\u" + hex(cp, 4, false), cp);
        c.escape("\\U" + hex(cp, 8, true), cp);
        c.escape("\\U" + hex(cp, 8, false), cp);
    }
    for (const unsigned cp : {0x10000u, 0x10001u, 0x1F600u, 0xFFFFFu, 0x100000u, 0x10FFFFu, 0xF0000u, 0x4FFFFu}) {
        c.escape("\\U" + hex(cp, 8, true), cp);
    }
    //  beyond 10FFFF: the first four digits above 0010
    for (const char * const s : {"\\U00110000", "\\U0011FFFF", "\\U00200000", "\\U01000000", "\\U10000000", "\\UFFFFFFFF",
                                 "\\U00120000", "\\U0100FFFF", "\\U00FFFFFF", "\\U11100000"}) {
        c.bad(s);
        c.unchanged("-");
    }
    //  mixed in with text, adjacent
    c.unchanged("x");
    c.escape("\\u0041", 'A');
    c.escape("\\u00e9", 0xE9);
    c.escape("\\U0001F600", 0x1F600);
    c.bad("\\U00110000");
    c.escape("\\u4E2D", 0x4E2D);
    c.unchanged("y");
    //  not escapes
    c.unchanged("\\u004");              // 3 digits
    c.unchanged("\\U0000004");          // 7 digits
    c.unchanged("\\uZZZZ");
    c.unchanged("\\x0041");
    c.unchanged("u0041");
    c.unchanged("\\ u0041");
    c.add("\\u00411", "A1", "A1");      // only 4 digits
    c.add("\\\\u0041", "\\A", "\\A");   // a backslash before: it stays
    c.add("\\U000000411", "A1", "A1");  // only 8 digits
    //  surrogates: the 3 bytes of the encodings
    c.add("\\uD800", "\xED\xA0\x80", "\xED\xA0\x80");
    c.add("\\uDBFF", "\xED\xAF\xBF", "\xED\xAF\xBF");
    c.add("\\udc00", "\xED\xB0\x80", "\xED\xB0\x80");
    c.add("\\U0000DFFF", "\xED\xBF\xBF", "\xED\xBF\xBF");
    //  within a mask or not (the first 3, with only their last position not)
    c.escape("\\u0041", 'A', false);
    c.escape("\\U0001F600", 0x1F600, false);
    c.bad("\\U00110000", false);
    c.escape("\\u0041", 'A', true, true);
    c.escape("\\U0001F600", 0x1F600, true, true);
    c.bad("\\U00110000", true, true);
    c.unchanged(">");
    return c;
}

struct Generator {
    unsigned seed;
    Case c;
    explicit Generator(unsigned s) : seed(s) {}
    unsigned next(unsigned n) {
        seed = seed * 1103515245 + 12345;
        return ((seed >> 8) & 0xFFFFFF) % n;
    }
    unsigned value() {
        switch (next(5)) {
            case 0: return 1 + next(0x7F);
            case 1: return 0x80 + next(0x780);
            case 2: return 0x800 + next(0xD800 - 0x800);
            case 3: return 0xE000 + next(0x10000 - 0xE000);
            default: return 0x10000 + next(0x100000);
        }
    }
    void generate(size_t size, bool masked) {
        while (c.text.size() < size) {
            //  (about 1 in 6 not in the mask, 1 in 12 only partly)
            const unsigned m = masked ? next(12) : 3;
            const bool inMask = m >= 2;
            const bool partial = m == 0;
            switch (next(8)) {
                case 0: {
                    const unsigned cp = value() & 0xFFFF;
                    c.escape("\\u" + hex(cp ? cp : 1, 4, next(2)), cp ? cp : 1, inMask, partial);
                    break;
                }
                case 1: case 2: {
                    const unsigned cp = value();
                    c.escape("\\U" + hex(cp, 8, next(2)), cp, inMask, partial);
                    break;
                }
                case 3: {
                    const unsigned cp = static_cast<unsigned>(0x110000 + ((static_cast<uint64_t>(next(0x1000000)) << 8) | next(0x100)) % (0xFFFFFFFFull - 0x110000));
                    c.bad("\\U" + hex(cp, 8, next(2)), inMask, partial);
                    break;
                }
                case 4: c.unchanged(next(2) ? "abc \xC3\xA9 " : "\\u12 \\U1234567 \\x41"); break;
                case 5: c.unchanged(next(2) ? "\xE2\x82\xAC\xF0\x9F\x98\x80" : "\\"); break;
                default: c.unchanged("lorem ipsum "); break;
            }
        }
        c.unchanged("\n");
    }
};

//  Surrogates: a text as a sequence of tokens, each a source text (the 3 UTF-8
//  bytes of a surrogate, as HexAnyUTF8Decode leaves it, or an escape, in the
//  test of the two kernels together) with what it stands for.
struct Token {
    std::string source;
    unsigned surrogate;         // the codepoint, if it is one
    bool bad;                   // an escape beyond 10FFFF
    std::string plain;          // otherwise: its decoding
};

struct Tokens {
    std::vector<Token> list;
    bool escapes;
    unsigned seed = 99;
    explicit Tokens(bool e) : escapes(e) {}
    unsigned next(unsigned n) {
        seed = seed * 1103515245 + 12345;
        return ((seed >> 8) & 0xFFFFFF) % n;
    }
    void text(const std::string & s) {list.push_back({s, 0, false, s});}
    //  A surrogate: its bytes, or an escape of either form.
    void surrogate(unsigned cp) {
        std::string source = utf8(cp);
        if (escapes) source = next(2) ? "\\u" + hex(cp, 4, next(2)) : "\\U" + hex(cp, 8, next(2));
        list.push_back({source, cp, false, ""});
    }
    void high() {surrogate(0xD800 + next(0x400));}
    void low() {surrogate(0xDC00 + next(0x400));}
    //  An escape beyond 10FFFF.
    void bad() {list.push_back({"\\U00110000", 0, true, ""});}
    std::string source() const {
        std::string s;
        for (const Token & t : list) s += t.source;
        return s;
    }
    //  A high surrogate immediately followed by a low one is the codepoint of
    //  the pair, any other surrogate is bad input (as an escape beyond 10FFFF),
    //  U+FFFD or deleted; a bad escape too, so that a deleted one leaves its
    //  neighbors adjacent.
    std::string expected(bool replace) const {
        std::vector<Token> seq;
        for (const Token & t : list) {
            if (!t.bad) seq.push_back(t);
            else if (replace) seq.push_back({"", 0, false, "\xEF\xBF\xBD"});
        }
        std::string s;
        for (size_t i = 0; i < seq.size(); i++) {
            const unsigned cp = seq[i].surrogate;
            if (cp == 0) {
                s += seq[i].plain;
            } else if (cp < 0xDC00 && i + 1 < seq.size() && seq[i + 1].surrogate >= 0xDC00) {
                s += utf8(0x10000 + ((cp - 0xD800) << 10) + (seq[i + 1].surrogate - 0xDC00));
                i++;
            } else if (replace) {
                s += "\xEF\xBF\xBD";
            }
        }
        return s;
    }
};

Tokens surrogateCase(bool escapes) {
    Tokens t(escapes);
    t.text("<");
    t.high(); t.low();                                  // a pair
    t.text("a");
    t.high();                                           // isolated
    t.text("b");
    t.low();
    t.text("c");
    t.low(); t.high();                                  // not a pair
    t.text("d");
    t.high(); t.high(); t.low();                        // the second and the third
    t.text("e");
    t.high(); t.low(); t.low();
    t.high(); t.low(); t.high(); t.low();               // adjacent pairs
    t.text("\xED\x9F\xBF\xEE\x80\x80\xEF\xBF\xBD");     // U+D7FF, U+E000, U+FFFD
    t.surrogate(0xD800); t.surrogate(0xDC00);           // the least pair: U+10000
    t.surrogate(0xDBFF); t.surrogate(0xDFFF);           // the greatest: U+10FFFF
    t.surrogate(0xD83D); t.surrogate(0xDE00);
    t.surrogate(0xDBFF); t.surrogate(0xDC00);
    t.surrogate(0xD800); t.surrogate(0xDFFF);
    if (escapes) {
        t.high(); t.bad(); t.low();                     // a bad escape between: apart (replaced) or adjacent (deleted)
        t.high(); t.text("x"); t.low();
    }
    t.text(">");
    return t;
}

Tokens randomSurrogates(unsigned seed, size_t size, bool escapes) {
    Tokens t(escapes);
    t.seed = seed;
    size_t length = 0;
    while (length < size) {
        switch (t.next(7)) {
            case 0: case 1: t.high(); break;
            case 2: case 3: t.low(); break;
            case 4: t.text("abc \xC3\xA9 \xE2\x82\xAC "); break;
            case 5: if (escapes) t.bad(); else t.text("\xF0\x9F\x98\x80"); break;
            default: t.text(t.next(2) ? "\xED\x9F\xBF" : "lorem "); break;
        }
        length += t.list.back().source.size();
    }
    return t;
}

const Case Short = shortCase();
const Case Long = [] {
    Generator g(1234);
    g.generate(30000, false);
    return g.c;
}();
const Tokens SurrogatesShort = surrogateCase(false);
const Tokens SurrogatesLong = randomSurrogates(777, 30000, false);
const Tokens EscapesShort = surrogateCase(true);
const Tokens EscapesLong = randomSurrogates(555, 30000, true);
const Case LongMasked = [] {
    Generator g(4321);
    g.generate(30000, true);
    return g.c;
}();

}

const std::string str_1 = SurrogatesShort.source();
auto sur_short_text = TextStream(str_1.c_str());
const std::string str_2 = SurrogatesShort.expected(true);
auto sur_short_replace = TextStream(str_2.c_str());
const std::string str_3 = SurrogatesShort.expected(false);
auto sur_short_drop = TextStream(str_3.c_str());
const std::string str_4 = SurrogatesLong.source();
auto sur_long_text = TextStream(str_4.c_str());
const std::string str_5 = SurrogatesLong.expected(true);
auto sur_long_replace = TextStream(str_5.c_str());
const std::string str_6 = SurrogatesLong.expected(false);
auto sur_long_drop = TextStream(str_6.c_str());
const std::string str_7 = EscapesShort.source();
auto esc_short_text = TextStream(str_7.c_str());
const std::string str_8 = EscapesShort.expected(true);
auto esc_short_replace = TextStream(str_8.c_str());
const std::string str_9 = EscapesShort.expected(false);
auto esc_short_drop = TextStream(str_9.c_str());
const std::string str_10 = EscapesLong.source();
auto esc_long_text = TextStream(str_10.c_str());
const std::string str_11 = EscapesLong.expected(true);
auto esc_long_replace = TextStream(str_11.c_str());
const std::string str_12 = EscapesLong.expected(false);
auto esc_long_drop = TextStream(str_12.c_str());
auto short_text = TextStream(Short.text.c_str());
auto short_replace = TextStream(Short.allReplace.c_str());
auto short_drop = TextStream(Short.allDrop.c_str());
auto short_mask = TextStream(Short.mask.c_str());
auto short_masked_replace = TextStream(Short.expectedReplace.c_str());
auto short_masked_drop = TextStream(Short.expectedDrop.c_str());
auto long_text = TextStream(Long.text.c_str());
auto long_replace = TextStream(Long.allReplace.c_str());
auto long_drop = TextStream(Long.allDrop.c_str());
auto masked_text = TextStream(LongMasked.text.c_str());
auto masked_mask = TextStream(LongMasked.mask.c_str());
auto masked_replace = TextStream(LongMasked.expectedReplace.c_str());
auto masked_drop = TextStream(LongMasked.expectedDrop.c_str());

//  The ends of the matches of a pattern, as the regular expression engine places
//  them on the code units of the text.
static StreamSet * matchEnds(kernel::ProgramBuilder & P, StreamSet * basis, const std::string & pattern) {
    StreamSet * const ends = P.CreateStreamSet(1);
    RE_PipelineBuilder engine(P, RE_context{&cc::UTF8, basis});
    engine.matchSearchPipeline(re::RE_Parser::parse(pattern), ends);
    if (engine.usesUnicodeIndexing()) llvm::report_fatal_error(llvm::StringRef("test_hex_any_utf8: Unicode indexing for " + pattern));
    return ends;
}

static StreamSet * hexAny(kernel::ProgramBuilder & P, StreamSet * text, codegen::UTF8ErrorMode mode, StreamSet * maskText = nullptr) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    StreamSet * const u4End = matchEnds(P, basis, "\\\\u[0-9A-Fa-f]{4}");
    StreamSet * const U8End = matchEnds(P, basis, "\\\\U[0-9A-Fa-f]{8}");
    StreamSet * mask = nullptr;
    if (maskText) {
        StreamSet * const maskBasis = P.CreateStreamSet(8, 1);
        P.CreateKernelCall<S2PKernel>(maskText, maskBasis);
        mask = P.CreateStreamSet(1);
        P.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{re::makeCC('1')}, maskBasis, mask);
    }
    StreamSet * const decoded = P.CreateStreamSet(8, 1);
    StreamSet * const keep = P.CreateStreamSet(1);
    P.CreateKernelCall<HexAnyUTF8Decode>(basis, u4End, U8End, mask, decoded, keep, mode);
    StreamSet * const kept = P.CreateStreamSet(8, 1);
    FilterByMask(P, keep, decoded, kept);
    StreamSet * const out = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(kept, out);
    return out;
}

//  The surrogates only (the bytes of the surrogates as texts), or the escapes decoded
//  and then the surrogates.
static StreamSet * surrogates(kernel::ProgramBuilder & P, StreamSet * text, codegen::UTF8ErrorMode mode) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    StreamSet * const decoded = P.CreateStreamSet(8, 1);
    StreamSet * const keep = P.CreateStreamSet(1);
    P.CreateKernelCall<HexAnyUTF8Surrogates>(basis, decoded, keep, mode);
    StreamSet * const kept = P.CreateStreamSet(8, 1);
    FilterByMask(P, keep, decoded, kept);
    StreamSet * const out = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(kept, out);
    return out;
}

static StreamSet * escapesAndSurrogates(kernel::ProgramBuilder & P, StreamSet * text, codegen::UTF8ErrorMode mode) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    StreamSet * const u4End = matchEnds(P, basis, "\\\\u[0-9A-Fa-f]{4}");
    StreamSet * const U8End = matchEnds(P, basis, "\\\\U[0-9A-Fa-f]{8}");
    StreamSet * const decoded = P.CreateStreamSet(8, 1);
    StreamSet * const keep = P.CreateStreamSet(1);
    P.CreateKernelCall<HexAnyUTF8Decode>(basis, u4End, U8End, nullptr, decoded, keep, mode);
    StreamSet * const kept = P.CreateStreamSet(8, 1);
    FilterByMask(P, keep, decoded, kept);
    StreamSet * const combined = P.CreateStreamSet(8, 1);
    StreamSet * const keep2 = P.CreateStreamSet(1);
    P.CreateKernelCall<HexAnyUTF8Surrogates>(kept, combined, keep2, mode);
    StreamSet * const result = P.CreateStreamSet(8, 1);
    FilterByMask(P, keep2, combined, result);
    StreamSet * const out = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(result, out);
    return out;
}

TEST_CASE(surrogates_short_replace, sur_short_text, sur_short_replace) {
    AssertEQ(P, surrogates(P, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}
TEST_CASE(surrogates_short_drop, sur_short_text, sur_short_drop) {
    AssertEQ(P, surrogates(P, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}
TEST_CASE(surrogates_long_replace, sur_long_text, sur_long_replace) {
    AssertEQ(P, surrogates(P, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}
TEST_CASE(surrogates_long_drop, sur_long_text, sur_long_drop) {
    AssertEQ(P, surrogates(P, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}
TEST_CASE(escapes_surrogates_short_replace, esc_short_text, esc_short_replace) {
    AssertEQ(P, escapesAndSurrogates(P, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}
TEST_CASE(escapes_surrogates_short_drop, esc_short_text, esc_short_drop) {
    AssertEQ(P, escapesAndSurrogates(P, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}
TEST_CASE(escapes_surrogates_long_replace, esc_long_text, esc_long_replace) {
    AssertEQ(P, escapesAndSurrogates(P, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}
TEST_CASE(escapes_surrogates_long_drop, esc_long_text, esc_long_drop) {
    AssertEQ(P, escapesAndSurrogates(P, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}


TEST_CASE(hex_any_utf8_short_replace, short_text, short_replace) {
    AssertEQ(P, hexAny(P, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}

TEST_CASE(hex_any_utf8_short_drop, short_text, short_drop) {
    AssertEQ(P, hexAny(P, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}

TEST_CASE(hex_any_utf8_short_masked_replace, short_text, short_mask, short_masked_replace) {
    AssertEQ(P, hexAny(P, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar, Input<1>(T)), Input<2>(T));
}

TEST_CASE(hex_any_utf8_short_masked_drop, short_text, short_mask, short_masked_drop) {
    AssertEQ(P, hexAny(P, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput, Input<1>(T)), Input<2>(T));
}

TEST_CASE(hex_any_utf8_long_replace, long_text, long_replace) {
    AssertEQ(P, hexAny(P, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}

TEST_CASE(hex_any_utf8_long_drop, long_text, long_drop) {
    AssertEQ(P, hexAny(P, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}

TEST_CASE(hex_any_utf8_masked_replace, masked_text, masked_mask, masked_replace) {
    AssertEQ(P, hexAny(P, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar, Input<1>(T)), Input<2>(T));
}

TEST_CASE(hex_any_utf8_masked_drop, masked_text, masked_mask, masked_drop) {
    AssertEQ(P, hexAny(P, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput, Input<1>(T)), Input<2>(T));
}

RUN_TESTS(
    CASE(surrogates_short_replace),
    CASE(surrogates_short_drop),
    CASE(surrogates_long_replace),
    CASE(surrogates_long_drop),
    CASE(escapes_surrogates_short_replace),
    CASE(escapes_surrogates_short_drop),
    CASE(escapes_surrogates_long_replace),
    CASE(escapes_surrogates_long_drop),
    CASE(hex_any_utf8_short_replace),
    CASE(hex_any_utf8_short_drop),
    CASE(hex_any_utf8_short_masked_replace),
    CASE(hex_any_utf8_short_masked_drop),
    CASE(hex_any_utf8_long_replace),
    CASE(hex_any_utf8_long_drop),
    CASE(hex_any_utf8_masked_replace),
    CASE(hex_any_utf8_masked_drop),
)
