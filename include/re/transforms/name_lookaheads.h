/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once
#include <string>
#include <utility>
#include <vector>
#include <re/transforms/re_transformer.h>
#include <re/transforms/name_intro.h>
#include <re/alphabet/alphabet.h>
namespace re { class Assertion; }
namespace re { class Name; }
namespace re { class RE; }
namespace cc { class Alphabet; }

namespace re {

/* Transform a regular expression r so that all lookahead
   assertions of length more than maxLookahead are transformed into
   names to be externally defined.  Lookaheads that cannot be compiled are
   left in place and recorded in mUnsupported, with the reasons.  Given the
   code unit alphabet, a lookahead of variable length with no unique prefix
   whose asserted RE is a P Y S with P unique in P Y (see
   parsePrefixBeforeSuffix) is named with LookaheadPrefixSuffixPrefix. */
class LookAheadNamer final : public NameIntroduction {
public:
    LookAheadNamer(const cc::Alphabet & alpha = cc::Unicode, unsigned maxLookahead = 1,
                   const cc::Alphabet * codeUnitAlphabet = nullptr) :
         NameIntroduction("LookAheadNamer"), mAlphabet(alpha), mMaxLookahead(maxLookahead),
         mCodeUnitAlphabet(codeUnitAlphabet) {}
    RE * transformAssertion (Assertion * a) override;
    std::vector<std::pair<Assertion *, std::string>> mUnsupported;
private:
   // The name of a lookahead (asserting x) whose starts are found from a
   // prefix unique before a bounded suffix, or nullptr.
   RE * prefixBeforeSuffixName(Assertion * a, RE * x);
   const cc::Alphabet & mAlphabet;
   const unsigned mMaxLookahead;
   const cc::Alphabet * const mCodeUnitAlphabet;
};

/*  Lookaheads whose starts are found from a prefix unique before a bounded
    suffix (see RE_PipelineBuilder::prefixBeforeSuffixStarts) are named by the
    LookAheadNamer with this prefix. */
const std::string LookaheadPrefixSuffixPrefix = "LApys_";

/*  Lookaheads compiled as lookahead chains (see parseLookaheadChain) are
    named by the LookAheadNamer with this prefix. */
const std::string LookaheadChainPrefix = "LAchain_";

/*  Lookaheads matched by reversal (see RE_PipelineBuilder::reversedStarts)
    are named with this prefix, before the other passes. */
const std::string ReversedLookaheadPrefix = "LArev_";

/*  Lookaheads of the UTF-8 indexed mode whose starts need one position per
    character (of more than one character, of several UTF-8 lengths or with a
    boundary) are named with this prefix, before the other passes, and
    computed by a pipeline of their own with full Unicode indexing (see
    RE_PipelineBuilder::unicodeIndexedStarts). */
const std::string UnicodeLookaheadPrefix = "LAuni_";

/*  Lookaheads of the UTF-8 indexed mode that need one position per character
    but are chains matched on the code units (see parseCodeUnitChain in
    regexp_engine.cpp) are named with this prefix, before the other passes, so
    that their definitions are planned as written (in Unicode classes). */
const std::string CodeUnitChainPrefix = "LAcu_";

/*  Lookbehinds of an RE matched by reversal that are matched forward, as
    externals of the backward pass (see RE_PipelineBuilder::reversedStarts),
    are named with this prefix. */
const std::string ForwardLookbehindPrefix = "LBfwd_";
}

