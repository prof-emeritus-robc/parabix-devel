/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/unicode/regex_passes.h>

#include <llvm/Support/raw_ostream.h>
#include <re/adt/adt.h>
#include <re/analysis/validation.h>
#include <re/transforms/name_lookaheads.h>
#include <re/analysis/re_analysis.h>
#include <re/analysis/re_inspector.h>
#include <re/transforms/re_minimizer.h>
#include <re/transforms/re_simplifier.h>
#include <re/transforms/re_star_normal.h>
#include <re/transforms/resolve_diffs.h>
#include <re/transforms/re_transformer.h>
#include <re/transforms/remove_nullable.h>
#include <re/transforms/resolve_ranges.h>
#include <re/transforms/resolve_atomic.h>
#include <re/transforms/resolve_possessive.h>
#include <re/transforms/capture_removal.h>
#include <re/transforms/inline_grammar_rules.h>
#include <re/transforms/assertion_transformations.h>
#include <re/unicode/cluster_lowering.h>
#include <re/unicode/boundaries.h>
#include <re/unicode/casing.h>
#include <re/unicode/decomposition.h>
#include <re/unicode/equivalence.h>
#include <re/unicode/re_name_resolve.h>
#include <re/unicode/resolve_properties.h>
#include <re/toolchain/toolchain.h>
#include <toolchain/toolchain.h>
#include <re/printer/re_printer.h>
#include <algorithm>
#include <functional>
#include <vector>

using namespace llvm;
using namespace re;

namespace re {

// Without -U2, each (?K) group is resolved alone: its body matches every
// string compatibility-equivalent (NFKD) to what it names, and the rest of the
// RE is unchanged.  (With -U2 the whole RE is resolved, and the passes switch
// to compatibility equivalence within these groups.)
class CompatibilityGroupResolver final : public RE_Transformer {
public:
    CompatibilityGroupResolver() : RE_Transformer("CompatibilityGroupResolver") {}
    RE * transformGroup(Group * g) override {
        if (g->getMode() != Group::Mode::CompatibilityMode) {
            return RE_Transformer::transformGroup(g);
        }
        if (g->getSense() == Group::Sense::Off) {
            return transform(g->getRE());
        }
        RE * r = UCD::toNFD(g->getRE(), UCD::DecompositionOptions::NFKD);
        r = UCD::addClusterMatches(r, UCD::Compatible);
        return UCD::addEquivalentCodepoints(r, UCD::Compatible);
    }
};

const char * goalName(RE_Goal goal) {
    switch (goal) {
        case RE_Goal::MatchEnds: return "MatchEnds";
        case RE_Goal::MatchSpans: return "MatchSpans";
        case RE_Goal::MatchStarts: return "MatchStarts";
        case RE_Goal::SearchReplace: return "SearchReplace";
    }
    return "?";
}

namespace {

// A pass, applied for the goals of a mask of goals (see goalBit).
struct RE_Pass {
    const char * name;
    unsigned goals;
    std::function<RE * (RE *)> apply;
};

constexpr unsigned goalBit(RE_Goal goal) {
    return 1u << static_cast<unsigned>(goal);
}

constexpr unsigned AllGoals = goalBit(RE_Goal::MatchEnds) | goalBit(RE_Goal::MatchSpans) |
                              goalBit(RE_Goal::MatchStarts) | goalBit(RE_Goal::SearchReplace);

// The captures of a search pattern referenced by its replacement must be kept,
// and passes that may restructure captures are not yet applied to it.
constexpr unsigned AllButSearchReplace = AllGoals & ~goalBit(RE_Goal::SearchReplace);

RE * applyPasses(RE * r, RE_Goal goal, const std::vector<RE_Pass> & passes) {
    for (const RE_Pass & p : passes) {
        if (p.goals & goalBit(goal)) {
            r = p.apply(r);
        } else if ((goal != RE_Goal::MatchEnds) && (PrintOptionIsSet(ShowAllREs) || PrintOptionIsSet(ShowREs))) {
            // (The output for the default goal is that of the passes applied.)
            errs() << p.name << ": skipped for goal " << goalName(goal) << '\n';
        }
    }
    return r;
}

}

ClusterRE resolveModesToClusters(RE * r, GrepLinesFunctionType grep, RE_Goal goal, RE * replacement) {
    ClusterRE result;
    std::string & failure = result.failure;
    if (UnicodeLevel2IsSet()) {
        failure = "Unicode level 2 equivalents";
        return result;
    }
    //  The passes of resolveModesAndExternalSymbols, with grapheme mode resolved in two
    //  steps, before and after the classes of the RE are.  (Properties are not inlined:
    //  a boundary is one of the code points, and not of the clusters.)
    const std::vector<RE_Pass> passes = {
        {"inlineGrammarRules", AllGoals, [](RE * r) {return inlineGrammarRules(r);}},
        {"resolveEscapeNames", AllGoals, [](RE * r) {return resolveEscapeNames(r);}},
        {"markClusterLiterals", AllGoals, [&failure](RE * r) {return markClusterLiterals(r, failure);}},
        {"linkAndResolve", AllGoals, [grep](RE * r) {return UCD::linkAndResolve(r, grep);}},
        {"removeUnneededCaptures", AllButSearchReplace, [](RE * r) {return removeUnneededCaptures(r);}},
        {"removeUnreplacedCaptures", goalBit(RE_Goal::SearchReplace), [replacement](RE * r) {
            return replacement ? removeUnneededCaptures(r, {r, replacement}) : r;}},
        {"resolveRanges", AllGoals, [](RE * r) {return resolveRanges(r);}},
        {"resolveCaseInsensitiveMode", AllGoals, [](RE * r) {return resolveCaseInsensitiveMode(r);}},
        {"lowerToClusters", AllGoals, [&result](RE * r) {return lowerToClusters(r, result.alphabet, result.failure);}},
        {"resolveAtomicGroups", AllGoals, [](RE * r) {return resolveAtomicGroups(r);}},
        {"resolvePossessiveQuantifiers", AllGoals, [](RE * r) {return resolvePossessiveQuantifiers(r);}},
    };
    for (const RE_Pass & p : passes) {
        if (p.goals & goalBit(goal)) r = p.apply(r);
        if (!failure.empty()) return result;
    }
    result.re = regular_expression_passes(r, &cc::Unicode, goal);
    return result;
}

RE * resolveModesAndExternalSymbols(RE * r, GrepLinesFunctionType grep, RE_Goal goal, RE * replacement) {
    if (PrintOptionIsSet(ShowAllREs) || PrintOptionIsSet(ShowREs)) {
        errs() << "Parser:\n" << Printer_RE::PrintRE(r) << '\n';
        if (goal != RE_Goal::MatchEnds) {
            errs() << "Goal: " << goalName(goal) << '\n';
        }
    }
    const std::vector<RE_Pass> passes = {
        {"inlineGrammarRules", AllGoals, [](RE * r) {return inlineGrammarRules(r);}},
        {"resolveEscapeNames", AllGoals, [](RE * r) {return resolveEscapeNames(r);}},
        {"resolveGraphemeMode", AllGoals, [](RE * r) {
            return resolveGraphemeMode(r, false /* not in grapheme mode at top level*/);}},
        {"linkAndResolve", AllGoals, [grep](RE * r) {return UCD::linkAndResolve(r, grep);}},
        {"removeUnneededCaptures", AllButSearchReplace, [](RE * r) {return removeUnneededCaptures(r);}},
        //  The captures referenced by the search pattern itself or by the replacement.
        {"removeUnreplacedCaptures", goalBit(RE_Goal::SearchReplace), [replacement](RE * r) {
            return replacement ? removeUnneededCaptures(r, {r, replacement}) : r;}},
        {"inlineSimpleProperties", AllGoals, [](RE * r) {return UCD::inlineSimpleProperties(r);}},
        {"validateNamesDefined", AllGoals, [](RE * r) {validateNamesDefined(r); return r;}},
        {"resolveRanges", AllGoals, [](RE * r) {return resolveRanges(r);}},
        {"UnicodeLevel2", AllGoals, [](RE * r) {
            if (UnicodeLevel2IsSet() && validateAlphabet(&cc::Unicode, r)) {
                r = UCD::toNFD(r);
                r = UCD::addClusterMatches(r);
                r = UCD::addEquivalentCodepoints(r);
            } else if (validateAlphabet(&cc::Unicode, r)) {
                r = CompatibilityGroupResolver().transformRE(r);
            }
            return r;}},
        {"resolveCaseInsensitiveMode", AllGoals, [](RE * r) {return resolveCaseInsensitiveMode(r);}},
        //  Atomic groups are resolved to lookaheads and possessive repetitions,
        //  once modes that change what is matched are resolved.
        {"resolveAtomicGroups", AllGoals, [](RE * r) {return resolveAtomicGroups(r);}},
        //  Possessive repetitions are resolved once the character classes are final
        //  (ranges and case-insensitive classes resolved), so that classes following
        //  them can be compared with those repeated.
        {"resolvePossessiveQuantifiers", AllGoals, [](RE * r) {return resolvePossessiveQuantifiers(r);}},
    };
    return applyPasses(r, goal, passes);
}

//  Whether re has an alternation of many strings (Seqs of CCs), such as the
//  class of a property of strings (\p{RGI_Emoji}).  Compiled separately, its
//  strings give a Pablo program whose optimization takes time growing faster
//  than their number (8 s for the 675 of RGI_Emoji_Modifier_Sequence); with
//  their common prefixes and suffixes factored by the minimizer, under a
//  second for the 3,972 of RGI_Emoji (doc/re-modes.md §9).
struct LargeStringAltFinder final : public RE_Inspector {
    static constexpr unsigned Threshold = 32;
    bool found = false;
    LargeStringAltFinder() : RE_Inspector(NameProcessingMode::ProcessDefinition) {}
    void inspectAlt(Alt * alt) override {
        unsigned strings = 0;
        for (RE * e : *alt) {
            if (const Seq * seq = dyn_cast<Seq>(e)) {
                if ((seq->size() > 1) && std::all_of(seq->begin(), seq->end(), [](const RE * x) {return isa<CC>(x);})) {
                    strings++;
                }
            }
        }
        if (strings >= Threshold) found = true;
        RE_Inspector::inspectAlt(alt);
    }
};

static bool hasLargeStringAlt(RE * re) {
    LargeStringAltFinder f;
    f.inspectRE(re);
    return f.found;
}

RE * regular_expression_passes(RE * re, const cc::Alphabet * lengthAlpha, RE_Goal goal) {
    //Optimization passes to simplify the AST.
    const std::vector<RE_Pass> passes = {
        {"standardizeAssertions", AllGoals, [lengthAlpha](RE * r) {return standardizeAssertions(r, lengthAlpha);}},
        //  (Repetitions with captures or references within them are not changed.)
        {"convertToStarNormalForm", AllGoals, [](RE * r) {return convertToStarNormalForm(r);}},
        {"minimizeRE", AllButSearchReplace, [](RE * r) {
            if ((codegen::OptLevel > CodeGenOptLevel::Less) || hasLargeStringAlt(r)) {
                r = minimizeRE(r);
                //  Factoring may expose repetitions to combine.
                RE * const normal = convertToStarNormalForm(r);
                return (normal == r) ? r : minimizeRE(normal);
            }
            return simplifyRE(r);}},
        {"resolveDiffs", AllGoals, [](RE * r) {return resolveDiffs(r);}},
        //  The starts of the matches are unchanged by matching a trailing lookahead
        //  as part of its alternative, and by removing a nullable suffix (ab* → a).
        {"foldTrailingLookaheads", goalBit(RE_Goal::MatchStarts), [lengthAlpha](RE * r) {
            return foldTrailingLookaheads(r, lengthAlpha);}},
        {"removeNullableSuffix", goalBit(RE_Goal::MatchStarts), [](RE * r) {return removeNullableSuffix(r);}},
    };
    return applyPasses(re, goal, passes);
}

} // namespace re
