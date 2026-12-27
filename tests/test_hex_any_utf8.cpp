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
//  HexAnyUTF8Pipeline: every form of escape, among other text, with the
//  values at the limits, bad input, surrogate pairs (also of two forms), and
//  near misses, with and without a mask.

#include <testing/testing.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/streamutils/filterbymask.h>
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

//  HexAnyUTF8Pipeline: the escapes of the given forms (Perl, Unicode, XML,
//  XML10, and the bare Hex-Any, all of them, Java and C included) among other
//  text, as tokens: each an escape (decoded, a surrogate, or bad) or a plain
//  text, in the mask, out of it, or partly (its last position out).
const std::string BS(1, char(92));

std::string decimal(unsigned v, unsigned digits) {
    std::string s = std::to_string(v);
    while (s.size() < digits) s = "0" + s;
    return s;
}

//  The decoding of tokens: a high surrogate immediately followed by a low one
//  is the codepoint of the pair; any other surrogate, and a bad escape, is
//  U+FFFD (replace) or deleted, a deleted one leaving its neighbors adjacent.
std::string decodeTokens(const std::vector<Token> & list, bool replace) {
    std::vector<Token> seq;
    for (const Token & t : list) {
        if (!t.bad) seq.push_back(t);
        else if (replace) seq.push_back({"", 0, false, utf8(0xFFFD)});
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
            s += utf8(0xFFFD);
        }
    }
    return s;
}

struct FormText {
    std::vector<unsigned> formList;
    std::vector<Token> list;
    std::string mask;
    unsigned seed;
    bool allowBad = true;       // (false: no bad escapes nor isolated surrogates)
    FormText(unsigned forms, unsigned s) : seed(s) {
        for (unsigned f : {HexEscapeJava, HexEscapeC, HexEscapePerl, HexEscapeUnicode, HexEscapeXML, HexEscapeXML10}) {
            if (forms & f) formList.push_back(f);
        }
    }
    unsigned next(unsigned n) {
        seed = seed * 1103515245 + 12345;
        return ((seed >> 8) & 0xFFFFFF) % n;
    }
    std::string text() const {
        std::string s;
        for (const Token & t : list) s += t.source;
        return s;
    }
    void plain(const std::string & s) {
        list.push_back({s, 0, false, s});
        mask.append(s.size(), '1');
    }
    //  An escape of the value v: in the mask (1), out of it (0), or partly (2).
    void escape(const std::string & source, unsigned v, unsigned inMask = 1) {
        if (inMask == 1) {
            if (v > 0x10FFFF) list.push_back({source, 0, true, ""});
            else if (v >= 0xD800 && v <= 0xDFFF) list.push_back({source, v, false, ""});
            else list.push_back({source, 0, false, utf8(v)});
            mask.append(source.size(), '1');
        } else {
            list.push_back({source, 0, false, source});
            if (inMask == 2) {
                mask.append(source.size() - 1, '1');
                mask += '0';
            } else {
                mask.append(source.size(), '0');
            }
        }
    }
    //  An escape of v in form f with a number of digits the form allows (at
    //  random, leading zeros included), or "" if f cannot write v; variable:
    //  whether cutting its last position leaves a shorter escape (the Unicode
    //  form of 5 or 6 digits).
    std::string write(unsigned f, unsigned v, bool & variable) {
        variable = false;
        unsigned m = 1;
        while (m < 8 && (v >> (4 * m)) != 0) m++;
        switch (f) {
            case HexEscapeJava:
                return v <= 0xFFFF ? BS + "u" + hex(v, 4, next(2)) : "";
            case HexEscapeC:
                if (v <= 0xFFFF && next(2)) return BS + "u" + hex(v, 4, next(2));
                return BS + "U" + hex(v, 8, next(2));
            case HexEscapePerl:
                return m > 6 ? "" : BS + "x{" + hex(v, m + next(7 - m), next(2)) + "}";
            case HexEscapeUnicode: {
                m = std::max(m, 4u);
                if (m > 6) return "";
                const unsigned n = m + next(7 - m);
                variable = n > 4;
                return "U+" + hex(v, n, next(2));
            }
            case HexEscapeXML:
                return m > 6 ? "" : "&#x" + hex(v, m + next(7 - m), next(2)) + ";";
            case HexEscapeXML10: {
                const unsigned d = std::to_string(v).size();
                return d > 7 ? "" : "&#" + decimal(v, d + next(8 - d)) + ";";
            }
        }
        return "";
    }
    unsigned form() {return formList[next(formList.size())];}
    //  A supplementary character as a pair of surrogate escapes (of any forms).
    void pair(unsigned v) {
        bool variable;
        const unsigned hi = 0xD800 + ((v - 0x10000) >> 10), lo = 0xDC00 + ((v - 0x10000) & 0x3FF);
        escape(write(form(), hi, variable), hi);
        escape(write(form(), lo, variable), lo);
    }
    unsigned value() {
        switch (next(8)) {
            case 0: return 1 + next(0x7F);
            case 1: return 0x80 + next(0x780);
            case 2: return 0x800 + next(0xD800 - 0x800);
            case 3: return 0xE000 + next(0x2000);
            case 4: return 0x10000 + next(0x100000);
            case 5: return allowBad ? 0xD800 + next(0x800) : 0x20 + next(0x5F);
            case 6: return allowBad ? 0x110000 + next(0xEF0000) : 0x20 + next(0x5F);
            default: return 0x20 + next(0x5F);
        }
    }
    void randomEscape(bool masked) {
        const unsigned f = form();
        unsigned v = value();
        if (f == HexEscapeXML10 && v >= 0x110000 && v <= 0xFFFFFF) v = 0x110000 + next(9999999 - 0x110000);
        bool variable;
        std::string s = write(f, v, variable);
        if (s.empty()) {
            if (v >= 0x10000 && v <= 0x10FFFF) {
                pair(v);
                return;
            }
            v = 0x20 + next(0x5F);
            s = write(f, v, variable);
        }
        unsigned m = 1;
        if (masked) {
            const unsigned r = next(12);
            m = r == 0 ? 0 : (r == 1 && !variable) ? 2 : 1;
        }
        escape(s, v, m);
    }
    //  Plain texts: none begins with a hexadecimal digit (which would extend an
    //  escape of the Unicode form before it), and none is an escape.
    void randomPlain() {
        switch (next(12)) {
            case 0: plain("lorem ipsum "); break;
            case 1: plain(" " + utf8(0xE9) + " " + utf8(0x20AC) + utf8(0x1F600) + " "); break;
            case 2: plain("xyz "); break;
            case 3: plain(BS); break;
            case 4: plain("&"); break;
            case 5: plain(BS + "u12 " + BS + "U1234567 " + BS + "x{} " + BS + "x{1234567} "); break;
            case 6: plain("&#x; &#; &#x1234567; &#12345678; "); break;
            case 7: plain("U+41 u+0041 U+ 0041 "); break;
            case 8: plain(BS + "X{41} &#X41; " + BS + "x{41 &#x41 &#65 "); break;
            default: plain("-"); break;
        }
    }
    //  The values at the limits of the lengths of the UTF-8 forms, beyond
    //  10FFFF, and surrogates, in every form.
    void boundaries() {
        for (const unsigned f : formList) {
            for (const unsigned v : {0x1u, 0x41u, 0x7Fu, 0x80u, 0x7FFu, 0x800u, 0xD7FFu, 0xE000u, 0xFFFDu, 0xFFFFu,
                                     0x10000u, 0x10FFFFu, 0x110000u, 0xFFFFFFu, 1114111u, 1114112u, 9999999u}) {
                bool variable;
                const std::string s = write(f, v, variable);
                if (s.empty()) continue;
                escape(s, v);
                plain("-");
            }
            bool variable;
            escape(write(f, 0xD83D, variable), 0xD83D);
            escape(write(f, 0xDE00, variable), 0xDE00);
            plain("-");
            escape(write(f, 0xD83D, variable), 0xD83D);
            plain("x");
            escape(write(f, 0xDE00, variable), 0xDE00);
            plain("-");
        }
        pair(0x1F600);
        pair(0x10000);
        pair(0x10FFFF);
        plain("-");
    }
    void generate(size_t size, bool masked) {
        if (allowBad) boundaries();
        size_t length = 0;
        while (length < size) {
            if (next(2)) randomEscape(masked); else randomPlain();
            length += list.back().source.size();
        }
        plain(std::string(1, char(10)));
    }
};

//  Abort: the decoding of the tokens before the first bad input (a bad escape or
//  an isolated surrogate), the text ending there.
std::string decodeTokensAbort(const std::vector<Token> & list) {
    std::string s;
    for (size_t i = 0; i < list.size(); i++) {
        if (list[i].bad) return s;
        const unsigned cp = list[i].surrogate;
        if (cp == 0) {
            s += list[i].plain;
        } else if (cp < 0xDC00 && i + 1 < list.size() && list[i + 1].surrogate >= 0xDC00) {
            s += utf8(0x10000 + ((cp - 0xD800) << 10) + (list[i + 1].surrogate - 0xDC00));
            i++;
        } else {
            return s;
        }
    }
    return s;
}

//  The strings of a test of HexAnyUTF8Pipeline on the forms: the text, its
//  decodings (bad input replaced or deleted), and a masked text, its mask and
//  its decoding (replaced).
struct FormStrings {
    std::string text, replace, drop, maskedText, mask, maskedReplace, abortText, abortExpected;
    FormStrings(unsigned forms, unsigned seed) {
        FormText t(forms, seed);
        t.generate(20000, false);
        text = t.text();
        replace = decodeTokens(t.list, true);
        drop = decodeTokens(t.list, false);
        FormText m(forms, seed + 1);
        m.generate(20000, true);
        maskedText = m.text();
        mask = m.mask;
        maskedReplace = decodeTokens(m.list, true);
        //  Abort: good text, one bad escape or isolated surrogate (of a form at
        //  random), and more good text, which the output does not have.
        FormText a(forms, seed + 2);
        a.allowBad = false;
        a.generate(8000, false);
        bool variable;
        const unsigned f = a.form();
        if (seed % 2) {
            const unsigned v = (f == HexEscapeXML10) ? 1114112 + a.next(1000) : (f == HexEscapeJava) ? 0xD800 : 0x110000 + a.next(0x1000);
            a.escape(a.write(f, v, variable), v);
        } else {
            a.escape(a.write(f, 0xD83D, variable), 0xD83D);
            a.plain("x");
        }
        FormText more(forms, seed + 3);
        more.allowBad = false;
        more.generate(2000, false);
        a.list.insert(a.list.end(), more.list.begin(), more.list.end());
        abortText = a.text();
        abortExpected = decodeTokensAbort(a.list);
    }
};

const FormStrings PerlStrings(HexEscapePerl, 11);
const FormStrings UnicodeStrings(HexEscapeUnicode, 22);
const FormStrings XMLStrings(HexEscapeXML, 33);
const FormStrings XML10Strings(HexEscapeXML10, 44);
const FormStrings AllStrings(HexEscapeAll, 55);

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
auto perl_text = TextStream(PerlStrings.text.c_str());
auto perl_replace = TextStream(PerlStrings.replace.c_str());
auto perl_drop = TextStream(PerlStrings.drop.c_str());
auto perl_masked_text = TextStream(PerlStrings.maskedText.c_str());
auto perl_mask = TextStream(PerlStrings.mask.c_str());
auto perl_masked_replace = TextStream(PerlStrings.maskedReplace.c_str());
auto unicode_text = TextStream(UnicodeStrings.text.c_str());
auto unicode_replace = TextStream(UnicodeStrings.replace.c_str());
auto unicode_drop = TextStream(UnicodeStrings.drop.c_str());
auto unicode_masked_text = TextStream(UnicodeStrings.maskedText.c_str());
auto unicode_mask = TextStream(UnicodeStrings.mask.c_str());
auto unicode_masked_replace = TextStream(UnicodeStrings.maskedReplace.c_str());
auto xml_text = TextStream(XMLStrings.text.c_str());
auto xml_replace = TextStream(XMLStrings.replace.c_str());
auto xml_drop = TextStream(XMLStrings.drop.c_str());
auto xml_masked_text = TextStream(XMLStrings.maskedText.c_str());
auto xml_mask = TextStream(XMLStrings.mask.c_str());
auto xml_masked_replace = TextStream(XMLStrings.maskedReplace.c_str());
auto xml10_text = TextStream(XML10Strings.text.c_str());
auto xml10_replace = TextStream(XML10Strings.replace.c_str());
auto xml10_drop = TextStream(XML10Strings.drop.c_str());
auto xml10_masked_text = TextStream(XML10Strings.maskedText.c_str());
auto xml10_mask = TextStream(XML10Strings.mask.c_str());
auto xml10_masked_replace = TextStream(XML10Strings.maskedReplace.c_str());
auto all_text = TextStream(AllStrings.text.c_str());
auto all_replace = TextStream(AllStrings.replace.c_str());
auto all_drop = TextStream(AllStrings.drop.c_str());
auto all_masked_text = TextStream(AllStrings.maskedText.c_str());
auto all_mask = TextStream(AllStrings.mask.c_str());
auto all_masked_replace = TextStream(AllStrings.maskedReplace.c_str());
auto perl_abort_text = TextStream(PerlStrings.abortText.c_str());
auto perl_abort_expected = TextStream(PerlStrings.abortExpected.c_str());
auto unicode_abort_text = TextStream(UnicodeStrings.abortText.c_str());
auto unicode_abort_expected = TextStream(UnicodeStrings.abortExpected.c_str());
auto xml_abort_text = TextStream(XMLStrings.abortText.c_str());
auto xml_abort_expected = TextStream(XMLStrings.abortExpected.c_str());
auto xml10_abort_text = TextStream(XML10Strings.abortText.c_str());
auto xml10_abort_expected = TextStream(XML10Strings.abortExpected.c_str());
auto all_abort_text = TextStream(AllStrings.abortText.c_str());
auto all_abort_expected = TextStream(AllStrings.abortExpected.c_str());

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


//  HexAnyUTF8Pipeline on the forms (with a mask of '1's, if given).
static StreamSet * hexAnyForms(kernel::ProgramBuilder & P, unsigned forms, StreamSet * text, codegen::UTF8ErrorMode mode,
                               StreamSet * maskText = nullptr) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(text, basis);
    StreamSet * mask = nullptr;
    if (maskText) {
        StreamSet * const maskBasis = P.CreateStreamSet(8, 1);
        P.CreateKernelCall<S2PKernel>(maskText, maskBasis);
        mask = P.CreateStreamSet(1);
        P.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{re::makeCC('1')}, maskBasis, mask);
    }
    StreamSet * const result = P.CreateStreamSet(8, 1);
    std::vector<StreamSet *> keeps;
    HexAnyUTF8Pipeline(P, forms, basis, mask, result, keeps, mode);
    StreamSet * const out = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(result, out);
    return out;
}

TEST_CASE(forms_perl_replace, perl_text, perl_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapePerl, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}
TEST_CASE(forms_perl_drop, perl_text, perl_drop) {
    AssertEQ(P, hexAnyForms(P, HexEscapePerl, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}
TEST_CASE(forms_perl_masked_replace, perl_masked_text, perl_mask, perl_masked_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapePerl, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar, Input<1>(T)), Input<2>(T));
}

TEST_CASE(forms_unicode_replace, unicode_text, unicode_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapeUnicode, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}
TEST_CASE(forms_unicode_drop, unicode_text, unicode_drop) {
    AssertEQ(P, hexAnyForms(P, HexEscapeUnicode, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}
TEST_CASE(forms_unicode_masked_replace, unicode_masked_text, unicode_mask, unicode_masked_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapeUnicode, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar, Input<1>(T)), Input<2>(T));
}

TEST_CASE(forms_xml_replace, xml_text, xml_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapeXML, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}
TEST_CASE(forms_xml_drop, xml_text, xml_drop) {
    AssertEQ(P, hexAnyForms(P, HexEscapeXML, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}
TEST_CASE(forms_xml_masked_replace, xml_masked_text, xml_mask, xml_masked_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapeXML, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar, Input<1>(T)), Input<2>(T));
}

TEST_CASE(forms_xml10_replace, xml10_text, xml10_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapeXML10, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}
TEST_CASE(forms_xml10_drop, xml10_text, xml10_drop) {
    AssertEQ(P, hexAnyForms(P, HexEscapeXML10, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}
TEST_CASE(forms_xml10_masked_replace, xml10_masked_text, xml10_mask, xml10_masked_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapeXML10, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar, Input<1>(T)), Input<2>(T));
}

TEST_CASE(forms_all_replace, all_text, all_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapeAll, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar), Input<1>(T));
}
TEST_CASE(forms_all_drop, all_text, all_drop) {
    AssertEQ(P, hexAnyForms(P, HexEscapeAll, Input<0>(T), codegen::UTF8ErrorMode::DropBadInput), Input<1>(T));
}
TEST_CASE(forms_all_masked_replace, all_masked_text, all_mask, all_masked_replace) {
    AssertEQ(P, hexAnyForms(P, HexEscapeAll, Input<0>(T), codegen::UTF8ErrorMode::UseReplacementChar, Input<1>(T)), Input<2>(T));
}

TEST_CASE(forms_perl_abort, perl_abort_text, perl_abort_expected) {
    AssertEQ(P, hexAnyForms(P, HexEscapePerl, Input<0>(T), codegen::UTF8ErrorMode::Abort), Input<1>(T));
}
TEST_CASE(forms_unicode_abort, unicode_abort_text, unicode_abort_expected) {
    AssertEQ(P, hexAnyForms(P, HexEscapeUnicode, Input<0>(T), codegen::UTF8ErrorMode::Abort), Input<1>(T));
}
TEST_CASE(forms_xml_abort, xml_abort_text, xml_abort_expected) {
    AssertEQ(P, hexAnyForms(P, HexEscapeXML, Input<0>(T), codegen::UTF8ErrorMode::Abort), Input<1>(T));
}
TEST_CASE(forms_xml10_abort, xml10_abort_text, xml10_abort_expected) {
    AssertEQ(P, hexAnyForms(P, HexEscapeXML10, Input<0>(T), codegen::UTF8ErrorMode::Abort), Input<1>(T));
}
TEST_CASE(forms_all_abort, all_abort_text, all_abort_expected) {
    AssertEQ(P, hexAnyForms(P, HexEscapeAll, Input<0>(T), codegen::UTF8ErrorMode::Abort), Input<1>(T));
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
    CASE(forms_perl_replace),
    CASE(forms_perl_drop),
    CASE(forms_perl_masked_replace),
    CASE(forms_unicode_replace),
    CASE(forms_unicode_drop),
    CASE(forms_unicode_masked_replace),
    CASE(forms_xml_replace),
    CASE(forms_xml_drop),
    CASE(forms_xml_masked_replace),
    CASE(forms_xml10_replace),
    CASE(forms_xml10_drop),
    CASE(forms_xml10_masked_replace),
    CASE(forms_all_replace),
    CASE(forms_all_drop),
    CASE(forms_all_masked_replace),
    CASE(forms_perl_abort),
    CASE(forms_unicode_abort),
    CASE(forms_xml_abort),
    CASE(forms_xml10_abort),
    CASE(forms_all_abort),
)
