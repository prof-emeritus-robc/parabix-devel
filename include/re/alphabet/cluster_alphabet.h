/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <set>
#include <string>
#include <vector>
#include <re/alphabet/alphabet.h>

namespace cc {

//
// An alphabet whose characters are grapheme clusters.  The code of a cluster of one
// code point is the code point; those of several code points have surrogates as codes,
// which no text has as characters:
//   - OtherClusters (U+D800): the clusters in none of the sets of strings;
//   - OtherClusters + 1 + i: the strings of the i-th set of strings.
//
// What a surrogate stands for depends on the sets, so the mapping is the identity of the
// alphabet: get returns the same alphabet for the same sets in the same order, and for
// different ones, alphabets that differ in name as well.  Hence CCs of different mappings are
// different REs (memoization compares alphabets), the kernels made from them have
// different names, and so they do not share an entry of the object cache.
//
class ClusterAlphabet final : public Alphabet {
public:
    using StringSet = std::set<std::u32string>;

    static constexpr UCD::codepoint_t OtherClusters = 0xD800;
    static constexpr UCD::codepoint_t LastCode = 0xDFFF;
    static constexpr unsigned MaxStringSets = LastCode - OtherClusters;

    static inline bool classof(const Alphabet * a) {
        return a->getClassTypeId() == ClassTypeId::ClusterAlphabet;
    }
    static inline bool classof(const void *) {return false;}

    // The alphabet of a mapping.  The sets are to be of strings of two or more code points, not
    // empty, disjoint and at most MaxStringSets: otherwise, a fatal error.
    static const ClusterAlphabet * get(const std::vector<StringSet> & stringSets);

    const unsigned getSize() const override {return UCD::UNICODE_MAX + 1;}

    const std::vector<StringSet> & getStringSets() const {return mStringSets;}

    // The code of a cluster, given as its code points (one or more).
    UCD::codepoint_t codeOf(const std::u32string & cluster) const;

    // The mapping of the surrogates, for -ShowREs: "d800 others, d801 {65.301 75.301}".
    // (Of a set of many strings, their number.)
    std::string describe() const;

private:
    ClusterAlphabet(const std::string & name, const std::vector<StringSet> & stringSets);
    const std::vector<StringSet> mStringSets;
};

// Whether the CCs of an alphabet are classes of characters, each of length 1 in the
// length alphabet &cc::Unicode: &cc::Unicode itself, or a cluster alphabet, where the
// characters are clusters.
inline bool isCharacterAlphabet(const Alphabet * a) {
    return (a == static_cast<const Alphabet *>(&cc::Unicode)) || (a->getClassTypeId() == Alphabet::ClassTypeId::ClusterAlphabet);
}

}
