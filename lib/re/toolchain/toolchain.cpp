/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/toolchain/toolchain.h>

#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>

using namespace llvm;

namespace re {

codegen::OptionCategory RE_Options("Regular Expression Options",
    "These options control regular expression parsing and interpretation.", codegen::OptionCategory::Tier::User, codegen::OptionCategory::RegularExpressionRank);

bool IgnoreCaseFlag;
static cl::opt<bool, true> IgnoreCaseOption("i", cl::location(IgnoreCaseFlag), cl::desc("Ignore case distinctions in the pattern and the file."), cl::cat(re::RE_Options), cl::Grouping);
static cl::alias IgnoreCaseAlias("ignore-case", cl::desc("Alias for -i"), cl::aliasopt(IgnoreCaseOption), cl::cat(re::RE_Options));

static cl::bits<RE_PrintFlags>
    PrintOptions(cl::desc("Regular expression passes to print"),
                 cl::values(clEnumVal(ShowREs, "Show parsed regular expressions and transformations that change them"),
                            clEnumVal(ShowAllREs, "Print all regular expression passes"),
                            clEnumVal(ShowPlan, "Show the plan of the regular expression engine for each pipeline: "
                                      "the strategies chosen, and why others do not apply")), cl::cat(codegen::JIT_InfoOptions));

static cl::bits<RE_AlgorithmFlags>
    AlgorithmOptions(cl::values(clEnumVal(DisableLog2BoundedRepetition, "disable log2 optimizations for bounded repetition of bytes"),
                              clEnumVal(DisableMatchStar, "disable MatchStar optimization"),
                              clEnumVal(DisableCharacteristicStar, "repeat R* by a loop, not a MatchStar over a characteristic subexpression of R or through a mask")), cl::cat(codegen::RE_EngineOptions));

static cl::opt<bool> UnicodeLevel2("U2", cl::desc("Enable Unicode Level matching under canonical and compatible (?K) equivalence."), 
    cl::Hidden, cl::cat(RE_Options));

static thread_local unsigned QuietPrintingDepth = 0;

QuietREPrinting::QuietREPrinting() {
    QuietPrintingDepth++;
}

QuietREPrinting::~QuietREPrinting() {
    QuietPrintingDepth--;
}

bool LLVM_READONLY PrintOptionIsSet(RE_PrintFlags flag) {
    return (QuietPrintingDepth == 0) && PrintOptions.isSet(flag);
}

bool LLVM_READONLY AlgorithmOptionIsSet(RE_AlgorithmFlags flag) {
    return AlgorithmOptions.isSet(flag);
}

bool LLVM_READONLY UnicodeLevel2IsSet() {
    return UnicodeLevel2;
}

const int DefaultIfInsertionGap = 3;
int IfInsertionGap;
static cl::opt<int, true>
    IfInsertionGapOption("if-insertion-gap",  cl::location(IfInsertionGap), cl::init(DefaultIfInsertionGap),
                         cl::desc("Minimum number of nonempty elements between inserted if short-circuit tests"),
                         cl::cat(codegen::RE_EngineOptions));

unsigned FilteredRepetitionThreshold;
static cl::opt<unsigned, true>
    FilteredRepetitionThresholdOption("filtered-rep-threshold", cl::location(FilteredRepetitionThreshold), cl::init(64),
                                      cl::desc("The bound from which a repetition with a characteristic subexpression "
                                               "is bounded in the positions of its matches (0: never)"),
                                      cl::cat(codegen::RE_EngineOptions));

const unsigned DefaultMaxFixedRepetitionLength = 8;
unsigned MaxFixedRepetitionLength;
static cl::opt<unsigned, true>
    MaxFixedRepetitionLengthOption("max-fixed-repetition-length", cl::location(MaxFixedRepetitionLength),
                                   cl::init(DefaultMaxFixedRepetitionLength),
                                   cl::desc("The largest fixed length of a repeated expression without a characteristic "
                                            "subexpression bounded in log2 steps by positions modulo its length "
                                            "(greater lengths: by doubling)"),
                                   cl::cat(codegen::RE_EngineOptions));

unsigned MaxRepetitionExpansion;
static cl::opt<unsigned, true>
    MaxRepetitionExpansionOption("max-repetition-expansion", cl::location(MaxRepetitionExpansion), cl::init(10),
                                 cl::desc("The largest number of copies made of an expression by bounded repetitions "
                                          "that are neither of a fixed length nor with a characteristic subexpression "
                                          "(nested ones multiply); more is an error (0: no limit)"),
                                 cl::cat(codegen::RE_EngineOptions));

unsigned MaxAtomicGroupCopies;
static cl::opt<unsigned, true>
    MaxAtomicGroupCopiesOption("max-atomic-group-copies", cl::location(MaxAtomicGroupCopies), cl::init(2),
                        cl::desc("The most copies that the bounded repetitions with choices in atomic groups are expanded to, in all "
                                 "(0: no limit)"), cl::cat(codegen::RE_EngineOptions));

unsigned MaxAtomicGroupSize;
static cl::opt<unsigned, true>
    MaxAtomicGroupSizeOption("max-atomic-group-size", cl::location(MaxAtomicGroupSize), cl::init(60),
                             cl::desc("The largest total size of the lookaheads and copies for the choices within atomic "
                                      "groups, in character classes and strings; more is an error (0: no limit)"),
                             cl::cat(codegen::RE_EngineOptions));

unsigned MaxStarHeight;
static cl::opt<unsigned, true>
    MaxStarHeightOption("max-star-height", cl::location(MaxStarHeight), cl::init(5),
                        cl::desc("The largest nesting depth of repetitions in a regular expression, once "
                                 "simplified; more is an error (0: no limit)"),
                        cl::cat(codegen::RE_EngineOptions));

unsigned MaxLog2RepetitionSteps;
static cl::opt<unsigned, true>
    MaxLog2RepetitionStepsOption("max-log2-repetition-steps", cl::location(MaxLog2RepetitionSteps), cl::init(20),
                                 cl::desc("The most log2 steps in which bounded repetitions may be counted: 20 for a "
                                          "bound of 1048576 (those of nested ones add up); more is an error "
                                          "(0: no limit)"),
                                 cl::cat(codegen::RE_EngineOptions));

unsigned ReverseRegionLimit;
static cl::opt<unsigned, true>
    ReverseRegionLimitOption("reverse-region-limit", cl::location(ReverseRegionLimit), cl::init(1000),
                             cl::desc("Maximum length of the regions (between characters the regular expression "
                                      "cannot match, and line breaks) that it reverses to match backward"),
                             cl::cat(codegen::RE_EngineOptions));

ReversalFilterMode ReversalFilter;
static cl::opt<ReversalFilterMode, true>
    ReversalFilterOption("reversal-filter", cl::location(ReversalFilter), cl::init(ReversalFilterMode::Windows),
                         cl::desc("The text reversed for the lookaheads of a regular expression matched backward"),
                         cl::values(clEnumValN(ReversalFilterMode::None, "none", "all of the text"),
                                    clEnumValN(ReversalFilterMode::Regions, "regions", "the lines that match with "
                                               "these lookaheads relaxed"),
                                    clEnumValN(ReversalFilterMode::Windows, "windows", "from the positions where the "
                                               "lookaheads are tested (default)")),
                         cl::cat(codegen::RE_EngineOptions));

ReversalMethodMode ReversalMethod;
static cl::opt<ReversalMethodMode, true>
    ReversalMethodOption("reversal", cl::location(ReversalMethod), cl::init(ReversalMethodMode::Auto),
                         cl::desc("How the text is reversed for the lookaheads of a regular expression matched backward"),
                         cl::values(clEnumValN(ReversalMethodMode::Auto, "auto", "region, then whole for a text with a longer "
                                               "region (default)"),
                                    clEnumValN(ReversalMethodMode::Region, "region", "each region in place, within "
                                               "--reverse-region-limit"),
                                    clEnumValN(ReversalMethodMode::Whole, "whole", "the whole text, in passes before "
                                               "the search, with no limit of length (icgrep, grepcsv)")),
                         cl::cat(codegen::RE_EngineOptions));

uint64_t WholeTextReversalLimit;
static cl::opt<uint64_t, true>
    WholeTextReversalLimitOption("whole-text-reversal-limit", cl::location(WholeTextReversalLimit), cl::init(0),
                                 cl::desc("Maximum memory, in bytes, for the streams of a text kept by "
                                          "whole-text reversal (0: half of the physical memory)"),
                                 cl::value_desc("bytes"), cl::cat(codegen::RE_EngineOptions));

CaptureReplaceMode CaptureReplace;
static cl::opt<CaptureReplaceMode, true>
    CaptureReplaceOption("capture-replace", cl::location(CaptureReplace), cl::init(CaptureReplaceMode::Auto),
                         cl::desc("How a search and replace assembles the references to captures of its replacement"),
                         cl::values(clEnumValN(CaptureReplaceMode::Auto, "auto", "in place, by rotation, else by "
                                               "sorting each match (default)"),
                                    clEnumValN(CaptureReplaceMode::Sort, "sort", "by sorting each match, wherever "
                                               "that applies"),
                                    clEnumValN(CaptureReplaceMode::Rearrange, "rearrange", "by rearranging the "
                                               "captures of each match as the regions of a record, wherever "
                                               "that applies")),
                         cl::cat(codegen::RE_EngineOptions));

MultiplexMode Multiplexing;
static cl::opt<MultiplexMode, true>
    MultiplexingOption("re-multiplex", cl::location(Multiplexing), cl::init(MultiplexMode::Auto),
                       cl::desc("Match over the codes of a multiplexed alphabet of the character classes of a "
                                "regular expression, rather than the 21-bit Unicode basis"),
                       cl::values(clEnumValN(MultiplexMode::Off, "off", "never"),
                                  clEnumValN(MultiplexMode::Auto, "auto", "where the regular expression allows it "
                                             "and its codes need at most --multiplexed-stream-limit streams (default)"),
                                  clEnumValN(MultiplexMode::Force, "force", "wherever the regular expression allows it")),
                       cl::cat(codegen::RE_EngineOptions));

ModeCostsOf ModeCosts;
static cl::opt<ModeCostsOf, true>
    ModeCostsOption("re-mode-costs", cl::location(ModeCosts), cl::init(ModeCostsOf::Host),
                    cl::desc("The machine by whose costs the indexing mode of a regular expression is chosen"),
                    cl::values(clEnumValN(ModeCostsOf::Host, "host", "this one, or the one below most like it (default)"),
                               clEnumValN(ModeCostsOf::AVX512, "avx512", "x86-64 with AVX-512 and BMI2"),
                               clEnumValN(ModeCostsOf::AVX2, "avx2", "x86-64 with AVX2 and BMI2"),
                               clEnumValN(ModeCostsOf::SSE2, "sse2", "x86-64 with blocks of 128 bits, or without BMI2"),
                               clEnumValN(ModeCostsOf::ARM, "arm", "ARM"),
                               clEnumValN(ModeCostsOf::None, "none", "no costs: byte mode if it can match the regular "
                                          "expression, or else the UTF-8 indexed mode")),
                    cl::cat(codegen::RE_EngineOptions));

unsigned MultiplexedStreamLimit;
static cl::opt<unsigned, true>
    MultiplexedStreamLimitOption("multiplexed-stream-limit", cl::location(MultiplexedStreamLimit), cl::init(8),
                                 cl::desc("With --re-multiplex=auto, the most streams of multiplexed codes used in "
                                          "place of the 21-bit Unicode basis"),
                                 cl::cat(codegen::RE_EngineOptions));

GraphemeIndexingMode GraphemeIndexing;
static cl::opt<GraphemeIndexingMode, true>
    GraphemeIndexingOption("grapheme-indexing", cl::location(GraphemeIndexing), cl::init(GraphemeIndexingMode::Off),
                           cl::desc("How regular expressions in grapheme mode, (?g), are matched"),
                           cl::values(clEnumValN(GraphemeIndexingMode::Off, "off", "over characters, with the "
                                                 "boundaries of the grapheme clusters (default)"),
                                      clEnumValN(GraphemeIndexingMode::Index, "index", "over characters, with an index "
                                                 "of the grapheme clusters, where the regular expression allows it, "
                                                 "or else as cluster"),
                                      clEnumValN(GraphemeIndexingMode::Cluster, "cluster", "over grapheme clusters, "
                                                 "where the regular expression allows it (icgrep, grepcsv)")),
                           cl::cat(codegen::RE_EngineOptions));

std::string AnnotateWithREflags(std::string name) {
    if (re::AlgorithmOptionIsSet(re::DisableMatchStar)) {
        name += "-MatchStar";
    }
    if (re::AlgorithmOptionIsSet(re::DisableCharacteristicStar)) {
        name += "-csastar";
    }
    if (re::AlgorithmOptionIsSet(re::DisableLog2BoundedRepetition)) {
        name += "-log2rep";
    }
    if (IfInsertionGap != DefaultIfInsertionGap) {
        name += "+ifGap="+std::to_string(IfInsertionGap);
    }
    if (MaxFixedRepetitionLength != DefaultMaxFixedRepetitionLength) {
        name += "+fixedRep="+std::to_string(MaxFixedRepetitionLength);
    }
    return name;
}

} // namespace re
