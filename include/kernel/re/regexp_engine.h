/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/streamutils/position_map.h>
#include <kernel/core/streamset.h>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>
#include <re/transforms/name_intro.h>
#include <re/transforms/reference_transform.h>
#include <re/adt/adt.h>
#include <re/unicode/regex_passes.h>
#include <pablo/pablo.h>
namespace kernel { class StreamSet; }
namespace re { struct LookaheadSegment; struct CaptureWalk; }
struct ChainForm;
struct MatchStartsAlternative;
struct EndsPlan;
struct LookaheadPlan;
struct CodeUnitChainStep;
struct SpanPlan;
namespace cc { class Alphabet; class MultiplexedAlphabet; class ClusterAlphabet; }
namespace kernel { class PipelineBuilder; class StashBuffer; struct ReversalResults; }
class BaseDriver;

using Alphabets = std::vector<std::pair<const cc::Alphabet *, kernel::StreamSet *>>;

// A StringClassRep external is the repeated string class of an unbounded
// repetition (see re::StringClassRepNamer); its stream set holds the Fill,
// Starts and Ends streams of the string class (see StringClassSpans), or only
// the Ends of a single string whose occurrences may overlap: then lgthRange is
// its length, and offset the length of its first character, in code units.
enum ExternalStreamKind {ZeroWidth, FixedLength, StartIndexed, EndIndexed, StringClassRep};

struct ExternalStream {
    ExternalStreamKind kind;
    unsigned offset;
    std::pair<int, int> lgthRange;
    kernel::StreamSet * extStream;
    // For a StartIndexed (lookahead) external: the stream marks where the
    // positive lookahead holds, and the consuming kernel negates it.
    bool negated = false;
};

enum class RE_CombiningType {None, Exclude, Include};

using ExternalNameMap = std::map<std::string, ExternalStream>;

//
// The simplified caller-facing description of the regex engine's input: a
// source stream, the alphabet it's expressed in, and the match regions
// within it (matchStarts/matchFollows are optional -- nullptr if the RE
// isn't anchored to any region). This one bundle is the entire "context"
// a client (grep_engine, json_support, grepcsv) hands to the engine.
//
//   - encoding == &cc::UTF8: source is UTF-8 code units, as either a raw
//     1-element byte stream or an already-transposed 8-element basis. The
//     engine decides for itself whether/how far to go (byte mode /
//     UTF8-indexed / full Unicode) and builds whatever derived streams that
//     requires, recalculating matchStarts/matchFollows into the new index
//     space if it ends up switching to full Unicode indexing.
//   - encoding == &cc::Unicode: source is already a 21-element Unicode
//     basis; the engine uses it, and matchStarts/matchFollows, as-is, no
//     analysis performed.
//   - encoding a cc::MultiplexedAlphabet of Unicode: source is the basis of
//     its codes, one position per character, used as for &cc::Unicode.  The
//     CCs of the RE (as prepared, and of the passes of its pipelines) must
//     be unions of its exclusive sets; REs that need the codepoints
//     themselves (references, properties compiled as kernels, the text of
//     a replacement) are a fatal error.
struct RE_context {
    const cc::Alphabet * encoding;
    kernel::StreamSet * source;
    kernel::StreamSet * matchStarts = nullptr;
    kernel::StreamSet * matchFollows = nullptr;
    //  Externals of the client, by name (a name of the RE with that full name
    //  is compiled as the external, rather than by its definition), as streams
    //  of the positions of the source; for a source of Unicode (or of the codes
    //  of a multiplexed alphabet of it) only.
    std::vector<std::pair<std::string, ExternalStream>> externals = {};
    //  The positions the text of a match may cover (for a source of Unicode,
    //  or of UTF-8 in byte mode or with full Unicode indexing, see
    //  RE_ModeOptions::forceUnicodeIndexing, where the bit of a character is
    //  the same at each of its code units): the characters a pattern matches, other
    //  than those of its positive lookarounds (its contexts, which match the
    //  whole source), must be at positions of textMask, as if the source were
    //  divided into the runs of textMask, with the rest of the source as their
    //  context (e.g. a filter of a transform).  The characters of negative
    //  lookarounds are restricted as well (they are matches that must not be
    //  there, e.g. X+(?!X)).  The analyses of the pattern (the preconditions,
    //  and the strategies for the starts of matches and the walks of captures)
    //  are those of the pattern as given: a match restricted to the runs is a
    //  match of the pattern in the text of the runs.  See textMaskFailures for
    //  what this does not support.
    kernel::StreamSet * textMask = nullptr;
    //  The match follows have one position more than the source (made by a
    //  binding of rate Add1, as with UnterminatedLineAtEOF::Add1): a region
    //  that reaches the end of the text is followed by the position after it
    //  (e.g. the regions of xlit --lines, whose last line may have no line
    //  feed).  For a source of bit streams, the text is then extended by that
    //  position, with the starts, the externals and the text mask, as the
    //  engine extends a text without match regions (see RE_PipelineBuilder::
    //  mTextExtended): otherwise the kernels made over the text (the index of
    //  UTF-8 characters, the runs of a repetition, ...) do not reach it.
    bool followsPastText = false;
    //  Whether the match regions are separate parts of the text (the selected
    //  fields of grepcsv), rather than each beginning after the follow of the
    //  one before it (lines): their starts are then kept with a source of UTF-8
    //  decoded, rather than made from the follows.
    bool separateRegions = false;
};

// The default of RE_ModeOptions::wellFormedInput: set by a client that makes all
// of its input well-formed UTF-8 before matching (xlit, which repairs its input as
// --input-errors says before any transform).
extern bool RE_WellFormedInputByDefault;

// A mode given for an RE (--re-mode), for tests and measurements, instead of
// the one that the engine chooses (Auto).
enum class RE_ForcedMode {Auto, Byte, UTF8Indexed, UnicodeIndexed};

struct RE_ModeOptions {
    // Set by a caller for its own reasons (grep's Unicode record-break mode,
    // or -- until match-span support lands -- its coloring requirement)
    // without the engine needing to know why.
    bool forceUnicodeIndexing = false;
    bool unicodeIndexingOverride = false; // debug: always use full Unicode indexing
    bool unicodeBasisOverride = false;    // debug: disable the UTF8-indexed optimization
    // The mode given for the RE itself, not for the pipelines that the engine makes
    // for a part of it. It overrides the choice of the engine and
    // unicodeIndexingOverride, not forceUnicodeIndexing. Where the mode would give
    // wrong matches or cannot match the RE, its preconditions fail
    // (checkPreconditions). Byte mode does not find the ill-formed input that a
    // class with U+FFFD, such as `.`, matches.
    RE_ForcedMode forcedMode = RE_ForcedMode::Auto;
    unsigned byteCClimit = 6;
    // What the RE is prepared for (see re::RE_Goal), which selects its passes.
    re::RE_Goal goal = re::RE_Goal::MatchEnds;
    // Whether the engine may match backward, by reversing the regions of the
    // text, where no forward strategy applies: the starts of matches (the
    // MatchStarts goal) and lookaheads (see RE_PipelineBuilder::
    // reversedStarts).  A client whose regions may exceed the region limit
    // (re::ReverseRegionLimit, a runtime error) turns it off.
    bool reversal = true;
    // For the MatchSpans goal: whether spans may be partial where no span
    // algorithm applies to an alternative of the RE (see checkPreconditions):
    // the spans of the shortest matches ending at each end, which cover a
    // part of a longer match (e.g. enough for coloring).  Without it, such an
    // RE fails the preconditions of the goal.
    bool partialSpans = false;
    // Whether the client computes the spans of the matches of an RE prepared
    // for another goal (grep's -o and colouring, of the lines of MatchEnds):
    // the mode is then chosen for the spans as well (see determineMode).
    // (Implied by partialSpans.)
    bool spansComputed = false;
    // Whether the mode is the one of the least estimated cost that can match the RE
    // (see estimateModes), for the MatchEnds goal with no spans computed, rather than
    // the first that can: byte mode, or else the UTF-8 indexed mode.  Not with
    // unicodeIndexingOverride or unicodeBasisOverride.
    bool modeByCost = false;
    // Whether the text matched is well-formed UTF-8 (its ill-formed input already
    // replaced, dropped or cut off by the client): codegen::UTF8Errors is then
    // ignored (no full Unicode indexing for dropped input, no U+FFFD for the
    // maximal ill-formed subparts).
    bool wellFormedInput = RE_WellFormedInputByDefault;
    // Set by prepareRE: whether the RE had atomic groups, whose choices are restated
    // with more repetitions and lookaheads.  Full Unicode indexing is then used
    // where a repetition, expanded on UTF-8 code units, is counted in log2 steps there.
    bool atomicGroups = false;
    // Whether the client takes the results of an RE in grapheme mode, (?g), at the positions of
    // grapheme clusters (see PreparedRE::clusters), or those of characters with an index of the
    // clusters, for a source without a text mask.  Full Unicode indexing is then used, where
    // re::GraphemeIndexing says so and the RE allows it.  (A search and replace has the latter only.)
    bool clusterIndexing = false;
    // With clusterIndexing, whether the source is of code points: the clusters are then indexed over
    // them (&cc::ClusterUnits), if at all.
    bool clusterUnitsOnly = false;
    // Whether the RE is a part of one over grapheme clusters as prepared: its modes and properties
    // are resolved (a boundary property left in it is one of the characters, and has no form
    // in classes of clusters).
    bool ofClusters = false;
    // A transformation of the RE by the client, applied by prepareRE once its modes and properties are
    // resolved.  The alphabet is that of its characters: &cc::Unicode, or a cc::ClusterAlphabet
    // for the form over grapheme clusters (whose boundary properties are of the characters).
    std::function<re::RE *(re::RE *, const cc::Alphabet *)> transformResolved = nullptr;
};

struct RE_Mode {
    const cc::Alphabet * lengthAlphabet;  // &cc::UTF8 or &cc::Unicode
    const cc::Alphabet * indexAlphabet;   // &cc::UTF8, &cc::Unicode or (see PreparedRE::clusters) &cc::ClusterUnits
};

//
// The first step of the regular expression engine: the RE as parsed is
// prepared (modes and external symbols resolved -- escapes, properties,
// including property values given by regular expressions, case folding,
// grapheme mode -- and the RE passes), and the mode for compiling it is
// determined (see RE_Mode), given the client's options.  Clients that need
// to know about the prepared RE before building a pipeline (for example, its
// length range) prepare it with prepareRE and pass the result to the
// pipeline methods; otherwise the pipeline methods prepare it themselves.
//
struct PreparedRE {
    re::RE * re = nullptr;
    RE_Mode mode{nullptr, nullptr};
    RE_ModeOptions options;
    // If set, re is an RE over grapheme clusters, whose CCs are of this alphabet (see
    // re::resolveModesToClusters), and lengths are numbers of clusters.  The mode is full Unicode
    // indexing with one position for each cluster, or (index alphabet &cc::ClusterUnits) with one
    // for each character and an index of the clusters, as the UTF-8 indexed mode has one of the
    // characters: starts are then at the first characters of clusters, ends at the last.
    const cc::ClusterAlphabet * clusters = nullptr;
    // With RE_ModeOptions::clusterIndexing, why an RE in grapheme mode is not (else empty).
    std::string notClusters = {};
    // Likewise, why the clusters are not indexed over the characters (GraphemeIndexingMode::Index).
    std::string notClusterUnits = {};
    // For -ShowPlan: each mode not used, and why (see otherModes).
    std::vector<std::string> otherModes;
    // The range of match lengths, in the mode's length alphabet.
    std::pair<int, int> lengthRange() const;
    // Must every match end at the end anchor $?
    bool endAnchored() const;
    // The offset of the match positions after the last matched character
    // (see re::grepOffset).  sourceEncoding: that of the source given to the engine
    // (see RE_context), as for checkPreconditions: with &cc::Unicode, the RE is
    // compiled over code points whatever its mode.
    unsigned grepOffset(const cc::Alphabet * sourceEncoding = &cc::UTF8) const;
};

PreparedRE prepareRE(re::RE * re, const RE_ModeOptions & opts = RE_ModeOptions{});

//
// The preconditions of the engine for a prepared RE: whether its mode and goal
// can be implemented with the engine's current capabilities.  Each failure
// names the construct (a subexpression of the RE as transformed for its mode)
// that cannot be implemented, and why.  Clients may check the preconditions
// to choose another implementation or report an error of their own; the
// pipeline methods check them for the RE they compile and report any failure
// as a fatal error.
//   sourceEncoding: the encoding of the source given to the engine (see
//   RE_context): with &cc::Unicode, the RE is compiled over Unicode code units
//   whatever its mode.
//
// The preconditions checked so far are those of the lookaheads (named as
// externals: fixed length, a fixed-length unique prefix or a lookahead chain,
// which requires Unicode code units) and of the back references (to captures
// of fixed length at fixed distances, of enumerated or codepoint properties).
// For the MatchStarts goal, each alternative must have a strategy for the
// starts of its matches (see matchStartsPipeline).  A search and replace has
// further preconditions (see checkPreconditions for PreparedSearchReplace).
//
struct PreconditionFailure {
    re::RE_Goal goal;
    re::RE * construct;
    std::string reason;
};

std::vector<PreconditionFailure> checkPreconditions(const PreparedRE & prepared,
                                                    const cc::Alphabet * sourceEncoding = &cc::UTF8);

// The modes other than that of a prepared RE, on a source of UTF-8: each with why
// it was not chosen, and whether it could be given (RE_ModeOptions::forcedMode) or
// why not.
std::vector<std::string> otherModes(const PreparedRE & prepared);

//
// The plan of the engine for a prepared RE on a source of an encoding: how its
// pipeline methods compile the RE for its goal, without building a pipeline,
// for clients that need to know before they build one (e.g. xlit choosing
// between implementations, or reporting how a pattern is matched).
//   - lengthAlphabet, codeUnitAlphabet: the alphabets as compiled (byte mode:
//     UTF-8/UTF-8; UTF-8 indexed: Unicode lengths over UTF-8 code units;
//     Unicode indexed: Unicode/Unicode, see RE_Mode);
//   - compiled: the RE after the mode passes, as compiled;
//   - matchOffset: the marks of matchSearchPipeline are this many positions
//     after the last position of each match (e.g. for a trailing lookahead
//     not looked ahead by name): positions of code units in byte mode; of
//     characters in the UTF-8 indexed mode (the marks at their last code
//     units); or, with Unicode indexing of a UTF-8 source (codeUnitAlphabet
//     Unicode), of characters, which RE_PipelineBuilder::getU8Index maps to
//     their last code units;
//   - startsByReversal: the starts of the matches found by reversal (the
//     MatchStarts goal);
//   - failures: the preconditions that do not hold (see checkPreconditions;
//     for the MatchSpans goal, the alternatives with no span algorithm,
//     unless RE_ModeOptions::partialSpans).
//
//
// A decision of the plan of the engine (see RE_Plan::decisions, and -ShowPlan,
// which prints the plans of the pipelines built): what is decided (subject:
// "ends", "starts", "spans", "repetition", ...), for which construct, the
// strategy chosen ("" if none applies; note adds what it is applied to, or
// why its result is partial), the strategies tried before it or instead of
// it, each with why it does not apply (rejected), and the decisions within
// it (parts).  The pipeline methods carry out the plan as made: the reports
// of the preconditions (see checkPreconditions) are those of its decisions.
//
struct RE_Decision {
    std::string subject;
    re::RE * construct = nullptr;
    std::string strategy;
    std::string note;
    std::vector<std::string> rejected;
    std::vector<RE_Decision> parts;
};

// The decisions, one per line, indented by their depth.
std::string decisionReport(const std::vector<RE_Decision> & decisions, unsigned depth = 0);

struct RE_Plan {
    const cc::Alphabet * lengthAlphabet = nullptr;
    const cc::Alphabet * codeUnitAlphabet = nullptr;
    re::RE * compiled = nullptr;
    unsigned matchOffset = 0;
    bool startsByReversal = false;
    std::vector<PreconditionFailure> failures;
    // The decisions for the goal (see RE_Decision): the mode, then the ends,
    // starts or spans of the matches, the repetitions as compiled within them.
    std::vector<RE_Decision> decisions;
    bool feasible() const {return failures.empty();}
    // Whether the positions are those of grapheme clusters (see PreparedRE::clusters).
    bool clusters = false;
    // "byte", "UTF-8 indexed", "Unicode indexed" or "grapheme cluster indexed".
    std::string modeName() const;
};

RE_Plan planRE(const PreparedRE & prepared, const cc::Alphabet * sourceEncoding = &cc::UTF8);

// A report of the failures, one per line.
std::string preconditionReport(const std::vector<PreconditionFailure> & failures);

//
// A search and replace: the search pattern prepared with the SearchReplace
// goal (keeping the captures referenced by the replacement), and the
// replacement (see re::parseReplacement), whose references refer to the
// captures of the search pattern as parsed.
//
struct PreparedSearchReplace {
    PreparedRE search;
    re::RE * replacement = nullptr;
};

PreparedSearchReplace prepareSearchReplace(re::RE * search, re::RE * replacement,
                                           const RE_ModeOptions & opts = RE_ModeOptions{});

// How a search and replace assembles the references to captures of its
// replacement (re::CaptureReplace applied): "in place", "rotation", "sorting",
// "rearrangement", or "" (no references, or a replacement the engine does not
// assemble).  For a client's plans (xlit --plan).
std::string referencesStrategy(const PreparedSearchReplace & sr);

// The preconditions of a search and replace: those of the search pattern
// (each alternative must have a strategy for the starts of its matches, see
// matchStartsPipeline); the search pattern must not match the empty string,
// and no match may end within another (re::matchEndsUnique), so that the
// matches replaced are the same whatever the matching conventions; every
// reference of the replacement must be to a capture of the search pattern,
// and a capture that does not match one string only (which is folded into
// the literal text) must have unique boundaries found by a re::CaptureWalk,
// each capture referred to once and not within another, and the references
// in the order of the captures in the search pattern, but for captures of
// fixed lengths moved back: each referred to just before a capture kept in
// place that precedes it, and rotated back to it in each match (see
// ReferencePlan in regexp_engine.cpp).
// What a search and replace with a text mask (see RE_context) does not
// support, beyond its preconditions: starts of matches found by reversal or by
// a lookahead chain with a string class, and negative lookaheads of variable
// length (whose starts are found by kernels other than the RE compiler's).
// On a source of UTF-8, the search must be in byte mode (the text mask
// applies to the code units of whole characters) or have full Unicode
// indexing (RE_ModeOptions::forceUnicodeIndexing); not the UTF-8 indexed mode.
std::vector<PreconditionFailure> textMaskFailures(const PreparedSearchReplace & sr);
// (The same for the other goals: matches, spans and starts.  Preparing an RE for
// the starts of its matches folds a trailing lookahead of variable length into
// the text (foldTrailingLookaheads), which the mask would then restrict: the
// client must not use a text mask for such an RE.)
std::vector<PreconditionFailure> textMaskFailures(const PreparedRE & search);

std::vector<PreconditionFailure> checkPreconditions(const PreparedSearchReplace & sr,
                                                    const cc::Alphabet * sourceEncoding = &cc::UTF8);

// The numbers (from 0) of the lines of a buffer that contain a match to an
// RE (as parsed).  This resolves property values given by regular
// expressions, as a search over the lines of the property value names.
std::vector<uint64_t> matchingLineNumbers(re::RE * pattern, const char * buffer, size_t bufSize);

class RE_CompilerContext {
    friend class RE_Kernel;
    friend class RE_PipelineBuilder;
public:
    RE_CompilerContext();

    void setCodeUnitContext(const cc::Alphabet * a, kernel::StreamSet * s);

    // The code units are characters of the source alphabet of mpx (whose
    // lengths they are), represented by the basis of its codes: the CCs of
    // the source alphabet are translated to codes where kernels are made.
    void setMultiplexedCodeUnitContext(const cc::MultiplexedAlphabet * mpx, kernel::StreamSet * basis);

    void setMatchRegions(kernel::StreamSet * starts, kernel::StreamSet * follows);

    void setIndexingContext(const cc::Alphabet * a, kernel::StreamSet * s);

    void addAlphabet(const cc::Alphabet * a, kernel::StreamSet * basis);

    void addExternal(std::string extName, ExternalStream s);
    
    void setCombiningStream(kernel::StreamSet * combiningStream, RE_CombiningType k);

    // The positions the text of a match may cover (see RE_context::textMask).
    void setTextMask(kernel::StreamSet * textMask) {mTextMask = textMask;}

private:
    const cc::Alphabet * mCodeUnitAlphabet;
    kernel::StreamSet * mCodeUnitStream;
    // If set, mCodeUnitStream is the basis of its codes, and mCodeUnitAlphabet
    // its source alphabet (see setMultiplexedCodeUnitContext).
    const cc::MultiplexedAlphabet * mMultiplexed;
    kernel::StreamSet * mMatchStarts;
    kernel::StreamSet * mMatchFollows;
    const cc::Alphabet * mLengthAlphabet;
    kernel::StreamSet * mIndexStream;
    RE_CombiningType mCombiningType;
    kernel::StreamSet * mCombiningStream;
    Alphabets mAlphabets;
    ExternalNameMap mExternals;
    std::vector<std::string> mSpanNames;
    kernel::StreamSet * mTextMask = nullptr;
};

class RE_Kernel : public pablo::PabloKernel {
public:
    RE_Kernel(LLVMTypeSystemInterface & ts,
              RE_CompilerContext & ctxt, re::RE * re, kernel::StreamSet * results);
    void generatePabloMethod() override;

    std::string makeSignature(RE_CompilerContext & ctxt, re::RE * r);
    kernel::Bindings makeInputBindings(RE_CompilerContext & ctxt, re::RE * r);
    kernel::Bindings makeOutputBindings(RE_CompilerContext & ctxt, re::RE * r, kernel::StreamSet * results);
    static bool needsTextInput(RE_CompilerContext & ctxt, re::RE * r);

private:
    // The RE as compiled: with a multiplexed context, its CCs translated to codes.
    struct Multiplexed { re::RE * re; };
    RE_Kernel(LLVMTypeSystemInterface & ts, RE_CompilerContext & ctxt, Multiplexed re, kernel::StreamSet * results);
    RE_CompilerContext mContext;
    re::RE * mRE;
};

//
// The bounding of a repetition R{lb,ub} (lb >= 1, ub possibly unbounded) with
// a characteristic subexpression C, R = E1 C E2, in the positions of the
// matches of C (see EndsPlan in regexp_engine.cpp): with the streams
// filtered by the matches of C, one position per occurrence of C,
//   - start marks the occurrences of C ending P E1 C, for the RE P before
//     the repetition (the first iteration, but for E2);
//   - step marks the occurrences of C ending C E2 E1 C, joined to the
//     occurrence before by an iteration.
// The result marks the occurrences of C that end P R{lb-1,ub-1} E1 C:
// those lb-1 steps after a start, the steps between all marked, and at most
// ub-1 steps.  Ordinary advances count the occurrences.
//
class FilteredRepetitionKernel : public pablo::PabloKernel {
public:
    FilteredRepetitionKernel(LLVMTypeSystemInterface & ts, int lb, int ub,
                             kernel::StreamSet * start, kernel::StreamSet * step, kernel::StreamSet * result);
protected:
    void generatePabloMethod() override;
private:
    const int mLB;
    const int mUB;
};

//
// The positions within k positions after a marked one (k >= 0): reach marks
// p if some position of marks lies in [p - k, p].  (In the positions of the
// occurrences of a characteristic subexpression, see FilteredRepetitionKernel.)
//
class FilteredReachKernel : public pablo::PabloKernel {
public:
    FilteredReachKernel(LLVMTypeSystemInterface & ts, unsigned k, kernel::StreamSet * marks, kernel::StreamSet * reach);
protected:
    void generatePabloMethod() override;
private:
    const unsigned mK;
};

//
// One doubling step of a backward window over the occurrences, d = 2^k:
// given reach (a position of targets within [p, p + d - 1], the steps
// between continuous) and cont (the d steps after p all present), gives them
// for 2d.  Level 0: reach = the targets, cont = the steps shifted back by 1.
//
class FilteredBackReachStep : public pablo::PabloKernel {
public:
    FilteredBackReachStep(LLVMTypeSystemInterface & ts, unsigned d, kernel::StreamSet * reach, kernel::StreamSet * cont,
                          kernel::StreamSet * reach2, kernel::StreamSet * cont2);
protected:
    void generatePabloMethod() override;
private:
    const unsigned mD;
};

//
// The first occurrences of the matches of P R{m,n} S, and the occurrences
// joined to the next within a match, for the sub-ranges [a,b] (b <= 2a - 1)
// of [m,n] (see filteredRepetitionSpans).  Inputs: the starts (ends of P E1 C),
// the lasts (the last occurrences of the matches of the whole range), for
// each sub-range other than [m,n] its bounded ends (FilteredRepetitionKernel),
// and if some a < b, the levels of FilteredBackReachStep over the lasts.
//
class FilteredRangeKernel : public pablo::PabloKernel {
public:
    FilteredRangeKernel(LLVMTypeSystemInterface & ts, std::vector<std::pair<unsigned, unsigned>> ranges,
                        kernel::StreamSet * starts, kernel::StreamSet * lasts,
                        std::vector<kernel::StreamSet *> rangeEnds,
                        std::vector<kernel::StreamSet *> reach, std::vector<kernel::StreamSet *> cont,
                        kernel::StreamSet * firsts, kernel::StreamSet * joined);
protected:
    void generatePabloMethod() override;
private:
    const std::vector<std::pair<unsigned, unsigned>> mRanges;
    const unsigned mLevels;
};

//
// The text from just after each marked occurrence of a characteristic
// subexpression to the next occurrence, inclusive: marks at the last code
// units of occurrences (a subset of occurrences), each followed by another.
//
class JoinedOccurrenceSpans : public pablo::PabloKernel {
public:
    JoinedOccurrenceSpans(LLVMTypeSystemInterface & ts, kernel::StreamSet * marks, kernel::StreamSet * occurrences,
                          kernel::StreamSet * spans);
protected:
    void generatePabloMethod() override;
};

class FixedDistanceMatchesKernel : public pablo::PabloKernel {
public:
    FixedDistanceMatchesKernel(LLVMTypeSystemInterface & ts, unsigned distance, unsigned length,
                               kernel::StreamSet * Basis, kernel::StreamSet * Matches, kernel::StreamSet * ToCheck  = nullptr);
protected:
    void generatePabloMethod() override;
private:
    unsigned mMatchDistance;
    unsigned mMatchLength;
    bool mHasCheckStream;
};

class CodePointMatchKernel : public pablo::PabloKernel {
public:
    CodePointMatchKernel(LLVMTypeSystemInterface & ts,
                         UCD::property_t prop, unsigned distance, unsigned length,
                         kernel::StreamSet * Basis, kernel::StreamSet * Matches);
protected:
    void generatePabloMethod() override;
private:
    unsigned mMatchDistance;
    unsigned mMatchLength;
    UCD::property_t mProperty;
};

class FixedMatchSpansKernel : public pablo::PabloKernel {
public:
    FixedMatchSpansKernel(LLVMTypeSystemInterface & ts, unsigned length, unsigned offset, kernel::StreamSet * MatchMarks, kernel::StreamSet * MatchSpans);
protected:
    void generatePabloMethod() override;
    unsigned mMatchLength;
    unsigned mOffset;
};

// The spans of the matches of an RE with a unique prefix (see
// RE_PipelineBuilder::uniquePrefixSpans).  If given, atPrefix marks the ends
// (of offset 0) at their own prefixes (after a zero-width suffix), which are
// not shifted back, and endBack the shifts of the other ends.
class LongestSpan : public pablo::PabloKernel {
public:
    LongestSpan(LLVMTypeSystemInterface & ts, unsigned pfxOffset, unsigned endOffset, 
                kernel::StreamSet * pfxStrm, kernel:: StreamSet * endBack, kernel::StreamSet * matchEnd,
                kernel::StreamSet * spans, kernel::StreamSet * atPrefix = nullptr);
protected:
    void generatePabloMethod() override;
private:
    unsigned mPfxOffset;
    unsigned mEndOffset;
    bool mAtPrefix;
};

//
// Kernels for a lookahead chain such as (?=B*C D{2,}E) (see
// re::parseLookaheadChain), with one stream position per character.  The
// chain is processed from the right, maintaining a stream H that marks the
// first character after each position where the rest of the chain holds.
//
// The end of the text gives the region follows (the positions following the
// ends of the match regions), as End is compiled.  A fixed segment F of length
// k (StarChainFixedStep) gives the starts of F matches followed immediately by
// a position of H.
//
// A star segment B{lb,} uses the other two kernels.  With B' the B positions
// other than region follows, StarLookaheadIndex marks the positions not in B'
// together with the first position of each run of B'.  Shifting each position
// of H back to the preceding index position (IndexedShiftBack) reaches the
// start of the run of B' before it, if there is one.  StarLookaheadSpans then
// marks, from each such run start (and each position of H), the positions
// through that position of H, keeping those followed by at least lb
// characters of B'.
//
class StarLookaheadIndex : public pablo::PabloKernel {
public:
    StarLookaheadIndex(LLVMTypeSystemInterface & ts, kernel::StreamSet * B, kernel::StreamSet * breaks,
                       kernel::StreamSet * index);
protected:
    void generatePabloMethod() override;
private:
    const bool mHasBreaks;
};

class StarChainFixedStep : public pablo::PabloKernel {
public:
    // H may be nullptr, standing for all positions.
    StarChainFixedStep(LLVMTypeSystemInterface & ts, unsigned length, kernel::StreamSet * Fends,
                       kernel::StreamSet * H, kernel::StreamSet * result);
protected:
    void generatePabloMethod() override;
private:
    const unsigned mLength;
    const bool mHasH;
};

//
// A string class: an alternation of strings, each a sequence of character
// classes over the alphabet of the basis (e.g. 21-bit Unicode, or 8-bit UTF-8
// code units after toUTF8).
//
// StringClassEnds marks the final positions of the occurrences of the strings,
// matched forward from their first characters, so that each character class is
// computed once.  Its output has a stream for each group of strings of the same
// length and guards, in the order of their first strings, and then one for each
// of the guards (see StringClassShape).
//
// With the region follows (the position after each match region), occurrences
// that include a region follow are excluded.  With guards (see
// re::parseGuardedStringClass), an occurrence of strings[i] counts only where
// none of guards[i] follows it (within the region).  With a text mask (see
// RE_context::textMask), the occurrences (and those of the guards) are those at
// positions of the mask only.
//
using StringGuards = std::vector<std::vector<std::vector<re::CC *>>>;

struct StringClassShape {
    StringClassShape(const std::vector<std::vector<re::CC *>> & strings, const StringGuards & guards);
    struct Group {
        unsigned length;                // of the strings of the group
        std::vector<unsigned> guards;   // that must not follow them: of guards
    };
    std::vector<Group> groups;
    std::vector<unsigned> groupOf;                  // of each string
    std::vector<std::vector<re::CC *>> guards;      // the distinct guards
    unsigned streams() const {return static_cast<unsigned>(groups.size() + guards.size());}
    unsigned lookahead() const;     // of the ends, to the starts and the guards
    std::string name() const;       // of the lengths and guards only
};

class StringClassEnds : public pablo::PabloKernel {
public:
    StringClassEnds(LLVMTypeSystemInterface & ts, std::vector<std::vector<re::CC *>> strings,
                    kernel::StreamSet * basis, kernel::StreamSet * ends,
                    kernel::StreamSet * follows = nullptr, StringGuards guards = {},
                    kernel::StreamSet * textMask = nullptr);
    bool hasSignature() const override { return true; }
    llvm::StringRef getSignature() const override { return mSignature; }
protected:
    void generatePabloMethod() override;
private:
    const std::vector<std::vector<re::CC *>> mStrings;
    const StringGuards mGuards;
    const bool mHasFollows;
    const bool mHasTextMask;
    const std::string mSignature;
};

//
// The fill, starts and ends of a string class, in that order, from the output of
// StringClassEnds: Starts marks the first positions of the occurrences, the ends
// looked ahead by the length of the strings less one; Fill every position within
// an occurrence, the span from its start to its end.  The occurrences of strings
// of one length must not overlap (see re::isRepeatableStringClass).
//
class StringClassSpans : public pablo::PabloKernel {
public:
    StringClassSpans(LLVMTypeSystemInterface & ts, StringClassShape shape, kernel::StreamSet * ends,
                     kernel::StreamSet * fillStartsEnds);
protected:
    void generatePabloMethod() override;
private:
    const StringClassShape mShape;
};

//
// The fill, starts and ends (see StringClassSpans) of the string class of
// the one-character strings of a class X, given its stream: X itself,
// excluding the region follows.
//
class CharClassFillStartsEnds : public pablo::PabloKernel {
public:
    CharClassFillStartsEnds(LLVMTypeSystemInterface & ts, kernel::StreamSet * X, kernel::StreamSet * follows,
                            kernel::StreamSet * fillStartsEnds);
protected:
    void generatePabloMethod() override;
private:
    const bool mHasFollows;
};

//
// A star segment (s1|s2|...){lb,} (lb <= 1) of a lookahead chain, for a
// string class satisfying re::isRepeatableStringClass.  From a start of an
// occurrence p, the repetitions reach exactly the positions just after the
// end of an occurrence that lie after p within its run of Fill (or just
// after that run).  The rest of the chain must hold at one of them: these are
// the good positions G = H & Advance(Ends, 1).  StringClassStarIndex marks
// G together with the positions not in Fill (or at region follows) and the
// first position of each run of Fill, as the index I.  Shifting G back along I (IndexedShiftBack) marks each index
// position whose next index position is good; StringClassStarSpans spreads
// that mark forward over the positions before the next index position, and
// keeps the starts of occurrences (and, with lb = 0, the positions of H).
//
class StringClassStarIndex : public pablo::PabloKernel {
public:
    StringClassStarIndex(LLVMTypeSystemInterface & ts, kernel::StreamSet * fillStartsEnds, kernel::StreamSet * H,
                         kernel::StreamSet * breaks, kernel::StreamSet * index, kernel::StreamSet * good);
protected:
    void generatePabloMethod() override;
private:
    const bool mHasBreaks;
};

class StringClassStarSpans : public pablo::PabloKernel {
public:
    StringClassStarSpans(LLVMTypeSystemInterface & ts, unsigned lb, kernel::StreamSet * fillStartsEnds,
                         kernel::StreamSet * H, kernel::StreamSet * index, kernel::StreamSet * goodNext,
                         kernel::StreamSet * result);
protected:
    void generatePabloMethod() override;
private:
    const unsigned mLB;
};

//
// One-character lookaheads (?=Y) or (?!Y) of a lookahead chain, at its end
// or within it: given the streams of the classes Y (one per lookahead,
// negated as given), H marks the positions at which all of them hold (and,
// within the chain, the rest of the chain holds: Hrest).  At a region follow
// (the end of the text), only negative lookaheads hold.
//
//
// For a text without match regions (see RE_PipelineBuilder::ensurePrepared):
// ExtendByOne extends the bit streams of a text by one (zero) position, after
// its last code unit; EndOfTextMark marks that position (an output of one
// more item than the source), the follow of the text as one match region;
// StartOfTextMark marks the first position of the (extended) text.
//
class ExtendByOne : public pablo::PabloKernel {
public:
    ExtendByOne(LLVMTypeSystemInterface & ts, kernel::StreamSet * source, kernel::StreamSet * extended);
protected:
    void generatePabloMethod() override;
};

class EndOfTextMark : public pablo::PabloKernel {
public:
    EndOfTextMark(LLVMTypeSystemInterface & ts, kernel::StreamSet * source, kernel::StreamSet * mark);
protected:
    void generatePabloMethod() override;
};

class StartOfTextMark : public pablo::PabloKernel {
public:
    StartOfTextMark(LLVMTypeSystemInterface & ts, kernel::StreamSet * source, kernel::StreamSet * mark);
protected:
    void generatePabloMethod() override;
};

class ChainAssertionEnd : public pablo::PabloKernel {
public:
    // Hrest: for lookaheads within the chain, where the rest of the chain holds
    // (nullptr at the end of the chain).
    ChainAssertionEnd(LLVMTypeSystemInterface & ts, std::vector<kernel::StreamSet *> classes,
                      std::vector<bool> negated, kernel::StreamSet * follows, kernel::StreamSet * Hrest,
                      kernel::StreamSet * H);
protected:
    void generatePabloMethod() override;
private:
    const std::vector<bool> mNegated;
    const bool mHasFollows;
    const bool mHasRest;
};

//
// The coverage of the matches of a lookahead chain (as parsed for match
// spans, see RE_PipelineBuilder::chainSpans): every position within some
// match.  From the starts of the matches, the segments are followed forward,
// each from its entries (the positions where it begins on the way to a
// complete match) to the entries of the next segment, which are where the
// rest of the chain holds (the stream H of the next segment):
//   - a fixed segment of length k covers each entry and the k - 1 positions
//     after it, and the next entries are k positions after;
//   - a fixed segment of several lengths does so for each length k from the
//     entries where its class of length k begins on the way to a complete
//     match (the stream of the class, see chainMatchStarts);
//   - a star of a class covers the run of the class from each entry, and
//     the next entry is the end of the run (the rest holds only there);
//   - a star of a string class covers the positions reached from entries
//     that are starts of occurrences, up to the last end of an occurrence
//     followed by a position of H in the run of fill (see
//     StringClassStarSpans), and the next entries are the reached positions
//     after ends of occurrences where H holds (and the entries themselves
//     where H holds, with no lower bound);
//   - the end of the text and final lookaheads are zero-width.
// Final stars (of a class, or a string class with no lower bound) follow:
// each covers its runs from the entries, and every position it reaches is
// an entry of the next.  Runs exclude the region follows.
//
class ChainCoverage : public pablo::PabloKernel {
public:
    // Segment kinds: 'f' fixed (length), 'm' fixed of several lengths, 's'
    // class star, 'c' string-class star (lower bound), 'z' zero-width.
    struct Step {
        char kind;
        unsigned n;     // fixed: the length; star: the lower bound
        kernel::StreamSet * Hnext;
        kernel::StreamSet * cls;
        kernel::StreamSet * fse;
        kernel::StreamSet * index;
        kernel::StreamSet * goodNext;
        // 'm': the lengths, and for each the positions where its class
        // begins followed by a position of Hnext.
        std::vector<unsigned> lengths = {};
        std::vector<kernel::StreamSet *> classStarts = {};
    };
    // A final star: 's' of a class (its stream), 'c' of a string class
    // (fill, starts and ends).
    struct Final {
        char kind;
        kernel::StreamSet * strm;
    };
    ChainCoverage(LLVMTypeSystemInterface & ts, kernel::StreamSet * starts, std::vector<Step> steps,
                  std::vector<Final> finals, kernel::StreamSet * follows, kernel::StreamSet * coverage);
protected:
    void generatePabloMethod() override;
private:
    const std::vector<Step> mSteps;
    const std::vector<Final> mFinals;
    const bool mHasFollows;
};

class StarLookaheadSpans : public pablo::PabloKernel {
public:
    StarLookaheadSpans(LLVMTypeSystemInterface & ts, unsigned lb, kernel::StreamSet * B, kernel::StreamSet * breaks,
                       kernel::StreamSet * runStarts, kernel::StreamSet * Cstarts, kernel::StreamSet * spans);
protected:
    void generatePabloMethod() override;
private:
    const unsigned mLB;
    const bool mHasBreaks;
};

//
// The region follows (e.g. line breaks) of the regions that contain a match,
// given the matches (each marked at or after the end of the match, within
// its region).
//
namespace kernel {
class MatchedLinesKernel : public pablo::PabloKernel {
public:
    MatchedLinesKernel(LLVMTypeSystemInterface & ts, StreamSet * OriginalMatches, StreamSet * LineBreakStream, StreamSet * Matches);
protected:
    void generatePabloMethod() override;
};
}

//
// The records of a buffer that contain a match to an RE (as parsed), marked
// at their record breaks, for searches of records (e.g. lines) internal to
// clients.  The RE is compiled by the regular expression engine in the mode
// that it chooses; results of full Unicode indexing are spread back to code
// unit positions.
//   basis: the UTF-8 basis bits of the buffer.
//   u8index: the final UTF-8 code units of the characters.
//   breaks: the record breaks.
//   matchStarts: the starts of the records (LineStartsKernel of breaks).
//   records: the output, a bit at each break of a matching record.
//
void matchingRecords(kernel::PipelineBuilder & P, re::RE * re,
                     kernel::StreamSet * basis, kernel::StreamSet * u8index,
                     kernel::StreamSet * breaks, kernel::StreamSet * matchStarts,
                     kernel::StreamSet * records);

//
// Whole-text reversal (re::ReversalMethodMode::Whole): the lookaheads of an RE
// matched by reversal, computed in passes over the whole text that run before
// the pipeline of the client, with no limit of the length of its regions.
//   1. A forward pass (a pipeline of the client, whose source and match regions
//      are made as those of its main pipeline) stashes the streams that the
//      backward pass reads: RE_PipelineBuilder::reversalStash.
//   2. The backward pass reads the stash reversed (kernel::ReversedStashSource)
//      and matches the reversed REs of all these lookaheads.
//   3. The main pipeline reads the starts found, reversed back, instead of
//      reversing each region in place: RE_PipelineBuilder::useReversalStages.
// Unless --reversal-filter=none, the stash is filtered to the parts of the text
// in which one of the lookaheads is tested (see RE_PipelineBuilder::
// reversalMask); the forward pass then also stashes the mask of these parts, by
// which the main pipeline spreads the results.
// The lookaheads of the backward pass that are matched by reversal in turn (of
// a lookbehind within a lookahead that is reversed, itself with such a
// lookahead) are computed by stages of its own (mNested), to any depth.
//
class ReversalStages {
    friend class RE_PipelineBuilder;
public:
    // Whether an RE prepared for a source of UTF-8 has such lookaheads.
    static bool needed(const PreparedRE & prepared);
    // Whether a client uses these stages for an RE prepared for a source of
    // UTF-8: if needed, as --reversal says.  With auto, unless the passes over
    // texts of textBytes bytes in all (the texts held at one time; 0 if not
    // known, as for a pipe) could need more than memoryLimit() for all of it.
    static bool selected(const PreparedRE & prepared, uint64_t textBytes);
    // Whether the memory for such texts is within memoryLimit().
    static bool withinMemory(uint64_t textBytes);
    // Compiles the backward pass, after the forward pass has been built.
    void compile(BaseDriver & driver);
    // The backward pass for a text of the forward pass (whose stash is
    // released): the results for the main pipeline, and the number of positions
    // of the stash to read of them (the results have those of the padding too).
    size_t run(kernel::StashBuffer & stash, kernel::StashBuffer & results) const;
    // The number of streams of the results.
    unsigned resultStreams() const {return mBodies.size();}
    // Whether the stash is filtered, and the results are to be spread by the mask.
    bool filtered() const {return mFiltered;}
    // The limit of the memory of a stash (re::WholeTextReversalLimit), in bytes.
    static uint64_t memoryLimit();
private:
    // A lookahead: its name (as an external of the main pipeline), the
    // reversed RE of its body, and the externals of that RE: the lookbehinds
    // matched forward and the boundary properties, which follow the code
    // units and the marks of the regions in the stash, first the lookbehinds
    // of all of the lookaheads.
    struct Body {
        std::string name;
        PreparedRE reversed;
        std::vector<std::pair<re::Name *, re::Assertion *>> lookbehinds;
        std::vector<std::string> boundaries;
    };
    std::vector<Body> mBodies;
    const cc::Alphabet * mEncoding = nullptr;
    unsigned mCodeUnits = 0;
    unsigned mLookbehinds = 0;
    unsigned mBoundaries = 0;
    // A filtered stash has the ends of its windows in place of the marks of
    // the regions, and these after them only if a reversed RE has anchors.
    bool mFiltered = false;
    bool mAnchored = false;
    // The RE compiled in the forward pass (printed), if the results are found
    // only where it tests its lookaheads: they are for the ends of its matches.
    std::string mTestingRE;
    unsigned stashStreams() const;
    typedef void (*BackwardFunction)(const uint8_t * stash, size_t positions, kernel::StashBuffer & results);
    BackwardFunction mBackward = nullptr;
    // With reversed REs that have such lookaheads in turn: the stages of the
    // backward pass for them, their forward pass (which reads the stash of this
    // one), and the backward pass that reads their results.
    std::unique_ptr<ReversalStages> mNested;
    typedef void (*NestedForwardFunction)(const uint8_t * stash, size_t positions, kernel::StashBuffer & nestedStash,
                                          kernel::StashBuffer & nestedWindows);
    typedef void (*StagedBackwardFunction)(const uint8_t * stash, size_t positions, kernel::StashBuffer & results,
                                           const uint8_t * lookaheads, size_t lookaheadPositions,
                                           const uint8_t * windows, size_t windowPositions);
    NestedForwardFunction mNestedForward = nullptr;
    StagedBackwardFunction mStagedBackward = nullptr;
    std::vector<RE_context> backwardContexts(kernel::PipelineBuilder & P) const;
    void backwardPipeline(kernel::PipelineBuilder & P) const;
};

class RE_PipelineBuilder {
    friend class ReversalStages;
public:
    RE_PipelineBuilder(kernel::PipelineBuilder & P, RE_CompilerContext & ctxt) :
        mPB(P), mCtxt(ctxt),
        mHaveSourceContext(false), mPrepared(false), mHaveMode(false),
        mLineBreakHint(nullptr), mU8IndexHint(nullptr),
        mUsesUnicodeIndexing(false), mU8Index(nullptr),
        mFinalMatchStarts(nullptr), mFinalMatchFollows(nullptr) {}

    // Auto-determining entry point: the engine decides (and builds) whatever
    // representation it needs to compile a given RE against this source.
    RE_PipelineBuilder(kernel::PipelineBuilder & P, RE_context context);

    // Only meaningful for the RE_context constructor.
    // The options used when the pipeline methods prepare the RE themselves.
    void setModeOptions(const RE_ModeOptions & opts) {mModeOptions = opts;}
    void setLineBreakStream(kernel::StreamSet * lb) {mLineBreakHint = lb;}
    void setU8IndexHint(kernel::StreamSet * idx) {mU8IndexHint = idx;}
    // No plan of this pipeline with -ShowPlan (as for the rule of the grapheme clusters, which is the
    // same for every RE).
    void hidePlan() {mPlanHidden = true;}

    bool usesUnicodeIndexing() const {return mUsesUnicodeIndexing;}
    // Whether the code units are the codes of a multiplexed alphabet (see
    // ensurePrepared), and if not, why (empty before the pipeline is built).
    bool usesMultiplexing() const {return mMultiplexed;}
    const std::string & multiplexingFailure() const {return mMultiplexingFailure;}
    // The last code units of the positions: of characters, or of grapheme clusters
    // (RE_ModeOptions::clusterIndexing: not then an index for setU8IndexHint).
    kernel::StreamSet * getU8Index() const {return mU8Index;}
    // The code units covered by the positions marked (spans), for a source of UTF-8 with full
    // Unicode indexing: all those of each character or grapheme cluster marked.
    kernel::StreamSet * codeUnitSpans(kernel::StreamSet * spans);
    kernel::StreamSet * getMatchStarts() const {return mFinalMatchStarts;}
    kernel::StreamSet * getMatchFollows() const {return mFinalMatchFollows;}

    // Whole-text reversal (see ReversalStages): the stash of the forward pass
    // for the lookaheads of a prepared RE, which are recorded in stages; and,
    // in the main pipeline, the results of the backward pass, used for the
    // lookaheads recorded.  windows: the mask of the text by which the stash is
    // filtered, or null (see ReversalStages::filtered).  endsOnly: whether the
    // main pipeline finds only the ends of the matches of the RE.
    kernel::StreamSet * reversalStash(const PreparedRE & prepared, ReversalStages & stages, kernel::StreamSet * & windows,
                                      bool endsOnly);
    // (The main pipeline has the input scalars lookaheads, positions, windows
    // and windowPositions, given from a kernel::ReversalResults.)
    void useReversalStages(const ReversalStages & stages);
    // A region too long for region reversal (--reverse-region-limit) is
    // reported to a callback object (an input scalar of the pipeline), by the
    // signal kernel::RegionOverflowSignal, and not as a fatal error: the client
    // then discards the results of the pipeline.
    void signalRegionOverflow(kernel::Scalar * callbackObject) {mOverflowHandler = callbackObject;}

    // With the RE_context constructor, an RE as parsed is first prepared
    // (prepareRE); with a hand-built RE_CompilerContext, the RE is compiled
    // as given.
    void matchSearchPipeline(re::RE * re, kernel::StreamSet * results);
    void matchSpanPipeline(re::RE * re, kernel::StreamSet * matches, kernel::StreamSet * spans);
    void matchSearchPipeline(const PreparedRE & re, kernel::StreamSet * results);
    // The match regions (e.g. lines) that have a match: at least one mark within
    // each of these (or at its follow), and none in the others.  Returns whether
    // the marks may be elsewhere than at the ends of matches: where the
    // lookaheads matched by reversal allow it (see planRegionMatches), the
    // matches found in the reversed regions are not reversed back.
    bool matchRegionsPipeline(const PreparedRE & re, kernel::StreamSet * results);
    void matchSpanPipeline(const PreparedRE & re, kernel::StreamSet * matches, kernel::StreamSet * spans);

    // The starts of the matches: a mark at the first code unit of each match
    // (for an empty match, at its position).  Each alternative of the RE has
    // the starts of its matches computed by the first strategy that applies:
    // fixed length, a unique prefix (after lookbehinds), length classes (a
    // bounded RE) or a lookahead chain; a trailing lookahead of variable length
    // is matched as part of it, and a nullable suffix is removed.  The RE must be prepared with the
    // MatchStarts goal: in byte mode and in the UTF-8 indexed mode, the marks
    // are at the first code units of the matches; in full Unicode indexing, at
    // the positions of characters (see usesUnicodeIndexing and getU8Index).
    void matchStartsPipeline(re::RE * re, kernel::StreamSet * starts);
    void matchStartsPipeline(const PreparedRE & re, kernel::StreamSet * starts);

    // The text with the matches of the search pattern replaced: the first
    // start of each set of overlapping matches is replaced (as every matching
    // convention selects matches from the left), with the replacement: its
    // literal text, and the text of the captures it refers to, which stay in
    // place (references in the order of the captures in the search pattern).  output: the UTF-8 code units of the result, as a
    // byte stream.  With match regions (see RE_context), also the region
    // follows of the result (follows) and those of the regions in which a
    // match was replaced (replaced), at their positions in the result; the
    // source must then end with a region follow.  The preconditions (see
    // checkPreconditions) must hold: a failure is fatal.
    void searchReplacePipeline(const PreparedSearchReplace & sr, kernel::StreamSet * output,
                               kernel::StreamSet * follows = nullptr, kernel::StreamSet * replaced = nullptr);

    // The text with the matches replaced, as for searchReplacePipeline, in
    // the form the client creates result in: the bytes of UTF-8 (<1 x i8>),
    // the basis bits of UTF-8 (8 streams), or those of codepoints (21
    // streams; not from a search on UTF-8 code units).  With positions, the
    // changes from the positions of the source to those of the result are
    // added to it (see kernel::PositionMap), by which the client keeps its
    // other streams of the source in step: the position after the text if the
    // engine extends it (outside the matches), the text the replacements
    // insert (within the matches replaced: Inserted::In), and the positions
    // deleted.  The text of a match may also be permuted within it (the
    // references assembled by sorting or rearranging), so the client's streams
    // must be constant over each match replaced (as the mask of a filter the
    // matches lie in, which is then 1 at the text inserted).  Where the
    // matches are replaced in codepoints (a source of codepoints, or one of
    // UTF-8 with full Unicode indexing: the codepoints decoded from it, its
    // code units mapped to its characters at their final code units, given the
    // same bit at every code unit of a character) and the result is UTF-8,
    // it is encoded, and the code units before the final one of each
    // character of the result are inserted with its bit.
    // Returns the bytes of UTF-8 of the result where the engine makes them as
    // well (rearranged references), else nullptr: the client may read them
    // instead of encoding or transposing the result (the kernels of either
    // form are removed from the pipeline unless their output is read).
    kernel::StreamSet * searchReplaceCodeUnitsPipeline(const PreparedSearchReplace & sr, kernel::StreamSet * result,
                                                       kernel::PositionMap * positions = nullptr);

    // The captures named (see re::capturesByName) in the matches replaced by
    // searchReplacePipeline, for clients that transform captured text
    // themselves: for each capture, three streams, marking its start (its
    // first character, or the position of an empty capture), its coverage,
    // and its follow (the position after its last character).  The positions
    // are those of the characters of the text (full Unicode indexing, which
    // prepareSearchReplace selects for a replacement with references to
    // captures of more than one string); without match regions, the text is
    // extended by one position, which a follow may mark.  The preconditions
    // of the search and replace must hold, and the boundaries of each capture
    // must be found by a re::CaptureWalk: a failure is fatal.
    void captureSpansPipeline(const PreparedSearchReplace & sr, const std::vector<std::string> & captures,
                              kernel::StreamSet * spans);
    kernel::PipelineBuilder & getPipelineBuilder() {return mPB;}

protected:
    // Internal methods.
    void addExternal(std::string extName, ExternalStream s);

    // The codes of the grapheme clusters of a source of UTF-8 (the basis), one position for each
    // (see PreparedRE::clusters), from the characters: their index, and the match regions.  In the
    // mode of &cc::ClusterUnits, the codes stay at the last characters of the clusters.
    void prepareClusters(re::RE * re, kernel::StreamSet * basis, kernel::StreamSet * matchStarts, kernel::StreamSet * matchFollows);
    // What the boundary properties of the characters are computed from, where the positions are
    // those of clusters: the basis of UTF-8, the index of the characters in it, and, at the
    // characters, the match regions and the first characters of the clusters.
    struct ClusterCharacters {
        kernel::StreamSet * basis;
        kernel::StreamSet * index;
        kernel::StreamSet * matchStarts;
        kernel::StreamSet * matchFollows;
        kernel::StreamSet * clusterStarts;
        kernel::StreamSet * clusterIndex;   // (the last characters of the clusters)
        kernel::StreamSet * codepoints;     // (made when needed)
    };
    std::shared_ptr<ClusterCharacters> mCharacters;
    kernel::StreamSet * charactersOfClusters();     // (the codepoints)
    // In the mode of &cc::ClusterUnits: the same text with one position for each cluster, for the
    // parts of an RE that need it (made when needed).
    std::shared_ptr<RE_context> mAtClusters;
    bool clusterUnits() const {return mCtxt.mCodeUnitAlphabet == &cc::ClusterUnits;}
    const RE_context & textAtClusters();
    // In an indexed mode, the first code units of the characters whose last ones are marked (in
    // firsts, if given).
    kernel::StreamSet * firstCodeUnits(kernel::StreamSet * marks, kernel::StreamSet * firsts = nullptr);
    // In an indexed mode, the code units of the characters whose last ones are in the spans.
    void characterSpans(kernel::StreamSet * marks, kernel::StreamSet * spans);
    // The positions that a boundary property holds before (a cluster position: before its
    // first character).
    kernel::StreamSet * boundaryMarks(re::PropertyExpression * pe);

    // The mode-specific steps for a prepared RE (expandPermutes, the RE passes
    // for the mode's length alphabet, externals, toUTF8, LookAheadNamer...).
    // The preconditions for the goal are checked (see checkPreconditions); a
    // failure is fatal.
    re::RE * applyModePasses(re::RE * re, re::RE_Goal goal);


    // The external of a back reference named by the mode passes.
    void compileReference(re::Name * n);

    void prepareExternals(re::RE * re);

    void compileExternal(re::Name * name);
    // The minimum length of a compiled external in code units, the positions of
    // its stream (see externalCodeUnits).
    int externalCodeUnits(re::Name * name) const;

    // The external X of a filtered repetition of an ends plan (see EndsPlan):
    // the ends of P R{lb-1,ub-1} E1 C, bounded by FilteredRepetitionKernel in
    // the positions of the occurrences of C.
    void filteredRepetition(const EndsPlan & plan);
    // The occurrences of C of each filtered repetition made (by the name of
    // X), and the starts and steps filtered by them.
    struct FilteredStreams {
        kernel::StreamSet * occurrences;
        kernel::StreamSet * start;
        kernel::StreamSet * step;
    };
    std::map<std::string, FilteredStreams> mFilteredStreams;

    // The ends of the matches of an RE (its marks, see grepOffset), as
    // planned (see EndsPlan: with a large repetition of its main sequence
    // filtered): for every goal, the kernels that mark the ends of the
    // matches of the RE or of a part of it that begins a match (its
    // alternatives, length classes, a unique prefix with its suffix), before
    // the starts or spans are found from them.
    void compileMatchEnds(const EndsPlan & plan, kernel::StreamSet * ends);

    // With -ShowPlan, the decisions of a pipeline (see RE_Decision).
    void showPlan(re::RE_Goal goal, const std::vector<RE_Decision> & decisions);

    void compileProperty(re::PropertyExpression * pe);

    // The spans of the matches of an RE as factored for spans, as planned.
    void getSpan(const SpanPlan & plan, kernel::StreamSet * spans);

    // The starts of the matches of a prepared RE (with its externals
    // compiled): stream marks, for each start position s of a match, the
    // position s + offset - 1 (as for a StartIndexed external).  A fixed
    // length RE gives its match ends, with the length as offset; an RE
    // Seq[P, S] for a named unique prefix P gives the ends of the matches of
    // P that begin matches of the RE, with the length of P as offset; a
    // lookahead chain (see parseLookaheadChain, with Unicode code units)
    // gives the starts themselves, with offset 1.
    struct MatchStarts {
        kernel::StreamSet * stream;
        unsigned offset;
    };
    // The starts of the matches of the asserted RE of a lookahead (see
    // LookaheadPlan), other than by reversal.
    MatchStarts lookaheadStarts(const LookaheadPlan & plan);

    // The streams used for a segment of a lookahead chain by chainMatchStarts,
    // as needed for the coverage of its matches (see ChainCoverage).
    struct ChainStepStreams {
        kernel::StreamSet * Hnext = nullptr;    // where the rest of the chain holds
        kernel::StreamSet * cls = nullptr;      // class star: the class
        kernel::StreamSet * fse = nullptr;      // string-class star: fill, starts, ends
        kernel::StreamSet * index = nullptr;    // string-class star: see StringClassStarIndex
        kernel::StreamSet * goodNext = nullptr;
        // fixed of several lengths: for each length, where its class begins
        // followed by a position of Hnext
        std::vector<kernel::StreamSet *> classStarts = {};
    };

    // The starts of the matches of a lookahead chain (offset 1), recording
    // the streams of each segment if steps is given.  Hend marks where the
    // rest after the chain holds (nullptr for all positions).
    kernel::StreamSet * chainMatchStarts(const std::vector<re::LookaheadSegment> & segments,
                                         std::vector<ChainStepStreams> * steps = nullptr,
                                         kernel::StreamSet * Hend = nullptr);

    // The starts of the matches of a chain form (see parseChainForm): for its
    // coverage, recording the streams of its segments and final stars; or
    // into out, for the starts alone.
    kernel::StreamSet * chainFormStarts(const ChainForm & form, std::vector<ChainStepStreams> & rec,
                                        std::vector<ChainCoverage::Final> & finalSteps,
                                        kernel::StreamSet * out = nullptr);

    // The starts of the matches of a prepared RE as compiled (after the mode
    // passes, see matchStartsPipeline).
    void compileStarts(const std::vector<MatchStartsAlternative> & plan, kernel::StreamSet * starts);
    // The starts of the matches of an RE (prepared with the MatchStarts goal)
    // by reversal: the ends of the matches of the reversed RE in the regions
    // reversed in place (kernel::RegionReversal, with the region follows and
    // the characters the RE cannot match as barriers), reversed back.
    // For a lookahead (its name), only the part of the text in which it is
    // tested is reversed (see reversalMask), and the starts are those within it.
    // With tests, for a client that needs only the regions with a match (see
    // matchRegionsPipeline): the marks are those of the tests where the
    // lookahead holds, each somewhere in its region: they are not reversed back.
    struct RegionTests;
    void reversedStarts(re::RE * re, kernel::StreamSet * starts, re::Name * lookahead = nullptr,
                        const RegionTests * tests = nullptr);
    // The ends of the lookbehinds of an RE matched forward for the reversed RE
    // (see ForwardLookbehindNamer), at their last characters.
    std::vector<kernel::StreamSet *> forwardLookbehindEnds(const std::vector<std::pair<re::Name *, re::Assertion *>> & lookbehinds);
    // The positions of the text to reverse for a lookahead matched by reversal
    // (see re::ReversalFilter), given the barriers of its reversal, or nullptr
    // for all of them: whole parts of regions, from any position up to and
    // including the next barrier.  Elsewhere, the value of the lookahead does
    // not matter to the matches.  before: whether a part is also to have the
    // position before the first one at which the lookahead is tested.
    // regions: whether the parts are whole match regions.
    // tests: where the lookahead is tested, if known (see reversedStarts).
    kernel::StreamSet * reversalMask(re::Name * lookahead, kernel::StreamSet * barriers, bool before, bool & regions,
                                     const RegionTests * tests = nullptr);
    // The options for the parts of an RE compiled by pipelines of their own, with full Unicode indexing.
    RE_ModeOptions partOptions() const;
    // The ends of the matches of an RE in the text, with full Unicode indexing,
    // by a pipeline of its own.
    kernel::StreamSet * textEnds(const PreparedRE & prepared);
    // These for each of the lookaheads (their asserted REs by name) of the RE
    // stashed by the forward pass of whole-text reversal (one for all of them,
    // if whole regions), or none to stash all of the text.
    std::vector<kernel::StreamSet *> stashMasks(const std::map<std::string, re::RE *> & lookaheads, bool endsOnly,
                                                ReversalStages & stages);
    // In the UTF-8 indexed mode, the starts of the matches of an RE (the body
    // of a lookahead named UnicodeLookaheadPrefix) computed by a pipeline of
    // its own with full Unicode indexing, over the same UTF-8 basis, index
    // and match regions, and moved to the first code units of the characters
    // that begin the matches (read as a StartIndexed external of offset 1).
    kernel::StreamSet * unicodeIndexedStarts(re::RE * re);
    // In the UTF-8 indexed mode, the starts of the matches of a lookahead chain
    // on the code units (see parseCodeUnitChain), at the first code units of
    // their characters (offset 1), and the code units of the characters of a
    // class.
    kernel::StreamSet * codeUnitChainStarts(const std::vector<CodeUnitChainStep> & steps);
    kernel::StreamSet * codeUnitClassFill(re::CC * cc);
    // The barriers of the regions of a reversal for the matches of an RE:
    // the region follows, and the characters that the RE (including its
    // assertions) cannot match.
    kernel::StreamSet * reversalBarriers(re::RE * re);

    // The starts of the matches of an alternative (see matchStartsPipeline).
    void alternativeStarts(const MatchStartsAlternative & a, kernel::StreamSet * out);

    // The starts of the matches of a leading star C{lb,} E: the starts of
    // E extended back through the runs of C (LeadingStarIndex,
    // IndexedShiftBack, LeadingStarStarts), then lb characters of C back.
    // With runCoverage (no lower bound, no lookbehinds: see
    // leadingStarSpans), also the positions of the runs of C within the
    // matches, the starts of C* E on every code unit, which it returns.
    kernel::StreamSet * leadingStarStarts(const MatchStartsAlternative & a, kernel::StreamSet * out,
                                          bool runCoverage = false);

    // The starts of the matches of an RE of fixed length (in code units).
    void fixedLengthStarts(re::RE * re, int length, const EndsPlan & ends, kernel::StreamSet * out);

    // In the UTF-8 indexed mode: marks at the last code units of characters,
    // each moved back by its number of characters (along the index), then to
    // the first code unit of the character reached (see characterStarts).
    void characterStarts(const std::vector<std::pair<unsigned, kernel::StreamSet *>> & marks, kernel::StreamSet * out);
    // In the UTF-8 indexed mode: the last code units of the characters of
    // matches of k characters, given their ends at the last code units of
    // their last characters (see lengthClassSpans).
    void characterSpanMarks(const std::vector<std::pair<unsigned, kernel::StreamSet *>> & ends, kernel::StreamSet * out);

    // The spans of the matches of an RE that is a chain (with no star
    // segment required), possibly followed by final stars, each of a class
    // or of a string class (with a lower bound of 1 only for the first; the
    // chain may then be empty), with positions of code units.
    void chainSpans(re::RE * re, kernel::StreamSet * spans);

    // The spans of the matches of an RE with a unique prefix (see
    // ParseUniquePrefix), from each match of the prefix that begins a match
    // to the longest end before the next (LongestSpan).
    void uniquePrefixSpans(const SpanPlan & plan, kernel::StreamSet * spans);

    // The spans of the matches of P Y S, P unique in P Y (see
    // planPrefixBeforeSuffixSpans): those of P Y as for a unique prefix, from
    // the ends of P Y S_k shifted back, and those of the classes S_k.
    void prefixBeforeSuffixSpans(const SpanPlan & plan, kernel::StreamSet * spans);
    // The starts of the matches of P Y S (as for its spans), at their first
    // code units: the matches of P reached from the ends of P Y, shifted back.
    void prefixBeforeSuffixStarts(const SpanPlan & plan, kernel::StreamSet * starts);
    // The ends of P Y in the matches of P Y S (the ends of P Y S_k shifted back
    // by k), with (if given) the spans of the S_k.
    kernel::StreamSet * prefixYEnds(const SpanPlan & plan, std::vector<kernel::StreamSet *> * suffixSpans);

    // The spans of the matches of a sequence B X whose maximal nullable suffix
    // X is prefix-closed (see prefixClosedExtension), as the spans of B with
    // the ends of B X.
    void nullableExtensionSpans(const SpanPlan & plan, kernel::StreamSet * spans);

    // The spans of the matches of a bounded RE, as the union of the spans of
    // its matches of each length (see lengthClasses), each a fixed-length RE,
    // with positions of code units.
    void lengthClassSpans(const SpanPlan & plan, kernel::StreamSet * spans);

    // The first occurrences of C in the matches of P R{m,n} S, R filtered
    // (see SpanPlan), in the text, with (spans) the occurrences joined to the
    // next and the spans of the classes of E2 S after the last occurrences.
    struct FilteredMatchStreams {
        kernel::StreamSet * occurrences = nullptr;
        kernel::StreamSet * first = nullptr;
        kernel::StreamSet * joined = nullptr;
        std::vector<kernel::StreamSet *> suffixSpans;
    };
    FilteredMatchStreams filteredMatchStreams(const SpanPlan & plan, bool spans);
    // The starts of the matches of P R{m,n} S, R filtered: the classes of
    // P E1 C ending at the first occurrences, shifted back.
    void filteredRepetitionStarts(const SpanPlan & plan, kernel::StreamSet * starts);
    // The spans of the matches of P R{m,n} S, R filtered (see SpanPlan).
    void filteredRepetitionSpans(const SpanPlan & plan, kernel::StreamSet * spans);

    // The basis bits of the code units (transposed from a byte stream if
    // needed), for CC kernels.  With a multiplexed context, the basis of
    // its codes, over which the CCs given to kernels are codeUnitCC.
    kernel::StreamSet * codeUnitBasis();

    // A CC of the code-unit alphabet as compiled over codeUnitBasis: with a
    // multiplexed context, its codes (a fatal error if it is not a union of
    // exclusive sets); otherwise the CC itself.
    re::CC * codeUnitCC(re::CC * cc) const;
    std::vector<std::vector<re::CC *>> codeUnitStrings(const std::vector<std::vector<re::CC *>> & strings) const;

    // The streams of CCs of the code-unit alphabet (out: one per CC), over
    // the codes of a multiplexed context, or otherwise over basis (by
    // default, codeUnitBasis).
    void compileClasses(const std::vector<re::CC *> & ccs, kernel::StreamSet * out, kernel::StreamSet * basis = nullptr);

    // The encoding of the code units, for the RE_context of another builder
    // over the same (or reversed) code units: the multiplexed alphabet, if
    // any, or the code-unit alphabet.
    const cc::Alphabet * codeUnitEncoding() const;

    // The stream of a character class, given as the RE re (which may be the
    // name of an external, whose stream is then used).
    kernel::StreamSet * classStream(re::RE * re, re::CC * cc);

    // For the matches of an RE Seq[P, S] with a named unique prefix P (see
    // matchStartPipeline), marked at their ends: the ends shifted back to the
    // preceding position of P or of an end.  Marked at a match of P, it
    // identifies those that begin matches of the RE.  If given, only the ends
    // of moved (a subset of the ends) are shifted.
    kernel::StreamSet * uniquePrefixEndsBack(kernel::StreamSet * prefix, kernel::StreamSet * ends,
                                             kernel::StreamSet * moved = nullptr);
    // In the UTF-8 indexed mode, the ends of matches marked at the next
    // character (offset 1, see re::grepOffset), at its last code unit, moved
    // to its first code unit, where the offset is one code unit, as the span
    // kernels count it; otherwise the ends as they are.
    kernel::StreamSet * nextCodeUnitEnds(kernel::StreamSet * ends, unsigned offset);

    // Use the mode and options of a prepared RE.
    void usePrepared(const PreparedRE & prepared);

    // The matches of a search and replace selected from the left (see
    // searchReplacePipeline): the selected starts, the ends (last positions)
    // of all matches, the positions of the selected matches (covered), and
    // the positions not covered (keep, less the extension of the text).
    struct SelectedMatches {
        kernel::StreamSet * selected = nullptr;
        kernel::StreamSet * ends = nullptr;
        kernel::StreamSet * covered = nullptr;
        kernel::StreamSet * keep = nullptr;
    };
    // (captureDecisions: those of the captures and references, for -ShowPlan.)
    SelectedMatches selectMatches(const PreparedSearchReplace & sr, bool extendText,
                                  const std::vector<RE_Decision> & captureDecisions = {});

    // The starts and follows of the captures of a walk in the selected
    // matches of the search pattern (two streams per capture), with Unicode
    // code units.
    kernel::StreamSet * captureBoundaries(const re::CaptureWalk & walk, const SelectedMatches & m);
    // The same, of a text with one position for each character (or grapheme cluster).
    kernel::StreamSet * captureBoundaries(const re::CaptureWalk & walk, kernel::StreamSet * text, const SelectedMatches & m);
    kernel::StreamSet * backwardWalk(const re::CaptureWalk & walk, kernel::StreamSet * ends, kernel::StreamSet * covered,
                                     kernel::StreamSet * classes);

    // The text with the selected matches replaced (see searchReplacePipeline),
    // as the basis bits of the code units of the source (written to
    // result, if given), and, if requested, the region follows of the
    // result and those of the regions with a replacement, at the positions
    // of the code units.  With result, the text in its form (see
    // searchReplaceCodeUnitsPipeline: text is then result), and the follows at
    // the positions of its units.
    struct ReplacedText {
        kernel::StreamSet * text = nullptr;
        kernel::StreamSet * follows = nullptr;
        kernel::StreamSet * replaced = nullptr;
        // The bytes of UTF-8 of the text, where they are made too (see
        // searchReplaceCodeUnitsPipeline).
        kernel::StreamSet * bytes = nullptr;
    };
    ReplacedText replaceMatches(const PreparedSearchReplace & sr, bool follows, bool replaced,
                                kernel::StreamSet * result, kernel::PositionMap * positions = nullptr);
    // The same, in the code units of the search (target: written where it is
    // their basis bits, or where the rearrangement writes UTF-8; text, the
    // code units otherwise).
    ReplacedText replaceMatchesInCodeUnits(const PreparedSearchReplace & sr, bool follows, bool replaced,
                                           kernel::StreamSet * target, kernel::PositionMap * positions);
    // The references of a replacement assembled by rearranging the captures
    // of each match as the regions of a record (n references, between the
    // n + 1 literal pieces; the capture of reference j is j in marks, and
    // regionOrder[j] - 1 its rank in the text), from the text of the code
    // units.
    ReplacedText rearrangeReferences(const std::vector<std::u32string> & pieces, const std::vector<unsigned> & regionOrder,
                                     const SelectedMatches & m, kernel::StreamSet * marks, kernel::StreamSet * text,
                                     bool follows, bool replaced, kernel::StreamSet * result,
                                     kernel::StreamSet * utf8Out, kernel::PositionMap * positions);
    // The references of a replacement assembled by sorting each match (n
    // references, between the n + 1 literal pieces; capture[j], the capture
    // of reference j in marks, or -1 for the whole match), from the text of
    // the code units.
    ReplacedText sortReferences(const std::vector<std::u32string> & pieces, const std::vector<int> & capture,
                                const SelectedMatches & m, kernel::StreamSet * marks, kernel::StreamSet * text,
                                bool follows, bool replaced, kernel::StreamSet * result,
                                kernel::PositionMap * positions);

    // Mode determination + source preparation, run once before compiling.
    void ensurePrepared(re::RE *& re);

private:
    kernel::PipelineBuilder & mPB;
    RE_CompilerContext mCtxt;
    re::RE * mRE = nullptr;
    // The RE with its hard lookaheads named (see ReversedLookaheadNamer) and
    // as compiled, while the ends of its matches are (see reversalMask), and
    // the lookaheads whose starts are found only where these RE test them.
    re::RE * mNamedRE = nullptr;
    re::RE * mTestingRE = nullptr;
    bool mStashing = false;     // (in stashMasks)
    std::vector<std::string> mFilteredLookaheads;
    const ReversalStages * mReversalStages = nullptr;
    kernel::StreamSet * mReversalResults = nullptr;
    kernel::Scalar * mOverflowHandler = nullptr;
    void compileTestedEnds(kernel::StreamSet * ends);
    // The names of the externals computed by the mode passes: the classes
    // and the string classes (see applyModePasses and ExternalPlan).
    std::set<std::string> mNamedClasses;
    std::set<std::string> mNamedStringClasses;
    // The references named (see re::FixedReferenceTransformer).
    std::map<std::string, re::FixedReferenceTransformer::Compared> mReferences;

    bool mHaveSourceContext;
    RE_context mSourceContext;
    RE_ModeOptions mModeOptions;
    std::vector<std::string> mOtherModes;       // see PreparedRE::otherModes
    bool mPrepared;
    bool mHaveMode;
    RE_Mode mMode;
    kernel::StreamSet * mLineBreakHint;
    kernel::StreamSet * mU8IndexHint;
    bool mUsesUnicodeIndexing;
    kernel::StreamSet * mU8Index;
    kernel::StreamSet * mFinalMatchStarts;
    kernel::StreamSet * mFinalMatchFollows;
    kernel::StreamSet * mCodeUnitBasis = nullptr;
    // Was the text extended by one position, as one match region (see
    // ensurePrepared), or past the last of the client's regions (see
    // RE_context::followsPastText)?
    bool mTextExtended = false;
    // The position the text is extended by, if it is.
    kernel::StreamSet * mTextEnd = nullptr;
    // With full Unicode indexing of a source of UTF-8 whose index is made
    // with the line breaks (setLineBreakStream, UnterminatedLineAtEOF::Add1):
    // the character the index adds after the text when its last line is
    // unterminated (a U+0000 of the codepoints), which a search and replace
    // drops, as it drops mTextEnd (see selectMatches).
    kernel::StreamSet * mIndexEnd = nullptr;
    bool mIndexExtended = false;
    // Extend the text without match regions in any case (see ensurePrepared).
    bool mExtendText = false;
    // The pipeline needs the codepoints of the text (the text of a
    // replacement), which a multiplexed basis does not give.
    bool mNeedsCodepoints = false;
    bool mMultiplexed = false;
    std::string mMultiplexingFailure;
    bool mPlanHidden = false;
    // (See PreparedRE::clusters and notClusters.)
    const cc::ClusterAlphabet * mClusters = nullptr;
    std::string mNotClusters;
    std::string mNotClusterUnits;
};

//
// Create the kernels and pipeline necessary for any Unicode boundary or codepoint property.
// BasisBits may either be 8 basis streams for UTF-8 or 21 streams for Unicode.
// In the case of UTF-8, u8index is required as the IndexStream.
// The boundaries \b{g} and \b{w} are those of each match region as a text of its
// own, if regions are given: a region begins and ends with a boundary (rules GB1,
// GB2, WB1 and WB2), and the characters outside it have no effect.
//
void UnicodePropertyLogic(kernel::PipelineBuilder & P, re::PropertyExpression * pe,
                          kernel::StreamSet * BasisBits, kernel::StreamSet * IndexStream,
                          kernel::StreamSet * PropertyStream,
                          kernel::StreamSet * MatchStarts = nullptr, kernel::StreamSet * MatchFollows = nullptr);
void UnicodePropertyLogic(kernel::PipelineBuilder & P, re::PropertyExpression * pe,
                          kernel::StreamSet * BasisBits, kernel::StreamSet * PropertyStream);

//
// The grapheme cluster index of a text of one position per character: the last
// character of each extended grapheme cluster (UAX #29), as UTF8_index marks the
// last code unit of each character.
//
// The text is given as it is to RE_PipelineBuilder, with a source of &cc::Unicode, or
// of the codes of a cc::MultiplexedAlphabet of Unicode, made with the CCs of
// graphemeClusterCCs() among others.  (Its externals and its text mask are not used.)
//   - With match regions, each region is a text of its own, which begins and ends with
//     a boundary.  The region follows are in the index too, so that they are kept in a
//     filter by it, and it has the positions of the follows.  The positions outside the
//     regions may or may not be in the index, other than the one before a region,
//     which is.
//   - Without, the text is one region, and the index has the positions of the source.
//
void GraphemeClusterIndex(kernel::PipelineBuilder & P, const RE_context & text, kernel::StreamSet * Index);
std::vector<re::CC *> graphemeClusterCCs();
