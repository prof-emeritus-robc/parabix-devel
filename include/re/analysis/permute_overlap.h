/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <string>
#include <vector>

namespace re { class RE; }

namespace re {

// Checks whether the given permutation elements (one per top-level
// permutation term, or one per Interleavable sub-term, as already
// flattened by the caller) are each a fixed string, and that those fixed
// strings are non-overlapping: no element's string may occur, whole or as
// a substring, within another element's string or within a concatenation
// of the other elements (with repetition). Such an overlap would let the
// per-element lookbehind checks in expandPermutes (expand_permutes.cpp) be
// satisfied without the matched text actually being a permutation of the
// elements.
//
// slotAligned should be true iff the caller will compile the permutation
// via the fixed-width-slot construction (all elements the same nonzero
// length, no Interleavable term): there, each element's lookbehind can
// only be satisfied by an occurrence that starts at a multiple of the
// common length, so a plain pairwise containment check (which reduces to
// an equality check when every element has the same length) already rules
// out every unsound case, and the more expensive concatenation-of-others
// search below is unnecessary (see doc/parabix-regex.md §7.1, "Exact for
// distinct terms of one length"). When false, the fuller search also
// checks whether an element's string can occur inside a concatenation of
// the other elements, since that construction's lookbehinds are not
// slot-aligned.
//
// Returns an empty string if the elements are verified non-overlapping
// fixed strings, or a diagnostic message otherwise (naming the offending
// term(s), or that a term is not a fixed string).
std::string findPermuteOverlap(const std::vector<RE *> & elems, bool slotAligned);

}
