/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Internal to the ldml library: the codepoint sets of set expressions of
//  transform rules, with Unicode properties resolved.

#pragma once

#include <map>
#include <set>
#include <string>
#include <vector>
#include <re/adt/set_with_strings.h>
#include <ucd/core/unicode_set.h>

namespace re { class RE; class PropertyExpression; }

namespace ldml {

extern const UCD::UnicodeSet AllCodepoints;

class CharSetAnalysis {
public:
    // The codepoints of a set expression (a CC, property expression, Any,
    // Diff, Intersect, set union, or variable defined as one of these).
    // Strings within sets are approximated by their characters, or excluded
    // if !stringChars, and the text boundary is excluded.  Unknown properties
    // are treated as all codepoints.
    UCD::UnicodeSet setOf(const re::RE * re, bool stringChars = true);
    // The value of a set expression with its strings (re::SetWithStrings:
    // doc/re-modes.md §9), the text boundary excluded; unknown
    // properties and variables are all codepoints.  False if re is not a set
    // expression.
    bool valueOf(const re::RE * re, re::SetWithStrings & value);
    // The strings (of two or more characters) of a set, through alternations,
    // differences, intersections and variables ([aeiou{ü}], [$vowel-[ae]]);
    // none for anything else.
    static std::set<std::u32string> stringsOf(const re::RE * re);
    // Is the RE a UnicodeSet, possibly with strings (possibly through variables)?
    static bool isSet(const re::RE * re);
    static bool isSetExpression(const re::RE * re);
private:
    UCD::UnicodeSet propertySet(const re::PropertyExpression * pe);
    std::map<const re::PropertyExpression *, UCD::UnicodeSet> mPropertySets;
};

class Rule;

//  Whether the rules apply to each run of the characters of a global filter (a
//  filter with transform rules, see MoveTextAnchors), and then the characters
//  of the filter (without noncharacters).  within: also to each run of the filter
//  of another transform, with the characters within (filterChars: then all
//  characters, without a filter of their own), unless
//  they have a filter and no transform rules: ICU's texts see beyond that filter,
//  which the pipeline does not tell from the other.
bool filteredRuns(const std::vector<Rule *> & rules, CharSetAnalysis & sets, UCD::UnicodeSet & filterChars, const UCD::UnicodeSet * within = nullptr);
//  The characters that may be outside those runs.
UCD::UnicodeSet charactersOutside(const UCD::UnicodeSet & filterChars, const UCD::UnicodeSet * within);

//  For each rule (with a global filter and transform rules, see
//  MoveTextAnchors): whether the characters its text may meet within a run of
//  the filter are known, and those characters.  A run starts with characters
//  of the filter; each rule set writes the characters of its results there
//  (counted for all the rules of the set, which may revisit what any of them
//  writes), NFD and NFKD the decompositions of the characters before them, NFC
//  and NFKC (also) any character with a decomposition; Null nothing.  After
//  any other transform, or a result calling a function, they are not known.
std::vector<std::pair<bool, UCD::UnicodeSet>> reachableChars(const std::vector<Rule *> & rules, const UCD::UnicodeSet & filterChars,
                                                             CharSetAnalysis & sets);

}
