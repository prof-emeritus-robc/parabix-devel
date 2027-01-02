/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <cstdint>
#include <string>
#include <llvm/Support/Compiler.h>

namespace codegen { class OptionCategory; }

namespace re {

extern codegen::OptionCategory RE_Options;

extern bool IgnoreCaseFlag; // -i

enum RE_PrintFlags {
    ShowREs, ShowAllREs, ShowPlan
};
    
enum RE_AlgorithmFlags {
    DisableLog2BoundedRepetition, DisableIfHierarchy, DisableMatchStar, DisableCharacteristicStar
};
    
bool LLVM_READONLY PrintOptionIsSet(RE_PrintFlags flag);

// While an object of this class exists, PrintOptionIsSet is false on the
// thread that made it: RE passes run to check an RE, not to compile it,
// print nothing.
class QuietREPrinting {
public:
    QuietREPrinting();
    ~QuietREPrinting();
};
bool LLVM_READONLY AlgorithmOptionIsSet(RE_AlgorithmFlags flag);
bool LLVM_READONLY UnicodeLevel2IsSet();

extern int IfInsertionGap;

// The bound (the lower bound, or a finite upper bound) from which a bounded
// repetition with a characteristic subexpression C, an element of the main
// sequence of an RE matched for its ends, is bounded in the positions of the
// matches of C (filtered by them) with ordinary advances, rather than with
// advances indexed by them: --filtered-rep-threshold (0: never).
extern unsigned FilteredRepetitionThreshold;

// The largest fixed length N (in code units) of a repeated RE without a
// characteristic subexpression that is bounded in about log2 steps, separately
// for the positions of each residue modulo N, with advances by N:
// --max-fixed-repetition-length (0 or 1: never).  Greater lengths are bounded in
// about log2 steps by doubling.
extern unsigned MaxFixedRepetitionLength;

// The largest number of copies of an RE that bounded repetitions may be
// expanded to (--max-repetition-expansion; 0: no limit).  Those of a fixed
// length or with a characteristic subexpression are not expanded; nested
// expansions multiply.  An RE beyond it is refused, so that a short RE cannot
// take unbounded time and memory to compile (doc/pxre.md §8.3).
extern unsigned MaxRepetitionExpansion;

// The largest total size, in classes and strings, of the lookaheads and the copies
// of repetitions that atomic groups are restated with (--max-atomic-group-size; 0:
// no limit).  Each choice within a group may need a lookahead with a copy of the
// rest of the group.
extern unsigned MaxAtomicGroupSize;

// The most copies, in all, that bounded repetitions with choices within atomic
// groups are expanded to (--max-atomic-group-copies; 0: no limit).  Copies within
// copies are never made.
extern unsigned MaxAtomicGroupCopies;

// The largest nesting depth of repetitions (X*, X+ and those with an upper bound over
// 1, of classes too, but not X?) in an RE after the passes that simplify it
// (--max-star-height; 0: no limit).  A definition of a name has a depth of its own.
extern unsigned MaxStarHeight;

// The most steps in which bounded repetitions may be counted, ceil(log2 n) for a bound
// of n, where the steps of nested ones add up, as their bounds multiply
// (--max-log2-repetition-steps; 0: no limit).  The steps limit the distance of the
// advances, for which each kernel holds that length of the stream.
extern unsigned MaxLog2RepetitionSteps;

// The maximum length of a region (between barriers) reversed by the regular
// expression engine (see kernel::RegionReversal): --reverse-region-limit.
extern unsigned ReverseRegionLimit;

// The part of the text that is reversed for a lookahead matched by reversal:
// --reversal-filter.  None: all of it; Regions: the match regions (lines) in
// which the RE matches with its hard lookaheads relaxed (see
// re::relaxLookaheads); Windows (the default): the text from each position at
// which the lookahead may be tested, up to a character its body cannot match.
// (ReverseRegionLimit then applies to the regions of that part.)
enum class ReversalFilterMode {None, Regions, Windows};
extern ReversalFilterMode ReversalFilter;

// How the text is reversed for the lookaheads matched by reversal: --reversal.
// Region: each region in place, within ReverseRegionLimit; Whole: the whole
// text, in passes over it before the search, with no limit of length, where the
// client provides them (grep::GrepEngine; see ReversalStages), and otherwise as
// Region; Auto (the default): Region, and Whole for a text with a region too long
// for it, if the client can search the text again (icgrep), or else Whole; but
// Region alone if the memory for the text could be more than the limit (see
// ReversalStages::withinMemory).
enum class ReversalMethodMode {Auto, Region, Whole};
extern ReversalMethodMode ReversalMethod;

// The memory for each of the streams kept between these passes, in bytes:
// --whole-text-reversal-limit (0: half of the physical memory).
extern uint64_t WholeTextReversalLimit;

// Whether the regular expression engine matches over the codes of a
// multiplexed alphabet of the CCs of an RE, rather than the 21-bit Unicode
// basis, with full Unicode indexing (see RE_PipelineBuilder::ensurePrepared):
// --re-multiplex.  Off: never; Auto (the default): where the RE allows it (it does not need
// the codepoints, as references do) and its codes need at most
// MultiplexedStreamLimit streams; Force: wherever the RE allows it.
enum class MultiplexMode {Off, Auto, Force};
extern MultiplexMode Multiplexing;
// --multiplexed-stream-limit (default 8).
extern unsigned MultiplexedStreamLimit;

// How REs in grapheme mode, (?g), are matched: --grapheme-indexing.  Off (the
// default): over characters, the RE rewritten with grapheme cluster boundaries
// (re::resolveGraphemeMode); Index: over the characters, with an index of the grapheme
// clusters, or else as Cluster; Cluster: over grapheme clusters, each at one position,
// where the client and the RE allow it (see RE_ModeOptions::clusterIndexing).
enum class GraphemeIndexingMode {Off, Index, Cluster};
extern GraphemeIndexingMode GraphemeIndexing;

// The machine by whose costs the regular expression engine chooses the mode of an RE
// (see kernel::RE_ModeOptions::modeByCost): --re-mode-costs.  Host (the default): the
// one of these that the host, as changed by --cpu-features and --BlockSize, is like;
// None: the first mode that can match the RE, whatever it costs.
enum class ModeCostsOf {Host, AVX512, AVX2, SSE2, ARM, None};
extern ModeCostsOf ModeCosts;

// How the search and replace of the regular expression engine assembles the
// references of a replacement (see RE_PipelineBuilder::replaceMatches,
// doc/re-modes.md §6): --capture-replace.  Auto (the default): in place, by
// rotation, else by sorting each match; Sort: by sorting each match wherever
// it applies; Rearrange: by rearranging the captures of each match as the
// regions of a record (kernel::RegionRearrangementKernel) wherever that
// applies.
// (Where the strategy chosen does not apply, as Auto.)
enum class CaptureReplaceMode {Auto, Sort, Rearrange};
extern CaptureReplaceMode CaptureReplace;

std::string AnnotateWithREflags(std::string name);

}
