#pragma once

#include <map>
#include <string>
#include <utility>
#include <vector>
namespace re { class RE; class Name; class CC; class Capture; class Reference; class Assertion;}
namespace cc { class Alphabet;}

namespace re {

std::pair<int, int> getLengthRange(const RE * re, const cc::Alphabet * indexingAlphabet);

// Does every string matched by re (an RE of UTF-8 code unit CCs) encode
// exactly one character?  getLengthRange counts such an RE in code units.
bool isUTF8EncodedCharacter(const RE * re);

// Attempt to parse a regular expression into a prefix-suffix pair
// such that any match to the prefix cannot be matched at any
// other position within the RE.   If no such parse is found,
// return a pair consisting of the empty Sequence and the original RE.
std::pair<RE *, RE *> ParseUniquePrefix(RE * r);

unsigned maxLookaheadLength(const RE * re, const cc::Alphabet * lengthAlphabet);

// The character class matched by r, which is a CC or a combination of
// character classes (Any, Alt, Diff, Intersect), or nullptr.
CC * resolveCharClass(RE * r);

// The class of the characters that r matches, if r is an RE of exactly one
// character: a CC, a codepoint property, a name of one, or an alternation,
// a difference ([^,]) or an intersection of such REs; otherwise nullptr.  (UTF-8 CCs of ASCII
// characters are combined with Unicode CCs as Unicode CCs.)
CC * exactCharClass(RE * r);

// The class of characters that can begin a match of r (which matches at
// least one character), or nullptr if it cannot be determined.
CC * firstCharClass(RE * r);

// Parse r as an alternation of strings, each a sequence of items resolving to
// character classes, with at least one string of two or more characters.
bool parseStringClass(RE * r, std::vector<std::vector<CC *>> & strings);

// Parse r as an alternation of guarded strings: each a sequence of items
// resolving to character classes, possibly followed by a negative lookahead
// (?!g1|g2|...) of guard strings (sequences of character classes), as a
// possessive repetition of strings is made unambiguous (re::resolvePossessive:
// m(?!̥) | m̥).  guards[i] holds the guards of strings[i] (none: empty).  At
// least one string has two or more characters, or a guard.
bool parseGuardedStringClass(RE * r, std::vector<std::vector<CC *>> & strings,
                             std::vector<std::vector<std::vector<CC *>>> & guards);

// Can (s1|s2|...)* be matched as a run of the string class: from each
// starting position of a string, by MatchStar over the positions within
// occurrences of the strings (the fill), stopping just after the end of an
// occurrence?  This requires that (A) no proper suffix of any string matches
// a proper prefix of any string (itself included), and (B) no string matches
// strictly within another (other than as a prefix or suffix).
bool isRepeatableStringClass(const std::vector<std::vector<CC *>> & strings);

// Does the string s (a sequence of character classes) occur in s s only as its
// first and second halves?  Then no other occurrence starts between those of
// consecutive iterations of s*, although occurrences may overlap elsewhere:
// aba in ababa.
bool isPrimitiveString(const std::vector<CC *> & s);

// The length in code units of the first character of a string of character
// classes over its alphabet, or 0 if it is not known: for UTF-8 code units, if
// the first class is not one of the initial code units of one length.
unsigned firstCharacterLength(const std::vector<CC *> & s);

// The matches of a bounded RE by their length: classes[k] matches exactly
// the strings of length k that the RE matches (with the same contexts).
// Alternations are divided among the classes, the classes of the items of a
// sequence are combined, and X? is the alternation of X and the empty
// string; other repetitions must have a fixed length.  (Zero-width
// assertions, such as the alternative (?!X) of a possessive X?+, have length
// 0.)  Returns false if the RE is not of this form, or would have more than
// limit classes at any step.
using LengthClasses = std::map<int, RE *>;
bool lengthClasses(RE * re, const cc::Alphabet * alphabet, unsigned limit, LengthClasses & classes);

// The length range in characters of an RE as compiled for the UTF-8 indexed
// mode (doc/re-modes.md §2): its classes of one UTF-8 length are sequences of
// classes of UTF-8 code units (toUTF8), of which a class of continuation bytes
// (0x80-0xBF) is part of the character it follows (length 0) and any other
// is the first code unit of a character (length 1); a class of characters (an
// external of several UTF-8 lengths, a property) is one character.
std::pair<int, int> getCharacterLengthRange(const RE * re);
// As lengthClasses, with the lengths in characters of an RE as compiled for
// the UTF-8 indexed mode (getCharacterLengthRange).
bool characterLengthClasses(RE * re, unsigned limit, LengthClasses & classes);
// The limit on the number of length classes of an RE.
const unsigned LengthClassLimit = 16;

// A split of a sequence re into P Y S (doc/re-modes.md §3, a prefix unique
// before a bounded suffix): P, the items before prefixEnd, are classes of a
// fixed length in code units (or, for spans in the UTF-8 indexed mode,
// unless fixedUnits, one character); Y, the items from prefixEnd before
// suffixStart, matches at least one code unit (in the UTF-8 indexed mode,
// indexed, beginning with a character); S, the rest, has at most
// LengthClassLimit lengths in code units, and each P Y S_k is marked at its
// last code unit (grepOffset 0); P is unique in P Y (CC_Sequence_Search finds
// P nowhere in the rest of P followed by Y).  So no match of P ends within a
// match after its own P, up to the end of Y.  For each prefix of classes,
// the shortest Y with a bounded suffix.  If none, why (if given).
bool parsePrefixBeforeSuffix(RE * re, const cc::Alphabet * codeUnitAlphabet, bool indexed, bool fixedUnits,
                             unsigned & prefixEnd, unsigned & suffixStart, std::string * why = nullptr);

// A segment of a lookahead chain: X{lb,} for a character class X (star),
// a fixed-length RE of at least one character, or the end of the text (End,
// directly after a star).
struct LookaheadSegment {
    bool star;
    bool end;
    CC * cc;        // star: the class X
    RE * re;        // star: the repeated RE as written; fixed: the segment; end: End
    int lb;         // star: the minimum number of repetitions
    int length;     // fixed: the length (in the length alphabet)
    // A star of a string class (an alternation of strings, lb <= 1): the strings,
    // as sequences of character classes, and the class of their first characters
    // (cc is then the class of all their characters).
    std::vector<std::vector<CC *>> strings = {};
    CC * first = nullptr;
    // The guards of the strings (see parseGuardedStringClass): an occurrence of
    // strings[i] counts only where none of guards[i] follows it.  (Empty: no
    // guards.)
    std::vector<std::vector<std::vector<CC *>>> guards = {};
    // An assertion segment is a run of one-character lookaheads (?=Y) or
    // (?!Y), within the chain or at its end (it is then an end segment): cc is
    // the class of the characters at which they all hold, and negated is true
    // if all are negative, so that they also hold at the end of the text.
    bool assertion = false;
    bool negated = false;
    std::vector<Assertion *> assertions = {};   // the lookaheads
    // A fixed segment of several lengths (accepted with boundedFixed, see
    // parseLookaheadChain): its matches of each length (see lengthClasses),
    // each of fixed length, by increasing length; length is the shortest.
    // (Empty: one length.)
    std::vector<std::pair<int, RE *>> lengths = {};
};

// Parse a lookahead body as a chain of segments, e.g. B*C D{2,}E or B*C D*$,
// with at least one star segment and ending with a fixed segment (which ends
// with a character, or with End) or with the end of the text.  Each star class
// X must be disjoint from the characters that can begin the rest of the body,
// so that a run of X is always maximal: the rest must then match at the first
// position after it not in X.  The end of the text is the end of a match
// region (the RE compiler's region follow), where runs end in any case.
// One-character lookaheads (?=Y) or (?!Y), for character classes Y, may
// follow any segment, within the body or at its end: they hold where all of
// them hold, at the characters of Y or not of Y, and at the end of the text
// if all are negative.  Lookbehinds of any length may occur within a fixed
// segment (as in the expansion of a permutation \A{...}): its ends are
// compiled over the whole text, where they test the text before them.
// (A possessive repetition S{lb,}+ followed by B is
// resolved as S{lb,} (?!S) B, a chain whenever the rest begins with
// characters of B outside S.)
// A star segment may also be (s1|s2|...){lb,} (lb <= 1) for a class of strings
// (sequences of character classes) satisfying isRepeatableStringClass, with
// no condition on the rest of the body; a star of a class that is not
// disjoint from the rest is such a star, of the one-character strings of
// the class (preceded by a fixed segment, for a lower bound above 1).
// With requireStar false, a chain need not have a star segment (for the
// coverage of match spans).  With boundedFixed, a fixed segment may have up to
// LengthClassLimit lengths, none of them 0 (as for X+ (a|bcd) q, or the
// alternatives of a permutation after a common star, merged for spans): it is
// matched as the alternation of its length classes.
// Is r (through names) a lookahead of the end of the text, (?=$)?  At the end
// of a pattern, it is the end of the text.
bool isEndLookahead(RE * r);

bool parseLookaheadChain(RE * body, const cc::Alphabet * lengthAlpha, std::vector<LookaheadSegment> & segments,
                         bool requireStar = true, bool boundedFixed = false);

// Can the lookahead body be split by ParseUniquePrefix?  The unique prefix
// method is used for such a body, in preference to a lookahead chain.
bool hasUniquePrefix(RE * body);

// Does the RE contain a lookahead that is compiled as a lookahead chain
// (accepted by parseLookaheadChain, with no unique prefix)?
bool hasLookaheadChain(const RE * r);

int minMatchLength(const RE * re);

/* Validate that the given RE can be compiled in UTF-8 mode
   without variable advances. */
bool validateFixedUTF8(const RE * r);

bool hasReference(const RE * r);

// Does the RE contain a lookahead or lookbehind assertion?
bool hasAssertion(const RE * r);

bool hasPropertyReference(const RE * r);

    
    
bool byteTestsWithinLimit(RE * re, unsigned limit);

// Returns true if the given RE must match the
// end anchor "$" in all cases.
bool hasEndAnchor(const RE * r);
    
// Returns true if the given RE has at least one
// alternative requiring a match to the end anchor "$".
bool anyEndAnchor(const RE * r);

// Whether the RE has Start or End anchors anywhere (including within
// assertions and the definitions of names).
bool hasAnchorAnywhere(const RE * re);
    
    
// The offset of the match marker produced by RE_Block_Compiler after the last
// matched code unit (0 or 1).  indexedUTF8: the RE is compiled over UTF-8 code
// units with a Unicode character index (the UTF-8 indexed mode).
unsigned grepOffset(const RE * re, bool indexedUTF8 = false);

// Can no match of re end within another match, other than at its end?  (A
// sufficient test, on an RE of Unicode CCs.)  Matches that overlap then end at
// the same position, and each start has one end, so that the matches selected
// from the left, without overlap, are the same whatever the matching
// conventions: the first start of each set of overlapping matches.  For a
// bounded re (with at most 64 strings of character classes), the strings are
// compared, with its assertions ignored.  Otherwise, for each alternative A of
// re, one of:
//   - A ends with End (its matches end at the end of the text or region);
//   - A ends with a negative lookahead (?!Y), for a class Y including every
//     character that can occur at a position of a match other than its first
//     (so a match cannot continue after the end of A);
//   - no character that can be the last of a match of A can occur at a
//     position of a match other than its last.
bool matchEndsUnique(const RE * re);
}

