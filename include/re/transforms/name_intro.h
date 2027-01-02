/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <string>
#include <map>
#include <re/transforms/re_transformer.h>
#include <ucd/utf/utf_encoder.h>

namespace cc {class Alphabet;}

namespace re {
class RE; class Name; class Alt; class Seq; class Rep; class Assertion; class CC; class String;

class NameIntroduction : public RE_Transformer {
public:
    NameIntroduction(std::string xfrmName) : RE_Transformer(xfrmName) {}
    std::map<std::string, RE *> mNameMap;
protected:
    Name * createName(std::string, RE * defn);
    void showProcessing() override;
};

// Names the CCs of characters of more than one encoded length, and, with
// replacementChar, those of U+FFFD (which also match ill-formed input, see
// codegen::UTF8Errors).
class VariableLengthCCNamer final : public NameIntroduction {
public:
    VariableLengthCCNamer(unsigned UTF_bits = 8, bool replacementChar = false);
protected:
    RE * transformCC (CC * cc) override;
    RE * transformString (String * s) override;
private:
    UTF_Encoder mEncoder;
    const bool mReplacementChar;
};

class FixedSpanNamer final : public NameIntroduction {
public:
    FixedSpanNamer(const cc::Alphabet * a);
protected:
    RE * transform (RE * r) override;
    void processOneAlt(RE * r);
private:
    const cc::Alphabet * mAlphabet;
    std::string mLgthPrefix;
    std::map<int, std::vector<RE *>> mFixedLengthAlts;
    std::vector<RE *> mNewAlts;
};

class UniquePrefixNamer final : public NameIntroduction {
public:
    UniquePrefixNamer();
protected:
    RE * transform (RE * r) override;
};

class Repeated_CC_Seq_Namer final : public NameIntroduction {
public:
    Repeated_CC_Seq_Namer();
    std::map<std::string, std::pair<re::CC *, unsigned>> mInfoMap;
protected:
    RE * transform (RE * r) override;
private:
    std::string mPrefix;
    unsigned mGenSym;
    std::string genSym();
};

// Name the repeated string class of each unbounded repetition (s1|s2|...){lb,}
// (outside of assertions) whose strings are over the given code unit alphabet
// and satisfy isRepeatableStringClass, or are a single string satisfying
// isPrimitiveString:  the repetition becomes N* or N{1,}, or for lb > 1
// (s1|s2|...){lb} N*, for a name N whose definition is the string class.
// mStrings maps each name to the strings.
class StringClassRepNamer final : public NameIntroduction {
public:
    StringClassRepNamer(const cc::Alphabet * codeUnitAlphabet);
    std::map<std::string, std::vector<std::vector<CC *>>> mStrings;
protected:
    RE * transformRep (Rep * rep) override;
    RE * transformAssertion (Assertion * a) override;
private:
    const cc::Alphabet * mAlphabet;
};

// The name of the fixed-length unique prefix of an RE split by
// ParseUniquePrefix (as Seq[prefix name, suffix]), in its own namespace so
// that such a split may be recognized.
Name * makeUniquePrefixName(RE * prefix);
bool isUniquePrefixName(const Name * n);

RE * canonicalizeExternals(RE * r, const std::vector<std::string> & external_names);

}
