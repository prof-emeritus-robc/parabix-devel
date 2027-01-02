/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/compile/re_compiler.h>
#include <re/adt/memoization.h>
#include <re/analysis/re_inspector.h>

#include <llvm/ADT/STLExtras.h>         // for std::make_unique
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/ErrorHandling.h>
#include <pablo/pablo.h>
#include <re/adt/adt.h>
#include <re/cc/cc_compiler_target.h>
#include <re/alphabet/multiplex_CCs.h>
#include <re/cc/cc_compiler.h>
#include <re/analysis/re_analysis.h>
#include <re/analysis/cc_sequence_search.h>
#include <re/transforms/name_lookaheads.h>
#include <re/transforms/re_transformer.h>
#include <re/toolchain/toolchain.h>
#include <re/printer/re_printer.h>
#include <set>

namespace pablo { class PabloAST; }
namespace pablo { class Var; }
namespace pablo { class PabloKernel; }

using namespace pablo;
using namespace llvm;

namespace re {

using Marker = RE_Compiler::Marker;



class RE_Block_Compiler {
public:

    RE_Block_Compiler(RE_Compiler & main, PabloBuilder & pb);
    RE_Block_Compiler(RE_Block_Compiler * parent, PabloBuilder & pb);
    Marker process(RE * re, Marker marker);

private:

    Marker compile(RE * re);
    Marker compile(RE * re, Marker initialMarkers);
    // The matches of an RE starting at every position (in the given position
    // convention), compiled in the entry scope (see compileEverywhere).
    Marker compileEverywhere(RE * re, RE_Compiler::Marker::Position p);
    // The same, for a sequence of items, each processed in turn.
    Marker compileEverywhere(const std::vector<RE *> & items, RE_Compiler::Marker::Position p);

    Marker compileName(Name * name, Marker marker);
    Marker compileAny(Marker marker);
    Marker compileCC(CC * cc, Marker marker);
    Marker compileSeq(Seq * seq, Marker marker);
    Marker compileSeqTail(Seq::const_iterator current, const Seq::const_iterator end, int matchLenSoFar, Marker marker);
    unsigned codeUnitCharacterSpan(Seq::const_iterator current, const Seq::const_iterator end, Marker marker);
    Marker compileCodeUnitCharacter(Seq::const_iterator current, unsigned span, Marker marker);
    Marker compileAlt(Alt * alt, Marker base);
    Marker compileAssertion(Assertion * a, Marker marker);
    Marker compileAssertionBody(Assertion * a, Marker marker);
    Marker compileOneCharacterLookahead(RE * asserted);
    Marker compileRep(int LB, int UB, RE * repeated, Marker marker);
    Marker compileDiff(Diff * diff, Marker marker);
    Marker compileIntersect(Intersect * x, Marker marker);
    pablo::PabloAST * consecutive_matches(pablo::PabloAST * repeated_j, int j, int repeat_count, const int match_length, pablo::PabloAST * indexStream, int ifGap);
    pablo::PabloAST * reachable(pablo::PabloAST * repeated, int length, int repeat_count, pablo::PabloAST * indexStream);
    const std::vector<pablo::PabloAST *> & residueStreams(unsigned N);
    Marker compileFixedLengthRep(int lb, int ub, RE * repeated, int N, Marker marker);
    //  R{lb,ub} (lb >= 1) for R = E1 C E2, C a characteristic subexpression.
    Marker compileCharacteristicRep(int lb, int ub, RE * repeated, RE * E1, RE * C, RE * E2, Marker marker);
    Marker compileRepEndingAfter(int lb, int ub, RE * repeated, Marker ends, Marker marker);
    std::pair<int, int> lengthRange(RE * regexp);
    Marker expandLowerBound(RE * repeated,  int lb, Marker marker, int ifGroupSize);
    //  R* or, if atLeastOne, R+ from the marker.
    Marker processUnboundedRep(RE * repeated, Marker marker, bool atLeastOne = false);
    //  The form of R* and R+ for R of more than one character, other than a string class.
    struct StarForm {
        enum {Loop, Masked, Characteristic, Factored, FactoredLoop} kind = Loop;
        RE * E1 = nullptr; RE * C = nullptr; RE * E2 = nullptr;     // Characteristic: R = E1 C E2
        RE * single = nullptr; RE * rest = nullptr;                 // Factored, FactoredLoop: R* = single* rest*
        std::vector<std::vector<CC *>> strings;                     // Masked: R = single | strings
    };
    Marker compileMaskedStar(const StarForm & form, PabloAST * base, bool atLeastOne);
    StarForm starForm(RE * repeated);
    bool usesExternal(const Name * name) const;
    bool repeatedByLoop(RE * repeated);
    friend class LoopFinder;
    //  R{lb,}, by the expansion of the lower bound.
    Marker expandUnboundedRep(RE * repeated, int lb, Marker marker);
    Marker expandUpperBound(RE * repeated, int ub, Marker marker, int ifGroupSize);

    Marker compileName(Name * name);
    Marker compileStart(Marker marker);
    Marker compileEnd(Marker marker);

    PabloAST * getCompiledCC(CC * cc);
    // The positions of characters matched, restricted to the text mask
    // outside the contexts (see RE_Compiler::setTextMask).
    PabloAST * inText(PabloAST * matched) {
        if ((mMain.mTextMask == nullptr) || (mMain.mContextDepth > 0)) return matched;
        return mPB.createAnd(matched, mMain.mTextMask, "inText");
    }

    PabloAST * NextCharacter(Marker marker, PabloBuilder & pb);
    PabloAST * NextCodeUnitStream(Marker marker, PabloBuilder & pb);
    void AlignMarkers(Marker & m1, Marker & m2);

private:
    RE_Compiler &               mMain;
    RE_Block_Compiler *         mParent;
    PabloBuilder &              mPB;
    std::map<CC *, PabloAST *>  mLocallyCompiledCCs;
};

using Position = RE_Compiler::Marker::Position;

bool RE_Compiler::Everywhere::operator < (const Everywhere & other) const {
    if (position != other.position) return position < other.position;
    if (inContext != other.inContext) return inContext < other.inContext;
    return std::lexicographical_compare(items.begin(), items.end(), other.items.begin(), other.items.end(), MemoizerComparator());
}

inline Marker RE_Block_Compiler::compile(RE * const re) {
    return compileEverywhere(re, Position::AtNextCodeUnit);
}

//
//  Matches that start everywhere do not depend on the current marker, so they
//  are compiled in the entry scope.  Within an If scope on the marker, the
//  carries of their computation (e.g. Advances over the code units of a
//  character crossing a block boundary) would be lost in blocks where the
//  marker is empty.  (Their compilation is outside any enclosing star.)
//
Marker RE_Block_Compiler::compileEverywhere(RE * const re, Position p) {
    return compileEverywhere(std::vector<RE *>{re}, p);
}

//  They are compiled only once.  The log2 forms of repetitions match their bodies
//  everywhere, as well as from the marker: if this were repeated, the program for
//  nested repetitions would grow by a factor at each level.
//
Marker RE_Block_Compiler::compileEverywhere(const std::vector<RE *> & items, Position p) {
    const RE_Compiler::Everywhere key{items, p, mMain.mContextDepth > 0};
    const auto f = mMain.mEverywhere.find(key);
    if (f != mMain.mEverywhere.end()) {
        return f->second;
    }
    PabloBuilder entry(mMain.mEntryScope);
    RE_Block_Compiler entryCompiler(mMain, entry);
    const int starDepth = mMain.mStarDepth;
    PabloAST * const whileTest = mMain.mWhileTest;
    mMain.mStarDepth = 0;
    Marker m(entry.createOnes(), p);
    for (RE * re : items) {
        m = entryCompiler.process(re, m);
    }
    mMain.mStarDepth = starDepth;
    mMain.mWhileTest = whileTest;
    mMain.mEverywhere.emplace(key, m);
    return m;
}

inline Marker RE_Block_Compiler::compile(RE * const re, Marker initialMarkers) {
    return process(re, initialMarkers);
}

PabloAST * ScanToIndex(PabloAST * cursor, PabloAST * indexStrm, PabloBuilder & pb) {
    return pb.createOr(pb.createAnd(cursor, indexStrm),
                       pb.createScanTo(pb.createAnd(pb.createNot(indexStrm), cursor), indexStrm),
                       "ScanToIndex");
}

std::pair<int, int> RE_Block_Compiler::lengthRange(RE * regexp) {
    if (Name * n = dyn_cast<Name>(regexp)) {
        const auto & nameString = n->getFullName();
        auto f = mMain.mExternalNameMap.find(nameString);
        if (f == mMain.mExternalNameMap.end()) {
            return std::make_pair<int, int>(1, 1);  // default for non-external names
        }
        return f->second.lengthRange();
    }
    auto alphabet = mMain.mIndexingAlphabet ? mMain.mIndexingAlphabet : mMain.mCodeUnitAlphabet;
    return getLengthRange(regexp, alphabet);
}

Marker RE_Block_Compiler::process(RE * const re, Marker marker) {
    if (isa<Name>(re)) {
        return compileName(cast<Name>(re), marker);
    } else if (Capture * c = dyn_cast<Capture>(re)) {
        return process(c->getCapturedRE(), marker);
    } else if (LLVM_UNLIKELY(isa<Reference>(re))) {
        llvm::report_fatal_error("back references not supported in icgrep.");
    } else if (isa<Seq>(re)) {
        return compileSeq(cast<Seq>(re), marker);
    } else if (String * s = dyn_cast<String>(re)) {
        // A String is compiled as the Seq of its singleton CCs.
        std::vector<RE *> ccs;
        for (const char32_t c : *s) {
            ccs.push_back(makeCC(c));
        }
        return compileSeq(Seq::Create(ccs.begin(), ccs.end()), marker);
    } else if (isa<Alt>(re)) {
        return compileAlt(cast<Alt>(re), marker);
    } else if (Rep * rep = dyn_cast<Rep>(re)) {
        return compileRep(rep->getLB(), rep->getUB(), rep->getRE(), marker);
    } else if (isa<Assertion>(re)) {
        return compileAssertion(cast<Assertion>(re), marker);
    } else if (isa<Diff>(re)) {
        return compileDiff(cast<Diff>(re), marker);
    } else if (isa<Intersect>(re)) {
        return compileIntersect(cast<Intersect>(re), marker);
    } else if (isa<Start>(re)) {
        return compileStart(marker);
    } else if (isa<End>(re)) {
        return compileEnd(marker);
    } else if (isa<CC>(re)) {
        // CCs may be passed through the toolchain directly to the compiler.
        return compileCC(cast<CC>(re), marker);
    } else if (isa<Any>(re)) {
        // CCs may be passed through the toolchain directly to the compiler.
        return compileAny(marker);
    } else {
        UnsupportedRE("RE Compiler failed to process " + Printer_RE::PrintRE(re));
    }
}

Marker RE_Block_Compiler::compileAny(Marker marker) {
    PabloAST * nextPos = NextCharacter(marker, mPB);
    return Marker(inText(mPB.createAnd(nextPos, mMain.mMatchable, "Any")));
}

Marker RE_Block_Compiler::compileCC(CC * const cc, Marker marker) {
    if (cc->empty()) {
        return Marker(mPB.createZeroes());
    }
    const cc::Alphabet * a = cc->getAlphabet();
    PabloAST * ccStrm = getCompiledCC(cc);
    if (ccStrm == nullptr) {
        unsigned i = 0;
        while (i < mMain.mAlphabets.size() && (a != mMain.mAlphabets[i])) i++;
        if (i < mMain.mAlphabets.size()) {
            //llvm::errs() << "Found alphabet: " << i << ", " << mMain.mAlphabets[i]->getName() << "\n";
            ccStrm = mPB.createAnd(mMain.mMatchable, mMain.mAlphabetCompilers[i]->compileCC(cc, mPB));
            mLocallyCompiledCCs.emplace(cc, ccStrm);
        } else {
            llvm::report_fatal_error(llvm::StringRef("Alphabet ") + a->getName() + " has no CC compiler, codeUnitAlphabet = " + mMain.mCodeUnitAlphabet->getName() + "\n in compiling RE: " + Printer_RE::PrintRE(cc) + "\n");
        }
    }
    PabloAST * nextPos = nullptr;
    if (a == mMain.mCodeUnitAlphabet) {
        nextPos = NextCodeUnitStream(marker, mPB);
    } else {
        nextPos = NextCharacter(marker, mPB);
    }
    return Marker(inText(mPB.createAnd(nextPos, ccStrm, "cc_" + cc->canonicalName())));
}

Marker RE_Block_Compiler::compileName(Name * const name, Marker marker) {
    const auto & nameString = name->getFullName();
    auto f = mMain.mExternalNameMap.find(nameString);
    if (f == mMain.mExternalNameMap.end()) {
        // Names which are not in the external map are required to
        // be unit length Unicode REs, expressed as a code unit
        // sequences (e.g., sequences of UTF-8 CCs).
        RE * defn = name->getDefinition();
        if (!defn) {
            llvm::report_fatal_error(llvm::StringRef("RE compiler cannot find name as external or definition: ") + nameString);
        }
        if (mMain.mIndexingAlphabet) {
            // If we have an indexing alphabet, then the marker may be aligned
            // at the final byte of the code unit sequence.  We compile the
            // definition and align the marker based on the final position of
            // the compiled code unit sequence sequence.
            auto nameMarker = compileEverywhere(defn, Position::AtNextChar);
            PabloAST * nextPos = marker.stream();
            if (marker.position() == Position::AtEnd) {
                nextPos = mPB.createIndexedAdvance(nextPos, mMain.mIndexStream, 1);
            }
            return Marker(mPB.createAnd(nextPos, nameMarker.stream(), nameString), nameMarker.position());
        } else {
            return compile(defn, marker);
        }
    }
    auto ext = f->second;
    // A named lookahead: the external marks its starts, offset as given.
    const unsigned amt = ext.fromFirst() ? ext.offset() : 0;
    if (amt > 0) {
        // Named lookahead expression.  The external stream marks where the
        // positive lookahead holds; negate it here for a negative lookahead, so
        // that the lookahead also holds where it would extend past the end of
        // the data (read as zeroes).
        const Assertion * const a = cast<Assertion>(name->getDefinition());
        auto lookahead = [&](unsigned k) -> PabloAST * {
            PabloAST * la = mPB.createLookahead(ext.stream(), k);
            if (a->getSense() == Assertion::Sense::Negative) {
                la = mPB.createNot(la);
            }
            return la;
        };
        // The offset counts code units from the start of the lookahead.
        if (marker.position() == Position::AtEnd) {
            return Marker(mPB.createAnd(marker.stream(), lookahead(amt)));
        } else if (mMain.mIndexingAlphabet == nullptr) {
            PabloAST * nextPos = NextCharacter(marker, mPB);
            return Marker(mPB.createAnd(nextPos, lookahead(amt - 1)), Position::AtNextChar);
        } else if (marker.position() == Position::AtNextCodeUnit) {
            // At the first code unit of the next character (a negative lookahead
            // holds only there: not within a character of several code units,
            // where a marker of this kind may be, e.g. at the start of the body
            // of a lookbehind, which is matched everywhere).
            PabloAST * la = lookahead(amt - 1);
            if (a->getSense() == Assertion::Sense::Negative) {
                la = mPB.createAnd(la, mPB.createNot(mPB.createAdvance(mPB.createNot(mMain.mIndexStream), 1)), "atCharStarts");
            }
            return Marker(mPB.createAnd(marker.stream(), la), Position::AtNextCodeUnit);
        } else {
            // At the final code unit of the next character: the lookahead is
            // evaluated at the first code units of characters (those after an
            // index position, or at the start), and moved to their final ones.
            PabloAST * const idx = mMain.mIndexStream;
            PabloAST * const charStarts = mPB.createNot(mPB.createAdvance(mPB.createNot(idx), 1), "charStarts");
            PabloAST * const atStarts = mPB.createAnd(charStarts, lookahead(amt - 1));
            PabloAST * const atFinals = ScanToIndex(atStarts, idx, mPB);
            return Marker(mPB.createAnd(marker.stream(), atFinals), Position::AtNextChar);
        }
    }
    auto externalLength = ext.minLength();
    //llvm::errs() << "External: " << nameString << ", lgth " << externalLength << ", offset " << ext.offset() << "\n"; 
    if (ext.fromFirst() && (externalLength == ext.maxLength())) {
        // We have an external marker whose offset is from the
        // start of the external matched string; adjust to final position.
        auto adv = externalLength - 1 - ext.offset();
        if (marker.position() == Position::AtNextChar) {
            adv++;
        }
        PabloAST * extFinal = ext.stream();
        if (adv > 0) {
            extFinal = mPB.createIndexedAdvance(extFinal, mMain.mIndexStream, adv);
        }
        PabloAST * const matched = mPB.createAnd(extFinal, marker.stream(), "la_" + nameString);
        return Marker((externalLength > 0) ? inText(matched) : matched, marker.position());
    }
    if (marker.stream() == mMain.mIndexStream) {
        // We are at the beginning of a regular expression;
        // the external marker should become the new marker,
        // if it is at a matchable position.
        if (ext.offset() > 0) {
            return Marker(ext.stream(), Position::AtNextChar);
        }
        PabloAST * const matched = mPB.createAnd(mMain.mMatchable, ext.stream());
        return Marker((ext.maxLength() > 0) ? inText(matched) : matched);
    }
    if (externalLength != ext.maxLength()) {
        llvm::report_fatal_error(llvm::StringRef("Variable length external not in initial position:  ")  + nameString);
    }
    PabloAST * nextPos = NextCharacter(marker, mPB);
    auto external_adv = externalLength + ext.offset() - 1;
    if (external_adv > 0) {
        nextPos = mPB.createIndexedAdvance(nextPos, mMain.mIndexStream, external_adv);
    }
    PabloAST * extStream = mPB.createAnd(nextPos, ext.stream(), "ext_" + nameString);
    if (ext.offset() == 0) {
        PabloAST * const matched = mPB.createAnd(mMain.mMatchable, extStream);
        return Marker((externalLength > 0) ? inText(matched) : matched);
    }
    return Marker(extStream, Position::AtNextChar);
}

Marker RE_Block_Compiler::compileSeq(Seq * const seq, Marker marker) {

    // if-hierarchies are not inserted within unbounded repetitions
    if (mMain.mStarDepth > 0) {
        for (auto current = seq->cbegin(); current != seq->cend(); ) {
            if (const unsigned span = codeUnitCharacterSpan(current, seq->cend(), marker)) {
                marker = compileCodeUnitCharacter(current, span, marker);
                current += span;
            } else {
                marker = process(*current++, marker);
            }
        }
        return marker;
    } else {
        return compileSeqTail(seq->cbegin(), seq->cend(), 0, marker);
    }
}

Marker RE_Block_Compiler::compileSeqTail(Seq::const_iterator current, const Seq::const_iterator end, const int matchLenSoFar, Marker marker) {
    if (current == end) {
        return marker;
    } else if (matchLenSoFar < IfInsertionGap) {
        if (const unsigned span = codeUnitCharacterSpan(current, end, marker)) {
            marker = compileCodeUnitCharacter(current, span, marker);
            int lgth = 0;
            for (unsigned i = 0; i < span; ++i) {
                lgth += minMatchLength(*current++);
            }
            return compileSeqTail(current, end, matchLenSoFar + lgth, marker);
        }
        RE * r = *current;
        marker = process(r, marker);
        return compileSeqTail(++current, end, matchLenSoFar + minMatchLength(r), marker);
    } else {
        Var * m = mPB.createVar("m", mPB.createZeroes());
        auto nested = mPB.createScope();
        RE_Block_Compiler subcompiler(mMain, nested);
        Marker m1 = subcompiler.compileSeqTail(current, end, 0, marker);
        nested.createAssign(m, m1.stream());
        mPB.createIf(marker.stream(), nested);
        return Marker(m, m1.position());
    }
}

//
//  A marker positioned AtNextChar lies on the final code unit of the next
//  character (e.g., following a zero-width external).  If the RE continues with
//  the individual UTF-8 code units of that character, they must be matched so
//  as to end at the marker, rather than starting from it.  Return the number of
//  sequence elements that encode that multibyte character, or 0 if no special
//  treatment is needed (including single-byte characters, for which the first
//  and final code units coincide).
unsigned RE_Block_Compiler::codeUnitCharacterSpan(Seq::const_iterator current, const Seq::const_iterator end, Marker marker) {
    if ((marker.position() != Marker::Position::AtNextChar) || (mMain.mIndexingAlphabet == nullptr) ||
            (mMain.mCodeUnitAlphabet != &cc::UTF8) || (current == end)) {
        return 0;
    }
    const RE * const first = *current;
    if (const CC * cc = dyn_cast<CC>(first)) {
        if ((cc->getAlphabet() != &cc::UTF8) || cc->empty()) return 0;
        const auto lo = lo_codepoint(cc->front());
        const auto hi = hi_codepoint(cc->back());
        unsigned lgth = 0;
        if ((lo >= 0xC0) && (hi <= 0xDF)) lgth = 2;
        else if ((lo >= 0xE0) && (hi <= 0xEF)) lgth = 3;
        else if ((lo >= 0xF0) && (hi <= 0xF7)) lgth = 4;
        else return 0;  // ASCII, continuation or mixed code units
        // The continuation units may be single CCs or factored by toUTF8 into
        // alternations (e.g., \xE1(?:\x88[\xB4-\xBF]|\x89[\x80-\x85])): take
        // the shortest run of elements encoding exactly one character.
        for (unsigned span = 2; span <= lgth; ++span) {
            if (static_cast<size_t>(std::distance(current, end)) < span) return 0;
            if (isUTF8EncodedCharacter(makeSeq(current, current + span))) return span;
        }
        return 0;
    }
    // A UTF-8 encoded character class (an Alt of code unit sequences, as
    // produced by toUTF8) is one character; only multibyte ones need care.
    // An Alt of longer code unit sequences (e.g., (?:[bc]c|b)) is not.
    if (isa<Alt>(first) && isUTF8EncodedCharacter(first)) {
        const auto range = getLengthRange(first, &cc::UTF8);
        return (range.second > 1) ? 1 : 0;
    }
    return 0;
}

Marker RE_Block_Compiler::compileCodeUnitCharacter(Seq::const_iterator current, unsigned span, Marker marker) {
    // Match the character's code units wherever they occur (see
    // compileEverywhere), then keep the occurrences whose final code unit is
    // at the marker.
    // (The units are processed one by one: as a sequence, they would be
    // recognized as this character again.)
    Marker charEnd = compileEverywhere(std::vector<RE *>(current, current + span), Marker::Position::AtNextChar);
    assert (charEnd.position() == Marker::Position::AtEnd);
    return Marker(mPB.createAnd(marker.stream(), charEnd.stream(), "aligned"), Marker::Position::AtEnd);
}

Marker RE_Block_Compiler::compileAlt(Alt * const alt, const Marker base) {
    std::vector<PabloAST *>  accum(1, mPB.createZeroes());
    // The following may be useful to force a common Advance rather than separate
    // Advances in each alternative.
    for (RE * re : *alt) {
        Marker m = process(re, base);
        const unsigned o = static_cast<unsigned>(m.position());
        while (o >= accum.size()) {accum.push_back(mPB.createZeroes());}
        accum[o] = mPB.createOr(accum[o], m.stream(), "offset" + std::to_string(o) + "_alt");
    }
    if (accum.size() == 1) {
        // Only have accumulated AtEnd results.
        return Marker(accum[0]);
    } else {
        PabloAST * accumNext = mPB.createIndexedAdvance(accum[0], mMain.mIndexStream, 1);
        if (!isa<Zeroes>(accum[1])) {
            accumNext = mPB.createOr(accumNext, ScanToIndex(accum[1], mMain.mIndexStream, mPB));
        }
        if (accum.size() == 3) {
            accumNext = mPB.createOr(accumNext, accum[2]);
        }
        return Marker(accumNext, Position::AtNextChar);
    }
}

Marker RE_Block_Compiler::compileAssertion(Assertion * const a, Marker marker) {
    // (A positive lookaround is a context: its characters are not restricted
    // to the text mask, see RE_Compiler::setTextMask.)
    const bool context = (a->getSense() == Assertion::Sense::Positive);
    if (context) mMain.mContextDepth++;
    Marker result = compileAssertionBody(a, marker);
    if (context) mMain.mContextDepth--;
    return result;
}

// The body of a lookahead of one character, matched everywhere: a marker at
// that character (Position::AtEnd) where possible.  A body that ends with
// zero-width externals after its character (in grapheme mode, x\b{g}), or
// their complements (\B{g}, Diff(Seq[], name)), has its matches after the
// character; the character is compiled alone, and each external, marked
// offset positions after the character, is read that far ahead (an external
// is an input of the kernel, given the lookahead by RE_Kernel, see
// LookaheadTrailingNames).  Positions are code units (no indexing alphabet).
Marker RE_Block_Compiler::compileOneCharacterLookahead(RE * asserted) {
    if (mMain.mIndexingAlphabet) return compile(asserted);
    // The alternatives of an alternation, each at its character.
    if (Alt * const alt = dyn_cast<Alt>(asserted)) {
        PabloAST * u = nullptr;
        for (RE * e : *alt) {
            Marker m = compileOneCharacterLookahead(e);
            if (m.position() != Position::AtEnd) return compile(asserted);
            u = u ? mPB.createOr(u, m.stream()) : m.stream();
        }
        if (u) return Marker(u, Position::AtEnd);
        return compile(asserted);
    }
    Seq * const seq = dyn_cast<Seq>(asserted);
    if (seq == nullptr) return compile(asserted);
    auto last = seq->end();
    // The conditions at the character of the trailing zero-width items: the
    // externals (or their complements) and the end of the region ($).
    std::vector<PabloAST *> trailing;
    while (last != seq->begin()) {
        if (isa<End>(*(last - 1))) {
            trailing.push_back(mPB.createLookahead(mMain.mRegionFollow, 1));
            --last;
            continue;
        }
        Name * n = dyn_cast<Name>(*(last - 1));
        bool complemented = false;
        if (const Diff * const d = dyn_cast<Diff>(*(last - 1))) {
            if (isEmptySeq(d->getLH())) {
                n = dyn_cast<Name>(d->getRH());
                complemented = true;
            }
        }
        if (n == nullptr) break;
        auto f = mMain.mExternalNameMap.find(n->getFullName());
        if ((f == mMain.mExternalNameMap.end()) || f->second.fromFirst() || (f->second.maxLength() != 0)) break;
        PabloAST * e = f->second.stream();
        if (f->second.offset() > 0) e = mPB.createLookahead(e, f->second.offset());
        trailing.push_back(complemented ? mPB.createNot(e) : e);
        --last;
    }
    if (trailing.empty()) {
        // (The last item itself may end with such externals: an alternation
        // of whole clusters, (?g)[bc].)
        if (seq->size() < 2) return compile(asserted);
        Marker m = compileOneCharacterLookahead(seq->back());
        if (m.position() != Position::AtEnd) return compile(asserted);
        Marker before = compile(makeSeq(seq->begin(), seq->end() - 1));
        if (before.position() != Position::AtNextChar) return compile(asserted);
        // The items before the character are zero-width, at its position.
        return Marker(mPB.createAnd(before.stream(), m.stream()), Position::AtEnd);
    }
    if (last == seq->begin()) return compile(asserted);
    Marker m = compileOneCharacterLookahead(makeSeq(seq->begin(), last));
    if (m.position() != Position::AtEnd) return compile(asserted);
    PabloAST * la = m.stream();
    for (PabloAST * e : trailing) la = mPB.createAnd(la, e);
    return Marker(la, Position::AtEnd);
}

Marker RE_Block_Compiler::compileAssertionBody(Assertion * const a, Marker marker) {
    RE * asserted = a->getAsserted();
    if (a->getKind() == Assertion::Kind::LookBehind) {
        Marker lookback = compile(asserted);
        AlignMarkers(marker, lookback);
        PabloAST * lb = lookback.stream();
        if (a->getSense() == Assertion::Sense::Negative) {
            // The negation holds at the positions of the marker's kind only: the
            // final code units of characters (AtEnd, AtNextChar), or their first
            // code units (AtNextCodeUnit: those after an index position, or at
            // the start), not within a character of several code units.
            PabloAST * valid = mMain.mIndexStream;
            if (marker.position() == Position::AtNextCodeUnit) {
                valid = mPB.createNot(mPB.createAdvance(mPB.createNot(mMain.mIndexStream), 1), "charStarts");
            }
            lb = mPB.createAnd(mPB.createNot(lb), valid);
        }
        return Marker(mPB.createAnd(marker.stream(), lb, "lookback"), marker.position());
    }
    // Lookahead assertions.
    auto lengths = lengthRange(asserted);
    if (mMain.mIndexingAlphabet && isUTF8EncodedCharacter(asserted)) {
        // One character in UTF-8 code units (left in place by LookAheadNamer).
        lengths = std::make_pair(1, 1);
    }
    // A lookahead to the end of the text (or region) holds where End does,
    // compiled from the marker itself, which it leaves in place (as
    // grepOffset expects: End is compiled with a lookahead).
    if (isa<End>(asserted) &&
            ((marker.position() == Position::AtEnd) || (marker.position() == Position::AtNextChar))) {
        Marker atEnd = compileEnd(marker);
        if (a->getSense() == Assertion::Sense::Positive) return atEnd;
        return Marker(mPB.createAnd(marker.stream(), mPB.createNot(atEnd.stream()), "notEnd"), marker.position());
    }
    // Zero-width assertions
    if (lengths.second == 0) {
        Marker lookahead = compile(asserted);
        AlignMarkers(marker, lookahead);
        PabloAST * la = lookahead.stream();
        if (a->getSense() == Assertion::Sense::Negative) {
            la = mPB.createNot(la);
        }
        return Marker(mPB.createAnd(marker.stream(), la, "lookahead"), marker.position());
    }
    Marker lookahead = (lengths.second == 1) ? compileOneCharacterLookahead(asserted) : compile(asserted);
    if (LLVM_LIKELY((lengths.second == 1) && (lookahead.position() == Position::AtEnd))) {
        PabloAST * la = lookahead.stream();
        if (a->getSense() == Assertion::Sense::Negative) {
            la = mPB.createNot(la);
            if (mMain.mIndexStream) {
                la = mPB.createAnd(la, mMain.mIndexStream);
            }
        }
        PabloAST * following = NextCharacter(marker, mPB);
        return Marker(mPB.createAnd(following, la, "lookahead"), Position::AtNextChar);
    }
    // If the lookahead expression is an externally defined Name, we
    // may be able to use lookahead operations.
    if (Name * n = dyn_cast<Name>(asserted)) {
        const auto & nameString = n->getFullName();
        auto f = mMain.mExternalNameMap.find(nameString);
        if (f != mMain.mExternalNameMap.end()) {
            auto ext = f->second;
            auto extStream = ext.stream();
            if (ext.fromFirst()) {
                // We have an external marker whose offset is from the
                // start of the external matched string, enabling lookahead.
                if ((marker.position() == Position::AtNextChar) && (ext.offset() == 0)) {
                    // The current marker is already aligned with the
                    // external marker.
                    return Marker(mPB.createAnd(marker.stream(), extStream), marker.position());
                }
                auto ahead = ext.offset() + 1;
                if (marker.position() == Position::AtNextChar) {
                    ahead--;
                }
                PabloAST * extLookahead = mPB.createLookahead(extStream, ahead);
                if (a->getSense() == Assertion::Sense::Negative) {
                    extLookahead = mPB.createNot(extLookahead);
                }
                return Marker(mPB.createAnd(marker.stream(), extLookahead), marker.position());
            } else {
                PabloAST * following = NextCharacter(marker, mPB);
                auto extLength = ext.minLength();
                if (extLength == ext.maxLength()) {
                    auto ahead = extLength + ext.offset() - 1;
                    PabloAST * extLookahead = mPB.createLookahead(extStream, ahead);
                    if (a->getSense() == Assertion::Sense::Negative) {
                        extLookahead = mPB.createNot(extLookahead);
                    }
                    return Marker(mPB.createAnd(following, extLookahead), Position::AtNextChar);
                }
            }
        }
    }
    UnsupportedRE("Unsupported lookahead assertion:" + Printer_RE::PrintRE(a));
}

inline bool alignedUnicodeLength(const RE * const lh, const RE * const rh) {
    const auto lhl = getLengthRange(lh, &cc::Unicode);
    const auto rhl = getLengthRange(rh, &cc::Unicode);
    //llvm::errs() << "lhl: (" << lhl.first << ", " << lhl.second << ")\n";
    //llvm::errs() << "rhl: (" << rhl.first << ", " << rhl.second << ")\n";
    return (lhl.first == lhl.second && lhl.first == rhl.first && lhl.second == rhl.second);
}

Marker RE_Block_Compiler::compileDiff(Diff * diff, Marker marker) {
    RE * const lh = diff->getLH();
    RE * const rh = diff->getRH();
    if (true) {
        Marker t1 = process(lh, marker);
        Marker t2 = process(rh, marker);
        AlignMarkers(t1, t2);
        return Marker(mPB.createAnd(t1.stream(), mPB.createNot(t2.stream()), "diff"), t1.position());
    }
    UnsupportedRE("Unsupported Diff operands: " + Printer_RE::PrintRE(diff));
}

Marker RE_Block_Compiler::compileIntersect(Intersect * const x, Marker marker) {
    RE * const lh = x->getLH();
    RE * const rh = x->getRH();
    if (alignedUnicodeLength(lh, rh)) {
        Marker t1 = process(lh, marker);
        Marker t2 = process(rh, marker);
        AlignMarkers(t1, t2);
        return Marker(mPB.createAnd(t1.stream(), t2.stream(), "intersect"), t1.position());
    }
    UnsupportedRE("Unsupported Intersect operands: " + Printer_RE::PrintRE(x));
}

// The alphabets of the CCs of an RE (including those of names defined as CCs).
static void collectAlphabets(RE * re, std::set<const cc::Alphabet *> & alphabets) {
    if (CC * cc = dyn_cast<CC>(re)) {
        alphabets.insert(cc->getAlphabet());
    } else if (const String * s = dyn_cast<String>(re)) {
        if (!s->empty()) alphabets.insert(&cc::Unicode);
    } else if (Name * n = dyn_cast<Name>(re)) {
        if (n->getDefinition()) collectAlphabets(n->getDefinition(), alphabets);
    } else if (PropertyExpression * pe = dyn_cast<PropertyExpression>(re)) {
        if ((pe->getKind() == PropertyExpression::Kind::Codepoint) && pe->getResolvedRE()) {
            collectAlphabets(pe->getResolvedRE(), alphabets);
        }
    } else if (Seq * s = dyn_cast<Seq>(re)) {
        for (RE * e : *s) collectAlphabets(e, alphabets);
    } else if (Alt * a = dyn_cast<Alt>(re)) {
        for (RE * e : *a) collectAlphabets(e, alphabets);
    } else if (Rep * r = dyn_cast<Rep>(re)) {
        collectAlphabets(r->getRE(), alphabets);
    } else if (Any * a = dyn_cast<Any>(re)) {
        alphabets.insert(a->getAlphabet());
    } else if (Diff * d = dyn_cast<Diff>(re)) {
        collectAlphabets(d->getLH(), alphabets);
        collectAlphabets(d->getRH(), alphabets);
    } else if (Intersect * x = dyn_cast<Intersect>(re)) {
        collectAlphabets(x->getLH(), alphabets);
        collectAlphabets(x->getRH(), alphabets);
    }
}

// Unicode CCs in place of the UTF-8 CCs of an RE that are of ASCII characters,
// each a whole character, to compare them with other Unicode CCs, those of
// properties and of characters of several UTF-8 lengths.  (Other UTF-8 CCs are
// kept, and the alphabets still differ.)
struct ASCIIasUnicode final : public RE_Transformer {
    ASCIIasUnicode() : RE_Transformer("ASCIIasUnicode") {}
    RE * transformCC(CC * cc) override {
        if ((cc->getAlphabet() != &cc::UTF8) || cc->empty() || (cc->max_codepoint() > 0x7F)) return cc;
        return makeCC(static_cast<const UCD::UnicodeSet &>(*cc), &cc::Unicode);
    }
};

// An RE with its Strings as the Seqs of their CCs (as they are compiled).
static RE * stringsAsSeqs(RE * re) {
    if (String * s = dyn_cast<String>(re)) {
        std::vector<RE *> ccs;
        for (const char32_t c : *s) ccs.push_back(makeCC(c));
        return makeSeq(ccs.begin(), ccs.end());
    } else if (Seq * s = dyn_cast<Seq>(re)) {
        std::vector<RE *> items;
        for (RE * e : *s) items.push_back(stringsAsSeqs(e));
        return makeSeq(items.begin(), items.end());
    } else if (Alt * a = dyn_cast<Alt>(re)) {
        std::vector<RE *> items;
        for (RE * e : *a) items.push_back(stringsAsSeqs(e));
        return makeAlt(items.begin(), items.end());
    } else if (Rep * r = dyn_cast<Rep>(re)) {
        return makeRep(stringsAsSeqs(r->getRE()), r->getLB(), r->getUB());
    }
    return re;
}

bool CharacteristicSubexpressionAnalysis(RE * repeated, RE * &E1, RE * &C, RE * &E2, std::string * why) {
    auto fail = [&](const char * reason) {
        if (why) *why = reason;
        return false;
    };
    repeated = stringsAsSeqs(repeated);
    // The search for occurrences of C compares CCs, which is meaningful only
    // within one alphabet (e.g. not between a Unicode CC, the definition of a
    // name for a CC of characters of several UTF-8 lengths, and UTF-8 code
    // unit CCs).
    std::set<const cc::Alphabet *> alphabets;
    collectAlphabets(repeated, alphabets);
    // The RE and the CCs as compared (the subexpressions are of the RE as given).
    RE * compared = repeated;
    const bool mixed = alphabets.size() > 1;
    if (mixed) {
        compared = ASCIIasUnicode().transformRE(repeated);
        alphabets.clear();
        collectAlphabets(compared, alphabets);
        if (alphabets.size() > 1) return fail("classes of more than one alphabet");
    }
    auto comparedCC = [mixed](RE * re) -> CC * {
        CC * const cc = exactCharClass(re);
        return (cc && mixed) ? cast<CC>(ASCIIasUnicode().transformRE(cc)) : cc;
    };
    if (isa<CC>(repeated)) {
        E1 = makeSeq();
        E2 = makeSeq();
        C = repeated;
        return true;
    }
    if (Seq * s = dyn_cast<Seq>(repeated)) {
        unsigned i = 0;
        while (i < s->size()) {
            unsigned j = i;
            std::vector<CC *> CC_seq;
            while (j < s->size()) {
                CC * const cc = comparedCC((*s)[j]);
                if (cc == nullptr) break;
                CC_seq.push_back(cc);
                j++;
            }
            // If we found a nonempty CC_seq, determine if it is a characteristic
            // expression: CC_seq must occur exactly once per repetition, even
            // across the boundary between consecutive repetitions.  So in two
            // consecutive repetitions, it must occur exactly twice.
            if (j > i) {
                RE * R2 = makeSeq({compared, compared});
                if (CC_Sequence_Search(CC_seq, R2) == 2) {
                    // C is a characteristic subexpression
                    E1 = makeSeq(s->begin(), s->begin()+i);
                    C = makeSeq(s->begin()+i, s->begin()+j);
                    E2 = makeSeq(s->begin()+j, s->end());
                    return true;
                }
            }
            i = j+1;
        }
        return fail("no sequence of classes occurs exactly once in each iteration");
    }
    if (Alt * alt = dyn_cast<Alt>(repeated)) {
        // An alternation C1 T1 | C2 T2 | ... whose alternatives each begin with
        // a character class Ci: F, the union of the Ci, is characteristic if
        // it occurs in no Ti.  Each iteration then holds exactly one F, its
        // first character, and a single class cannot straddle two iterations.
        // The continuation after F is that of the alternatives whose first
        // class holds the character matched:
        //     E1 = (), C = (C1|C2|...), E2 = (?<=C1)T1 | (?<=C2)T2 | ...
        std::vector<RE *> firsts;
        std::vector<RE *> rests;
        CC * F = nullptr;
        for (RE * a : *alt) {
            RE * first = a;
            RE * rest = makeSeq();
            if (Seq * s = dyn_cast<Seq>(a)) {
                if (s->empty()) return fail("an alternative is empty");
                first = s->front();
                rest = makeSeq(s->begin() + 1, s->end());
            }
            CC * cc = comparedCC(first);
            if (cc == nullptr) return fail("an alternative does not begin with a class");
            F = (F == nullptr) ? cc : makeCC(F, cc);
            firsts.push_back(first);
            rests.push_back(rest);
        }
        if (F == nullptr) return fail("an empty alternation");
        std::vector<CC *> F_seq{F};
        for (RE * rest : rests) {
            RE * const r = mixed ? ASCIIasUnicode().transformRE(rest) : rest;
            if (CC_Sequence_Search(F_seq, r) != 0) {
                return fail("the classes beginning the alternatives also occur after them");
            }
        }
        std::vector<RE *> continuations;
        for (unsigned i = 0; i < firsts.size(); i++) {
            continuations.push_back(makeSeq({makeLookBehindAssertion(firsts[i]), rests[i]}));
        }
        E1 = makeSeq();
        C = makeAlt(firsts.begin(), firsts.end());
        E2 = makeAlt(continuations.begin(), continuations.end());
        return true;
    }
    return fail("not a class, a sequence or an alternation");
}

bool splitsCharacter(RE * C, const cc::Alphabet * indexingAlphabet) {
    if (indexingAlphabet == nullptr) return false;
    auto single = [](RE * re) {
        const CC * const cc = exactCharClass(re);
        return cc && ((cc->getAlphabet() != &cc::UTF8) || isUTF8EncodedCharacter(cc));
    };
    if (single(C)) return false;
    if (Alt * alt = dyn_cast<Alt>(C)) {
        return !std::all_of(alt->begin(), alt->end(), single);
    }
    if (Seq * seq = dyn_cast<Seq>(C)) {
        for (auto i = seq->begin(); i != seq->end(); ) {
            auto j = i + 1;
            if (!single(*i)) {
                while ((j != seq->end()) && !isUTF8EncodedCharacter(makeSeq(i, j))) ++j;
                if (!isUTF8EncodedCharacter(makeSeq(i, j))) return true;
            }
            i = j;
        }
        return false;
    }
    return true;
}

const char * repetitionFormName(RepetitionForm form) {
    switch (form) {
        case RepetitionForm::SmallExpansion: return "expansion (small bounds)";
        case RepetitionForm::CodeUnitLog2: return "log2 of code units";
        case RepetitionForm::IndexedLog2: return "log2 of characters (indexed advances)";
        case RepetitionForm::CharacteristicLog2: return "log2 by a characteristic subexpression (indexed advances)";
        case RepetitionForm::FixedLengthLog2: return "log2 of a fixed length N (advances by N)";
        case RepetitionForm::ZeroWidth: return "zero width (matched once)";
        case RepetitionForm::Expansion: return "expansion (in groups)";
    }
    return "";
}

//  Whether an RE has a repetition of more than a character class within it.
class GroupRepetitionFinder final : public RE_Inspector {
public:
    GroupRepetitionFinder() : RE_Inspector(NameProcessingMode::None) {}
    static bool in(RE * re) {
        GroupRepetitionFinder f;
        f.inspectRE(re);
        return f.mFound;
    }
protected:
    void inspectRep(Rep * rep) override {
        if ((rep->getUB() != 1) && !isa<CC, Any, Name>(rep->getRE())) mFound = true;
        RE_Inspector::inspectRep(rep);
    }
    //  (Lookarounds are matched everywhere, once: see compileEverywhere.)
    void inspectAssertion(Assertion *) override {}
private:
    bool mFound = false;
};

static RepetitionForm log2Form(RE * repeated, const cc::Alphabet * codeUnitAlphabet,
                               const cc::Alphabet * indexingAlphabet, std::vector<std::string> & rejected);

//  The most copies made of any part of an RE by the expansion of repetitions with a
//  bound of 2 within it. Expanded, a few copies are faster to match than the log2 forms.
class SmallExpansionCopies final : public RE_Inspector {
public:
    static constexpr unsigned Threshold = 4;
    SmallExpansionCopies(const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet)
    : RE_Inspector(NameProcessingMode::None, InspectionMode::TraverseNonUnique)
    , mCodeUnitAlphabet(codeUnitAlphabet), mIndexingAlphabet(indexingAlphabet) {}
    unsigned in(RE * re) {
        mCopies = 1;
        inspectRE(re);
        return mCopies;
    }
protected:
    void inspectRep(Rep * rep) override {
        const unsigned outer = mCopies;
        mCopies = 1;
        RE_Inspector::inspectRep(rep);
        const int bound = (rep->getUB() == Rep::UNBOUNDED_REP) ? rep->getLB() : rep->getUB();
        if (bound == 2) {
            std::vector<std::string> why;
            if ((mCopies < Threshold) || (log2Form(rep->getRE(), mCodeUnitAlphabet, mIndexingAlphabet, why) == RepetitionForm::Expansion)) {
                mCopies *= 2;
            }
        }
        mCopies = std::max(mCopies, outer);
    }
    //  (Lookarounds are matched everywhere, once: see compileEverywhere.)
    void inspectAssertion(Assertion *) override {}
private:
    const cc::Alphabet * const mCodeUnitAlphabet;
    const cc::Alphabet * const mIndexingAlphabet;
    unsigned mCopies = 1;
};

RepetitionForm repetitionForm(int lb, int ub, RE * repeated, const cc::Alphabet * codeUnitAlphabet,
                              const cc::Alphabet * indexingAlphabet, std::vector<std::string> & rejected) {
    const int bound = (ub == Rep::UNBOUNDED_REP) ? lb : ub;
    if (bound > 2) {
        return log2Form(repeated, codeUnitAlphabet, indexingAlphabet, rejected);
    }
    if ((bound == 2) && (SmallExpansionCopies(codeUnitAlphabet, indexingAlphabet).in(repeated) >= SmallExpansionCopies::Threshold)) {
        std::vector<std::string> why;
        const RepetitionForm form = log2Form(repeated, codeUnitAlphabet, indexingAlphabet, why);
        if (form != RepetitionForm::Expansion) return form;
    }
    return RepetitionForm::SmallExpansion;
}

static RepetitionForm log2Form(RE * repeated, const cc::Alphabet * codeUnitAlphabet,
                               const cc::Alphabet * indexingAlphabet, std::vector<std::string> & rejected) {
    // (A lower bound of 0 is compiled as the alternative of a lower bound of 1.)
    if (AlgorithmOptionIsSet(DisableLog2BoundedRepetition)) {
        rejected.push_back("log2: disabled (-DisableLog2BoundedRepetition)");
        return RepetitionForm::Expansion;
    }
    const auto lengths = getLengthRange(repeated, codeUnitAlphabet);
    if (lengths.second == 0) return RepetitionForm::ZeroWidth;
    if ((lengths.first == 1) && (lengths.second == 1)) return RepetitionForm::CodeUnitLog2;
    rejected.push_back("log2 of code units: not a single code unit");
    if (indexingAlphabet) {
        const auto chars = getLengthRange(repeated, indexingAlphabet);
        if ((chars.first == 1) && (chars.second == 1)) return RepetitionForm::IndexedLog2;
        rejected.push_back("log2 of characters: not a single character");
    }
    RE * E1; RE * C; RE * E2;
    std::string why;
    if (CharacteristicSubexpressionAnalysis(repeated, E1, C, E2, &why)) {
        // (The marker before C in an iteration after the first: that of a
        // match of C E2 E1.)
        if (!splitsCharacter(C, indexingAlphabet) || (grepOffset(makeSeq({C, E2, E1}), true) == 0)) {
            return RepetitionForm::CharacteristicLog2;
        }
        why = "part of a character, which may follow a zero-width item";
    }
    rejected.push_back("log2 by a characteristic subexpression: " + why);
    if ((lengths.first != lengths.second) || (lengths.first < 2)) {
        rejected.push_back("log2 of a fixed length: not of a fixed length of at least 2 code units");
    } else if (indexingAlphabet && (grepOffset(repeated, true) != 0)) {
        // (The next characters after consecutive matches, where a zero-width
        // item marks their ends, are not a fixed number of code units apart.)
        rejected.push_back("log2 of a fixed length: ends with a zero-width item, in the UTF-8 indexed mode");
    } else {
        return RepetitionForm::FixedLengthLog2;
    }
    return RepetitionForm::Expansion;
}

Marker RE_Block_Compiler::compileRep(int lb, int ub, RE * repeated, Marker marker) {
    Name * const n = dyn_cast<Name>(repeated);
    if (n && (ub == Rep::UNBOUNDED_REP) && mMain.mStringClassMap.count(n->getFullName())) {
        // (Within a text mask, by the definition: the streams are of the whole
        // text, see RE_Compiler::setTextMask.)
        if ((mMain.mTextMask != nullptr) && (mMain.mContextDepth == 0) && n->getDefinition()) {
            return compileRep(lb, ub, n->getDefinition(), marker);
        }
        if (lb <= 1) return processUnboundedRep(repeated, marker, lb == 1);
    }
    // The form is that of the plan of the engine (see repetitionForm).
    std::vector<std::string> rejected;
    const RepetitionForm form = repetitionForm(lb, ub, repeated, mMain.mCodeUnitAlphabet, mMain.mIndexingAlphabet, rejected);
    if (form == RepetitionForm::SmallExpansion) {
        if (ub == Rep::UNBOUNDED_REP) {
            return expandUnboundedRep(repeated, lb, marker);
        }
        Marker at_lb = expandLowerBound(repeated, lb, marker, IfInsertionGap);
        if (lb == ub) return at_lb;
        return expandUpperBound(repeated, ub - lb, at_lb, IfInsertionGap);
    }
    if (form == RepetitionForm::ZeroWidth) {
        return (lb == 0) ? marker : process(repeated, marker);
    }
    // Handle the case of lb == 0 specially.
    if (lb == 0) {
        Marker at_least_one = compileRep(1, ub, repeated, marker);
        AlignMarkers(marker, at_least_one);
        return Marker(mPB.createOr(marker.stream(), at_least_one.stream(), "none_or_1+"), at_least_one.position());
    }
    if (form != RepetitionForm::Expansion) {
        auto lengths = getLengthRange(repeated, mMain.mCodeUnitAlphabet);
        int rpt = lb;
        // The matches of a single character everywhere.  They are marked at
        // the character, unless the RE ends with a zero-width item (b(?=b),
        // b\b{g}, a|b(?!b)): then after it, at the next character.
        const bool oneCharacter = (form == RepetitionForm::CodeUnitLog2) || (form == RepetitionForm::IndexedLog2);
        Marker single = oneCharacter ? compile(repeated) : Marker(nullptr);
        if (oneCharacter && (single.position() != Position::AtEnd)) {
            return compileRepEndingAfter(lb, ub, repeated, single, marker);
        }
        if (form == RepetitionForm::CodeUnitLog2) {
            PabloAST * cc = single.stream();
            if (lb > 0) {
                PabloAST * cc_lb = consecutive_matches(cc, 1, rpt, lengths.first, nullptr, IfInsertionGap);
                auto lb_lgth = lengths.first * rpt;
                if (marker.position() != Position::AtEnd) {
                    marker = Marker(NextCharacter(marker, mPB));
                    lb_lgth--;
                }
                PabloAST * marker_fwd = mPB.createAdvance(marker.stream(), lb_lgth, "marker_fwd");
                marker = Marker(mPB.createAnd(marker_fwd, cc_lb, "lowerbound"));
            }
            if (ub == Rep::UNBOUNDED_REP) {
                marker = processUnboundedRep(repeated, marker);
            } else if (lb < ub) {
                //marker = processBoundedRep(repeated, ub - lb, marker, IfInsertionGap);
                //  The marker is at the last character of the lower bound (AtEnd).
                //  MatchStar marks the run of masked positions from it and the
                //  position after the run, which is not a repetition: the
                //  repetitions end at the masked positions only (the cursor is
                //  one, a character of cc within the limit).
                PabloAST * cursor = marker.stream();
                PabloAST * upperLimitMask = reachable(cursor, lengths.first, ub - lb, nullptr);
                PabloAST * masked = mPB.createAnd(cc, upperLimitMask, "masked");
                PabloAST * bounded = mPB.createAnd(mPB.createMatchStar(cursor, masked), masked, "bounded");
                marker = Marker(bounded);
            }
            return marker;
        }
        if (form == RepetitionForm::IndexedLog2) {
            {
                PabloAST * cc = single.stream();
                PabloAST * cursor = marker.stream();
                if (marker.position() != Position::AtEnd) {
                    cursor = mPB.createAnd(cc, NextCharacter(marker, mPB));
                    rpt -= 1;
                }
                // The cursor is at the last of the occurrences matched so far;
                // rpt more must follow (none for a lower bound of 1 matched
                // from the next character: consecutive_matches needs rpt >= 1).
                PabloAST * at_lb = cursor;
                if (rpt > 0) {
                    PabloAST * cc_lb = consecutive_matches(cc, 1, rpt, 1, mMain.mIndexStream, IfInsertionGap);
                    PabloAST * marker_fwd = mPB.createIndexedAdvance(cursor, mMain.mIndexStream, rpt);
                    at_lb = mPB.createAnd(marker_fwd, cc_lb, "lowerbound");
                }
                if (ub == Rep::UNBOUNDED_REP) {
                    return processUnboundedRep(repeated, Marker(at_lb));
                }
                PabloAST * upperLimitMask = reachable(at_lb, 1, ub - lb, mMain.mIndexStream);
                PabloAST * ccWithinLimit = mPB.createAnd(cc, upperLimitMask, "masked");
                // The run continues through the code units before each final one.
                PabloAST * masked = mPB.createOr(ccWithinLimit, mPB.createNot(mMain.mIndexStream));
                // MatchStar also marks the position after the run, which is not
                // a repetition: the repetitions end at characters of cc within
                // the limit only (as in the code unit case above).
                PabloAST * bounded = mPB.createAnd(mPB.createMatchStar(at_lb, masked), ccWithinLimit, "bounded");
                return Marker(bounded);
            }
        }
        RE * C;
        RE * E1;
        RE * E2;
        if ((form == RepetitionForm::CharacteristicLog2) && CharacteristicSubexpressionAnalysis(repeated, E1, C, E2)) {
            //llvm::errs() << "E1 = " << Printer_RE::PrintRE(E1) << "\n";
            //llvm::errs() << "C = " << Printer_RE::PrintRE(C) << "\n";
            //llvm::errs() << "E2 = " << Printer_RE::PrintRE(E2) << "\n";
            return compileCharacteristicRep(lb, ub, repeated, E1, C, E2, marker);
        }
        if (form == RepetitionForm::FixedLengthLog2) {
            return compileFixedLengthRep(lb, ub, repeated, lengths.first, marker);
        }
    }
    if (ub == Rep::UNBOUNDED_REP) {
        return expandUnboundedRep(repeated, lb, marker);
    }
    if (lb > 0) {
        marker = expandLowerBound(repeated, lb, marker, IfInsertionGap);
    }
    if (lb < ub) {
        marker = expandUpperBound(repeated, ub - lb, marker, IfInsertionGap);
    }
    return marker;
}

//  The distances of the advances of the log2 forms of repetitions, in repetitions (shared
//  with indexedAdvances).  Of those for repeat_count consecutive matches, the one after
//  that for j of them:
static int consecutiveDistance(const int j, const int repeat_count) {
    return std::min(j, repeat_count - j);
}

//  For the positions within repeat_count (>= 1) repetitions: the first is apart.
static std::vector<int> withinDistances(const int repeat_count) {
    std::vector<int> distances{1};
    int i = 1;
    for (; (i * 2) < repeat_count; i *= 2) distances.push_back(i);
    if (i < repeat_count) distances.push_back(repeat_count - i);
    return distances;
}

namespace {
//
//  The indexed advances of an RE, by the rules of RE_Block_Compiler::compileRep.  (A
//  marker is at the next character at first and after items that end with one of zero
//  width, and otherwise at the last character matched, from which one more is to match.)
//
class IndexedAdvanceCounter {
public:
    IndexedAdvanceCounter(const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet,
                          const std::function<bool(const Name *)> & ownPipeline)
    : mCodeUnitAlphabet(codeUnitAlphabet), mIndexingAlphabet(indexingAlphabet), mOwnPipeline(ownPipeline) {}

    //  From a marker at the last character (atEnd) or the next; whether the matches are at the last.
    bool count(RE * re, bool atEnd) {
        if (Seq * const seq = dyn_cast<Seq>(re)) {
            for (RE * e : *seq) atEnd = count(e, atEnd);
            return atEnd;
        }
        if (Alt * const alt = dyn_cast<Alt>(re)) {
            bool allAtEnd = true;
            for (RE * e : *alt) allAtEnd &= count(e, atEnd);
            return allAtEnd;
        }
        if (Capture * const c = dyn_cast<Capture>(re)) return count(c->getCapturedRE(), atEnd);
        if (Group * const g = dyn_cast<Group>(re)) return count(g->getRE(), atEnd);
        if (Diff * const d = dyn_cast<Diff>(re)) {
            count(d->getRH(), atEnd);
            return count(d->getLH(), atEnd);
        }
        if (Intersect * const x = dyn_cast<Intersect>(re)) {
            count(x->getRH(), atEnd);
            return count(x->getLH(), atEnd);
        }
        if (Assertion * const a = dyn_cast<Assertion>(re)) {
            everywhere(a->getAsserted());
            return false;
        }
        if (Name * const n = dyn_cast<Name>(re)) {
            if (n->getDefinition() && !mOwnPipeline(n)) everywhere(n->getDefinition());
            return grepOffset(re, mIndexingAlphabet != nullptr) == 0;
        }
        if (Rep * const rep = dyn_cast<Rep>(re)) return countRep(rep->getLB(), rep->getUB(), rep->getRE(), atEnd);
        return !isa<Start, End>(re);
    }
    IndexedAdvances mAdvances;
private:
    //  Matches from every position, compiled once for an RE.
    void everywhere(RE * re) {
        if (mEverywhere.insert(re).second) count(re, false);
    }
    void consecutive(RE * of, const int repeat_count) {
        if (!mConsecutive[of].insert(repeat_count).second) return;
        for (int j = 1; j < repeat_count; ) {
            const int i = consecutiveDistance(j, repeat_count);
            mAdvances.add(i);
            j += i;
        }
    }
    void within(const int repeat_count) {
        if (repeat_count <= 0) return;
        for (const int i : withinDistances(repeat_count)) mAdvances.add(i);
    }
    bool copies(RE * repeated, const int n, bool atEnd) {
        for (int i = 0; i < n; i++) atEnd = count(repeated, atEnd);
        return atEnd;
    }
    bool countRep(int lb, const int ub, RE * const repeated, const bool atEnd) {
        const bool unbounded = (ub == Rep::UNBOUNDED_REP);
        std::vector<std::string> rejected;
        const RepetitionForm form = repetitionForm(lb, ub, repeated, mCodeUnitAlphabet, mIndexingAlphabet, rejected);
        switch (form) {
            case RepetitionForm::ZeroWidth:
                return (lb == 0) ? atEnd : count(repeated, atEnd);
            case RepetitionForm::SmallExpansion:
            case RepetitionForm::Expansion:
                //  (R{lb,} as lb - 1 copies and R+, which has one or, by C E2 E1 C, no advances more.)
                return copies(repeated, unbounded ? std::max(lb, 1) : std::max(ub, 1), atEnd);
            case RepetitionForm::FixedLengthLog2:
                //  (Plain advances.)
                return count(repeated, atEnd);
            default: break;
        }
        if (lb == 0) return countRep(1, ub, repeated, atEnd) && atEnd;
        const bool indexed = (form == RepetitionForm::CharacteristicLog2)
                             || ((form == RepetitionForm::IndexedLog2) && (mIndexingAlphabet != nullptr));
        if (form == RepetitionForm::CharacteristicLog2) {
            RE * E1; RE * C; RE * E2;
            if (!CharacteristicSubexpressionAnalysis(repeated, E1, C, E2)) return count(repeated, atEnd);
            if (!atEnd && splitsCharacter(C, mIndexingAlphabet)) {
                //  (The first iteration apart.)
                const bool p = count(repeated, atEnd);
                return ((lb == 1) && (ub == 1)) ? p : countRep(lb - 1, unbounded ? ub : ub - 1, repeated, p);
            }
            count(E1, atEnd);
            everywhere(makeSeq({C, E2, E1, C}));
            if (lb > 1) {
                consecutive(repeated, lb - 1);
                mAdvances.add(lb - 1);
            }
            if (!unbounded) within(ub - lb);
            return count(E2, true);
        }
        const bool endsAtCharacter = (grepOffset(repeated, mIndexingAlphabet != nullptr) == 0);
        if (indexed) {
            //  (One match is from the marker, if at the next character, or the first iteration
            //  apart, for matches marked after the character.)
            const int rpt = (atEnd && endsAtCharacter) ? lb : lb - 1;
            if (rpt > 0) {
                consecutive(repeated, rpt);
                mAdvances.add(rpt);
            }
            if (!unbounded) within(ub - lb);
        }
        return endsAtCharacter;
    }
    const cc::Alphabet * const mCodeUnitAlphabet;
    const cc::Alphabet * const mIndexingAlphabet;
    const std::function<bool(const Name *)> & mOwnPipeline;
    std::set<RE *, MemoizerComparator> mEverywhere;
    std::map<RE *, std::set<int>, MemoizerComparator> mConsecutive;
};
}

IndexedAdvances indexedAdvances(RE * const re, const cc::Alphabet * const codeUnitAlphabet,
                                const cc::Alphabet * const indexingAlphabet,
                                const std::function<bool(const Name *)> & ownPipeline) {
    IndexedAdvanceCounter counter(codeUnitAlphabet, indexingAlphabet, ownPipeline);
    counter.count(re, false);
    return counter.mAdvances;
}

//
//  R{lb,ub} (lb >= 1) for R = E1 C E2 with C characteristic: C occurs exactly once
//  in each iteration, and in no other place in two consecutive ones (see
//  CharacteristicSubexpressionAnalysis).  The C of consecutive iterations are then
//  consecutive occurrences of C, so the iterations from a C are a MatchStar over
//  the occurrences of C that end C E2 E1 C, through the positions between them.
//
Marker RE_Block_Compiler::compileCharacteristicRep(const int lb, const int ub, RE * const repeated,
                                                   RE * const E1, RE * const C, RE * const E2, Marker marker) {
    if ((marker.position() == Position::AtNextChar) && splitsCharacter(C, mMain.mIndexingAlphabet)) {
        // The first iteration apart, by whole characters, ends at a
        // character (see repetitionForm), from which C is matched.
        Marker first = process(repeated, marker);
        return compileRep(lb - 1, (ub == Rep::UNBOUNDED_REP) ? ub : ub - 1, repeated, first);
    }
    // Process an initial half iteration upto and including a match to C.
    Marker M1 = process(E1, marker);
    Marker half_mark = process(C, M1);
    assert(half_mark.position() == Position::AtEnd && "RE compiler error: characteristic subexpression with nonzero offset");
    //
    // Prepare the stream marking positions represent full repetitions.
    RE * C_E2_E1_C = makeSeq({C, E2, E1, C});
    PabloAST * iteration_marks = compile(C_E2_E1_C).stream();
    //
    // Prepare the matches to the characteristic subexpression C as the index stream.
    PabloAST * idx = compile(C).stream();
    //
    //  Restrict to positions with at least lb-1 iterations.
    if (lb > 1) {
        PabloAST * at_least_lb = consecutive_matches(iteration_marks, 1, lb - 1, 1, idx, IfInsertionGap);
        PabloAST * marker_fwd = mPB.createIndexedAdvance(half_mark.stream(), idx, lb - 1);
        half_mark = Marker(mPB.createAnd(marker_fwd, at_least_lb, "lower_bound"));
    }
    if (ub == Rep::UNBOUNDED_REP) {
        // Any number of further iterations, as in the bounded case below but with no
        // limit, rather than by a loop, which would have a copy of the body.
        PabloAST * at_lb = half_mark.stream();
        PabloAST * reached = mPB.createOr(iteration_marks, at_lb, "reachable");
        PabloAST * fill = mPB.createOr(reached, mPB.createNot(idx), "fill");
        PabloAST * unbounded = mPB.createAnd(mPB.createMatchStar(at_lb, fill), reached, "unbounded");
        return process(E2, Marker(unbounded));
    }
    if (ub == lb) {
        // No additional iterations, but finish the half-iteration.
        return process(E2, half_mark);
    }
    PabloAST * at_lb = half_mark.stream();
    PabloAST * upperLimitMask = reachable(at_lb, 1, ub - lb, idx);
    PabloAST * masked = mPB.createAnd(mPB.createOr(iteration_marks, at_lb, "reachable"), upperLimitMask, "masked");
    PabloAST * fill = mPB.createOr(masked, mPB.createNot(idx), "fill");
    PabloAST * bounded = mPB.createAnd(mPB.createMatchStar(at_lb, fill), masked, "bounded");
    return process(E2, Marker(bounded));
}

//
//  R{lb,ub} for R of a single character (lb >= 1), whose matches (everywhere:
//  ends) are marked after the character, as R ends with a zero-width item.  All
//  the marks are taken at the next character (its final code unit), where the
//  ends of consecutive matches are one index position apart.
//
Marker RE_Block_Compiler::compileRepEndingAfter(const int lb, const int ub, RE * const repeated, Marker ends, Marker marker) {
    PabloAST * const index = mMain.mIndexStream;
    // (The ends do not depend on the marker: see compileEverywhere.)
    PabloBuilder entry(mMain.mEntryScope);
    RE_Block_Compiler entryCompiler(mMain, entry);
    PabloAST * const E = entryCompiler.NextCharacter(ends, entry);
    // The first iteration, from any position convention of the marker.
    PabloAST * at_lb = NextCharacter(process(repeated, marker), mPB);
    if (lb > 1) {
        PabloAST * const E_lb = entryCompiler.consecutive_matches(E, 1, lb - 1, 1, index, IfInsertionGap);
        PabloAST * const fwd = mPB.createIndexedAdvance(at_lb, index, lb - 1);
        at_lb = mPB.createAnd(fwd, E_lb, "lowerbound");
    }
    if (ub == Rep::UNBOUNDED_REP) {
        return processUnboundedRep(repeated, Marker(at_lb, Position::AtNextChar));
    }
    if (ub == lb) {
        return Marker(at_lb, Position::AtNextChar);
    }
    // The run of ends within the limit, through the code units before each
    // index position (as in the indexed case of compileRep).
    PabloAST * const upperLimitMask = reachable(at_lb, 1, ub - lb, index);
    PabloAST * const masked = mPB.createAnd(E, upperLimitMask, "masked");
    PabloAST * const fill = mPB.createOr(masked, mPB.createNot(index), "fill");
    PabloAST * const bounded = mPB.createAnd(mPB.createMatchStar(at_lb, fill), masked, "bounded");
    return Marker(bounded, Position::AtNextChar);
}

//
//  The positions of each residue modulo N (N >= 2), in the entry scope (an
//  EveryNth counts across blocks, so it must see every block).  For N a power
//  of 2 of at most 64, repeating patterns; otherwise the advances of every
//  Nth position, from the first.
//
const std::vector<PabloAST *> & RE_Block_Compiler::residueStreams(const unsigned N) {
    auto f = mMain.mResidueStreams.find(N);
    if (f != mMain.mResidueStreams.end()) return f->second;
    PabloBuilder entry(mMain.mEntryScope);
    std::vector<PabloAST *> residues;
    const std::string mod = "mod" + std::to_string(N);
    if (((N & (N - 1)) == 0) && (N <= 64)) {
        const unsigned width = std::max(N, 8u);
        for (unsigned m = 0; m < N; m++) {
            uint64_t pattern = 0;
            for (unsigned k = m; k < width; k += N) pattern |= uint64_t{1} << k;
            residues.push_back(entry.createRepeat(1, entry.getInteger(static_cast<int64_t>(pattern), width),
                                                  "residue" + std::to_string(m) + mod));
        }
    } else {
        PabloAST * const r0 = entry.createEveryNth(entry.createOnes(), entry.getInteger(N), "residue0" + mod);
        residues.push_back(r0);
        for (unsigned m = 1; m < N; m++) {
            residues.push_back(entry.createAdvance(r0, m, "residue" + std::to_string(m) + mod));
        }
    }
    return mMain.mResidueStreams.emplace(N, std::move(residues)).first->second;
}

//
//  R{lb,ub} for R of a fixed length of N code units (N >= 2, lb >= 1, ub > 2),
//  with no characteristic subexpression.  Consecutive matches of R end N code
//  units apart, so the iterations from a cursor are steps of N within the
//  positions of the residue of the cursor modulo N: the lower bound as for a
//  single code unit, with advances by N; the upper bound by a MatchStar for
//  each residue separately, through the positions of the other residues.  For N
//  above --max-fixed-repetition-length, the upper bound is by doubling the
//  number of steps instead: from the positions reached in at most i steps, those
//  reached in at most 2i are also those i steps after them, at the ends of i
//  consecutive matches.
//
Marker RE_Block_Compiler::compileFixedLengthRep(const int lb, const int ub, RE * const repeated, const int N, Marker marker) {
    // The ends of the matches of R everywhere, and of the first iteration
    // (from any position convention of the marker).
    Marker ends = compileEverywhere(repeated, Position::AtNextCodeUnit);
    Marker first = process(repeated, marker);
    // The two in one convention (the ends aligned in the entry scope, where
    // the computations of the ends alone are placed: they do not depend on
    // the marker).
    PabloBuilder entry(mMain.mEntryScope);
    RE_Block_Compiler entryCompiler(mMain, entry);
    PabloAST * E = ends.stream();
    PabloAST * at_lb = first.stream();
    // (With a zero-width item at the end of R, or of an alternative, the ends are
    // at the next character: the next code unit, see repetitionForm.)
    const bool atNextChar = (ends.position() == Position::AtNextChar) || (first.position() == Position::AtNextChar);
    assert((!atNextChar || (mMain.mIndexingAlphabet == nullptr)) && "a repetition of a fixed length at the next characters");
    if (atNextChar) {
        if (ends.position() == Position::AtEnd) E = entry.createAdvance(E, 1, "ends");
        if (first.position() == Position::AtEnd) at_lb = mPB.createAdvance(at_lb, 1, "first");
    } else if ((ends.position() == Position::AtEnd) && (first.position() == Position::AtNextCodeUnit)) {
        E = entry.createAdvance(E, 1, "ends");
    } else if ((ends.position() == Position::AtNextCodeUnit) && (first.position() == Position::AtEnd)) {
        at_lb = mPB.createAdvance(at_lb, 1, "first");
    }
    const Position p = atNextChar ? Position::AtNextChar
                                  : (ends.position() == first.position()) ? first.position() : Position::AtNextCodeUnit;
    if (lb > 1) {
        // The ends of lb - 1 consecutive matches.
        PabloAST * const E_lb = entryCompiler.consecutive_matches(E, 1, lb - 1, N, nullptr, IfInsertionGap);
        PabloAST * const fwd = mPB.createAdvance(at_lb, N * (lb - 1), "marker_fwd");
        at_lb = mPB.createAnd(fwd, E_lb, "lowerbound");
    }
    // The further iterations of an unbounded repetition are by a loop, with a copy of R,
    // or, if R has repetitions of groups within it, as for an upper bound but with no limit.
    const bool unbounded = (ub == Rep::UNBOUNDED_REP);
    if (unbounded && ((N > static_cast<int>(MaxFixedRepetitionLength)) || !GroupRepetitionFinder::in(repeated))) {
        return processUnboundedRep(repeated, Marker(at_lb, p));
    }
    if (ub == lb) {
        return Marker(at_lb, p);
    }
    if (N > static_cast<int>(MaxFixedRepetitionLength)) {
        // runs[k]: the ends of 2^k consecutive matches.
        std::vector<PabloAST *> runs{E};
        PabloAST * reached = at_lb;
        for (int done = 0; done < ub - lb; ) {
            // At most done steps so far; steps more, the first one apart.
            const int steps = (done == 0) ? 1 : std::min(done, ub - lb - done);
            while ((1 << runs.size()) <= steps) {
                PabloAST * const last = runs.back();
                const int j = 1 << (runs.size() - 1);
                runs.push_back(entry.createAnd(last, entry.createAdvance(last, j * N), "run" + std::to_string(2 * j)));
            }
            PabloAST * run = nullptr;
            int length = 0;
            for (unsigned k = 0; k < runs.size(); k++) {
                if ((steps & (1 << k)) == 0) continue;
                run = run ? entry.createAnd(runs[k], entry.createAdvance(run, (1 << k) * N)) : runs[k];
                length += 1 << k;
            }
            assert(length == steps);
            PabloAST * const further = mPB.createAnd(mPB.createAdvance(reached, length * N), run);
            done += steps;
            reached = mPB.createOr(reached, further, "within" + std::to_string(done));
        }
        return Marker(reached, p);
    }
    // The ends within ub - lb steps of N from a cursor (of its residue).
    PabloAST * const masked = unbounded ? E
                                        : mPB.createAnd(E, reachable(at_lb, N, ub - lb, nullptr), "masked");
    PabloAST * bounded = nullptr;
    const auto & residues = residueStreams(N);
    for (int m = 0; m < N; m++) {
        const std::string r = std::to_string(m);
        PabloAST * const cursor = mPB.createAnd(at_lb, residues[m], "cursor_r" + r);
        PabloAST * const maskedHere = mPB.createAnd(masked, residues[m], "masked_r" + r);
        // The run continues through the positions of the other residues; it
        // ends at the first position of this residue that is not masked.
        PabloAST * const fill = mPB.createOr(maskedHere, mPB.createNot(residues[m]), "fill_r" + r);
        PabloAST * const run = mPB.createAnd(mPB.createMatchStar(cursor, fill), maskedHere, "bounded_r" + r);
        bounded = (bounded == nullptr) ? run : mPB.createOr(bounded, run, "bounded");
    }
    return Marker(bounded, p);
}

/*
   Given a stream |repeated_j| marking positions associated with |j| consecutive matches to an item
   of length |match_length| compute a stream marking |repeat_count| consecutive occurrences of such items.
*/

PabloAST * RE_Block_Compiler::consecutive_matches(PabloAST * const repeated_j, const int j, const int repeat_count, const int match_length, PabloAST * const indexStream, int ifGap) {
    if (j == repeat_count) {
        return repeated_j;
    }
    const int i = consecutiveDistance(j, repeat_count);
    const int k = j + i;
    if (j > ifGap) {
        Var * repeated = mPB.createVar("repeated", mPB.createZeroes());
        auto nested = mPB.createScope();
        RE_Block_Compiler subcompiler(mMain, nested);
        PabloAST * adv_i = nested.createIndexedAdvance(repeated_j, indexStream, i * match_length);
        PabloAST * repeated_k = nested.createAnd(repeated_j, adv_i, "at" + std::to_string(k) + "of" + std::to_string(repeat_count));
        nested.createAssign(repeated, subcompiler.consecutive_matches(repeated_k, k, repeat_count, match_length, indexStream, ifGap * ifGap));
        mPB.createIf(repeated_j, nested);
        return repeated;
    } else {
        PabloAST * adv_i = mPB.createIndexedAdvance(repeated_j, indexStream, i * match_length);
        PabloAST * repeated_k = mPB.createAnd(repeated_j, adv_i, "at" + std::to_string(k) + "of" + std::to_string(repeat_count));
        return consecutive_matches(repeated_k, k, repeat_count, match_length, indexStream, ifGap);
    }
}


inline PabloAST * RE_Block_Compiler::reachable(PabloAST * const repeated, const int length, const int repeat_count, PabloAST * const indexStream) {
    if (repeat_count == 0) {
        return repeated;
    }
    PabloAST * reachable = repeated;
    int within = 0;
    for (const int distance : withinDistances(repeat_count)) {
        PabloAST * const extension = mPB.createIndexedAdvance(reachable, indexStream, distance * length);
        within += distance;
        reachable = mPB.createOr(reachable, extension, "within" + std::to_string(within));
    }
    return reachable;
}

Marker RE_Block_Compiler::expandLowerBound(RE * const repeated, const int lb, Marker marker, const int ifGroupSize) {
    //llvm::errs() << "expandLowerBound(" << Printer_RE::PrintRE(repeated) << ", " << lb << ")\n";
    if (LLVM_UNLIKELY(lb == 0)) {
        return marker;
    } else if (LLVM_UNLIKELY(lb == 1)) {
        return process(repeated, marker);
    }
    // (If-hierarchies are not inserted within unbounded repetitions: see compileSeq. A loop
    // within the If could not keep its state in the scope of the enclosing loop.)
    const auto group = ((ifGroupSize < lb) && (mMain.mStarDepth == 0)) ? ifGroupSize : lb;
    for (auto i = 0; i < group; i++) {
        marker = process(repeated, marker);
    }
    if (lb == group) {
        return marker;
    }
    Var * m = mPB.createVar("m", mPB.createZeroes());
    auto nested = mPB.createScope();
    RE_Block_Compiler subcompiler(mMain, nested);
    Marker m1 = subcompiler.expandLowerBound(repeated, lb - group, marker, ifGroupSize * 2);
    nested.createAssign(m, m1.stream());
    mPB.createIf(marker.stream(), nested);
    return Marker(m, m1.position());
}

Marker RE_Block_Compiler::expandUpperBound(RE * const repeated, const int ub, Marker marker, const int ifGroupSize) {
    //llvm::errs() << "expandUpperBound(" << Printer_RE::PrintRE(repeated) << ", " << ub << ")\n";
    if (LLVM_UNLIKELY(ub == 0)) {
        return marker;
    }
    // (If-hierarchies are not inserted within unbounded repetitions: see expandLowerBound.)
    const auto group = ((ifGroupSize < ub) && (mMain.mStarDepth == 0)) ? ifGroupSize : ub;
    for (auto i = 0; i < group; i++) {
        Marker a = process(repeated, marker);
        Marker m = marker;
        AlignMarkers(a, m);
        marker = Marker(mPB.createOr(a.stream(), m.stream(), "ub_combine"), a.position());
    }
    if (ub == group) {
        return marker;
    }
    Var * const m1a = mPB.createVar("m", mPB.createZeroes());
    auto nested = mPB.createScope();
    RE_Block_Compiler subcompiler(mMain, nested);
    Marker m1 = subcompiler.expandUpperBound(repeated, ub - group, marker, ifGroupSize * 2);
    nested.createAssign(m1a, m1.stream());
    mPB.createIf(marker.stream(), nested);
    return Marker(m1a, m1.position());
}

//
//  Whether an RE has a difference or an intersection with an unbounded repetition in an
//  operand. In a loop, the matches of such an operand are found over several iterations,
//  so in any one iteration the other operand may be compared with only some of them.
//
class LoopWithinSetOperation final : public RE_Inspector {
public:
    LoopWithinSetOperation() : RE_Inspector(NameProcessingMode::ProcessDefinition, InspectionMode::TraverseNonUnique) {}
    static bool in(RE * re) {
        LoopWithinSetOperation f;
        f.inspectRE(re);
        return f.mFound;
    }
protected:
    void inspectDiff(Diff * d) override {
        mOperandDepth++;
        RE_Inspector::inspectDiff(d);
        mOperandDepth--;
    }
    void inspectIntersect(Intersect * x) override {
        mOperandDepth++;
        RE_Inspector::inspectIntersect(x);
        mOperandDepth--;
    }
    void inspectRep(Rep * rep) override {
        if ((mOperandDepth > 0) && (rep->getUB() == Rep::UNBOUNDED_REP)) mFound = true;
        RE_Inspector::inspectRep(rep);
    }
private:
    unsigned mOperandDepth = 0;
    bool mFound = false;
};

//
//  R{lb,}, as lb - 1 copies of R and R+, whose loop has the only other copy: R+ as R R*
//  would double the size of the program at each level of nested repetitions.
//
Marker RE_Block_Compiler::expandUnboundedRep(RE * const repeated, const int lb, Marker marker) {
    if (lb == 0) {
        return processUnboundedRep(repeated, marker);
    }
    if (LoopWithinSetOperation::in(repeated)) {
        return processUnboundedRep(repeated, expandLowerBound(repeated, lb, marker, IfInsertionGap));
    }
    return processUnboundedRep(repeated, expandLowerBound(repeated, lb - 1, marker, IfInsertionGap), true);
}

//
//  Whether an RE, as compiled from the marker, has an unbounded repetition by a loop.
//  (Not in an assertion: a lookbehind is matched everywhere in any case.)
//
class LoopFinder final : public RE_Inspector {
public:
    LoopFinder(RE_Block_Compiler & compiler)
    : RE_Inspector(NameProcessingMode::ProcessDefinition), mCompiler(compiler) {}
    bool in(RE * re) {
        inspectRE(re);
        return mFound;
    }
protected:
    void inspectName(Name * n) override {
        if (!mFound && !mCompiler.usesExternal(n)) RE_Inspector::inspectName(n);
    }
    void inspectAssertion(Assertion *) override {}
    void inspectRep(Rep * rep) override {
        if (!mFound && (rep->getUB() == Rep::UNBOUNDED_REP)) mFound = mCompiler.repeatedByLoop(rep->getRE());
        if (!mFound) RE_Inspector::inspectRep(rep);
    }
private:
    RE_Block_Compiler & mCompiler;
    bool mFound = false;
};

//  Whether a name is matched by streams given to the compiler, not by its definition.
bool RE_Block_Compiler::usesExternal(const Name * const name) const {
    const std::string n = name->getFullName();
    if (mMain.mExternalNameMap.count(n)) return true;
    return mMain.mStringClassMap.count(n)
            && ((mMain.mTextMask == nullptr) || (mMain.mContextDepth > 0) || (name->getDefinition() == nullptr));
}

//  Whether processUnboundedRep repeats an RE by a loop.
bool RE_Block_Compiler::repeatedByLoop(RE * const repeated) {
    if (AlgorithmOptionIsSet(DisableMatchStar)) return true;
    if (const Name * const n = dyn_cast<Name>(repeated)) {
        if (mMain.mStringClassMap.count(n->getFullName()) && usesExternal(n)) return false;
    }
    if (Seq * const seq = dyn_cast<Seq>(repeated)) {
        // (P A)*, A of zero width, is P (A P)* A.
        auto split = seq->end();
        while ((split != seq->begin()) && (getLengthRange(*(split - 1), mMain.mCodeUnitAlphabet).second == 0)) --split;
        if ((split != seq->end()) && (split != seq->begin())) {
            return repeatedByLoop(makeSeq({makeSeq(split, seq->end()), makeSeq(seq->begin(), split)}));
        }
    }
    const std::pair<int, int> one(1, 1);
    if ((getLengthRange(repeated, mMain.mCodeUnitAlphabet) == one)
            || (mMain.mIndexingAlphabet && (getLengthRange(repeated, mMain.mIndexingAlphabet) == one))) {
        if (grepOffset(repeated, mMain.mIndexingAlphabet != nullptr) == 0) return false;
    }
    const auto kind = starForm(repeated).kind;
    return (kind == StarForm::Loop) || (kind == StarForm::FactoredLoop);
}

//
//  The form of R* and R+:
//
//  Masked: for R = S|T1|T2|..., S a class of single code units and the Ti strings of
//  classes of code units whose first classes, the leads, are disjoint from each other,
//  from S and from the other classes of the Ti: [a-f]|%[0-9a-f]{2}.  By a MatchStar
//  through a mask that is the same for all markers (see compileMaskedStar).
//
//  Characteristic: by a MatchStar over the occurrences of a characteristic
//  subexpression C of R (see compileCharacteristicRep).  Not when C has part of a
//  character only: its first iteration would be by whole characters, with a loop of
//  its own.  Nor when R has a repetition by a loop: C E2 E1 C is matched from every
//  occurrence of C in the text, and the loop would then run from all of them, whether
//  or not a match reaches them, rather than only from the positions reached.
//
//  Factored: for R = S|T1|T2|..., S a class of single characters, as S*(T S*)*, for
//  T S* = T1 S*|T2 S*|..., when it has a characteristic subexpression though R has
//  none: [a-f]|%[0-9a-f]{2}, where % is in neither S nor the rest of T.
//
//  FactoredLoop: as Factored, but with (T S*)* by a loop, for T = T1|T2|...: a quoted
//  string, [^"\\]|(?:\\.).  Each run of S is matched at once, by a MatchStar, so that the
//  loop iterates over the Ti of a string only, rather than over all its characters.
//
static bool maskedForm(Alt * const alt, const cc::Alphabet * const codeUnitAlphabet, const bool indexed,
                       RE * & single, std::vector<std::vector<CC *>> & strings) {
    // The longest string: a mask has a match of each of its prefixes.
    const size_t MaxLength = 8;
    auto codeUnits = [&](RE * re) -> CC * {
        CC * const cc = dyn_cast<CC>(re);
        if ((cc == nullptr) || cc->empty() || (cc->getAlphabet() != codeUnitAlphabet)) return nullptr;
        // (With an index, characters of one code unit only.)
        if (indexed && (hi_codepoint(cc->back()) > 0x7F)) return nullptr;
        return cc;
    };
    CC * S = nullptr;
    std::vector<std::vector<CC *>> strs;
    for (RE * a : *alt) {
        if (CC * const cc = codeUnits(a)) {
            S = S ? makeCC(S, cc) : cc;
            continue;
        }
        Seq * const seq = dyn_cast<Seq>(a);
        if (seq == nullptr) return false;
        std::vector<CC *> str;
        for (RE * item : *seq) {
            int n = 1;
            if (Rep * const rep = dyn_cast<Rep>(item)) {
                if ((rep->getLB() != rep->getUB()) || (rep->getLB() > static_cast<int>(MaxLength))) return false;
                n = rep->getLB();
                item = rep->getRE();
            }
            CC * const cc = codeUnits(item);
            if (cc == nullptr) return false;
            str.insert(str.end(), n, cc);
        }
        if ((str.size() < 2) || (str.size() > MaxLength)) return false;
        strs.push_back(std::move(str));
    }
    if ((S == nullptr) || strs.empty()) return false;
    for (size_t i = 0; i < strs.size(); ++i) {
        CC * const lead = strs[i].front();
        if (lead->intersects(*S)) return false;
        for (size_t j = 0; j < strs.size(); ++j) {
            for (size_t k = (i == j) ? 1 : 0; k < strs[j].size(); ++k) {
                if (lead->intersects(*strs[j][k])) return false;
            }
        }
    }
    single = S;
    strings = std::move(strs);
    return true;
}

//
//  R* or R+ from base (at the next character), for the masked form R = S|T1|T2|...
//  A lead begins a string, and nothing else, so after it the string is the only way on:
//  the positions within strings are those after the match of a proper prefix of one.
//  From a lead reached, the iterations run through S and the leads other than within
//  strings, and within them through the matches of their prefixes only; they end at the
//  positions of the run that are not within a string.  (Only from a lead: base may be
//  within a string that no match has begun, 41 in %41, where S alone applies.)
//
Marker RE_Block_Compiler::compileMaskedStar(const StarForm & form, PabloAST * const base, const bool atLeastOne) {
    PabloAST * const S = compile(form.single).stream();
    PabloBuilder entry(mMain.mEntryScope);
    PabloAST * leads = entry.createZeroes();
    PabloAST * within = entry.createZeroes();
    PabloAST * matched = entry.createZeroes();
    for (const auto & str : form.strings) {
        for (size_t k = 1; k <= str.size(); ++k) {
            PabloAST * const prefix = compile(makeSeq(str.begin(), str.begin() + k)).stream();
            if (k == 1) {
                leads = entry.createOr(leads, prefix, "leads");
            } else {
                matched = entry.createOr(matched, prefix, "string_prefixes");
            }
            if (k < str.size()) {
                within = entry.createOr(within, entry.createAdvance(prefix, 1), "within_string");
            }
        }
    }
    PabloAST * boundary = entry.createNot(within);
    PabloAST * through = entry.createOr(S, leads);
    PabloAST * singles = S;
    if (mMain.mIndexingAlphabet) {
        // Through the code units before the final one of the next character.
        PabloAST * const notFinal = entry.createNot(mMain.mIndexStream);
        through = entry.createOr(through, notFinal);
        singles = entry.createOr(singles, notFinal);
        boundary = entry.createAnd(boundary, mMain.mIndexStream);
    }
    PabloAST * const fill = entry.createOr(entry.createAnd(through, entry.createNot(within)), matched, "masked_fill");
    // S*, then from a lead.
    PabloAST * from = mPB.createMatchStar(base, singles);
    if (mMain.mIndexingAlphabet) from = mPB.createAnd(from, mMain.mIndexStream);
    PabloAST * const atLead = mPB.createAnd(from, leads);
    PabloAST * const ends = mPB.createAnd(mPB.createMatchStar(mPB.createAdvance(atLead, 1), fill), boundary, "masked_ends");
    if (!atLeastOne) return Marker(mPB.createOr(from, ends, "masked_star"), Position::AtNextChar);
    // (S+ apart from S*: base may also be the end of a run of S from another.)
    PabloAST * const plus = processUnboundedRep(form.single, Marker(base, Position::AtNextChar), true).stream();
    return Marker(mPB.createOr(plus, ends, "masked_plus"), Position::AtNextChar);
}

RE_Block_Compiler::StarForm RE_Block_Compiler::starForm(RE * const repeated) {
    StarForm form;
    if (AlgorithmOptionIsSet(DisableMatchStar) || AlgorithmOptionIsSet(DisableCharacteristicStar)) return form;
    auto characteristic = [&](RE * R) {
        std::vector<std::string> rejected;
        return (log2Form(R, mMain.mCodeUnitAlphabet, mMain.mIndexingAlphabet, rejected) == RepetitionForm::CharacteristicLog2)
                && CharacteristicSubexpressionAnalysis(R, form.E1, form.C, form.E2)
                && !splitsCharacter(form.C, mMain.mIndexingAlphabet)
                && !LoopFinder(*this).in(R);
    };
    Alt * const alt = dyn_cast<Alt>(repeated);
    if (alt && maskedForm(alt, mMain.mCodeUnitAlphabet, mMain.mIndexingAlphabet != nullptr, form.single, form.strings)) {
        form.kind = StarForm::Masked;
        return form;
    }
    if (characteristic(repeated)) {
        form.kind = StarForm::Characteristic;
        return form;
    }
    if (alt == nullptr) return form;
    const std::pair<int, int> one(1, 1);
    std::vector<RE *> singles;
    std::vector<RE *> others;
    for (RE * a : *alt) {
        const auto units = getLengthRange(a, mMain.mCodeUnitAlphabet);
        const bool oneCharacter = (units == one)
                || (mMain.mIndexingAlphabet && (getLengthRange(a, mMain.mIndexingAlphabet) == one));
        if (oneCharacter && exactCharClass(a)) {
            singles.push_back(a);
        } else if (units.first == 0) {
            return form;
        } else {
            others.push_back(a);
        }
    }
    if (singles.empty() || others.empty()) return form;
    RE * const S = makeAlt(singles.begin(), singles.end());
    RE * const star = makeRep(S, 0, Rep::UNBOUNDED_REP);
    // (The characteristic form needs an alternation of sequences; a loop, one S*.
    // An iteration takes two of the Ti where they are short, as the MatchStar of S*
    // costs about as much as both; not others, whose own repetitions would double.)
    const int ShortLength = 16;
    RE * const T = makeAlt(others.begin(), others.end());
    const bool two = getLengthRange(T, mMain.mCodeUnitAlphabet).second <= ShortLength;
    RE * const looped = two ? makeSeq({T, makeRep(T, 0, 1), star}) : makeSeq({T, star});
    for (RE * & t : others) t = makeSeq({t, star});
    RE * const rest = (others.size() == 1) ? others[0] : makeAlt(others.begin(), others.end());
    form.single = S;
    if (characteristic(rest)) {
        form.kind = StarForm::Factored;
        form.rest = rest;
    } else {
        form.kind = StarForm::FactoredLoop;
        form.rest = looped;
    }
    return form;
}

Marker RE_Block_Compiler::processUnboundedRep(RE * const repeated, Marker marker, const bool atLeastOne) {
    // always use PostPosition markers for unbounded repetition.
    PabloAST * base = NextCharacter(marker, mPB);
    // (A string class matched by the streams of its occurrences, but within
    // the text mask, by its definition: see compileRep.)
    Name * const n = dyn_cast<Name>(repeated);
    if (n && !((mMain.mTextMask != nullptr) && (mMain.mContextDepth == 0) && n->getDefinition())) {
        auto f = mMain.mStringClassMap.find(n->getFullName());
        if (f != mMain.mStringClassMap.end()) {
            // A run of occurrences of the string class from base, ending just
            // after the end of an occurrence (or base itself, for no occurrences).
            // With an indexing alphabet, base lies on the final code unit of the
            // next character: the run is seeded there (within the fill of an
            // occurrence starting at that character), and its results realigned.
            const auto & sc = f->second;
            PabloAST * after = nullptr;
            if (sc.length > 0) {
                const unsigned toEnd = sc.length - (mMain.mIndexingAlphabet ? sc.firstCharacter : 1);
                PabloAST * first = mPB.createAnd(mPB.createAdvance(base, toEnd), sc.ends, "first_string");
                PabloBuilder entry(mMain.mEntryScope);
                PabloAST * consecutive = entry.createAnd(sc.ends, entry.createAdvance(sc.ends, sc.length), "consecutive");
                PabloAST * reached = mPB.createOr(consecutive, first);
                PabloAST * fill = mPB.createOr(reached, mPB.createNot(sc.ends));
                after = mPB.createAdvance(mPB.createAnd(mPB.createMatchStar(first, fill), reached), 1);
            } else {
                PabloAST * starts = sc.starts;
                if (mMain.mIndexingAlphabet) {
                    starts = ScanToIndex(starts, mMain.mIndexStream, mPB);
                }
                PabloAST * from = mPB.createAnd(base, starts);
                // (Past base for at least one occurrence: base may be just
                // after the end of an occurrence that is not from base.)
                if (atLeastOne) from = mPB.createAdvance(from, 1);
                PabloAST * run = mPB.createMatchStar(from, sc.fill);
                after = mPB.createAnd(run, mPB.createAdvance(sc.ends, 1));
            }
            if (mMain.mIndexingAlphabet) {
                after = ScanToIndex(after, mMain.mIndexStream, mPB);
            }
            if (atLeastOne) return Marker(after, Position::AtNextChar);
            return Marker(mPB.createOr(base, after, "strclass_star"), Position::AtNextChar);
        }
    }
    // A body ending with zero-width items, (P A)*, as (empty | P (A P)* A):
    // the repetition then ends with a character, and is a MatchStar when P is
    // of one code unit (a loop instead would accumulate the positions of P
    // over the iterations of an enclosing loop, which a Diff in that loop
    // does not see: (?g)[^ ] reversed).
    if (Seq * const seq = dyn_cast<Seq>(repeated)) {
        auto split = seq->end();
        while ((split != seq->begin()) && (getLengthRange(*(split - 1), mMain.mCodeUnitAlphabet).second == 0)) --split;
        if ((split != seq->end()) && (split != seq->begin())) {
            RE * const P = makeSeq(seq->begin(), split);
            RE * const A = makeSeq(split, seq->end());
            RE * const rotated = makeSeq({P, makeRep(makeSeq({A, P}), 0, Rep::UNBOUNDED_REP), A});
            Marker m = process(rotated, Marker(base, Position::AtNextChar));
            if (atLeastOne) return Marker(NextCharacter(m, mPB), Position::AtNextChar);
            return Marker(mPB.createOr(base, NextCharacter(m, mPB), "rotated_star"), Position::AtNextChar);
        }
    }
    if (LLVM_LIKELY(!AlgorithmOptionIsSet(DisableMatchStar))) {
        auto lengths = getLengthRange(repeated, mMain.mCodeUnitAlphabet);
        //llvm::errs() << "getLengthRange(repeated, mMain.mCodeUnitAlphabet) = " << lengths.first << ", " << lengths.second << "\n";
        // (A body of one code unit whose matches end at it: one ending with
        // a zero-width assertion, b\B{g} or b(?=b), has them after it, and is
        // repeated by the loop below.)
        Marker body = ((lengths.first == 1) && (lengths.second == 1)) ? compile(repeated) : Marker(nullptr);
        if (body.stream() && (body.position() == Position::AtEnd)) {
            if (atLeastOne) return processUnboundedRep(repeated, process(repeated, marker));
            PabloAST * mask = body.stream();
            mask = mPB.createOr(mask, mPB.createNot(mMain.mIndexStream));
            // The post position character may land on the initial byte of a multi-byte character. Combine them with the masked range.
            PabloAST * unbounded = mPB.createMatchStar(base, mask, "unbounded");
            return Marker(mPB.createAnd(unbounded, mMain.mIndexStream, "unbounded"), Position::AtNextChar);
        }
        if (mMain.mIndexingAlphabet) {
            auto lengths = getLengthRange(repeated, mMain.mIndexingAlphabet);
            //llvm::errs() << "getLengthRange(repeated, getIndexingAlphabet) = " << lengths.first << ", " << lengths.second << "\n";
            Marker body = ((lengths.first == 1) && (lengths.second == 1)) ? compile(repeated) : Marker(nullptr);
            if (body.stream() && (body.position() == Position::AtEnd)) {
                if (atLeastOne) return processUnboundedRep(repeated, process(repeated, marker));
                PabloAST * mask = body.stream();
                mask = mPB.createOr(mask, mPB.createNot(mMain.mIndexStream));
                PabloAST * unbounded = mPB.createMatchStar(base, mask);
                return Marker(mPB.createAnd(unbounded, mMain.mIndexStream, "unbounded"), Position::AtNextChar);
            }
        }
    }
    // With no loop, if R has a form for it (see starForm).
    const StarForm form = starForm(repeated);
    if (form.kind == StarForm::Characteristic) {
        Marker plus = compileCharacteristicRep(1, Rep::UNBOUNDED_REP, repeated, form.E1, form.C, form.E2, marker);
        PabloAST * const ends = NextCharacter(plus, mPB);
        if (atLeastOne) return Marker(ends, Position::AtNextChar);
        return Marker(mPB.createOr(base, ends, "characteristic_star"), Position::AtNextChar);
    }
    if (form.kind == StarForm::Masked) return compileMaskedStar(form, base, atLeastOne);
    if ((form.kind == StarForm::Factored) || (form.kind == StarForm::FactoredLoop)) {
        // R+ = S+ | S*(T S*)+.
        PabloAST * const singles = processUnboundedRep(form.single, Marker(base, Position::AtNextChar), true).stream();
        PabloAST * const from = mPB.createOr(base, singles);
        PabloAST * const rest = processUnboundedRep(form.rest, Marker(from, Position::AtNextChar), true).stream();
        if (atLeastOne) return Marker(mPB.createOr(singles, rest, "factored_plus"), Position::AtNextChar);
        return Marker(mPB.createOr(from, rest, "factored_star"), Position::AtNextChar);
    }
    // The loops accumulate the ends of the repetitions, including base, the end of none,
    // unless at least one is required. Then a position of base at which a repetition ends
    // too is processed twice; the ends still only grow, so the loop terminates.
    if (mMain.mStarDepth > 0){
        PabloBuilder * const outer = mPB.getParent();
        Var * starPending = outer->createVar("pending", outer->createZeroes());
        Var * starAccum = outer->createVar("accum", outer->createZeroes());
        mMain.mStarDepth++;
        PabloAST * m1 = mPB.createOr(base, starPending);
        PabloAST * m2 = atLeastOne ? static_cast<PabloAST *>(starAccum) : mPB.createOr(base, starAccum);
        Marker result = process(repeated, Marker(m1, Position::AtNextChar));
        PabloAST * loopComputation = NextCharacter(result, mPB);
        mPB.createAssign(starPending, mPB.createAnd(loopComputation, mPB.createNot(m2)));
        mPB.createAssign(starAccum, mPB.createOr(loopComputation, m2));
        mMain.mWhileTest = mPB.createOr(mMain.mWhileTest, starPending);
        mMain.mStarDepth--;
        if (atLeastOne) return Marker(starAccum, Position::AtNextChar);
        return Marker(mPB.createOr(base, starAccum, "unbounded"), Position::AtNextChar);
    } else {
        Var * whileTest = mPB.createVar("test", base);
        Var * whilePending = mPB.createVar("pending", base);
        Var * whileAccum = mPB.createVar("accum", atLeastOne ? mPB.createZeroes() : base);
        mMain.mWhileTest = mPB.createZeroes();
        auto wb = mPB.createScope();
        RE_Block_Compiler subcompiler(mMain, wb);
        mMain.mStarDepth++;
        Marker result = subcompiler.process(repeated, Marker(whilePending, Position::AtNextChar));
        PabloAST * loopComputation = NextCharacter(result, wb);
        wb.createAssign(whilePending, wb.createAnd(loopComputation, wb.createNot(whileAccum)));
        wb.createAssign(whileAccum, wb.createOr(loopComputation, whileAccum));
        wb.createAssign(whileTest, wb.createOr(mMain.mWhileTest, whilePending));
        mPB.createWhile(whileTest, wb);
        mMain.mStarDepth--;
        return Marker(whileAccum, Position::AtNextChar);
    }
}

//  A region start at the position that the marker has reached.
inline Marker RE_Block_Compiler::compileStart(Marker marker) {
    PabloAST * const starts = mMain.mRegionStart;
    // From everywhere, as for a Start that begins the RE, the starts themselves.
    if ((marker.stream() == mMain.mIndexStream) || isa<Ones>(marker.stream())) {
        return Marker(starts, Position::AtNextCodeUnit);
    }
    // Otherwise those of them that the items before the Start lead to.
    if (mMain.mIndexingAlphabet && (marker.position() == Position::AtNextChar)) {
        // (The marker is at the final code unit of the character at the start.)
        PabloAST * const finals = ScanToIndex(starts, mMain.mIndexStream, mPB);
        return Marker(mPB.createAnd(marker.stream(), finals, "start"), Position::AtNextChar);
    }
    return Marker(mPB.createAnd(NextCodeUnitStream(marker, mPB), starts, "start"), Position::AtNextCodeUnit);
}

inline Marker RE_Block_Compiler::compileEnd(Marker marker) {
    if (marker.position() == Position::AtEnd) {
        PabloAST * last = mPB.createLookahead(mMain.mRegionFollow, 1);
        return Marker(mPB.createAnd(marker.stream(), last, "EOT_match"));
    }
    PabloAST * nextPos = NextCharacter(marker, mPB);
    PabloAST * const EOT_match = mPB.createAnd(mMain.mRegionFollow, nextPos, "EOT_follow");
    return Marker(EOT_match, Position::AtNextChar);
}

PabloAST * RE_Block_Compiler::NextCharacter(Marker marker, PabloBuilder & pb) {
    if (marker.position() == Position::AtEnd) {
        return pb.createIndexedAdvance(marker.stream(), mMain.mIndexStream, 1);
    } else if  (marker.position() == Marker::Position::AtNextCodeUnit) {
        return ScanToIndex(marker.stream(), mMain.mIndexStream, pb);
    }
    return marker.stream();
}

inline PabloAST * RE_Block_Compiler::NextCodeUnitStream(Marker marker, PabloBuilder & pb) {
    if (marker.position() == Marker::Position::AtEnd) {
        return pb.createAdvance(marker.stream(), 1);
    }
    return marker.stream();
}

inline void RE_Block_Compiler::AlignMarkers(Marker & m1, Marker & m2) {
    if (m1.position() == m2.position()) return;
    if ((m1.position() == Position::AtEnd) && (m2.position() == Position::AtNextCodeUnit)) {
        m1 = Marker(NextCodeUnitStream(m1, mPB), Position::AtNextCodeUnit);
    } else if ((m1.position() == Position::AtEnd) && (m2.position() == Position::AtNextChar)) {
        m1 = Marker(NextCharacter(m1, mPB), Position::AtNextChar);
    } else if ((m1.position() == Position::AtNextCodeUnit) && (m2.position() == Position::AtNextChar)) {
        m1 = Marker(NextCharacter(m1, mPB), Position::AtNextChar);
    } else {
        AlignMarkers(m2, m1);
    }
}

PabloAST * RE_Block_Compiler::getCompiledCC(CC * cc) {
    if (mParent) {
        PabloAST * compiled = mParent->getCompiledCC(cc);
        if (compiled) return compiled;
    }
    auto f = mLocallyCompiledCCs.find(cc);
    if (f != mLocallyCompiledCCs.end()) {
        return f->second;
    }
    return nullptr;
}

RE_Block_Compiler::RE_Block_Compiler(RE_Compiler & main, PabloBuilder & pb)
: mMain(main)
, mParent(nullptr)
, mPB(pb) {
}

RE_Block_Compiler::RE_Block_Compiler(RE_Block_Compiler * parent, PabloBuilder & pb)
: mMain(parent->mMain)
, mParent(parent)
, mPB(pb) {
}
void RE_Compiler::addAlphabet(const cc::Alphabet * a, std::vector<pablo::PabloAST *> basis_set) {
    mAlphabets.push_back(a);
    mBasisSets.push_back(basis_set);
    bool useDirectCC = cast<VectorType>(basis_set[0]->getType())->getElementType()->getIntegerBitWidth() > 1;
    std::unique_ptr<cc::CC_Compiler> ccc;
    if (useDirectCC) {
        ccc = std::make_unique<cc::Direct_CC_Compiler>(basis_set[0]);
    } else {
        ccc = std::make_unique<cc::Parabix_CC_Compiler_Builder>(basis_set);
    }
    mAlphabetCompilers.push_back(std::move(ccc));
}

void RE_Compiler::setIndexing(const cc::Alphabet * indexingAlphabet, PabloAST * indexStream) {
    PabloBuilder pb(mEntryScope);
    mIndexingAlphabet = indexingAlphabet;
    mIndexStream = indexStream;
    mEverywhere.clear();
}
    
void RE_Compiler::addStringClassRep(std::string name, PabloAST * fill, PabloAST * starts, PabloAST * ends) {
    mStringClassMap.emplace(name, StringClassStreams{fill, starts, ends});
    mEverywhere.clear();
}

void RE_Compiler::addStringRep(std::string name, PabloAST * ends, unsigned length, unsigned firstCharacter) {
    mStringClassMap.emplace(name, StringClassStreams{nullptr, nullptr, ends, length, firstCharacter});
    mEverywhere.clear();
}

void RE_Compiler::addPrecompiled(std::string precompiledName, ExternalStream precompiled) {
    mExternalNameMap.emplace(precompiledName, precompiled);
    mEverywhere.clear();
}

Marker RE_Compiler::compileRE(RE * const re) {
    pablo::PabloBuilder mPB(mEntryScope);
    RE_Block_Compiler blockCompiler(*this, mPB);
    Marker m = blockCompiler.process(re, Marker(mIndexStream, Position::AtNextChar));
    if (mIndexingAlphabet && (m.position() == Position::AtNextCodeUnit)) {
        // With an index, a match ending at the next character (of offset 1,
        // see re::grepOffset) is marked at its last code unit, as the
        // consumers of the matches and of externals read it (a marker at
        // the first code unit, as of the Start of ^\p{L}, is moved there).
        return Marker(ScanToIndex(m.stream(), mIndexStream, mPB), Position::AtNextChar);
    }
    return m;
}

Marker RE_Compiler::compileRE(RE * const re, Marker initialMarkers) {
    pablo::PabloBuilder pb(mEntryScope);
    //  An important use case for an initial set of cursors to be passed in
    //  is that the initial cursors are computed from a prefix of an RE such
    //  that there is a high probability of all cursors remaining in a block
    //  are zeroed.   We therefore embed processing logic in an if-test,
    //  dependent on the initial cursors.
    Var * m = pb.createVar("m", pb.createZeroes());
    auto nested = pb.createScope();
    RE_Block_Compiler blockCompiler(*this, nested);
    Marker m1 = blockCompiler.process(re, initialMarkers);
    //Marker m1 = process(re, initialMarkers, nested);
    nested.createAssign(m, m1.stream());
    pb.createIf(initialMarkers.stream(), nested);
    return Marker(m, m1.position());
}

RE_Compiler::RE_Compiler(PabloBlock * scope,
                         PabloAST * regionStart,
                         PabloAST * regionFollow,
                         const cc::Alphabet * codeUnitAlphabet)
: mEntryScope(scope)
, mCodeUnitAlphabet(codeUnitAlphabet)
, mIndexingAlphabet(nullptr)
, mIndexStream(nullptr)
, mRegionStart(regionStart)
, mRegionFollow(regionFollow)
, mMatchable(nullptr)
, mWhileTest(nullptr)
, mStarDepth(0) {
    PabloBuilder pb(mEntryScope);
    mIndexStream = pb.createOnes();
    if (regionStart == nullptr) {
        PabloAST * advOnes = pb.createAdvance(pb.createOnes(), 1);
        mRegionStart = pb.createNot(advOnes);
        mRegionFollow = pb.createAtEOF(advOnes);
        mMatchable = pb.createOnes();
    } else {
        mMatchable = pb.createIntrinsicCall(pablo::Intrinsic::SpanUpTo, {regionStart, regionFollow});
    }
}

} // end of namespace re
