/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <string>
#include <vector>

namespace re { class RE; class CC; }

namespace re {

// The terms of a permutation phrase (one per top-level term, or one per term
// of an ordered group a<b, as flattened by the caller) must be suffix-disjoint
// concatenations of character classes (doc/parabix-regex.md §7.1):
//  - each term is a nonempty sequence of character classes (a string, a
//    class, a sequence of them, or a fixed repetition of one);
//  - for any two terms t and u with |t| <= |u|, no string matches t and also
//    the last |t| characters of u: at some position, the classes of t and of
//    the end of u are disjoint.
// Then at most one term matches the text ending at any position, so that the
// text before a position divides into terms in only one way, read back from
// that position, which is what makes expandPermutes exact.
//
// On success, returns an empty string with the class sequence of each term
// in terms; otherwise a diagnostic naming the offending term(s).
std::string checkPermuteTerms(const std::vector<RE *> & elems, std::vector<std::vector<CC *>> & terms);

}
