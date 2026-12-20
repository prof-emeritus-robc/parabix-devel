/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Sets with strings: the value of a character class that may hold strings,
//  as UTS #18 §2.2.1 defines it ([a-z\q{ch}], \p{RGI_Emoji}) and as ICU's
//  UnicodeSet has it ([a-z{ch}] in LDML transform rules).  One meaning for
//  icgrep and xlit (doc/strings-in-sets-plan.md §3):
//
//    union          (C1 | C2, T1 | T2)
//    intersection   (C1 & C2, T1 & T2)
//    difference     (C1 - C2, T1 - T2)
//    complement     (all code points - C, no strings): the code point
//                   complement of UTS #18 (and of ICU), which drops strings
//
//  where C is the set of code points and T the strings, of length 0 or of two
//  or more code points (a string of one code point is a member of C).

#pragma once

#include <functional>
#include <set>
#include <string>
#include <ucd/core/unicode_set.h>

namespace cc { class Alphabet; }

namespace re {

class RE;

struct SetWithStrings {
    UCD::UnicodeSet chars;
    std::set<std::u32string> strings;

    SetWithStrings() = default;
    explicit SetWithStrings(UCD::UnicodeSet c) : chars(std::move(c)) {}

    //  A member: a string of one code point is put in chars.
    void insert(const std::u32string & s);
    bool hasStrings() const {return !strings.empty();}
    bool empty() const {return chars.empty() && strings.empty();}
    //  The code points of the set and of its strings.
    UCD::UnicodeSet involvedChars() const;

    SetWithStrings & operator|=(const SetWithStrings & other);
    SetWithStrings & operator&=(const SetWithStrings & other);
    SetWithStrings & operator-=(const SetWithStrings & other);
    //  The code point complement: the strings are dropped.
    SetWithStrings complement() const;
    bool operator==(const SetWithStrings & other) const {
        return (chars == other.chars) && (strings == other.strings);
    }
};

//  Gives the value of a node of a set expression that evaluateSet does not
//  know (a property, a variable of a client, the text boundary of a transform
//  rule), or of any node it should take over; returns false to leave the node
//  to evaluateSet.  Called first at every node.
using SetLeafResolver = std::function<bool (const RE *, SetWithStrings &)>;

//  The value of a set expression: a CC, a Range of single code points, Any, an
//  alternation (union), a Seq of items of one member each (a string; Seq[]
//  is the empty string), a Diff (difference; Diff(Any, x) is the complement),
//  an Intersect, or a Name with a definition.  False if re is not one (nor
//  given by leaf).
bool evaluateSet(const RE * re, SetWithStrings & value, const SetLeafResolver & leaf = nullptr);

//  The RE of a value: an alternation of its strings, longest first (then in
//  order), and the CC of its code points (if any), as UTS #18 §2.2.1 gives
//  the alternation of a class with strings; the empty string is Seq[].
RE * makeSetRE(const SetWithStrings & value, const cc::Alphabet * alphabet = nullptr);

//  A class expression taken apart symbolically, before its classes are
//  resolved (icgrep's parser, doc/strings-in-sets-plan.md §5.2): its strings,
//  computed exactly by the operations above, and the expression of its single
//  code points, in which the leaves that are not strings (CCs, ranges,
//  properties, names) stay as they are and the strings are removed.  A Seq of
//  CCs of single code points is a string (Seq[] the empty string).
RE * separateStrings(RE * re, std::set<std::u32string> & strings);

//  The alternation of strings (longest first, then in order) and of chars (an
//  expression of single code points; left out if nullptr or an empty CC).
RE * makeStringsAlt(const std::set<std::u32string> & strings, RE * chars, const cc::Alphabet * alphabet = nullptr);

//  Whether re holds a string of a class: a Seq of CCs of single code points,
//  other than of one, within alternations, differences and intersections.
bool holdsSetStrings(const RE * re);

}
