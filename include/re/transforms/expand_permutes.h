#pragma once

#include <string>

namespace re {

class RE;

//  Expand the permutation phrases of an RE (doc/parabix-regex.md §7.1); a
//  phrase whose terms are not suffix-disjoint concatenations of character
//  classes is reported as an error.
RE * expandPermutes(RE * re);

//  The pieces of an expansion (groups of terms of one length) are names with
//  this prefix; their definitions are compiled as externals of fixed length.
const std::string PermutePiecePrefix = "PermD_";

//  The RE with the definitions of its pieces converted to UTF-8 code units
//  (toUTF8 leaves the definitions of names as they are).
RE * convertPermutePiecesToUTF8(RE * re);

}
