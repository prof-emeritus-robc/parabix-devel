/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  masked_replace: a search and replace within a text mask (RE_context::
//  textMask) on a UTF-8 file, for comparison of the engine's modes
//  (masked_replace_test.py).  The text mask is the spans of the matches of
//  -mask CLASS (the same bit at every code unit of a character); the matches
//  of -e PATTERN, whose text must lie within the mask while their contexts see
//  the whole text, are replaced by -r REPLACEMENT.  The search is prepared in
//  the mode the engine chooses for it, or with -force-unicode-indexing, with
//  full Unicode indexing.  With -lines, the file is divided into lines (match
//  regions).
//
//  Output: the text with the matches replaced; on stderr, the mode of the
//  search ("mode: byte", "mode: UTF-8 indexed" or "mode: Unicode indexed").
//  Exit 2 if the engine does not support the search within a text mask.

#include <kernel/basis/p2s_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/util/linebreak_kernel.h>
#include <re/parse/parser.h>
#include <re/parse/replacement_parser.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/raw_ostream.h>
#include <fcntl.h>
#include <unistd.h>

using namespace llvm;
using namespace kernel;

static codegen::OptionCategory maskedReplaceOptions("masked_replace Options", "masked_replace options.");
static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(maskedReplaceOptions));
static cl::opt<std::string> pattern("e", cl::desc("The search pattern"), cl::Required, cl::cat(maskedReplaceOptions));
static cl::opt<std::string> replacementText("r", cl::desc("The replacement"), cl::init(""), cl::cat(maskedReplaceOptions));
static cl::opt<std::string> maskClass("mask", cl::desc("The characters of the text mask (an RE of one character)"),
                                      cl::Required, cl::cat(maskedReplaceOptions));
static cl::opt<bool> forceUnicode("force-unicode-indexing", cl::desc("Prepare the search with full Unicode indexing"),
                                  cl::cat(maskedReplaceOptions));
static cl::opt<bool> noMask("nomask", cl::desc("Without the text mask (for comparison)"), cl::cat(maskedReplaceOptions));
static cl::opt<bool> lines("lines", cl::desc("With match regions (lines)"), cl::cat(maskedReplaceOptions));

typedef void (*MaskedReplaceFunctionType)(uint32_t fd);

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&maskedReplaceOptions, codegen::codegen_flags()});
    re::RE * const search = re::RE_Parser::parse(pattern);
    std::string error;
    re::RE * const replacement = re::parseReplacement(replacementText, search, error);
    if (replacement == nullptr) {
        errs() << "masked_replace: " << error << "\n";
        return 1;
    }
    RE_ModeOptions opts;
    opts.reversal = false;
    opts.forceUnicodeIndexing = forceUnicode;
    const PreparedSearchReplace sr = prepareSearchReplace(search, replacement, opts);
    const RE_Mode & mode = sr.search.mode;
    errs() << "mode: " << ((mode.indexAlphabet == &cc::Unicode) ? "Unicode indexed"
                          : (mode.lengthAlphabet == &cc::UTF8) ? "byte" : "UTF-8 indexed") << "\n";
    std::vector<PreconditionFailure> failures = checkPreconditions(sr, &cc::UTF8);
    for (PreconditionFailure & f : textMaskFailures(sr)) failures.push_back(std::move(f));
    if (!failures.empty()) {
        for (const PreconditionFailure & f : failures) errs() << "not supported: " << f.reason << "\n";
        return 2;
    }

    CPUDriver driver("masked_replace");
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"));
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ReadSourceKernel>(P.getInputScalar("fd"), bytes);
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(bytes, basis);
    StreamSet * breaks = nullptr;
    StreamSet * lineStarts = nullptr;
    if (lines) {
        breaks = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<UnixLinesKernelBuilder>(bytes, breaks, UnterminatedLineAtEOF::Add1);
        lineStarts = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<LineStartsKernel>(breaks, lineStarts);
    }
    //  The text mask: the spans of the characters of the class, at all of their
    //  code units.
    StreamSet * mask = P.CreateStreamSet(1, 1);
    {
        RE_PipelineBuilder engine(P, RE_context{&cc::UTF8, basis});
        StreamSet * const matches = P.CreateStreamSet(1, 1);
        engine.matchSpanPipeline(re::RE_Parser::parse(maskClass), matches, mask);
        if (engine.usesUnicodeIndexing()) {
            StreamSet * const spread = P.CreateStreamSet(1, 1);
            SpreadByMask(P, engine.getU8Index(), mask, spread);
            mask = spread;
        }
    }
    RE_context context{&cc::UTF8, basis, lineStarts, breaks};
    if (!noMask) context.textMask = mask;
    //  (The follow of the last line, without a line feed, is the position
    //  after the text: UnterminatedLineAtEOF::Add1.)
    context.followsPastText = lines;
    RE_PipelineBuilder engine(P, context);
    if (breaks) engine.setLineBreakStream(breaks);
    StreamSet * const result = P.CreateStreamSet(8, 1);
    engine.searchReplaceCodeUnitsPipeline(sr, result);
    StreamSet * const out = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(result, out);
    P.CreateKernelCall<StdOutKernel>(out);
    MaskedReplaceFunctionType fn = P.compile();
    const int fd = open(inputFile.c_str(), O_RDONLY);
    if (fd == -1) {
        errs() << "masked_replace: cannot open " << inputFile << "\n";
        return 1;
    }
    fn(fd);
    close(fd);
    return 0;
}
