/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <functional>
#include <string>
#include <vector>

namespace re {

class RE;

//
// The hard lookaheads of an RE, those matched by reversal, are names
// (ReversedLookaheadPrefix, see name_lookaheads.h) defined by the lookahead.
// The analyses here find where the text need not be reversed for them (see
// doc/re-modes.md §5).
//

// A simple approximation of the beginnings of the matches of B: every match of
// B begins with a match of one of the prefixes, of a fixed length (at least 1,
// in characters) and without assertions: for each alternative of B, the items
// of fixed length that begin it, else the class of its first characters.
// Empty if none is known (or B can match the empty string).
struct FixedPrefix {
    RE * re;
    int length;
};
std::vector<FixedPrefix> fixedPrefixes(RE * B);

// The relaxed RE Rx of an RE with hard lookaheads: each is replaced by a
// simple one, chosen by its sense and the polarity of its context, so that
// every match of the RE is a match of Rx, whatever the values of the hard
// lookaheads.  A lookahead that must be weakened asserts the fixed prefixes
// of its body; one that must be strengthened, the alternatives of its body
// that have a forward strategy (forward(lookahead)).  Null if a hard
// lookahead is within the definition of another name.
// (Not yet used by the engine: a match region without a match of Rx need not be
// reversed, but selecting whole regions meets a bug of the pipeline compiler,
// see doc/known-bugs.md, "A kernel behind the root of its partition".)
RE * relaxLookaheads(RE * re, const std::function<bool(RE *)> & forward);

// An RE whose matches end wherever the hard lookahead of a name is tested by a
// match of the RE that begins at any position (and possibly elsewhere): the
// parts of the RE before its occurrences.  Null if not known (occurrences in
// the definitions of other names, other hard lookaheads that consume text,
// references), or if it is no constraint (the lookahead begins the RE).
RE * lookaheadReach(RE * re, const std::string & name);

}
