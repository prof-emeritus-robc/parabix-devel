/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Thai word breaks by bitstreams: ICU's Any-BreakInternal (a space at each
//  word boundary between letters or marks) as Thai-Latin applies it, under
//  its global filter [[:Thai:] ก-ฺเ-๛], following ICU4C (doc/thai-break-plan.md).
//
//  The kernels work on UTF-8 code units; characters are marked at their first
//  bytes, and every Thai character is 3 bytes.  The equations are those of
//  QA/thai_break_equations.py, which reproduce ICU4C's ThaiBreakEngine
//  (dictbe.cpp) and BreakTransliterator (brktrans.cpp) with the word list
//  icu4c/source/data/brkitr/dictionaries/thaidict.txt.

#pragma once

#include <kernel/core/kernel.h>
#include <pablo/pablo.h>
#include <ucd/core/unicode_set.h>
#include <string>
#include <vector>

namespace re { class CC; }

namespace kernel {

class PipelineBuilder;

//  The longest word of the Thai word list, in characters; the dictionary
//  streams have one stream for each length up to it.
constexpr unsigned ThaiMaxWord = 20;

//  The Thai word list: $PARABIX_ICU_DIR/icu4c/source/data/brkitr/dictionaries/
//  thaidict.txt if that variable is set, else that file of the source tree's
//  third_party/icu.
std::string ThaiDictionaryPath();

//  The character classes of the Thai word breaks, marked at first bytes (in
//  this order, the streams of ThaiBreakClasses):
enum ThaiClass : unsigned {
    ThaiWord,          // [[:Thai:]&[:LineBreak=SA:]]: the characters of dictionary ranges
    ThaiWordExFm,      // ThaiWord ∧ ExFm (the Thai marks)
    ExFm,              // word.txt's [$Extend $Format $ZWJ] ($Extend less Han)
    JoinBase,          // AHLetter, Numeric, ExtendNumLet: a following letter joins (WB5, WB10, WB13b)
    AHLetter,          // word.txt's $ALetterPlus and $Hebrew_Letter
    MidLetterClass,    // MidLetter, MidNumLet, Single_Quote (WB6, WB7)
    LetterOrMark,      // gc L or M: BreakTransliterator's test on both sides of a boundary
    ThaiMark,          // [[:Thai:]&[:LineBreak=SA:]&[:M:]]
    EndWord,           // ThaiBreakEngine's fEndWordSet
    BeginWord,         // ThaiBreakEngine's fBeginWordSet
    Paiyannoi,         // ฯ U+0E2F
    Maiyamok,          // ๆ U+0E46
    ThaiClassCount
};
std::vector<UCD::UnicodeSet> ThaiBreakClassSets();
std::vector<re::CC *> ThaiBreakClassCCs();

//  Whether these kernels give ICU4C's Any-BreakInternal exactly under a filter
//  (the set of characters it applies to): when the filter has every Thai word
//  character (ThaiWord) and no other letter or mark, so that ICU's spaces are
//  only those of the Thai runs and the rule boundaries at their starts.
//  Thai-Latin's filter [[:Thai:] ก-ฺเ-๛] is such a filter.
bool ThaiBreakScope(const UCD::UnicodeSet & filter);

//  The dictionary streams of a UTF-8 text, given its bytes and classes
//  (ThaiBreakClasses): stream 0, W, a word starts here; 1, Ext2, the two
//  characters from here are a prefix of a word of three or more; k (2 to
//  ThaiMaxWord), D_k, a word of k characters starts here.  Words are looked
//  up in a trie of the word list, at the Thai word characters.
class ThaiDictionaryKernel final : public MultiBlockKernel {
public:
    ThaiDictionaryKernel(LLVMTypeSystemInterface & ts, StreamSet * ByteStream, StreamSet * classes, StreamSet * dict);
protected:
    void linkExternalMethods(KernelBuilder & b) override;
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

//  Good(q): a word starts at q and either its longest word ends the range or
//  some word at q is followed by a word (doc/thai-break-plan.md §2.3).
class ThaiGoodKernel final : public pablo::PabloKernel {
public:
    ThaiGoodKernel(LLVMTypeSystemInterface & ts, StreamSet * classes, StreamSet * dict, StreamSet * good);
protected:
    void generatePabloMethod() override;
};

//  The positions where a space is inserted: the dictionary breaks of the
//  Thai ranges (the selection, resync, mark and suffix steps of
//  divideUpDictionaryRange, with the path as a While closure) and the rule
//  boundaries before the first letters of Thai runs that do not join what
//  precedes them, between letters or marks.
class ThaiSegmentKernel final : public pablo::PabloKernel {
public:
    ThaiSegmentKernel(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * classes, StreamSet * dict,
                      StreamSet * good, StreamSet * insert);
protected:
    void generatePabloMethod() override;
};

//  The positions of a UTF-8 text (Basis, with its bytes ByteStream) before
//  which Any-BreakInternal under Thai-Latin's filter inserts a space.
void ThaiBreakPositions(PipelineBuilder & P, StreamSet * ByteStream, StreamSet * Basis, StreamSet * insert);

//  A space inserted before each position of insert in a text of any basis
//  (UTF-8 code units, 8 streams, or codepoints, 21 streams): BasisOut, and
//  spread, the spread mask of the insertions (0 at the positions inserted,
//  as kernel::PositionMap takes it).
void ThaiBreakInsertSpaces(PipelineBuilder & P, StreamSet * Basis, StreamSet * insert, StreamSet * BasisOut,
                           StreamSet * spread);

//  The text with the spaces inserted (BasisOut: basis bits of the result).
void ThaiBreakPipeline(PipelineBuilder & P, StreamSet * ByteStream, StreamSet * Basis, StreamSet * BasisOut);

//  The first code units of the characters of a UTF-8 text (its basis bits):
//  the bytes that are not continuation bytes.
void UTF8FirstBytes(PipelineBuilder & P, StreamSet * Basis, StreamSet * firsts);

}
