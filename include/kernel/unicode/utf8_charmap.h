/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/streamutils/position_map.h>

#include <string>
#include <utility>
#include <vector>
#include <ucd/core/unicode_set.h>

namespace kernel { class StreamSet; class PipelineBuilder; }

namespace kernel {

//
//  A character map applied to UTF-8 text in its basis bits (8 streams, one
//  position per code unit): each character of a set is replaced by a string
//  (of any length, empty to delete the character), without decoding the text
//  to codepoints.  The sets must be disjoint; the other characters are
//  copied.  The text must be well-formed (see WellFormedUTF8).
//
//  The characters mapped are marked at their first bytes (character classes
//  compiled on the UTF-8 basis by lookahead).  Each keeps, in place, as many
//  of its bytes as its replacement has (all of them, for a replacement of the
//  same length), their bits changed by XOR to those of the replacement; the
//  bytes of the character beyond are deleted (all of them, for an empty
//  replacement), or the bytes of the replacement beyond (its tail) inserted
//  after the character's last byte.  The distinct tails are numbered, and
//  only the basis bits, the lengths and the numbers of the tails are carried
//  through the deletions and insertions; the bytes of each tail are written
//  where it is inserted.  A map of characters of the same lengths as their
//  replacements takes two kernels: the classes and the
//  changes.
//
using UTF8_CharMap = std::vector<std::pair<UCD::UnicodeSet, std::u32string>>;

//  With Applies, the characters of contextual (characters of rules with
//  contexts) are mapped only where Applies marks their last bytes: the matches
//  of the rules with their contexts, as the regular expression engine marks
//  them on UTF-8 code units.
//  Within a filter (Within: the bytes of its characters), the characters are
//  mapped only within it.  The bytes deleted and inserted are added to
//  Positions (the bytes inserted after a character in its run, see
//  PositionMap::Inserted::Inherit), by which the caller keeps its other streams
//  of one bit per byte (as the masks of its filters) in step with the text.
StreamSet * UTF8_CharMapPipeline(PipelineBuilder & P, const UTF8_CharMap & map, StreamSet * Basis,
                                 const UCD::UnicodeSet & contextual = UCD::UnicodeSet(), StreamSet * Applies = nullptr,
                                 StreamSet * Within = nullptr, PositionMap * Positions = nullptr);

//  A map by selectors (doc/xlit.md §3): Selectors give
//  a number at the last byte of each character (0: the character is copied;
//  s: it is replaced by strings[s - 1], empty to delete it), as computed
//  elsewhere (e.g. by the rules of a transform matched one position per
//  character, and spread back to the bytes).  The replacement does not depend
//  on the character replaced: the first byte of the string is written at the
//  character's last byte, its other bytes deleted, and the rest of the string
//  inserted after it.  A string with UTF8_SelectorKept keeps the character
//  (its bytes unchanged), with the part of the string before the mark inserted
//  before it, and the part after inserted after it.  Positions as for
//  UTF8_CharMapPipeline (the bytes inserted before a character in its run,
//  PositionMap::Inserted::InheritNext).
//  (A surrogate, which a string of characters cannot have: a noncharacter, as
//  transform rules use them, would be taken for the mark.)
constexpr char32_t UTF8_SelectorKept = 0xD801;
StreamSet * UTF8_SelectorPipeline(PipelineBuilder & P, const std::vector<std::u32string> & strings, StreamSet * Basis,
                                  StreamSet * Selectors, PositionMap * Positions = nullptr);

}
