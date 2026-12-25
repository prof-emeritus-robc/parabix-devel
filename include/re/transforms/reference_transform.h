/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <re/transforms/re_transformer.h>
#include <re/transforms/name_intro.h>
#include <re/alphabet/alphabet.h>
#include <ucd/data/PropertyAliases.h>
#include <map>
#include <string>
namespace cc { class Alphabet; }

namespace re {

struct ReferenceInfo; class RE;

// Names the references to captures of fixed length at a fixed distance
// (<property>_dist_<distance>_<length>, defined by the reference).  mCompared
// has, by name, the texts compared: the length characters that end at a
// position with those that end distance before.
struct FixedReferenceTransformer : public NameIntroduction {
public:
    struct Compared {
        UCD::property_t property;
        unsigned distance;
        unsigned length;
    };
    std::map<std::string, Compared> mCompared;
    FixedReferenceTransformer(const ReferenceInfo & info, const cc::Alphabet & alpha = cc::Unicode) :
        NameIntroduction("FixedReferenceTransformer"), mRefInfo(info), mAlphabet(alpha) {}
    RE * transformReference(Reference * r) override;
private:
    const ReferenceInfo & mRefInfo;
    const cc::Alphabet & mAlphabet;
};

// The RE with the references that re::reverse cannot exchange with their
// captures restated by lookbehinds: a reference to a capture of length n at
// distance d as .{n}(?<=(.{n}).{d-n}\1), where . is any character.  The
// exchange is of a reference and a capture that every match has (neither in an
// alternative or a repetition): in (\w)\1*c, the reversed RE would have the
// capture in the optional part.  Property references are restated too.
RE * restateReferencesForReversal(RE * re);

}
