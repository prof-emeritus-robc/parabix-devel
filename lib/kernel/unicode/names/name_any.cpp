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
#include <llvm/IR/Module.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/ErrorHandling.h>
#include <cctype>
#include <cstring>
#include <map>
#include <unordered_map>
#include <memory>

using namespace pablo;

namespace kernel {

//  -----------------------------------------------------------------------
//  The candidate escapes.

re::RE * NameEscapePattern() {
    return re::RE_Parser::parse("\\\\N[\\t-\\r ]*\\{[-_A-Za-z0-9<>\\t-\\r ]+\\}");
}

//  Whether a basis is of codepoints (21 bits) rather than UTF-8 code units (8).
static bool isU21(StreamSet * Basis) {
    if (Basis->getNumElements() != 8 && Basis->getNumElements() != 21) {
        llvm::report_fatal_error("Name-Any: the basis must have 8 (UTF-8) or 21 (codepoints) streams");
    }
    return Basis->getNumElements() == 21;
}

//  The starts of the matches of a pattern: on UTF-8 code units, in byte mode
//  (fatal if the engine would need Unicode indexing: the patterns have the
//  unique prefix '\', and ASCII classes only), or on codepoints.
static void startsOf(PipelineBuilder & P, re::RE * pattern, StreamSet * Basis, StreamSet * starts,
                     StreamSet * regionStarts, StreamSet * regionFollows) {
    RE_ModeOptions opts;
    opts.goal = re::RE_Goal::MatchStarts;
    const PreparedRE prepared = prepareRE(pattern, opts);
    const cc::Alphabet * const alphabet = isU21(Basis) ? static_cast<const cc::Alphabet *>(&cc::Unicode)
                                                       : static_cast<const cc::Alphabet *>(&cc::UTF8);
    RE_PipelineBuilder engine(P, regionStarts ? RE_context{alphabet, Basis, regionStarts, regionFollows}
                                              : RE_context{alphabet, Basis});
    engine.matchStartsPipeline(prepared, starts);
    if (!isU21(Basis) && engine.usesUnicodeIndexing()) {
        llvm::report_fatal_error("Name-Any: the escapes are not found on the bytes");
    }
}

void NameEscapeCandidates(PipelineBuilder & P, StreamSet * Basis,
                          StreamSet * starts, StreamSet * ends, StreamSet * spans,
                          StreamSet * regionStarts, StreamSet * regionFollows) {
    startsOf(P, NameEscapePattern(), Basis, starts, regionStarts, regionFollows);
    P.CreateKernelCall<NameEscapeSpans>(Basis, starts, ends, spans);
}

NameEscapeSpans::NameEscapeSpans(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * starts,
                                 StreamSet * ends, StreamSet * spans)
: PabloKernel(ts, "NameEscapeSpans" + std::to_string(Basis->getNumElements()),
              {Binding{"basis", Basis}, Binding{"starts", starts}},
              {Binding{"ends", ends}, Binding{"spans", spans}}) {}

void NameEscapeSpans::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    cc::Parabix_CC_Compiler_Builder ccc(getInputStreamSet("basis"));
    PabloAST * const close = ccc.compileCC(re::makeCC('}'), pb);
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
        //  property), and of the name aliases.
        auto * const names = llvm::cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::na));
        std::vector<std::string> keys;
        for (const UCD::interval_t range : NameLookupWriter::IndividuallyNamed()) {
            for (UCD::codepoint_t cp = range.first; cp <= range.second; cp++) {
                const std::string name = names->GetStringValue(cp);
                if (!name.empty()) keys.push_back(LooseNameKey(name));
            }
        }
        auto * const aliases = llvm::cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::Name_Alias));
        for (unsigned i = 0; i < aliases->GetExplicitCps().size(); i++) {
            keys.push_back(LooseNameKey(aliases->GetExplicitValue(i)));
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
        if (prefix[0] == '<') continue;     // (the labels: all of them below)
        if (!alts.empty()) alts += "|";
        alts += phrasePattern(prefix) + hexValuePattern();
    }
    //  Any code point label: '<', the characters of a name (but '<' and '>'), '-',
    //  the digits, '>' -- the Unicode Standard's (<control-0009>, <private-use-E000>,
    //  ...), ICU's (<private use area-E000>, <unassigned-0378>), anyone's: the
    //  code point is decoded, whatever kind the label claims, never looked up.
    alts += "|<[A-Za-z0-9\\t-\\r _-]*-" + hexValuePattern() + ">";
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

//  The characters at anchor (codepoints cp) written: in UTF-8 code units from
//  the anchor on, or (on a basis of codepoints) at the anchor; and the
//  positions written.
void writeWindows(PabloBuilder & pb, const std::vector<PabloAST *> & basis, PabloAST * anchor,
                  const std::vector<PabloAST *> & cp, std::vector<PabloAST *> & out, PabloAST *& window);

//  The basis with the code units of the characters at anchor written from
//  there on, and the positions written.
void writeUTF8Windows(PabloBuilder & pb, const std::vector<PabloAST *> & basis, PabloAST * anchor,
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
    for (unsigned b = 0; b < out.size(); b++) pb.createAssign(pb.createExtract(basisOut, pb.getInteger(b)), out[b]);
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

void writeWindows(PabloBuilder & pb, const std::vector<PabloAST *> & basis, PabloAST * anchor,
                  const std::vector<PabloAST *> & cp, std::vector<PabloAST *> & out, PabloAST *& window) {
    if (basis.size() == 8) {
        writeUTF8Windows(pb, basis, anchor, encodeUTF8(pb, cp), out, window);
        return;
    }
    out = basis;
    for (unsigned b = 0; b < 21; b++) {
        out[b] = pb.createOr(pb.createAnd(anchor, cp[b]), pb.createAnd(pb.createNot(anchor), basis[b]));
    }
    window = anchor;
}

std::string trailing(StreamSet * Basis) {
    return "_t" + std::to_string(FastPathTrailingSpace) + "_b" + std::to_string(Basis->getNumElements());
}

constexpr unsigned LetterLookahead = FastPathTrailingSpace + 1;
constexpr unsigned HexLookahead = 6 + FastPathTrailingSpace + 2;
constexpr unsigned HangulLookahead = 2 + 7 + FastPathTrailingSpace + 1;

}

//  LATIN CAPITAL/SMALL LETTER x: the letter (the last character of the
//  name), with bit 0x20 cleared or set.
LetterNameDecoder::LetterNameDecoder(LLVMTypeSystemInterface & ts, bool capital, StreamSet * Basis, StreamSet * starts,
                                     StreamSet * ends, StreamSet * BasisOut, StreamSet * windows)
: PabloKernel(ts, std::string("LetterNameDecoder") + (capital ? "C" : "S") + trailing(Basis),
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
: PabloKernel(ts, "HexNameDecoder" + trailing(Basis),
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
    writeWindows(pb, basis, anchor, cp, out, window);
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
: PabloKernel(ts, "HangulNameDecoder" + trailing(Basis),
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
    writeWindows(pb, basis, anchor, cp, out, window);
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
        startsOf(P, pattern, Basis, s, regionStarts, regionFollows);
        return s;
    };
    StreamSet * const capital = starts(CapitalLetterNamePattern());
    StreamSet * const small = starts(SmallLetterNamePattern());
    StreamSet * const hex = starts(HexNamePattern());
    StreamSet * const hangul = starts(HangulNamePattern());
    std::vector<StreamSet *> allWindows;
    auto next = [&](bool last) {
        return last ? BasisOut : P.CreateStreamSet(Basis->getNumElements(), 1);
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

//  -----------------------------------------------------------------------
//  The lookup.

namespace {

bool validCodepoint(int64_t cp) {
    return (cp >= 0) && (cp <= 0x10FFFF) && !((cp >= 0xD800) && (cp <= 0xDFFF));
}

//  The value of 4 to 6 hexadecimal digits, or -1.
int64_t hexValue(const std::string & s) {
    if (s.size() < 4 || s.size() > 6) return -1;
    int64_t v = 0;
    for (char c : s) {
        if (!std::isxdigit(static_cast<unsigned char>(c))) return -1;
        v = v * 16 + (std::isdigit(static_cast<unsigned char>(c)) ? c - '0' : std::toupper(static_cast<unsigned char>(c)) - 'A' + 10);
    }
    return v;
}

//  The loose keys of the Name property (and of the ASCII letters, named
//  algorithmically by UnicodeNames), and of the name aliases (all of each
//  codepoint's: NULL and NUL, LINE FEED, LF, NEW LINE, END OF LINE and EOL,
//  ...; names and aliases share one namespace, UAX #44).
const std::unordered_map<std::string, uint32_t> & looseNameTable() {
    static const std::unordered_map<std::string, uint32_t> table = [] {
        std::unordered_map<std::string, uint32_t> t;
        auto * const names = llvm::cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::na));
        for (const UCD::interval_t range : NameLookupWriter::IndividuallyNamed()) {
            for (UCD::codepoint_t cp = range.first; cp <= range.second; cp++) {
                const std::string name = names->GetStringValue(cp);
                if (!name.empty()) t.emplace(LooseNameKey(name), cp);
            }
        }
        auto * const aliases = llvm::cast<UCD::StringPropertyObject>(UCD::getPropertyObject(UCD::Name_Alias));
        for (unsigned i = 0; i < aliases->GetExplicitCps().size(); i++) {
            t.emplace(LooseNameKey(aliases->GetExplicitValue(i)), aliases->GetExplicitCps()[i]);
        }
        for (const auto k : {UnicodeNames::ASCII_Small_Letter, UnicodeNames::ASCII_Capital_Letter}) {
            for (const UCD::interval_t range : UnicodeNames::AlgorithmicCodepointSet(k)) {
                for (UCD::codepoint_t cp = range.first; cp <= range.second; cp++) {
                    t.emplace(LooseNameKey(UnicodeNames::AlgorithmicName(cp)), cp);
                }
            }
        }
        return t;
    }();
    return table;
}

//  The index of a Jamo short name (upper case) in its table, or -1.
int jamoIndex(const std::string & s, const std::string & (*suffix)(unsigned), unsigned count) {
    for (unsigned i = 0; i < count; i++) if (suffix(i) == s) return static_cast<int>(i);
    return -1;
}

bool isJamoVowel(char c) {
    return std::strchr("AEIOUWY", c) != nullptr;
}

//  An algorithmic name, by its loose key, or -1.
int64_t algorithmicLookup(const std::string & key) {
    const std::string hangul = LooseNameKey(UnicodeNames::NamePrefix(UnicodeNames::Hangul));
    if (key.compare(0, hangul.size(), hangul) == 0) {
        const std::string syllable = key.substr(hangul.size());
        size_t v = 0;
        while (v < syllable.size() && !isJamoVowel(syllable[v])) v++;
        size_t t = v;
        while (t < syllable.size() && isJamoVowel(syllable[t])) t++;
        const int L = jamoIndex(syllable.substr(0, v), UnicodeNames::Hangul_L_suffix, LCount);
        const int V = jamoIndex(syllable.substr(v, t - v), UnicodeNames::Hangul_V_suffix, VCount);
        const int T = jamoIndex(syllable.substr(t), UnicodeNames::Hangul_T_suffix, TCount);
        if (L < 0 || V < 0 || T < 0 || t == v) return -1;
        return 0xAC00 + (L * VCount + V) * TCount + T;
    }
    for (unsigned k = 0; k <= static_cast<unsigned>(UnicodeNames::Reserved); k++) {
        const std::string & prefix = UnicodeNames::NamePrefix(static_cast<UnicodeNames::NameKind>(k));
        if (prefix.empty() || prefix.back() != '-' || prefix[0] == '<') continue;
        const std::string p = LooseNameKey(prefix.substr(0, prefix.size() - 1));
        if (key.compare(0, p.size(), p) != 0) continue;
        const int64_t v = hexValue(key.substr(p.size()));
        if (v >= 0) return v;
    }
    return -1;
}

//  The text of a name without whitespace and '_', in lower case: for a code
//  point label, '<' ... '>'.
std::string labelText(const std::string & name) {
    std::string s;
    for (char c : name) {
        if (c == '_' || std::isspace(static_cast<unsigned char>(c))) continue;
        s += static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return s;
}

//  Whether a name is a code point label: enclosed in '<' and '>' (whitespace
//  and '_' around them ignored).  A label is never looked up as a name.
bool isLabel(const std::string & s) {
    return s.size() >= 2 && s.front() == '<' && s.back() == '>';
}

//  The code point of a code point label (in the form of labelText): '<',
//  anything, '-' and 4 to 6 hexadecimal digits, '>', decoded, whatever kind the
//  label claims -- the Unicode Standard's (<control-0009>, <private-use-E000>,
//  <reserved-0378>, ...), ICU's (<private use area-E000>, <unassigned-0378>),
//  those of other implementations or Unicode versions (ICU 78's
//  <unassigned-0558> is U+0558, assigned in 18.0) -- or -1.
int64_t labelValue(const std::string & s) {
    const size_t dash = s.rfind('-');
    if (dash == std::string::npos || dash == 0) return -1;
    return hexValue(s.substr(dash + 1, s.size() - 2 - dash));
}

//  A name in algorithmic form, with any prefix: the hexadecimal digits
//  after its last '-', or -1.
int64_t genericLookup(const std::string & name) {
    size_t end = name.size();
    while (end > 0 && (name[end - 1] == '_' || std::isspace(static_cast<unsigned char>(name[end - 1])))) end--;
    const size_t dash = name.rfind('-', end);
    if (dash == std::string::npos || dash == 0 || dash + 1 >= end) return -1;
    return hexValue(name.substr(dash + 1, end - dash - 1));
}

}

int64_t NameAnyLookup(const std::string & name) {
    const std::string label = labelText(name);
    if (isLabel(label)) {
        const int64_t cp = labelValue(label);
        return validCodepoint(cp) ? cp : -1;
    }
    const std::string key = LooseNameKey(name);
    int64_t cp = -1;
    const auto & table = looseNameTable();
    const auto f = table.find(key);
    if (f != table.end()) {
        cp = f->second;
    } else if ((cp = algorithmicLookup(key)) < 0) {
        cp = genericLookup(name);
    }
    return validCodepoint(cp) ? cp : -1;
}

namespace {

//  The bits of a stream set of `streams` streams, from the block of position
//  0 (blocks of BlockWidth positions of each stream in turn).
struct StreamWords {
    uint64_t * words;
    uint64_t streams;
    uint64_t wordsPerBlock;     // of one stream
    uint64_t * word(uint64_t j, uint64_t r) const {
        const uint64_t blockBits = wordsPerBlock * 64;
        return words + (r / blockBits) * streams * wordsPerBlock + j * wordsPerBlock + (r % blockBits) / 64;
    }
    bool bit(uint64_t j, uint64_t r) const {
        return (*word(j, r) >> (r % 64)) & 1;
    }
    void put(uint64_t j, uint64_t r, bool v) const {
        const uint64_t m = uint64_t(1) << (r % 64);
        *word(j, r) = v ? (*word(j, r) | m) : (*word(j, r) & ~m);
    }
    //  The value at a position (a code unit or codepoint, of all the streams).
    uint32_t value(uint64_t r) const {
        uint32_t v = 0;
        for (uint64_t j = 0; j < streams; j++) v |= static_cast<uint32_t>(bit(j, r)) << j;
        return v;
    }
    void putValue(uint64_t r, uint32_t v) const {
        for (uint64_t j = 0; j < streams; j++) put(j, r, (v >> j) & 1);
    }
};

size_t encodeUTF8(uint32_t cp, uint8_t * u) {
    if (cp < 0x80) {u[0] = cp; return 1;}
    if (cp < 0x800) {u[0] = 0xC0 | (cp >> 6); u[1] = 0x80 | (cp & 0x3F); return 2;}
    if (cp < 0x10000) {u[0] = 0xE0 | (cp >> 12); u[1] = 0x80 | ((cp >> 6) & 0x3F); u[2] = 0x80 | (cp & 0x3F); return 3;}
    u[0] = 0xF0 | (cp >> 18); u[1] = 0x80 | ((cp >> 12) & 0x3F); u[2] = 0x80 | ((cp >> 6) & 0x3F); u[3] = 0x80 | (cp & 0x3F);
    return 4;
}

}

//  The escapes of the items [0, items) of an invocation looked up: the basis
//  (of streams streams: 8 for UTF-8 code units, 21 for codepoints) copied to
//  out, with the characters found written from the starts of their escapes
//  (in UTF-8, or as a codepoint at the start), marked in windows, and their
//  starts in decoded.  The code units of a window beyond the items are kept
//  in pending (a count, then the code units) and written at the start of the
//  next invocation's items.  Positions [items, items + limit) of the basis
//  are available beyond the items (none on the final invocation).
extern "C" void parabix_name_any_lookup(uint64_t * basis, uint64_t * candidates, uint64_t * fastStarts,
                                        uint64_t * out, uint64_t * windows, uint64_t * decoded, uint64_t * pending,
                                        uint64_t streams, uint64_t blockWidth, uint64_t items, uint64_t isFinal,
                                        uint64_t limit) {
    const uint64_t wordsPerBlock = blockWidth / 64;
    const StreamWords in{basis, streams, wordsPerBlock};
    const StreamWords cand{candidates, 1, wordsPerBlock};
    const StreamWords fast{fastStarts, 1, wordsPerBlock};
    const StreamWords o{out, streams, wordsPerBlock};
    const StreamWords win{windows, 1, wordsPerBlock};
    const StreamWords dec{decoded, 1, wordsPerBlock};
    const uint64_t blocks = (items + blockWidth - 1) / blockWidth;
    std::memcpy(out, basis, blocks * streams * (blockWidth / 8));
    std::memset(windows, 0, blocks * (blockWidth / 8));
    std::memset(decoded, 0, blocks * (blockWidth / 8));
    //  The code units carried over from the previous invocation.
    const uint64_t carried = pending[0];
    for (uint64_t i = 0; i < carried && i < items; i++) {
        o.putValue(i, static_cast<uint32_t>(pending[1 + i]));
        win.put(0, i, true);
    }
    pending[0] = 0;
    const uint64_t available = isFinal ? items : items + limit;
    for (uint64_t w = 0; w < blocks * wordsPerBlock; w++) {
        const uint64_t blk = w / wordsPerBlock, k = w % wordsPerBlock;
        uint64_t bits = cand.words[blk * wordsPerBlock + k] & ~fast.words[blk * wordsPerBlock + k];
        while (bits) {
            const uint64_t s = w * 64 + static_cast<uint64_t>(__builtin_ctzll(bits));
            bits &= bits - 1;
            if (s >= items) break;
            //  The name: from after the '{' to the '}'.
            uint64_t r = s + 2;
            while (r < available && r - s < limit && in.value(r) != '{') r++;
            const uint64_t open = r;
            while (r < available && r - s < limit && in.value(r) != '}') r++;
            if (r >= available || r - s >= limit || in.value(r) != '}') continue;
            std::string name;
            for (uint64_t i = open + 1; i < r; i++) name += static_cast<char>(in.value(i));     // (ASCII)
            const int64_t cp = NameAnyLookup(name);
            if (cp < 0) continue;
            if (streams == 21) {
                o.putValue(s, static_cast<uint32_t>(cp));
                win.put(0, s, true);
                dec.put(0, s, true);
                continue;
            }
            uint8_t units[4];
            const size_t n = encodeUTF8(static_cast<uint32_t>(cp), units);
            for (size_t i = 0; i < n; i++) {
                if (s + i < items) {
                    o.putValue(s + i, units[i]);
                    win.put(0, s + i, true);
                } else {
                    pending[1 + pending[0]++] = units[i];
                }
            }
            dec.put(0, s, true);
        }
    }
}

NameLookupDecoder::NameLookupDecoder(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * candidates,
                                     StreamSet * fastStarts, StreamSet * BasisOut, StreamSet * windows,
                                     StreamSet * decodedStarts)
: MultiBlockKernel(ts, "NameLookupDecoder" + std::to_string(NameLookupLimit) + "_b" + std::to_string(Basis->getNumElements()),
                   {Binding{"basis", Basis, FixedRate(1), LookAhead(NameLookupLimit)},
                    Binding{"candidates", candidates}, Binding{"fastStarts", fastStarts}},
                   {Binding{"basisOut", BasisOut}, Binding{"windows", windows}, Binding{"decodedStarts", decodedStarts}},
                   {}, {},
                   {InternalScalar{llvm::ArrayType::get(ts.getInt64Ty(), 5), "pending"}}) {
    isU21(Basis);
    setStride(ts.getBitBlockWidth());
}

void NameLookupDecoder::linkExternalMethods(KernelBuilder & b) {
    b.LinkFunction("parabix_name_any_lookup", parabix_name_any_lookup);
    Kernel::linkExternalMethods(b);
}

void NameLookupDecoder::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    llvm::Type * const i64Ty = b.getInt64Ty();
    auto toI64 = [&](llvm::Value * v) {return b.CreateZExtOrTrunc(v, i64Ty);};
    llvm::Value * const strideItems = toI64(b.CreateMul(numOfStrides, b.getSize(getStride())));
    llvm::Value * const accessible = toI64(b.getAccessibleItemCount("basis"));
    llvm::Value * const isFinal = b.isFinal();
    llvm::Value * const items = b.CreateSelect(isFinal, b.CreateUMin(accessible, strideItems), strideItems);
    llvm::Function * const lookup = b.getModule()->getFunction("parabix_name_any_lookup");
    b.CreateCall(lookup->getFunctionType(), lookup,
                 {b.getInputStreamBlockPtr("basis", b.getInt32(0)),
                  b.getInputStreamBlockPtr("candidates", b.getInt32(0)),
                  b.getInputStreamBlockPtr("fastStarts", b.getInt32(0)),
                  b.getOutputStreamBlockPtr("basisOut", b.getInt32(0)),
                  b.getOutputStreamBlockPtr("windows", b.getInt32(0)),
                  b.getOutputStreamBlockPtr("decodedStarts", b.getInt32(0)),
                  b.getScalarFieldPtr("pending").first,
                  b.getInt64(getInputStreamSet(0)->getNumElements()),
                  b.getInt64(b.getBitBlockWidth()), items, toI64(isFinal), b.getInt64(NameLookupLimit)});
}

void NameAnyPipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * Decoded, StreamSet * keep,
                     StreamSet * regionStarts, StreamSet * regionFollows) {
    StreamSet * const starts = P.CreateStreamSet(1);
    StreamSet * const ends = P.CreateStreamSet(1);
    StreamSet * const spans = P.CreateStreamSet(1);
    NameEscapeCandidates(P, Basis, starts, ends, spans, regionStarts, regionFollows);
    StreamSet * const fastBasis = P.CreateStreamSet(Basis->getNumElements(), 1);
    StreamSet * const fastStarts = P.CreateStreamSet(1);
    StreamSet * const fastWindows = P.CreateStreamSet(1);
    NameAnyFastPaths(P, Basis, ends, fastBasis, fastStarts, fastWindows, regionStarts, regionFollows);
    StreamSet * const lookupStarts = P.CreateStreamSet(1);
    StreamSet * const lookupWindows = P.CreateStreamSet(1);
    P.CreateKernelCall<NameLookupDecoder>(fastBasis, starts, fastStarts, Decoded, lookupWindows, lookupStarts);
    StreamSet * const decodedStarts = P.CreateStreamSet(1);
    P.CreateKernelCall<StreamsMerge>(std::vector<StreamSet *>{fastStarts, lookupStarts}, decodedStarts);
    StreamSet * const windows = P.CreateStreamSet(1);
    P.CreateKernelCall<StreamsMerge>(std::vector<StreamSet *>{fastWindows, lookupWindows}, windows);
    P.CreateKernelCall<NameAnyKeep>(decodedStarts, ends, windows, keep);
}

}
