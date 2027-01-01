/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Regular expressions in grapheme mode, (?g), as expressions over an alphabet of grapheme
//  clusters (cc::ClusterAlphabet): each item that matches whole clusters becomes a CC, of
//  length 1, in place of an expression between \b{g} boundaries (resolveGraphemeMode).
//
//  This is done in two steps, as classes are final only after properties, ranges and case
//  are resolved, but what is a literal, whose code points may form a cluster together,
//  is known only before: [e]\u{301} is the same as e\u{301}, and [eE]\u{301} is a class
//  and a literal, which never match within one cluster.

#pragma once

#include <string>

namespace cc { class ClusterAlphabet; }

namespace re {

class RE;

//  Whether an RE has a grapheme mode group, (?g) or (?g:...).
bool hasGraphemeMode(RE * re);

//  Step 1, in place of resolveGraphemeMode: the grapheme mode groups are removed, with \X as Any, and
//  each run of two or more literal code points is put in a grapheme mode group of its own.
//  If some item is not one of whole clusters (an item outside the mode, a back
//  reference, or \B{g}), failure is set to the reason.
RE * markClusterLiterals(RE * re, std::string & failure);

//  Step 2, when the character classes are final: the items as CCs of a cluster alphabet.
//  The alphabet is that of the strings of the RE, in sets of those that are in the same
//  classes, numbered in the order of their first strings; strings that are in the same
//  classes as every other cluster of several code points are in no set.
//  \b{g} is always true.  Other boundaries (\b, \b{w}) stay, as properties of
//  the code points.
RE * lowerToClusters(RE * re, const cc::ClusterAlphabet * & alphabet, std::string & failure);

}
