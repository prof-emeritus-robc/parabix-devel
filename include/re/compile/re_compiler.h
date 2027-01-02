/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <functional>

#include <map>                          // for ExternalNameMap
#include <string>                       // for ExternalNameMap key
#include <vector>                       // for vector<>::iterator
#include <boost/container/flat_map.hpp>
#include <re/adt/adt.h>

namespace cc { class CC_Compiler; class Alphabet;}
namespace pablo { class PabloAST; }
namespace pablo { class PabloBlock; }

namespace re {

class RE_Block_Compiler;

class RE_Compiler {
    friend class RE_Block_Compiler;
    public:

/*   The regular expression compiler works in terms of three fundamental bit stream
     concepts: region streams, index streams and marker streams.

     It is often desirable to consider that the input stream is divided
     into separate matching regions, such that any matched string must be
     wholly contained within one region.   For example, in grep-style
     matching, the matching regions are the individual lines of the line,
     and matches do not extend across more than one line.
     Two region streams are used to separate the input into regions broken by
     positions marked by 1 bits.   Region start streams mark the first
     matchable position of a region and region follow streams mark the position
     immediately after a region.   Regions may be empty, indicated by
     positions at which both the region start and region follow bits are 1.

     Index streams mark positions corresponding to whole matching units.
     For example, if the matching units are UTF-8 sequences, then the index
     stream identifies the last byte of each UTF-8 sequence denoting a single
     Unicode codepoint.   If the matching units are UTF-16 sequences then the
     index stream will have one bits on every UTF-16 code unit that denotes
     a full Unicode character itself, as well as on the final code unit of
     a surrogate pair.

     Index streams may be defined with respect to a particular regular expression.
     For example, an index stream with respect to an regular expression involved
     in a bounded repetition may mark the last code unit of substrings matching
     a so-called characteristic subexpression of the bounded repetition.
     As a characteristic subexpression is a subexpression that must be matched
     once and only once for the repetition, the index stream may be used to
     count the number of repetitions.

     If the unit of matching is defined in terms of code units (e.g., UTF-8 bytes
     or UTF-16 double bytes) then the correspoinding index stream is the stream
     of all one bits.

     Marker streams represent the results of matching steps.
     Markers have an offset with respect to compiled regular expressions.
     Offset 0 means that each marker bit is placed at a position corresponding
     to the last code unit of a matched substring.

     Offsets are expressed with respect to an index stream.   An offset N > 0
     means that the marker is placed N positions further along the index stream
     than the last code unit of the matched substring.

     An offset of 1 with an index stream of all ones means that marker stream
     is placed on the code unit immediately after the last code unit matched.  The offset
     1 naturally arises whenever a regular expression can match the empty string.

     Non-zero offsets also arise in matching lookahead assertions.  For example,
     Unicode boundary assertions such as word boundaries or grapheme cluster
     boundaries typically involving lookahead at one or two Unicode characters.
     If the underlying streams are based on UTF-8 code units, then the index
     stream for such an offset is the the stream marking the final bytes of
     UTF-8 code unit sequences.  */

    class Marker {
    public:
        enum class Position : unsigned {AtEnd, AtNextCodeUnit, AtNextChar};
        Marker(pablo::PabloAST * strm, Position p = Position::AtEnd) : mPosition(p), mStream(strm) {}
        Marker & operator =(const Marker &) = default;
        Position position() {return mPosition;}
        pablo::PabloAST * stream() {return mStream;}
    private:
        Position mPosition;
        pablo::PabloAST * mStream;
    };

    //
    // The regular expression compiler may include one or more externally
    // defined Names.  Each name has a length range and may also have a
    // nonzero offset.   The length range indicates the range of string
    // lengths that are considered to be matched by the named RE object.
    // Normally, the min and max values of the range must be the same for
    // successful compilation, but but variable length ranges may be used
    // as the first element of a regular expression.  The offset is
    // normally zero, indicating that the marker is placed on the last
    // matched character of the named object.   An offset of 1 is used
    // when the length is zero or potentially zero (e.g., zero-width assertions).
    // When the from_first parameter is true, offsets are counted from
    // the first matched character; these are intended for externals
    // used for lookahead assertions.
    //
    class ExternalStream {
    public:
        ExternalStream(pablo::PabloAST * s, unsigned offset, std::pair<int, int> lgthRange, bool from_first = false) :
            mStream(s), mOffset(offset), mLengthRange(lgthRange), mFromFirst(from_first) {}
        ExternalStream & operator = (const ExternalStream &) = default;
        pablo::PabloAST * stream() {return mStream;}
        unsigned offset() {return mOffset;}
        std::pair<int, int> lengthRange() {return mLengthRange;}
        unsigned minLength() {return mLengthRange.first;}
        unsigned maxLength() {return mLengthRange.second;}
        bool fromFirst() {return mFromFirst;}
    private:
        pablo::PabloAST * mStream;
        unsigned mOffset;
        std::pair<int, int> mLengthRange;
        bool mFromFirst;
    };

    void addPrecompiled(std::string externalName, ExternalStream s);

    //
    // The streams of a string class (an alternation of strings) named as the
    // repeated RE of a star repetition N* (see re::StringClassRepNamer):
    // Fill marks the positions within occurrences of the strings, Starts the
    // first positions of occurrences and Ends their last positions.  N* is
    // then matched from marker positions M (at the next character) as
    // M | N+, for N+ = MatchStar(Advance(M & Starts, 1), Fill) & Advance(Ends, 1).
    //
    // For a single string, of the given length, whose occurrences may overlap
    // (see re::isPrimitiveString), only the Ends are given: a run of iterations
    // then continues at the ends that are the length of the string after
    // another, and stops at any other.  (firstCharacter: the length in code
    // units of the first character of the string.)
    //
    struct StringClassStreams {
        pablo::PabloAST * fill;
        pablo::PabloAST * starts;
        pablo::PabloAST * ends;
        unsigned length = 0;
        unsigned firstCharacter = 1;
    };

    void addStringClassRep(std::string name, pablo::PabloAST * fill, pablo::PabloAST * starts, pablo::PabloAST * ends);
    void addStringRep(std::string name, pablo::PabloAST * ends, unsigned length, unsigned firstCharacter);

    RE_Compiler(pablo::PabloBlock * scope,
                pablo::PabloAST * regionStartStream,
                pablo::PabloAST * regionFollowStream,
                const cc::Alphabet * codeUnitAlphabet = &cc::UTF8);

    void setIndexing(const cc::Alphabet * indexingAlphabet, pablo::PabloAST * idxStream);

    //
    // The positions the text of a match may cover: the characters matched by
    // the RE, other than those within positive lookarounds (its contexts),
    // are restricted to the positions of textMask (e.g. a filter in which the
    // matches lie).  The characters of negative lookarounds are restricted as
    // well: they are matches that must not be there (e.g. X+(?!X)).
    //
    void setTextMask(pablo::PabloAST * textMask) {mTextMask = textMask; mEverywhere.clear();}
    
    //
    // The CCs (character classes) within a regular expression are generally
    // expressed using a single alphabet.   But multiple alphabets may be
    // used under some circumstances.   For example, regular expressions for
    // Unicode may use both the Unicode alphabet for full Unicode characters
    // as well as the Byte alphabet for the individual code units of UTF-8.
    // In other cases, a multiplexed alphabet may be used for a certain
    // subexpression, for example, if the subexpression involves a local
    // language or a capture-backreference combination.
    //
    // Alphabets are added as needed using the addAlphabet method, giving both
    // the alphabet value and the set of parallel bit streams that comprise
    // a basis for the coded alphabet values.

    void addAlphabet(const cc::Alphabet * a, std::vector<pablo::PabloAST* > basis_set);

    void addAlphabet(const std::shared_ptr<cc::Alphabet> & a, std::vector<pablo::PabloAST* > basis_set) {
        addAlphabet(a.get(), basis_set);
    }
    
    Marker compileRE(RE * re);
    
    Marker compileRE(RE * re, Marker initialMarkers);

private:
    using ExternalNameMap = std::map<std::string, ExternalStream>;
    pablo::PabloBlock * const                       mEntryScope;
    const cc::Alphabet *                            mCodeUnitAlphabet;
    const cc::Alphabet *                            mIndexingAlphabet;
    pablo::PabloAST *                               mIndexStream;
    pablo::PabloAST *                               mRegionStart;
    pablo::PabloAST *                               mRegionFollow;
    pablo::PabloAST *                               mMatchable;
    std::vector<const cc::Alphabet *>               mAlphabets;
    std::vector<std::vector<pablo::PabloAST *>>     mBasisSets;
    std::vector<std::unique_ptr<cc::CC_Compiler>>   mAlphabetCompilers;
    pablo::PabloAST *                               mWhileTest;
    int                                             mStarDepth;
    pablo::PabloAST *                               mTextMask = nullptr;
    unsigned                                        mContextDepth = 0;  // within positive lookarounds
    ExternalNameMap                                 mExternalNameMap;
    std::map<std::string, StringClassStreams>       mStringClassMap;
    // The streams of the positions of each residue modulo N, by N (in the
    // entry scope: see RE_Block_Compiler::residueStreams).
    std::map<unsigned, std::vector<pablo::PabloAST *>> mResidueStreams;
    // The matches compiled from every position (see RE_Block_Compiler::compileEverywhere),
    // by the REs matched in turn, compared by structure, the position convention that they
    // start with, and whether they are within a context (see setTextMask).
    struct Everywhere {
        std::vector<RE *> items;
        Marker::Position position;
        bool inContext;
        bool operator < (const Everywhere & other) const;
    };
    std::map<Everywhere, Marker> mEverywhere;
};


// A characteristic subexpression C of a repeated RE R = E1 C E2: C occurs
// exactly once in each iteration of R, and twice in R R (so that a match of
// C E2 E1 C joins two consecutive occurrences).  C is a CC, a sequence of CCs
// within R, or, for an alternation whose alternatives begin with CCs that
// occur nowhere else in them, the alternation of those CCs.
// If not, why (if why is given).
bool CharacteristicSubexpressionAnalysis(RE * repeated, RE * &E1, RE * &C, RE * &E2, std::string * why = nullptr);

// Whether C, a characteristic subexpression, has part of the UTF-8 code units of
// a character only (the first, \xC3, of (?:a|\xC3\xA9)).  With an indexing
// alphabet, C is then not matched from a marker at the next character, which
// is at its final code unit.
bool splitsCharacter(RE * C, const cc::Alphabet * indexingAlphabet);

// The form in which RE_Compiler compiles a repetition R{lb,ub} (shared with
// the plan of the engine, see RE_Decision): expanded for small bounds (up to 2),
// unless these are nested so that the copies would multiply (to 8 or more) and a
// form in log2 steps applies; else
// (a lower bound of 0 as the alternative of 1) in about log2 steps over single
// code units (ordinary advances), single characters (indexed advances, with
// an indexing alphabet), or the occurrences of a characteristic subexpression
// (advances indexed by them), or, failing those, a fixed length of N >= 2 code
// units (ordinary advances by N; the upper bound for the positions of each
// residue modulo N separately, or, for N above --max-fixed-repetition-length,
// by doubling); otherwise expanded in groups (the engine limits the copies, see
// --max-repetition-expansion).  An R of zero width is matched once.
// rejected: why the log2 forms tried do not apply.
enum class RepetitionForm {SmallExpansion, CodeUnitLog2, IndexedLog2, CharacteristicLog2, FixedLengthLog2, Expansion,
                           ZeroWidth};
RepetitionForm repetitionForm(int lb, int ub, RE * repeated, const cc::Alphabet * codeUnitAlphabet,
                              const cc::Alphabet * indexingAlphabet, std::vector<std::string> & rejected);
const char * repetitionFormName(RepetitionForm form);

// The indexed advances in the code that RE_Compiler makes for an RE as transformed
// for the alphabets given: those of fewer than 64 positions, and the others.  (Not
// those of 1, which are compiled as scans.)  For the cost of an indexing mode (see
// kernel::RE_ModeEstimate); the same repetition twice may be counted once.  The
// definition of a name, an external, is counted apart, once, unless it is not of the
// RE compiler (ownPipeline).
struct IndexedAdvances {
    unsigned shorter = 0;
    unsigned longer = 0;
    void add(int distance) {
        if (distance >= 64) longer++; else if (distance > 1) shorter++;
    }
};
IndexedAdvances indexedAdvances(RE * re, const cc::Alphabet * codeUnitAlphabet, const cc::Alphabet * indexingAlphabet,
                                const std::function<bool(const Name *)> & ownPipeline);

}

