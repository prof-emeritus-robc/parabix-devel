/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/unicode/names/name_any.h>

#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/streamutils/streams_merge.h>
#include <kernel/unicode/naming.h>
#include <pablo/bixnum/bixnum.h>
#include <re/adt/re_cc.h>
#include <re/cc/cc_compiler.h>
#include <re/cc/cc_compiler_target.h>
#include <re/parse/parser.h>
#include <ucd/algo/name_algorithms.h>
#include <ucd/core/unicode_set.h>
#include <ucd/data/PropertyAliases.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/ErrorHandling.h>
#include <cctype>
#include <map>
#include <memory>

using namespace pablo;

namespace kernel {

//  -----------------------------------------------------------------------
//  The candidate escapes.

re::RE * NameEscapePattern() {
    return re::RE_Parser::parse("\\\\N[\\t-\\r ]*\\{[-_A-Za-z0-9<>\\t-\\r ]+\\}");
}

//  The starts of the matches of a pattern on the bytes (fatal if the engine
//  would need Unicode indexing: the patterns have the unique prefix '\', and
//  ASCII classes only).
static void startsOnBytes(PipelineBuilder & P, re::RE * pattern, StreamSet * Basis, StreamSet * starts,
                          StreamSet * regionStarts, StreamSet * regionFollows) {
    RE_ModeOptions opts;
    opts.goal = re::RE_Goal::MatchStarts;
    const PreparedRE prepared = prepareRE(pattern, opts);
    RE_PipelineBuilder engine(P, regionStarts ? RE_context{&cc::UTF8, Basis, regionStarts, regionFollows}
                                              : RE_context{&cc::UTF8, Basis});
    engine.matchStartsPipeline(prepared, starts);
    if (engine.usesUnicodeIndexing()) {
        llvm::report_fatal_error("Name-Any: the escapes are not found on the bytes");
    }
}

void NameEscapeCandidates(PipelineBuilder & P, StreamSet * Basis,
                          StreamSet * starts, StreamSet * ends, StreamSet * spans,
                          StreamSet * regionStarts, StreamSet * regionFollows) {
    startsOnBytes(P, NameEscapePattern(), Basis, starts, regionStarts, regionFollows);
    P.CreateKernelCall<NameEscapeSpans>(Basis, starts, ends, spans);
}

NameEscapeSpans::NameEscapeSpans(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * starts,
                                 StreamSet * ends, StreamSet * spans)
: PabloKernel(ts, "NameEscapeSpans",
              {Binding{"basis", Basis}, Binding{"starts", starts}},
              {Binding{"ends", ends}, Binding{"spans", spans}}) {}

void NameEscapeSpans::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    cc::Parabix_CC_Compiler_Builder ccc(getInputStreamSet("basis"));
    PabloAST * const close = ccc.compileCC(re::makeByte('}'), pb);
    PabloAST * const starts = getInputStreamSet("starts")[0];
    PabloAST * const ends = pb.createAdvanceThenScanTo(starts, close);
    PabloAST * const spans = pb.createIntrinsicCall(Intrinsic::InclusiveSpan, {starts, ends});
    pb.createAssign(pb.createExtract(getOutputStreamVar("ends"), pb.getInteger(0)), ends);
    pb.createAssign(pb.createExtract(getOutputStreamVar("spans"), pb.getInteger(0)), spans);
}

//  The spans of the escapes that start at starts (some of the candidates),
//  given the ends of all the candidates: from each start to the first end
//  after it.  (InclusiveSpan would include every end.)
static PabloAST * spansOf(PabloBuilder & pb, PabloAST * starts, PabloAST * ends) {
    return pb.createIntrinsicCall(Intrinsic::InclusiveSpan, {starts, pb.createAdvanceThenScanTo(starts, ends)});
}

//  -----------------------------------------------------------------------
//  Loose matching of names.

static bool isAlnum(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) != 0;
}

std::string LooseNameKey(const std::string & name) {
    std::string upper;
    for (char c : name) upper += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
    std::string key;
    for (size_t i = 0; i < upper.size(); i++) {
        const char c = upper[i];
        if (c == '_' || std::isspace(static_cast<unsigned char>(c))) continue;
        if (c == '-' && i > 0 && i + 1 < upper.size() && isAlnum(upper[i - 1]) && isAlnum(upper[i + 1])) continue;
        key += c;
    }
    if (key == "HANGULJUNGSEONGOE") {
        //  Only O-E itself keeps its hyphen (U+1180; HANGUL JUNGSEONG OE is U+116C).
        std::string compact;
        for (char c : upper) if (c != '_' && !std::isspace(static_cast<unsigned char>(c))) compact += c;
        if (compact == "HANGULJUNGSEONGO-E") return "HANGULJUNGSEONGO-E";
    }
    return key;
}

//  -----------------------------------------------------------------------
//  The patterns of the fast paths.

namespace {

const std::string NameSpace = "[\\t-\\r _]";        // between words (and around the name)

//  A phrase of a name, matched loosely: ASCII letters in either case, and
//  whitespace or '_' between words.
std::string phrasePattern(const std::string & phrase) {
    std::string p;
    for (char c : phrase) {
        if (c == ' ') {
            p += NameSpace + "+";
        } else if (std::isalpha(static_cast<unsigned char>(c))) {
            p += "[";
            p += static_cast<char>(std::toupper(static_cast<unsigned char>(c)));
            p += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
            p += "]";
        } else if (c == '-' || c == '<' || c == '>' || std::isdigit(static_cast<unsigned char>(c))) {
            p += c;
        } else {
            llvm::report_fatal_error(llvm::StringRef("Name-Any: unexpected character in a name phrase: ") + phrase);
        }
    }
    return p;
}

std::string openPattern() {
    return "\\\\N[\\t-\\r ]*\\{" + NameSpace + "*";
}

std::string closePattern() {
    return NameSpace + "{0," + std::to_string(FastPathTrailingSpace) + "}\\}";
}

//  4 to 6 hexadecimal digits of a value up to 10FFFF, not a surrogate.
std::string hexValuePattern() {
    const std::string X = "[0-9A-Fa-f]";
    const std::string V4 = "(?:[0-9A-Ca-cEeFf]" + X + "{3}|[Dd][0-7]" + X + "{2})";
    return "(?:0{0,2}" + V4 + "|0?[1-9A-Fa-f]" + X + "{4}|10" + X + "{4})";
}

std::string letterPattern(const char * size) {
    return openPattern() + phrasePattern(std::string("LATIN ") + size + " LETTER") + NameSpace + "+[A-Za-z]" + closePattern();
}

//  Alternatives of strings (Jamo short names), possibly empty.
std::string alternatives(const std::vector<std::string> & strings) {
    std::string p = "(?:";
    for (size_t i = 0; i < strings.size(); i++) {
        if (i) p += "|";
        p += phrasePattern(strings[i]);
    }
    return p + ")";
}

std::vector<std::string> hangulSuffixes(const std::string & (*suffix)(unsigned), unsigned count) {
    std::vector<std::string> s;
    for (unsigned i = 0; i < count; i++) s.push_back(suffix(i));
    return s;
}

constexpr unsigned LCount = 19, VCount = 21, TCount = 28;

}

re::RE * CapitalLetterNamePattern() {
    return re::RE_Parser::parse(letterPattern("CAPITAL"));
}

re::RE * SmallLetterNamePattern() {
    return re::RE_Parser::parse(letterPattern("SMALL"));
}

const std::vector<unsigned> & HexFastPathKinds() {
    static const std::vector<unsigned> kinds = [] {
        std::vector<unsigned> result;
        //  The loose keys of the individually named characters (by the Name
        //  property; the Name_Alias values add no matches to the prefixes of
        //  UCD 18).
        auto * const names = llvm::cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::na));
        std::vector<std::string> keys;
        for (const UCD::interval_t range : NameLookupWriter::IndividuallyNamed()) {
            for (UCD::codepoint_t cp = range.first; cp <= range.second; cp++) {
                const std::string name = names->GetStringValue(cp);
                if (!name.empty()) keys.push_back(LooseNameKey(name));
            }
        }
        for (unsigned k = 0; k <= static_cast<unsigned>(UnicodeNames::Reserved); k++) {
            const std::string & prefix = UnicodeNames::NamePrefix(static_cast<UnicodeNames::NameKind>(k));
            if (prefix.empty() || prefix.back() != '-') continue;
            if (prefix[0] == '<') {
                result.push_back(k);        // a code point label: not a name
                continue;
            }
            const std::string key = LooseNameKey(prefix.substr(0, prefix.size() - 1));
            bool collides = false;
            for (const std::string & n : keys) {
                if (n.size() < key.size() + 4 || n.size() > key.size() + 6 || n.compare(0, key.size(), key) != 0) continue;
                bool hex = true;
                for (size_t i = key.size(); i < n.size(); i++) hex = hex && std::isxdigit(static_cast<unsigned char>(n[i]));
                if (hex) {collides = true; break;}
            }
            if (!collides) result.push_back(k);
        }
        return result;
    }();
    return kinds;
}

re::RE * HexNamePattern() {
    std::string alts;
    for (unsigned k : HexFastPathKinds()) {
        const std::string & prefix = UnicodeNames::NamePrefix(static_cast<UnicodeNames::NameKind>(k));
        if (!alts.empty()) alts += "|";
        alts += phrasePattern(prefix) + hexValuePattern() + (prefix[0] == '<' ? ">" : "");
    }
    return re::RE_Parser::parse(openPattern() + "(?:" + alts + ")" + closePattern());
}

re::RE * HangulNamePattern() {
    return re::RE_Parser::parse(openPattern() + phrasePattern("HANGUL SYLLABLE") + NameSpace + "+"
                                + alternatives(hangulSuffixes(UnicodeNames::Hangul_L_suffix, LCount))
                                + alternatives(hangulSuffixes(UnicodeNames::Hangul_V_suffix, VCount))
                                + alternatives(hangulSuffixes(UnicodeNames::Hangul_T_suffix, TCount))
                                + closePattern());
}

//  -----------------------------------------------------------------------
//  The decoder kernels.

namespace {

//  The classes and bits of the characters k positions ahead of each
//  position, and the closings of the escapes (their ends) ahead.
class Ahead {
public:
    Ahead(PabloBuilder & pb, std::vector<PabloAST *> basis, PabloAST * ends)
    : mPB(pb), mBasis(std::move(basis)), mEnds(ends) {}
    PabloAST * bit(unsigned k, unsigned b) {
        return k ? mPB.createLookahead(mBasis[b], k) : mBasis[b];
    }
    PabloAST * cls(unsigned k, re::CC * cc) {
        auto & m = mMemo[{k, cc->canonicalName()}];
        if (m) return m;
        auto & c = mCompilers[k];
        if (!c) {
            std::vector<PabloAST *> bits(mBasis.size());
            for (unsigned b = 0; b < mBasis.size(); b++) bits[b] = bit(k, b);
            c = std::make_unique<cc::Parabix_CC_Compiler_Builder>(bits);
        }
        return m = c->compileCC(cc, mPB);
    }
    PabloAST * end(unsigned k) {
        return k ? mPB.createLookahead(mEnds, k) : mEnds;
    }
    //  Where the last character of the name is k positions ahead: then at
    //  most FastPathTrailingSpace whitespace characters, and the '}'.
    PabloAST * closeAfter(unsigned k) {
        PabloAST * result = end(k + 1);
        PabloAST * run = mPB.createOnes();
        for (unsigned j = 1; j <= FastPathTrailingSpace; j++) {
            run = mPB.createAnd(run, cls(k + j, space()));
            result = mPB.createOr(result, mPB.createAnd(run, end(k + j + 1)));
        }
        return result;
    }
    //  The string (ASCII letters in either case) k positions ahead.
    PabloAST * str(unsigned k, const std::string & s) {
        PabloAST * r = mPB.createOnes();
        for (size_t i = 0; i < s.size(); i++) r = mPB.createAnd(r, cls(k + i, letter(s[i])));
        return r;
    }
    static re::CC * space() {
        return re::makeCC(re::makeCC(re::makeCC('\t', '\r'), re::makeCC(' ')), re::makeCC('_'));
    }
    static re::CC * alpha() {
        return re::makeCC(re::makeCC('A', 'Z'), re::makeCC('a', 'z'));
    }
    static re::CC * letter(char c) {
        return re::makeCC(re::makeCC(std::toupper(static_cast<unsigned char>(c))),
                          re::makeCC(std::tolower(static_cast<unsigned char>(c))));
    }
private:
    PabloBuilder & mPB;
    const std::vector<PabloAST *> mBasis;
    PabloAST * const mEnds;
    std::map<unsigned, std::unique_ptr<cc::Parabix_CC_Compiler_Builder>> mCompilers;
    std::map<std::pair<unsigned, std::string>, PabloAST *> mMemo;
};

//  The UTF-8 code units of a codepoint (21 bits, at the same position), and
//  the conditions for each to be present (the first always is).
struct UTF8Units {
    std::vector<PabloAST *> bytes[4];
    PabloAST * present[4];
};

UTF8Units encodeUTF8(PabloBuilder & pb, const std::vector<PabloAST *> & cp) {
    BixNumCompiler bnc(pb);
    PabloAST * const zero = pb.createZeroes();
    PabloAST * const one = pb.createOnes();
    auto anyOf = [&](unsigned lo, unsigned hi) {
        PabloAST * r = zero;
        for (unsigned i = lo; i <= hi; i++) r = pb.createOr(r, cp[i]);
        return r;
    };
    PabloAST * const atLeast2 = anyOf(7, 20);
    PabloAST * const atLeast3 = anyOf(11, 20);
    PabloAST * const four = anyOf(16, 20);
    PabloAST * const three = pb.createAnd(atLeast3, pb.createNot(four));
    PabloAST * const two = pb.createAnd(atLeast2, pb.createNot(atLeast3));
    //  The bits lo..hi of the codepoint, then the given high bits.
    auto field = [&](unsigned lo, unsigned hi, std::vector<PabloAST *> high) {
        BixNum r;
        for (unsigned i = lo; i <= hi; i++) r.push_back(cp[i]);
        for (PabloAST * h : high) r.push_back(h);
        return r;
    };
    auto cont = [&](unsigned lo) {return field(lo, lo + 5, {zero, one});};
    const BixNum lead1 = field(0, 6, {zero});
    const BixNum lead2 = field(6, 10, {zero, one, one});
    const BixNum lead3 = field(12, 15, {zero, one, one, one});
    const BixNum lead4 = field(18, 20, {zero, one, one, one, one});
    UTF8Units u;
    u.bytes[0] = bnc.Select(four, lead4, bnc.Select(three, lead3, bnc.Select(two, lead2, lead1)));
    u.bytes[1] = bnc.Select(four, cont(12), bnc.Select(three, cont(6), cont(0)));
    u.bytes[2] = bnc.Select(four, cont(6), cont(0));
    u.bytes[3] = cont(0);
    u.present[0] = one;
    u.present[1] = atLeast2;
    u.present[2] = atLeast3;
    u.present[3] = four;
    return u;
}

//  The basis with the code units of the characters at anchor written from
//  there on, and the positions written.
void writeWindows(PabloBuilder & pb, const std::vector<PabloAST *> & basis, PabloAST * anchor,
                  const UTF8Units & units, std::vector<PabloAST *> & out, PabloAST *& window) {
    out = basis;
    window = pb.createZeroes();
    for (unsigned j = 0; j < 4; j++) {
        PabloAST * const at = pb.createAdvance(pb.createAnd(anchor, units.present[j]), j);
        for (unsigned b = 0; b < 8; b++) {
            PabloAST * const value = pb.createAdvance(pb.createAnd(anchor, units.bytes[j][b]), j);
            out[b] = pb.createOr(pb.createAnd(at, value), pb.createAnd(pb.createNot(at), out[b]));
        }
        window = pb.createOr(window, at);
    }
}

void writeOutputs(PabloKernel * k, PabloBuilder & pb, const std::vector<PabloAST *> & out, PabloAST * window) {
    Var * const basisOut = k->getOutputStreamVar("basisOut");
    for (unsigned b = 0; b < 8; b++) pb.createAssign(pb.createExtract(basisOut, pb.getInteger(b)), out[b]);
    pb.createAssign(pb.createExtract(k->getOutputStreamVar("windows"), pb.getInteger(0)), window);
}

Bindings decoderInputs(StreamSet * Basis, StreamSet * starts, StreamSet * ends, unsigned lookahead) {
    return {Binding{"basis", Basis, FixedRate(), LookAhead(lookahead)}, Binding{"starts", starts},
            Binding{"ends", ends, FixedRate(), LookAhead(lookahead)}};
}

Bindings decoderOutputs(StreamSet * BasisOut, StreamSet * windows) {
    return {Binding{"basisOut", BasisOut}, Binding{"windows", windows}};
}

//  The spans of the escapes of a fast path.
PabloAST * decoderSpans(PabloKernel * k, PabloBuilder & pb) {
    return spansOf(pb, k->getInputStreamSet("starts")[0], k->getInputStreamSet("ends")[0]);
}

std::string trailing() {
    return "_t" + std::to_string(FastPathTrailingSpace);
}

constexpr unsigned LetterLookahead = FastPathTrailingSpace + 1;
constexpr unsigned HexLookahead = 6 + FastPathTrailingSpace + 2;
constexpr unsigned HangulLookahead = 2 + 7 + FastPathTrailingSpace + 1;

}

//  LATIN CAPITAL/SMALL LETTER x: the letter (the last character of the
//  name), with bit 0x20 cleared or set.
LetterNameDecoder::LetterNameDecoder(LLVMTypeSystemInterface & ts, bool capital, StreamSet * Basis, StreamSet * starts,
                                     StreamSet * ends, StreamSet * BasisOut, StreamSet * windows)
: PabloKernel(ts, std::string("LetterNameDecoder") + (capital ? "C" : "S") + trailing(),
              decoderInputs(Basis, starts, ends, LetterLookahead), decoderOutputs(BasisOut, windows))
, mCapital(capital) {}

void LetterNameDecoder::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    const std::vector<PabloAST *> basis = getInputStreamSet("basis");
    Ahead ahead(pb, basis, getInputStreamSet("ends")[0]);
    PabloAST * const anchor = pb.createAnd3(decoderSpans(this, pb), ahead.cls(0, Ahead::alpha()), ahead.closeAfter(0));
    std::vector<PabloAST *> out = basis;
    out[5] = mCapital ? pb.createAnd(basis[5], pb.createNot(anchor)) : pb.createOr(basis[5], anchor);
    writeOutputs(this, pb, out, anchor);
}

//  An algorithmic name or a code point label: the hexadecimal digits after
//  the last '-' (then '>' for a label), at the anchor (the first digit), and
//  the character written over them (4 to 6 digits, at most 4 code units).
HexNameDecoder::HexNameDecoder(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * starts,
                               StreamSet * ends, StreamSet * BasisOut, StreamSet * windows)
: PabloKernel(ts, "HexNameDecoder" + trailing(),
              decoderInputs(Basis, starts, ends, HexLookahead), decoderOutputs(BasisOut, windows)) {}

void HexNameDecoder::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    const std::vector<PabloAST *> basis = getInputStreamSet("basis");
    Ahead ahead(pb, basis, getInputStreamSet("ends")[0]);
    re::CC * const hex = re::makeCC(re::makeCC(re::makeCC('0', '9'), re::makeCC('A', 'F')), re::makeCC('a', 'f'));
    PabloAST * const afterDash = pb.createAdvance(ahead.cls(0, re::makeCC('-')), 1);
    PabloAST * const first = pb.createAnd3(decoderSpans(this, pb), ahead.cls(0, hex), afterDash);
    //  The number of digits: n, then a character other than a digit, which
    //  closes the name (or '>' does).
    PabloAST * digits[7];
    PabloAST * run = pb.createOnes();
    for (unsigned n = 1; n <= 6; n++) {
        run = pb.createAnd(run, ahead.cls(n - 1, hex));
        PabloAST * const closed = pb.createOr(ahead.closeAfter(n - 1),
                                              pb.createAnd(ahead.cls(n, re::makeCC('>')), ahead.closeAfter(n)));
        digits[n] = pb.createAnd3(first, run, pb.createAnd(pb.createNot(ahead.cls(n, hex)), closed));
    }
    //  The value of each digit, and of the digits (the regular expression
    //  allows 4 to 6 digits of a value up to 10FFFF).
    std::vector<BixNum> nibbles;
    for (unsigned i = 0; i < 6; i++) {
        BixNum low{ahead.bit(i, 0), ahead.bit(i, 1), ahead.bit(i, 2), ahead.bit(i, 3)};
        nibbles.push_back(bnc.Select(ahead.bit(i, 6), bnc.AddModular(low, 9), low));
    }
    std::vector<PabloAST *> cp(21, pb.createZeroes());
    PabloAST * anchor = pb.createZeroes();
    for (unsigned n = 4; n <= 6; n++) {
        anchor = pb.createOr(anchor, digits[n]);
        for (unsigned i = 0; i < n; i++) {
            for (unsigned b = 0; b < 4; b++) {
                const unsigned pos = 4 * (n - 1 - i) + b;
                if (pos < 21) cp[pos] = pb.createOr(cp[pos], pb.createAnd(digits[n], nibbles[i][b]));
            }
        }
    }
    std::vector<PabloAST *> out;
    PabloAST * window;
    writeWindows(pb, basis, anchor, encodeUTF8(pb, cp), out, window);
    writeOutputs(this, pb, out, window);
}

//  HANGUL SYLLABLE followed by the Jamo short names (L, V, T): the syllable
//  0xAC00 + (L * 21 + V) * 28 + T, written in 3 code units from the anchor, 2
//  positions before the syllable's letters (the last letter of SYLLABLE, or
//  whitespace, then whitespace).  The letters split into the leading
//  consonants (L), the vowels (V: A, E, I, O, U, W, Y) and the trailing
//  consonants (T).
HangulNameDecoder::HangulNameDecoder(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * starts,
                                     StreamSet * ends, StreamSet * BasisOut, StreamSet * windows)
: PabloKernel(ts, "HangulNameDecoder" + trailing(),
              decoderInputs(Basis, starts, ends, HangulLookahead), decoderOutputs(BasisOut, windows)) {}

void HangulNameDecoder::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    const std::vector<PabloAST *> basis = getInputStreamSet("basis");
    Ahead ahead(pb, basis, getInputStreamSet("ends")[0]);
    re::CC * anyVowel = re::makeCC();
    for (char c : std::string("AEIOUWY")) anyVowel = re::makeCC(anyVowel, Ahead::letter(c));
    //  The anchor: the syllable's letters (1 to 7) start 2 positions ahead,
    //  after whitespace, and close the name.
    PabloAST * word = pb.createZeroes();
    PabloAST * run = pb.createOnes();
    for (unsigned m = 1; m <= 7; m++) {
        run = pb.createAnd(run, ahead.cls(1 + m, Ahead::alpha()));
        word = pb.createOr(word, pb.createAnd(run, ahead.closeAfter(1 + m)));
    }
    PabloAST * const anchor = pb.createAnd3(decoderSpans(this, pb), ahead.cls(1, Ahead::space()), word);
    //  The parts: L at offset 2, then V, then T; the conditions of each
    //  part's alternatives are exclusive, and select the part's contribution
    //  to the syllable's offset (L * 21 * 28, V * 28, T), which are added.
    const unsigned SBits = 14;
    std::vector<BixNum> parts(3, BixNum(SBits, pb.createZeroes()));
    auto add = [&](unsigned part, PabloAST * cond, unsigned value) {
        for (unsigned b = 0; b < SBits; b++) {
            if ((value >> b) & 1) parts[part][b] = pb.createOr(parts[part][b], cond);
        }
    };
    PabloAST * afterL[3] = {pb.createZeroes(), pb.createZeroes(), pb.createZeroes()};   // by the length of L
    for (unsigned l = 0; l < LCount; l++) {
        const std::string & s = UnicodeNames::Hangul_L_suffix(l);
        PabloAST * const c = pb.createAnd(ahead.str(2, s), ahead.cls(2 + s.size(), anyVowel));
        afterL[s.size()] = pb.createOr(afterL[s.size()], c);
        add(0, c, l * VCount * TCount);
    }
    std::map<unsigned, PabloAST *> afterV;              // by the offset of T
    for (unsigned lLen = 0; lLen <= 2; lLen++) {
        for (unsigned v = 0; v < VCount; v++) {
            const std::string & s = UnicodeNames::Hangul_V_suffix(v);
            const unsigned at = 2 + lLen;
            PabloAST * const c = pb.createAnd3(afterL[lLen], ahead.str(at, s), pb.createNot(ahead.cls(at + s.size(), anyVowel)));
            auto & e = afterV[at + s.size()];
            e = e ? pb.createOr(e, c) : c;
            add(1, c, v * TCount);
        }
    }
    for (const auto & e : afterV) {
        for (unsigned t = 0; t < TCount; t++) {
            const std::string & s = UnicodeNames::Hangul_T_suffix(t);
            add(2, pb.createAnd3(e.second, ahead.str(e.first, s), pb.createNot(ahead.cls(e.first + s.size(), Ahead::alpha()))), t);
        }
    }
    const BixNum offset = bnc.AddModular(bnc.AddModular(bnc.ZeroExtend(parts[0], 16), bnc.ZeroExtend(parts[1], 16)),
                                         bnc.ZeroExtend(parts[2], 16));
    const BixNum syllable = bnc.AddModular(offset, 0xAC00);
    std::vector<PabloAST *> cp(syllable.begin(), syllable.end());
    cp.resize(21, pb.createZeroes());
    std::vector<PabloAST *> out;
    PabloAST * window;
    writeWindows(pb, basis, anchor, encodeUTF8(pb, cp), out, window);
    writeOutputs(this, pb, out, window);
}

NameAnyKeep::NameAnyKeep(LLVMTypeSystemInterface & ts, StreamSet * decodedStarts, StreamSet * ends,
                         StreamSet * windows, StreamSet * keep)
: PabloKernel(ts, "NameAnyKeep",
              {Binding{"decodedStarts", decodedStarts}, Binding{"ends", ends}, Binding{"windows", windows}},
              {Binding{"keep", keep}}) {}

void NameAnyKeep::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * const decoded = spansOf(pb, getInputStreamSet("decodedStarts")[0], getInputStreamSet("ends")[0]);
    PabloAST * const keep = pb.createOr(pb.createNot(decoded), getInputStreamSet("windows")[0]);
    pb.createAssign(pb.createExtract(getOutputStreamVar("keep"), pb.getInteger(0)), pb.createInFile(keep));
}

void NameAnyFastPaths(PipelineBuilder & P, StreamSet * Basis, StreamSet * ends,
                      StreamSet * BasisOut, StreamSet * decodedStarts, StreamSet * windows,
                      StreamSet * regionStarts, StreamSet * regionFollows) {
    auto starts = [&](re::RE * pattern) {
        StreamSet * const s = P.CreateStreamSet(1);
        startsOnBytes(P, pattern, Basis, s, regionStarts, regionFollows);
        return s;
    };
    StreamSet * const capital = starts(CapitalLetterNamePattern());
    StreamSet * const small = starts(SmallLetterNamePattern());
    StreamSet * const hex = starts(HexNamePattern());
    StreamSet * const hangul = starts(HangulNamePattern());
    std::vector<StreamSet *> allWindows;
    auto next = [&](bool last) {
        return last ? BasisOut : P.CreateStreamSet(8, 1);
    };
    auto window = [&]() {
        allWindows.push_back(P.CreateStreamSet(1));
        return allWindows.back();
    };
    StreamSet * const b1 = next(false);
    P.CreateKernelCall<LetterNameDecoder>(true, Basis, capital, ends, b1, window());
    StreamSet * const b2 = next(false);
    P.CreateKernelCall<LetterNameDecoder>(false, b1, small, ends, b2, window());
    StreamSet * const b3 = next(false);
    P.CreateKernelCall<HexNameDecoder>(b2, hex, ends, b3, window());
    P.CreateKernelCall<HangulNameDecoder>(b3, hangul, ends, next(true), window());
    P.CreateKernelCall<StreamsMerge>(std::vector<StreamSet *>{capital, small, hex, hangul}, decodedStarts);
    P.CreateKernelCall<StreamsMerge>(allWindows, windows);
}

}
