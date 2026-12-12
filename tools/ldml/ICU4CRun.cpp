//  Part of the Parabix Project, under the Open Software License 3.0.
//  SPDX-License-Identifier: OSL-3.0

//  ICU4CRun: apply transforms with ICU4C, for tools/ldml/xlit_survey.py and
//  icu4j_compare.py: the counterpart of ICU4JRun.java, with the same commands
//  (in the place of xlit --use-ICU, whose outputs it reproduces).
//  Not part of the CMake build: xlit_survey.py compiles it against an ICU
//  installation when it needs it (--icu4c-prefix), e.g.
//
//  c++ -std=c++17 -O2 -I<prefix>/include ICU4CRun.cpp -L<prefix>/lib \
//      -licui18n -licuuc -licudata -Wl,-rpath,<prefix>/lib -o ICU4CRun
//
//  ICU4CRun --version            the version of ICU (u_getVersion)
//  ICU4CRun <commands file>
//
//  Each line of the commands file is a command, its fields separated by tabs:
//      REG    id  reverse(0|1)  rules-file
//          make a transform from the rules (createFromRules) in the direction
//          and register it under the id (registerInstance); a failure is
//          ignored (ICU's own transform of the id then applies)
//      RULES  name  reverse(0|1)  rules-file  input  output  [mode]
//          make a transform from the rules and apply it to the input
//      NAME   name  input  output  [mode]
//          the same with ICU's own transform of a name (createInstance)
//  The mode:
//      lines       (the default) each line of the input a text of its own,
//                  the line feeds kept as they are (a last line without one
//                  stays without one);
//      text        the whole input as one text;
//      pieces      the pieces uconv -x of ICU 79.1 and earlier transliterates
//                  separately, each ending after CR, LF, CR LF, U+0085 or one of
//                  the many code units its test takes for U+2028 or U+2029
//                  (doc/ICU-uconv-CLDR-issues.md, "uconv"), that end included;
//      paragraphs  the pieces of a uconv with the fix of ICU-22413, each
//                  ending after CR, LF, CR LF, U+0085, U+2028 or U+2029.
//  A transform that cannot be made writes the reason to output + ".err".
//  The name of each command is written to the standard output when it is done.
//
//  The rules files are those the survey writes: the <tRule> text of a CLDR
//  file with `::Null ;` written `::Null (Null) ;` (ICU does not invert
//  ::Null), see xlit_survey_lib.rule_text.
//
//  A transform registered with registerInstance is a prototype: each use of
//  its id gets a copy (clone).  ICU4C's copies of transforms made from rules
//  keep stale segment positions (doc/ICU-uconv-CLDR-issues.md, "In ICU4C, a
//  copy of a transliterator made from rules keeps stale segment positions");
//  ICU4CRun registers as ICU4J's runner does, so that the two are compared
//  under the same use of the API.

#include <unicode/translit.h>
#include <unicode/unistr.h>
#include <unicode/parseerr.h>
#include <unicode/uversion.h>

#include <fstream>
#include <iostream>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

using icu::Transliterator;
using icu::UnicodeString;

static std::string readFile(const std::string & path) {
    std::ifstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot read " + path);
    std::stringstream s;
    s << f.rdbuf();
    return s.str();
}

static void writeFile(const std::string & path, const std::string & text) {
    std::ofstream f(path, std::ios::binary);
    if (!f) throw std::runtime_error("cannot write " + path);
    f << text;
}

static std::string transliterate(const Transliterator & t, const std::string & text) {
    UnicodeString u = UnicodeString::fromUTF8(text);
    t.transliterate(u);
    std::string out;
    u.toUTF8String(out);
    return out;
}

//  Whether a piece of uconv -x ends after the UTF-16 code unit c (see the
//  modes): the unmodified test (c & 0x2028) == 0x2028, or with the fix.
static bool pieceEnd(char16_t c, bool fixed) {
    if (c == 0x000A || c == 0x000D || c == 0x0085) return true;
    return fixed ? (c == 0x2028 || c == 0x2029) : (c & 0x2028) == 0x2028;
}

static std::string applyPieces(const Transliterator & t, const std::string & input, bool fixed) {
    const UnicodeString text = UnicodeString::fromUTF8(input);
    std::string out;
    int32_t start = 0;
    for (int32_t i = 0; i < text.length(); ) {
        const char16_t c = text.charAt(i++);
        //  (CR LF is one line end: the piece ends after the LF.)
        if (pieceEnd(c, fixed) && !(c == 0x000D && i < text.length() && text.charAt(i) == 0x000A)) {
            UnicodeString piece(text, start, i - start);
            t.transliterate(piece);
            piece.toUTF8String(out);
            start = i;
        }
    }
    if (start < text.length()) {
        UnicodeString piece(text, start);
        t.transliterate(piece);
        piece.toUTF8String(out);
    }
    return out;
}

static void apply(const Transliterator & t, const std::string & input, const std::string & output, const std::string & mode) {
    const std::string text = readFile(input);
    std::string out;
    if (mode == "text") {
        out = transliterate(t, text);
    } else if (mode == "pieces" || mode == "paragraphs") {
        out = applyPieces(t, text, mode == "paragraphs");
    } else if (mode == "lines") {
        for (size_t pos = 0; pos < text.size(); ) {
            const size_t nl = text.find('\n', pos);
            const size_t end = nl == std::string::npos ? text.size() : nl;
            out += transliterate(t, text.substr(pos, end - pos));
            if (nl == std::string::npos) break;
            out += '\n';
            pos = nl + 1;
        }
    } else {
        throw std::runtime_error("unknown mode " + mode);
    }
    writeFile(output, out);
}

static std::unique_ptr<Transliterator> fromRules(const std::string & id, const std::string & reverse, const std::string & rulesFile) {
    UErrorCode status = U_ZERO_ERROR;
    UParseError pe;
    std::unique_ptr<Transliterator> t(Transliterator::createFromRules(
        UnicodeString::fromUTF8(id), UnicodeString::fromUTF8(readFile(rulesFile)),
        reverse == "1" ? UTRANS_REVERSE : UTRANS_FORWARD, pe, status));
    if (U_FAILURE(status) || !t) {
        throw std::runtime_error(std::string("createFromRules: ") + u_errorName(status) + " (line " + std::to_string(pe.line) + ")");
    }
    return t;
}

static std::unique_ptr<Transliterator> fromName(const std::string & name) {
    UErrorCode status = U_ZERO_ERROR;
    UParseError pe;
    std::unique_ptr<Transliterator> t(Transliterator::createInstance(UnicodeString::fromUTF8(name), UTRANS_FORWARD, pe, status));
    if (U_FAILURE(status) || !t) {
        throw std::runtime_error(std::string("createInstance: ") + u_errorName(status));
    }
    return t;
}

static std::vector<std::string> fields(const std::string & line) {
    std::vector<std::string> f;
    size_t pos = 0;
    for (;;) {
        const size_t tab = line.find('\t', pos);
        f.push_back(line.substr(pos, tab == std::string::npos ? std::string::npos : tab - pos));
        if (tab == std::string::npos) return f;
        pos = tab + 1;
    }
}

int main(int argc, char * argv[]) {
    if (argc != 2) {
        std::cerr << "usage: ICU4CRun --version | <commands file>\n";
        return 2;
    }
    if (std::string(argv[1]) == "--version") {
        UVersionInfo info;
        char text[U_MAX_VERSION_STRING_LENGTH];
        u_getVersion(info);
        u_versionToString(info, text);
        std::cout << text << "\n";
        return 0;
    }
    std::istringstream commands(readFile(argv[1]));
    for (std::string line; std::getline(commands, line); ) {
        if (line.empty()) continue;
        const std::vector<std::string> f = fields(line);
        const std::string & kind = f[0];
        if (kind == "REG" && f.size() >= 4) {
            try {
                Transliterator::registerInstance(fromRules(f[1], f[2], f[3]).release());
            } catch (const std::exception &) {
                //  (ICU's own transform of the id applies)
            }
        } else if (kind == "RULES" && f.size() >= 6) {
            try {
                apply(*fromRules(f[1], f[2], f[3]), f[4], f[5], f.size() > 6 ? f[6] : "lines");
            } catch (const std::exception & e) {
                writeFile(f[5] + ".err", std::string(e.what()) + "\n");
            }
        } else if (kind == "NAME" && f.size() >= 4) {
            try {
                apply(*fromName(f[1]), f[2], f[3], f.size() > 4 ? f[4] : "lines");
            } catch (const std::exception & e) {
                writeFile(f[3] + ".err", std::string(e.what()) + "\n");
            }
        } else {
            std::cerr << "ICU4CRun: bad command: " << line << "\n";
            return 2;
        }
        std::cout << f[1] << std::endl;
    }
    return 0;
}
