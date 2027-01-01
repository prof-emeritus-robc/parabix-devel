#pragma once

#include <string>
#include <vector>
#include <ucd/core/unicode_set.h>

namespace UCD { class EnumeratedPropertyObject;}

namespace re {
    
class RE;
class Name;

class EnumeratedPropertyObject;

bool hasGraphemeClusterBoundary(const RE * re);

RE * resolveGraphemeMode(RE * re, bool inGraphemeMode);

//  The properties of a code point that the rules of \b{g} test: Grapheme_Cluster_Break,
//  Indic_Conjunct_Break and Extended_Pictographic.
struct ClusterProperties {
    unsigned gcb;
    unsigned incb;
    bool extPict;
    bool operator==(const ClusterProperties & o) const {
        return (gcb == o.gcb) && (incb == o.incb) && (extPict == o.extPict);
    }
};
ClusterProperties clusterProperties(UCD::codepoint_t c);

//  The positions i > 0 of a string with a grapheme cluster boundary before s[i], where
//  a cluster begins with the string.
std::vector<size_t> clusterBreaksWithin(const std::vector<ClusterProperties> & s);
std::vector<size_t> clusterBreaksWithin(const std::u32string & s);

RE * generateGraphemeClusterBoundaryRule(bool extendedGraphemeClusters = true);

RE * generateWordBoundaryRule();

RE * EnumeratedPropertyBoundary(UCD::EnumeratedPropertyObject * enumObj);

// Word Boundary Rules         
RE * generateWordBoundaryRule();

enum RE_TokenizerKind {
    GPT2R50K, WhitespaceBoundary, WhitespaceSplitBoundary, PunctuationBoundary, DigitBoundary, 
    ByteLevelBoundary, BertPreTokenizer, SequenceWhitespacePunctuation, KindCount
};

RE * generateRE_TokenizerRule(RE_TokenizerKind k);
}