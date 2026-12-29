/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/unicode/thai/thai_break.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/unicode/charclasses.h>
#include <pablo/pablo.h>
#include <re/adt/re_cc.h>
#include <ucd/core/unicode_set.h>
#include <ucd/data/PropertyAliases.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/ErrorHandling.h>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

using namespace pablo;
using namespace llvm;

namespace kernel {

//  -----------------------------------------------------------------------
//  Character classes.

static UCD::UnicodeSet propertySet(UCD::property_t prop, const std::string & value) {
    return UCD::getPropertyObject(prop)->GetCodepointSet(value);
}

static UCD::UnicodeSet range(UCD::codepoint_t lo, UCD::codepoint_t hi) {
    return UCD::UnicodeSet(lo, hi);
}

std::vector<UCD::UnicodeSet> ThaiBreakClassSets() {
    using UCD::UnicodeSet;
    const UnicodeSet han = propertySet(UCD::sc, "Han");
    const UnicodeSet wbExtend = propertySet(UCD::WB, "Extend") - han;           // word.txt: $Extend less $Han
    const UnicodeSet exfm = wbExtend + propertySet(UCD::WB, "Format") + propertySet(UCD::WB, "ZWJ");
    const UnicodeSet sa = propertySet(UCD::lb, "SA");
    const UnicodeSet dictionaryCJK = han + propertySet(UCD::sc, "Hiragana") + propertySet(UCD::WB, "Katakana")
                                     + range(0xAC00, 0xD7A3);
    const UnicodeSet control = propertySet(UCD::GCB, "Control");
    const UnicodeSet aletterPlus = (propertySet(UCD::WB, "ALetter") - dictionaryCJK) + (sa - wbExtend - control);
    const UnicodeSet ahletter = aletterPlus + propertySet(UCD::WB, "Hebrew_Letter");
    const UnicodeSet joinBase = ahletter + propertySet(UCD::WB, "Numeric") + propertySet(UCD::WB, "ExtendNumLet");
    const UnicodeSet mid = propertySet(UCD::WB, "MidLetter") + propertySet(UCD::WB, "MidNumLet")
                           + propertySet(UCD::WB, "Single_Quote");
    UnicodeSet letterOrMark;
    for (const char * gc : {"Lu", "Ll", "Lt", "Lm", "Lo", "Mn", "Mc", "Me"}) letterOrMark = letterOrMark + propertySet(UCD::gc, gc);
    UnicodeSet marks;
    for (const char * gc : {"Mn", "Mc", "Me"}) marks = marks + propertySet(UCD::gc, gc);
    const UnicodeSet thaiWord = propertySet(UCD::sc, "Thai") & sa;
    const UnicodeSet endWord = thaiWord - UnicodeSet(0x0E31) - range(0x0E40, 0x0E44);
    const UnicodeSet beginWord = range(0x0E01, 0x0E2E) + range(0x0E40, 0x0E44);
    std::vector<UnicodeSet> sets(ThaiClassCount);
    sets[ThaiWord] = thaiWord;
    sets[ThaiWordExFm] = thaiWord & exfm;
    sets[ExFm] = exfm;
    sets[JoinBase] = joinBase;
    sets[AHLetter] = ahletter;
    sets[MidLetterClass] = mid;
    sets[LetterOrMark] = letterOrMark;
    sets[ThaiMark] = thaiWord & marks;
    sets[EndWord] = endWord;
    sets[BeginWord] = beginWord;
    sets[Paiyannoi] = UnicodeSet(0x0E2F);
    sets[Maiyamok] = UnicodeSet(0x0E46);
    return sets;
}

std::vector<re::CC *> ThaiBreakClassCCs() {
    std::vector<re::CC *> ccs;
    for (UCD::UnicodeSet & s : ThaiBreakClassSets()) ccs.push_back(re::makeCC(std::move(s)));
    return ccs;
}

bool ThaiBreakScope(const UCD::UnicodeSet & filter) {
    static const std::vector<UCD::UnicodeSet> sets = ThaiBreakClassSets();
    const UCD::UnicodeSet & word = sets[ThaiWord];
    return word.subset(filter) && (filter & sets[LetterOrMark]).subset(word);
}

//  -----------------------------------------------------------------------
//  The word list.

std::string ThaiDictionaryPath() {
    const std::string rel = "/icu4c/source/data/brkitr/dictionaries/thaidict.txt";
    const char * dir = std::getenv("PARABIX_ICU_DIR");
    if (dir && *dir) return std::string(dir) + rel;
#ifdef PARABIX_SOURCE_ICU_DIR
    return std::string(PARABIX_SOURCE_ICU_DIR) + rel;
#else
    return "third_party/icu" + rel;
#endif
}

namespace {

//  A trie of the words, over the characters U+0E00..U+0E7F (all of the
//  list's: a word with another character is not one ICU's Thai dictionary
//  can match, as its byte transform maps only U+0E00..U+0EFD).
struct ThaiTrie {
    std::unordered_map<uint32_t, uint32_t> children;      // (node << 7 | char - U+0E00) -> child
    std::vector<uint8_t> isWord;
    std::vector<uint8_t> hasChild;
    bool loaded = false;

    void load(const std::string & path) {
        isWord.push_back(0);
        hasChild.push_back(0);
        std::ifstream in(path);
        if (!in) report_fatal_error(StringRef("Thai word breaks: cannot read " + path));
        std::string line;
        while (std::getline(in, line)) {
            if (line.compare(0, 3, "\xEF\xBB\xBF") == 0) line.erase(0, 3);
            const size_t hash = line.find('#');
            if (hash != std::string::npos) line.erase(hash);
            //  The first field (a value may follow after whitespace).
            size_t b = line.find_first_not_of(" \t\r");
            if (b == std::string::npos) continue;
            size_t e = line.find_first_of(" \t\r", b);
            const std::string word = line.substr(b, e == std::string::npos ? std::string::npos : e - b);
            addWord(word);
        }
        loaded = true;
    }

    void addWord(const std::string & utf8) {
        std::vector<uint32_t> cps;
        for (size_t i = 0; i < utf8.size();) {
            const unsigned char c = utf8[i];
            uint32_t cp;
            size_t n;
            if (c < 0x80) {cp = c; n = 1;}
            else if (c < 0xE0) {cp = c & 0x1F; n = 2;}
            else if (c < 0xF0) {cp = c & 0x0F; n = 3;}
            else {cp = c & 0x07; n = 4;}
            for (size_t j = 1; j < n && i + j < utf8.size(); j++) cp = (cp << 6) | (utf8[i + j] & 0x3F);
            i += n;
            if (cp < 0x0E00 || cp > 0x0E7F) return;
            cps.push_back(cp);
        }
        if (cps.empty() || cps.size() > ThaiMaxWord) return;
        uint32_t node = 0;
        for (uint32_t cp : cps) {
            const uint32_t key = (node << 7) | (cp - 0x0E00);
            auto f = children.find(key);
            if (f == children.end()) {
                const uint32_t child = static_cast<uint32_t>(isWord.size());
                isWord.push_back(0);
                hasChild.push_back(0);
                children.emplace(key, child);
                hasChild[node] = 1;
                node = child;
            } else {
                node = f->second;
            }
        }
        isWord[node] = 1;
    }

    //  The child of node by the character cp, or -1.
    int64_t child(uint32_t node, uint32_t cp) const {
        if (cp < 0x0E00 || cp > 0x0E7F) return -1;
        auto f = children.find((node << 7) | (cp - 0x0E00));
        return f == children.end() ? int64_t(-1) : int64_t(f->second);
    }
};

ThaiTrie & thaiTrie() {
    static ThaiTrie trie;
    static std::once_flag once;
    std::call_once(once, [] {trie.load(ThaiDictionaryPath());});
    return trie;
}

}

//  The callback of ThaiDictionaryKernel: for each Thai word character at p
//  (bit ThaiWord of the classes), the words of the trie that start there.
//  The bytes are those of the stride and its lookahead (ThaiMaxWord Thai
//  characters); a word is read as long as its characters are Thai (3 bytes,
//  E0 B8/B9 xx) and within the bytes available.
extern "C" void parabix_thai_dictionary(const uint8_t * bytes, const uint64_t * classes, uint64_t * dict,
                                        uint64_t blockWidth, uint64_t items, uint64_t available) {
    const ThaiTrie & trie = thaiTrie();
    const uint64_t wordsPerBlock = blockWidth / 64;
    const uint64_t blocks = (items + blockWidth - 1) / blockWidth;
    const uint64_t dictStreams = ThaiMaxWord + 1;
    std::memset(dict, 0, blocks * dictStreams * (blockWidth / 8));
    auto put = [&](unsigned stream, uint64_t p) {
        const uint64_t blk = p / blockWidth, r = p % blockWidth;
        dict[blk * dictStreams * wordsPerBlock + stream * wordsPerBlock + r / 64] |= uint64_t(1) << (r % 64);
    };
    auto thaiAt = [&](uint64_t q) -> int64_t {
        if (q + 3 > available) return -1;
        if (bytes[q] != 0xE0 || (bytes[q + 1] != 0xB8 && bytes[q + 1] != 0xB9) || (bytes[q + 2] & 0xC0) != 0x80) return -1;
        return 0x0E00 | ((bytes[q + 1] & 1) << 6) | (bytes[q + 2] & 0x3F);
    };
    for (uint64_t blk = 0; blk < blocks; blk++) {
        for (uint64_t k = 0; k < wordsPerBlock; k++) {
            uint64_t bits = classes[blk * ThaiClassCount * wordsPerBlock + ThaiWord * wordsPerBlock + k];
            while (bits) {
                const uint64_t p = blk * blockWidth + k * 64 + static_cast<uint64_t>(__builtin_ctzll(bits));
                bits &= bits - 1;
                if (p >= items) break;
                uint32_t node = 0;
                bool any = false;
                for (unsigned len = 1; len <= ThaiMaxWord; len++) {
                    const int64_t cp = thaiAt(p + 3 * (len - 1));
                    if (cp < 0) break;
                    const int64_t c = trie.child(node, static_cast<uint32_t>(cp));
                    if (c < 0) break;
                    node = static_cast<uint32_t>(c);
                    if (len == 2 && trie.hasChild[node]) put(1, p);
                    if (trie.isWord[node] && len >= 2) {
                        put(len, p);
                        any = true;
                    }
                    if (!trie.hasChild[node]) break;
                }
                if (any) put(0, p);
            }
        }
    }
}

ThaiDictionaryKernel::ThaiDictionaryKernel(LLVMTypeSystemInterface & ts, StreamSet * ByteStream, StreamSet * classes,
                                           StreamSet * dict)
: MultiBlockKernel(ts, "ThaiDictionary" + std::to_string(ThaiMaxWord),
                   {Binding{"bytes", ByteStream, FixedRate(1), LookAhead(3 * ThaiMaxWord)},
                    Binding{"classes", classes}},
                   {Binding{"dict", dict}}, {}, {}, {}) {
    setStride(ts.getBitBlockWidth());
}

void ThaiDictionaryKernel::linkExternalMethods(KernelBuilder & b) {
    b.LinkFunction("parabix_thai_dictionary", parabix_thai_dictionary);
    Kernel::linkExternalMethods(b);
}

void ThaiDictionaryKernel::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    Type * const i64Ty = b.getInt64Ty();
    auto toI64 = [&](Value * v) {return b.CreateZExtOrTrunc(v, i64Ty);};
    Value * const strideItems = toI64(b.CreateMul(numOfStrides, b.getSize(getStride())));
    Value * const accessible = toI64(b.getAccessibleItemCount("bytes"));
    Value * const isFinal = b.isFinal();
    Value * const items = b.CreateSelect(isFinal, b.CreateUMin(accessible, strideItems), strideItems);
    //  The bytes readable: the stride's and, but at the end, its lookahead.
    Value * const available = b.CreateSelect(isFinal, items, b.CreateAdd(items, b.getInt64(3 * ThaiMaxWord)));
    Function * const fn = b.getModule()->getFunction("parabix_thai_dictionary");
    b.CreateCall(fn->getFunctionType(), fn,
                 {b.CreatePointerCast(b.getInputStreamBlockPtr("bytes", b.getInt32(0)), b.getInt8PtrTy()),
                  b.CreatePointerCast(b.getInputStreamBlockPtr("classes", b.getInt32(0)), PointerType::get(b.getContext(), 0)),
                  b.CreatePointerCast(b.getOutputStreamBlockPtr("dict", b.getInt32(0)), PointerType::get(b.getContext(), 0)),
                  b.getInt64(b.getBitBlockWidth()), items, available});
}

//  -----------------------------------------------------------------------
//  The Pablo kernels.

namespace {

//  Streams of a Pablo kernel's scope, with the helpers of the equations.
struct ThaiStreams {
    PabloBuilder & pb;
    std::vector<PabloAST *> cls;
    std::vector<PabloAST *> clsRef;     // (the input streams, for Lookahead)

    PabloAST * adv(PabloAST * x, int64_t n) {return n == 0 ? x : pb.createAdvance(x, n);}
    //  E(p + j): the position j bytes ahead ends a Thai run (j a multiple of 3, ≥ 3).
    PabloAST * endAhead(int64_t j) {
        PabloAST * prev = j == 3 ? clsRef[ThaiWord] : pb.createLookahead(clsRef[ThaiWord], j - 3);
        return pb.createAnd(prev, pb.createNot(pb.createLookahead(clsRef[ThaiWord], j)));
    }
};

}

ThaiGoodKernel::ThaiGoodKernel(LLVMTypeSystemInterface & ts, StreamSet * classes, StreamSet * dict, StreamSet * good)
: PabloKernel(ts, "ThaiGood" + std::to_string(ThaiMaxWord),
              {Binding{"classes", classes, FixedRate(1), LookAhead(3 * ThaiMaxWord)},
               Binding{"dict", dict, FixedRate(1), LookAhead(3 * ThaiMaxWord)}},
              {Binding{"good", good}}) {}

void ThaiGoodKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> cls = getInputStreamSet("classes");
    std::vector<PabloAST *> D = getInputStreamSet("dict");
    ThaiStreams s{pb, cls, cls};
    PabloAST * const W = D[0];
    PabloAST * longer = pb.createZeroes();
    PabloAST * good = pb.createZeroes();
    for (unsigned k = ThaiMaxWord; k >= 2; k--) {
        PabloAST * const kmax = pb.createAnd(D[k], pb.createNot(longer));
        longer = pb.createOr(longer, D[k]);
        good = pb.createOr(good, pb.createAnd(kmax, s.endAhead(3 * k)));
        good = pb.createOr(good, pb.createAnd(D[k], pb.createLookahead(W, 3 * k)));
    }
    pb.createAssign(pb.createExtract(getOutputStreamVar("good"), pb.getInteger(0)), pb.createAnd(W, good, "good"));
}

ThaiSegmentKernel::ThaiSegmentKernel(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * classes,
                                     StreamSet * dict, StreamSet * good, StreamSet * insert)
: PabloKernel(ts, "ThaiSegment" + std::to_string(ThaiMaxWord),
              {Binding{"basis", Basis},
               Binding{"classes", classes, FixedRate(1), LookAhead(3 * ThaiMaxWord)},
               Binding{"dict", dict, FixedRate(1), LookAhead(3 * ThaiMaxWord)},
               Binding{"good", good, FixedRate(1), LookAhead(3 * ThaiMaxWord)}},
              {Binding{"insert", insert}}) {}

void ThaiSegmentKernel::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> basis = getInputStreamSet("basis");
    std::vector<PabloAST *> cls = getInputStreamSet("classes");
    std::vector<PabloAST *> D = getInputStreamSet("dict");
    PabloAST * const goodIn = getInputStreamSet("good")[0];
    ThaiStreams s{pb, cls, cls};
    auto Not = [&](PabloAST * x) {return pb.createNot(x);};
    auto And = [&](PabloAST * x, PabloAST * y, StringRef name = "") {
        return name.empty() ? pb.createAnd(x, y) : pb.createAnd(x, y, name);
    };
    auto Or = [&](PabloAST * x, PabloAST * y, StringRef name = "") {
        return name.empty() ? pb.createOr(x, y) : pb.createOr(x, y, name);
    };
    auto adv = [&](PabloAST * x, int64_t n) {return s.adv(x, n);};

    PabloAST * const cont = And(basis[7], Not(basis[6]));
    PabloAST * const sa = cls[ThaiWord];
    auto thaiBytes = [&](PabloAST * x) {return Or(x, Or(adv(x, 1), adv(x, 2)));};
    auto nextChar = [&](PabloAST * x) {return pb.createScanThru(adv(x, 1), cont);};
    auto allBytes = [&](PabloAST * x) {             // the bytes of the characters marked at x
        return Or(x, And(pb.createMatchStar(And(adv(x, 1), cont), cont), cont));
    };

    //  Runs, rule boundaries and ranges (doc/xlit.md §8).
    PabloAST * const exfmBytes = allBytes(cls[ExFm]);
    PabloAST * const saExFmBytes = thaiBytes(cls[ThaiWordExFm]);
    PabloAST * const runStart = And(sa, Not(adv(sa, 3)), "runStart");
    PabloAST * const E = And(adv(sa, 3), Not(sa), "rangeEnd");
    PabloAST * const firstLetter = And(pb.createScanThru(runStart, saExFmBytes), sa, "firstLetter");
    PabloAST * const midOk = And(cls[MidLetterClass], pb.createMatchStar(nextChar(cls[AHLetter]), exfmBytes));
    PabloAST * const joinReach = Or(pb.createMatchStar(nextChar(cls[JoinBase]), exfmBytes),
                                    pb.createMatchStar(nextChar(midOk), exfmBytes), "joinReach");
    PabloAST * const ruleBreak = And(firstLetter, Not(joinReach), "ruleBreak");
    PabloAST * const rangeStart = Or(And(runStart, joinReach), ruleBreak, "rangeStart");
    PabloAST * shortRange = pb.createZeroes();
    for (int64_t j = 1; j <= 4; j++) shortRange = Or(shortRange, s.endAhead(3 * j));
    PabloAST * const validStart = And(rangeStart, Not(shortRange), "validStart");

    //  Selection (§2.3): Sel_k at each position of a range.
    PabloAST * const W = D[0];
    std::vector<PabloAST *> kmax(ThaiMaxWord + 1), G(ThaiMaxWord + 1), Wf(ThaiMaxWord + 1);
    PabloAST * longer = pb.createZeroes();
    PabloAST * anyEnd = pb.createZeroes();
    PabloAST * anyGood = pb.createZeroes();
    PabloAST * anyWf = pb.createZeroes();
    for (unsigned k = ThaiMaxWord; k >= 2; k--) {
        kmax[k] = And(D[k], Not(longer));
        longer = Or(longer, D[k]);
        G[k] = And(D[k], pb.createLookahead(goodIn, 3 * k));
        Wf[k] = And(D[k], pb.createLookahead(W, 3 * k));
        anyEnd = Or(anyEnd, And(kmax[k], s.endAhead(3 * k)));
        anyGood = Or(anyGood, G[k]);
        anyWf = Or(anyWf, Wf[k]);
    }
    std::vector<PabloAST *> byGood(ThaiMaxWord + 1);
    PabloAST * longerGood = pb.createZeroes();
    for (unsigned k = ThaiMaxWord; k >= 2; k--) {           // the longest k followed by Good
        byGood[k] = And(G[k], Not(longerGood));
        longerGood = Or(longerGood, G[k]);
    }
    std::vector<PabloAST *> sel(ThaiMaxWord + 1);
    PabloAST * shorterWf = pb.createZeroes();
    for (unsigned k = 2; k <= ThaiMaxWord; k++) {           // the shortest k followed by a word
        PabloAST * const byWf = And(Wf[k], Not(shorterWf));
        shorterWf = Or(shorterWf, Wf[k]);
        PabloAST * const fallback = Or(byWf, And(Not(anyWf), kmax[k]));
        PabloAST * const chosen = Or(byGood[k], And(Not(anyGood), fallback));
        sel[k] = Or(And(kmax[k], s.endAhead(3 * k)), And(Not(anyEnd), chosen));
    }
    PabloAST * const sel0 = Not(W);
    //  LP3 at p + 2 characters: Ext2 there and no range end at p + 4.
    PabloAST * const lp3At2 = And(pb.createLookahead(D[1], 6), Not(s.endAhead(12)));
    PabloAST * const resync2 = And(sel[2], And(Not(s.endAhead(6)), And(Not(pb.createLookahead(W, 6)), Not(lp3At2))));
    PabloAST * const stop = Or(And(And(adv(cls[EndWord], 3), cls[BeginWord]), W), E, "stop");
    PabloAST * const markBytes = thaiBytes(cls[ThaiMark]);
    PabloAST * const pai = cls[Paiyannoi];
    PabloAST * const mai = cls[Maiyamok];
    PabloAST * const notAfterSuffix = Not(adv(Or(pai, mai), 3));
    PabloAST * const notAfterMai = Not(adv(mai, 3));
    PabloAST * const notResync2 = Not(resync2);

    //  The path: the closure of the valid range starts under succ, by a
    //  While loop whose Vars only accumulate (pending: the positions reached
    //  in the last iteration, not reached before; accum: all reached).
    Var * const pending = pb.createVar("pending", validStart);
    Var * const accum = pb.createVar("accum", validStart);
    auto wb = pb.createScope();
    {
        PabloAST * e1 = pb.createZeroes();
        for (unsigned k = 2; k <= ThaiMaxWord; k++) {
            PabloAST * const at = wb.createAnd(pending, sel[k]);
            e1 = wb.createOr(e1, wb.createAdvance(k == 2 ? wb.createAnd(at, notResync2) : at, 3 * k));
        }
        PabloAST * const resyncFrom = wb.createOr(wb.createAnd(pending, sel0),
                                                  wb.createAdvance(wb.createAnd(pending, resync2), 6));
        PabloAST * const e2 = wb.createOr(e1, wb.createScanTo(wb.createAdvance(resyncFrom, 3), stop));
        PabloAST * const e3 = wb.createScanThru(e2, markBytes);
        PabloAST * const open3 = wb.createAnd(e3, wb.createAnd(Not(E), Not(W)));
        PabloAST * const p1 = wb.createAnd(wb.createAnd(open3, pai), notAfterSuffix);
        PabloAST * const p1Next = wb.createAdvance(p1, 3);
        PabloAST * const p2 = wb.createAnd(wb.createAnd(open3, mai), notAfterMai);
        PabloAST * const stay = wb.createAnd(e3, wb.createNot(wb.createOr(p1, p2)));
        PabloAST * e4 = wb.createOr(stay, wb.createAnd(p1Next, Not(mai)));
        e4 = wb.createOr(e4, wb.createAdvance(wb.createAnd(p1Next, mai), 3));
        e4 = wb.createOr(e4, wb.createAdvance(p2, 3));
        PabloAST * const reached = wb.createAnd(e4, Not(E));
        wb.createAssign(pending, wb.createAnd(reached, wb.createNot(accum)));
        wb.createAssign(accum, wb.createOr(reached, accum));
    }
    pb.createWhile(pending, wb);
    PabloAST * const breaks = And(accum, Not(validStart), "breaks");
    PabloAST * const lm = cls[LetterOrMark];
    PabloAST * const insert = And(And(Or(breaks, ruleBreak), lm), nextChar(lm), "insert");
    pb.createAssign(pb.createExtract(getOutputStreamVar("insert"), pb.getInteger(0)), insert);
}

//  -----------------------------------------------------------------------
//  Pipelines.

namespace {

//  The inserted positions (the 0 bits of spread) filled with a space (0x20:
//  bit 5 only, in UTF-8 code units or codepoints), the others kept.
class ThaiFillSpaces final : public PabloKernel {
public:
    ThaiFillSpaces(LLVMTypeSystemInterface & ts, StreamSet * spread, StreamSet * spreadBasis, StreamSet * out)
    : PabloKernel(ts, "ThaiFillSpaces" + std::to_string(spreadBasis->getNumElements()),
                  {Binding{"spread", spread}, Binding{"basis", spreadBasis}}, {Binding{"out", out}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const spread = getInputStreamSet("spread")[0];
        std::vector<PabloAST *> basis = getInputStreamSet("basis");
        PabloAST * const inserted = pb.createInFile(pb.createNot(spread));
        Var * const out = getOutputStreamVar("out");
        for (unsigned j = 0; j < basis.size(); j++) {
            PabloAST * const v = j == 5 ? pb.createOr(basis[j], inserted) : basis[j];
            pb.createAssign(pb.createExtract(out, pb.getInteger(j)), v);
        }
    }
};

}

void ThaiBreakPositions(PipelineBuilder & P, StreamSet * ByteStream, StreamSet * Basis, StreamSet * insert) {
    StreamSet * const classes = P.CreateStreamSet(ThaiClassCount);
    P.CreateKernelCall<CharClassesKernel>(ThaiBreakClassCCs(), Basis, classes, BitMovementMode::LookAhead);
    StreamSet * const dict = P.CreateStreamSet(ThaiMaxWord + 1);
    P.CreateKernelCall<ThaiDictionaryKernel>(ByteStream, classes, dict);
    StreamSet * const good = P.CreateStreamSet(1);
    P.CreateKernelCall<ThaiGoodKernel>(classes, dict, good);
    P.CreateKernelCall<ThaiSegmentKernel>(Basis, classes, dict, good, insert);
}

void ThaiBreakInsertSpaces(PipelineBuilder & P, StreamSet * Basis, StreamSet * insert, StreamSet * BasisOut,
                           StreamSet * spread) {
    UnitInsertionSpreadMask(P, insert, spread, InsertPosition::Before);
    StreamSet * const spreadBasis = P.CreateStreamSet(Basis->getNumElements());
    SpreadByMask(P, spread, Basis, spreadBasis);
    P.CreateKernelCall<ThaiFillSpaces>(spread, spreadBasis, BasisOut);
}

void ThaiBreakPipeline(PipelineBuilder & P, StreamSet * ByteStream, StreamSet * Basis, StreamSet * BasisOut) {
    StreamSet * const insert = P.CreateStreamSet(1);
    ThaiBreakPositions(P, ByteStream, Basis, insert);
    StreamSet * const spread = P.CreateStreamSet(1);
    ThaiBreakInsertSpaces(P, Basis, insert, BasisOut, spread);
}

namespace {

class UTF8FirstBytesKernel final : public PabloKernel {
public:
    UTF8FirstBytesKernel(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * firsts)
    : PabloKernel(ts, "UTF8FirstBytes", {Binding{"basis", Basis}}, {Binding{"firsts", firsts}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> basis = getInputStreamSet("basis");
        PabloAST * const cont = pb.createAnd(basis[7], pb.createNot(basis[6]));
        pb.createAssign(pb.createExtract(getOutputStreamVar("firsts"), pb.getInteger(0)), pb.createInFile(pb.createNot(cont)));
    }
};

}

void UTF8FirstBytes(PipelineBuilder & P, StreamSet * Basis, StreamSet * firsts) {
    P.CreateKernelCall<UTF8FirstBytesKernel>(Basis, firsts);
}

}
