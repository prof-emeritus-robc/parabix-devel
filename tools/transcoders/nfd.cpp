/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <cstdio>
#include <vector>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/IR/Module.h>
#include <re/adt/re_name.h>
#include <re/adt/re_re.h>
#include <pablo/pablo.h>
#include <pablo/bixnum/bixnum.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/deletion.h>
#include <kernel/streamutils/focused_transform.h>
#include <kernel/streamutils/pdep_kernel.h>
#include <kernel/streamutils/run_replace.h>
#include <kernel/streamutils/run_index.h>
#include <kernel/streamutils/sentinel.h>
#include <kernel/streamutils/sorting.h>
#include <kernel/streamutils/stream_shift.h>
#include <kernel/streamutils/string_insert.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/bitwise/bixnum_kernel.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/unicode/charclasses.h>
#include <kernel/unicode/normalization/normalization.h>
#include "decomposition_modes.h"
#include <kernel/unicode/utf8gen.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/unicode/utf8_wellformed.h>
#include <kernel/unicode/UCD_property_kernel.h>
#include <re/adt/re_name.h>
#include <re/cc/cc_kernel.h>
#include <re/cc/cc_compiler.h>
#include <re/cc/cc_compiler_target.h>
#include <re/unicode/resolve_properties.h>
#include <string>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <fcntl.h>
#include <iostream>
#include <kernel/pipeline/driver/cpudriver.h>
#include <ucd/algo/normalization.h>
#include <ucd/core/unicode_set.h>
#include <ucd/data/PropertyAliases.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <ucd/utf/utf_compiler.h>
#include <re/toolchain/toolchain.h>
#include <kernel/core/streamsetptr.h>

using namespace kernel;
using namespace llvm;
using namespace pablo;

//  These declarations are for command line processing.
//  See the LLVM CommandLine Library Manual https://llvm.org/docs/CommandLine.html
static codegen::OptionCategory NFD_Options("nfd Options", "");
static codegen::OptionCategory NFD_ImplOptions("nfd Implementation Options", "", codegen::OptionCategory::Tier::Developer);
static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::cat(NFD_Options));
static toolio::RegisterInputOptions InputOptions;
static toolio::RegisterOutputOptions OutputOptions;
//  Aliases for the Focused Transform Options (-reintegrate, -unmodified-filter).
static cl::opt<bool> ByteMerging("ByteMerging", cl::desc("Same as --reintegrate=byte-spread"), cl::init(false), cl::cat(NFD_ImplOptions), cl::Hidden);
static cl::opt<bool> ByteReplace("ByteReplace", cl::desc("Same as --reintegrate=byte-replace"), cl::init(false), cl::cat(NFD_ImplOptions), cl::Hidden);
static cl::opt<bool> RunFiltering("RunFilter", cl::desc("Same as --unmodified-filter=run (with byte-spread reintegration unless another is given)"), cl::init(false), cl::cat(NFD_ImplOptions), cl::Hidden);
static cl::opt<bool> RunMerging("RunMerge", cl::desc("Same as --reintegrate=run"), cl::init(false), cl::cat(NFD_ImplOptions), cl::Hidden);
static cl::opt<bool> RunReplacement("RunReplace", cl::desc("Same as -RunFilter -RunMerge"), cl::init(false), cl::cat(NFD_ImplOptions), cl::Hidden);
static cl::opt<int> SeparatedPipelineStages("SeparatedPipelineStages", cl::desc("Use multiple separated pipeline stages"), cl::init(0), cl::cat(NFD_ImplOptions));
static cl::opt<bool> FilterViolations("FilterViolations", cl::desc("Only include reorderable sequences in work items if they are misordered or start with a decomposable character"), cl::init(false), cl::cat(NFD_ImplOptions));
static cl::opt<bool> UseIndexedShiftBack("IndexedShiftBack", cl::desc("Use IndexedShiftBack in place of Filter/Spread combination"), cl::init(false), cl::cat(NFD_ImplOptions));
static cl::opt<bool> UseLayers("UseLayers", cl::desc("Same as --focus-layers=filter"), cl::init(false), cl::cat(NFD_ImplOptions), cl::Hidden);

#define SHOW_STREAM(name) if (codegen::EnableIllustrator) P.captureBitstream(#name, name)
#define SHOW_BIXNUM(name) if (codegen::EnableIllustrator) P.captureBixNum(#name, name)
#define SHOW_BYTES(name) if (codegen::EnableIllustrator) P.captureByteData(#name, name)

//  The source: the input made well-formed UTF-8 (see kernel::WellFormedUTF8 and
//  --utf8-errors), as basis bits and bytes.
void source_input_stage(PipelineBuilder & P, Scalar *const fileDescriptor, StreamSet * ByteStream, StreamSet * BasisBits) {
    P.SetStageLabel("source");

    StreamSet * const InputBytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<FDSourceKernel>(P.getInputScalar("useMMap"), fileDescriptor, InputBytes);
    StreamSet * const InputBasis = P.CreateStreamSet(8, 1);
    Selected_S2P(P, InputBytes, InputBasis);
    WellFormedUTF8(P, InputBasis, BasisBits);
    P.CreateKernelCall<P2SKernel>(BasisBits, ByteStream);
    SHOW_BIXNUM(BasisBits);
}

//  With --utf8-errors=abort-on-error, the input is processed up to its first
//  ill-formed UTF-8: the error is reported, with its offset.
static bool reportUTF8Abort(size_t offset, const std::string & name) {
    llvm::errs() << toolio::programName() << ": " << name << ": ill-formed UTF-8 at byte " << offset
                 << ": the input after it is not processed (--utf8-errors=abort-on-error)\n";
    return true;
}

static bool reportUTF8Abort(const toolio::Input & in) {
    size_t offset = 0;
    return codegen::UTF8Errors == codegen::UTF8ErrorMode::Abort && UTF8_FileError(in.fd, in.useMMap, offset) &&
           reportUTF8Abort(offset, in.name);
}


typedef void (*SourceInputFunctionType)(StreamSetPtr &, StreamSetPtr &, uint32_t useMMap, uint32_t fd);

SourceInputFunctionType source_input_pipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver,
                            Output<streamset_t>("ByteStream", 1, 8, ReturnedBuffer(1)),
                            Output<streamset_t>("BasisBits", 8, 1, ReturnedBuffer(1)),
                            Input<uint32_t>("useMMap"),
                            Input<uint32_t>("inputFileDecriptor")
                            );
    Scalar * fileDescriptor = P.getInputScalar("inputFileDecriptor");

    StreamSet * const ByteStream = P.getOutputStreamSet("ByteStream");
    StreamSet * const BasisBits = P.getOutputStreamSet("BasisBits");
    source_input_stage(P, fileDescriptor, ByteStream, BasisBits);
    return P.compile();
}

//  The focused-transform options of nfd: the library options with the earlier nfd
//  options as aliases.
static FocusOptions NFD_FocusOptions() {
    FocusOptions options = FocusOptions::fromCommandLine();
    if (RunReplacement) {
        RunFiltering = RunMerging = true;
    }
    if (RunFiltering) {
        options.UnmodifiedFilter = UnmodifiedFilterMode::Run;
    }
    if (RunMerging) {
        options.Reintegration = ReintegrationMode::Run;
    } else if (ByteReplace) {
        options.Reintegration = ReintegrationMode::ByteReplace;
    } else if ((ByteMerging || RunFiltering) && options.Reintegration == ReintegrationMode::Bit) {
        options.Reintegration = ReintegrationMode::ByteSpread;
    }
    return options;
}

//  The form of the source the reintegration stage takes: bytes or basis bits.
static bool ReintegratesBytes() {
    return NFD_FocusOptions().Reintegration != ReintegrationMode::Bit;
}

typedef void (*NFD_FilterFunctionType)(const StreamSetPtr &, const StreamSetPtr &, StreamSetPtr &, StreamSetPtr &, StreamSetPtr &);

NFD_FilterFunctionType NFD_filter_pipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver,
                            Input<streamset_t>("ByteStream", 1, 8),
                            Input<streamset_t>("BasisBits", 8, 1),
                            Output<streamset_t>("WorkSelectionMask", 1, 1, ReturnedBuffer(1)),
                            Output<streamset_t>("FinalWorkPlacementMask", 1, 1, ReturnedBuffer(1)),
                            Output<streamset_t>("WorkingBasis", 8, 1, ReturnedBuffer(1))
                            );
    NFD_PipelineBuilder NFD_builder(P);
    const auto NFD = NFD_FocusedTransform(NFD_builder, NFD_FocusOptions());
    StreamSet * const BasisBits = P.getInputStreamSet("BasisBits");
    StreamSet * const WorkSelectionMask = P.getOutputStreamSet("WorkSelectionMask");
    StreamSet * const FinalWorkPlacementMask = P.getOutputStreamSet("FinalWorkPlacementMask");
    StreamSet * const WorkingBasis = P.getOutputStreamSet("WorkingBasis");

    NFD.focus(P, BasisBits, WorkSelectionMask);
    NFD.filter(P, P.getInputStreamSet("ByteStream"), BasisBits, WorkSelectionMask, WorkingBasis);
    if (UseLayers || NFD.getOptions().layerAfter(FocusStage::Filter)) {
        P.InsertPhaseBoundary();
    }
    NFD.placement(P, BasisBits, WorkSelectionMask, FinalWorkPlacementMask);
    return P.compile();
}

typedef void (*NFD_TransformFunctionType)(const StreamSetPtr &, StreamSetPtr &);

NFD_TransformFunctionType NFD_transform_pipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver,
                            Input<streamset_t>("WorkingBasis", 8, 1),
                            Output<streamset_t>("TransformedBasis", 8, 1, ReturnedBuffer(1))
                            );
    NFD_PipelineBuilder NFD_builder(P);
    const auto NFD = NFD_FocusedTransform(NFD_builder, NFD_FocusOptions());
    NFD.transform(P, P.getInputStreamSet("WorkingBasis"), P.getOutputStreamSet("TransformedBasis"));
    return P.compile();
}

typedef void (*CombinedWorkFunctionType)(StreamSetPtr &, StreamSetPtr &, StreamSetPtr &, StreamSetPtr &, uint32_t useMMap, uint32_t fd);

CombinedWorkFunctionType generate_combined_work_pipeline(CPUDriver & driver) {
    const bool bytes = ReintegratesBytes();
    auto P = CreatePipeline(driver,
                            Output<streamset_t>("WorkSelectionMask", 1, 1, ReturnedBuffer(1)),
                            Output<streamset_t>("FinalWorkPlacementMask", 1, 1, ReturnedBuffer(1)),
                            // the source data in the form generate_output_pipeline expects
                            Output<streamset_t>("Source", bytes ? 1 : 8, bytes ? 8 : 1, ReturnedBuffer(1)),
                            Output<streamset_t>("TransformedBasis", 8, 1, ReturnedBuffer(1)),
                            Input<uint32_t>("useMMap"),
                            Input<uint32_t>("inputFileDecriptor")
                            );
    NFD_PipelineBuilder NFD_builder(P);
    const auto NFD = NFD_FocusedTransform(NFD_builder, NFD_FocusOptions());
    Scalar * fileDescriptor = P.getInputScalar("inputFileDecriptor");

    StreamSet * const WorkSelectionMask = P.getOutputStreamSet("WorkSelectionMask");
    StreamSet * const FinalWorkPlacementMask = P.getOutputStreamSet("FinalWorkPlacementMask");
    StreamSet * const Source = P.getOutputStreamSet("Source");
    StreamSet * const TransformedBasis = P.getOutputStreamSet("TransformedBasis");

    StreamSet * const ByteStream = bytes ? Source : P.CreateStreamSet(1, 8);
    StreamSet * const BasisBits = bytes ? P.CreateStreamSet(8, 1) : Source;
    source_input_stage(P, fileDescriptor, ByteStream, BasisBits);

    NFD.focus(P, BasisBits, WorkSelectionMask);
    StreamSet * const WorkingBasis = NFD.filter(P, ByteStream, BasisBits, WorkSelectionMask);
    NFD.placement(P, BasisBits, WorkSelectionMask, FinalWorkPlacementMask);
    NFD.transform(P, WorkingBasis, TransformedBasis);
    return P.compile();
}

typedef void (*OutputAssemblyFunctionType)(const StreamSetPtr &, const StreamSetPtr &, const StreamSetPtr &, const StreamSetPtr &, uint32_t outputFD);

OutputAssemblyFunctionType generate_output_pipeline(CPUDriver & driver) {
    const bool bytes = ReintegratesBytes();
    auto P = CreatePipeline(driver,
                            Input<streamset_t>("WorkSelectionMask", 1, 1),
                            Input<streamset_t>("FinalWorkPlacementMask", 1, 1),
                            Input<streamset_t>("Source", bytes ? 1 : 8, bytes ? 8 : 1),
                            Input<streamset_t>("TransformedBasis", 8, 1),
                            Input<uint32_t>("outputFD")
                            );
    NFD_PipelineBuilder NFD_builder(P);
    const auto NFD = NFD_FocusedTransform(NFD_builder, NFD_FocusOptions());
    StreamSet * const Source = P.getInputStreamSet("Source");
    StreamSet * const OutputBytes = NFD.reintegrate(P, P.getInputStreamSet("WorkSelectionMask"),
                                                    P.getInputStreamSet("FinalWorkPlacementMask"),
                                                    bytes ? Source : nullptr, bytes ? nullptr : Source,
                                                    P.getInputStreamSet("TransformedBasis"));
    P.CreateKernelCall<FDSinkKernel>(P.getInputScalar("outputFD"), OutputBytes);
    return P.compile();
}

typedef void (*XfrmFunctionType)(uint32_t useMMap, uint32_t fd, uint32_t outputFD);

XfrmFunctionType generate_unitary_pipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<uint32_t>("useMMap"), Input<uint32_t>("inputFileDecriptor"), Input<uint32_t>("outputFD"));
    NFD_PipelineBuilder NFD_builder(P);
    const auto NFD = NFD_FocusedTransform(NFD_builder, NFD_FocusOptions());
    Scalar * fileDescriptor = P.getInputScalar("inputFileDecriptor");

    StreamSet * ByteStream = P.CreateStreamSet(1, 8);
    StreamSet * const BasisBits = P.CreateStreamSet(8, 1);
    source_input_stage(P, fileDescriptor, ByteStream, BasisBits);

    StreamSet * OutputBytes = DecompositionModes(P, NFD_builder, UCD::DecompositionOptions::NFD, NFD.getOptions(), ByteStream, BasisBits);
    if (OutputBytes == nullptr) OutputBytes = NFD.build(P, ByteStream, BasisBits);
    P.CreateKernelCall<FDSinkKernel>(P.getInputScalar("outputFD"), OutputBytes);
    return P.compile();
}


int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&NFD_Options, &DecompositionModeOptions(), &toolio::InputOutputOptions, &codegen::InputErrorOptions, &FocusedTransformOptions(), &NormalizationOptions(), &codegen::JIT_InfoOptions, &codegen::InstrumentationOptions});
    toolio::Input in;
    if (!toolio::openInput(inputFile, in) || !toolio::openOutput()) {
        return 1;
    }
    if (UseIndexedShiftBack) FilterViolations = true;
    if (SeparatedPipelineStages == 4 && (UseLayers || NFD_FocusOptions().layerAfter(FocusStage::Filter)) &&
            NFD_FocusOptions().FocusFilter != FocusFilterMode::Bit) {
        // With a phase boundary, a filter stage that reads the ByteStream input of the
        // filter pipeline makes the pipeline compiler report a cycle.
        llvm::report_fatal_error("-SeparatedPipelineStages=4 with --focus-layers=filter requires --focus-filter=bit");
    }
    CPUDriver driver("NFD_function");
    bool aborted = false;
    if (SeparatedPipelineStages == 2) {
        CombinedWorkFunctionType working_stages = generate_combined_work_pipeline(driver);
        kernel::StreamSetPtr WorkSelectionMask;
        kernel::StreamSetPtr FinalWorkPlacementMask;
        kernel::StreamSetPtr Source;
        kernel::StreamSetPtr TransformedBasis;
        working_stages(WorkSelectionMask, FinalWorkPlacementMask, Source, TransformedBasis, in.useMMap, in.fd);
        aborted = reportUTF8Abort(in);
        toolio::closeInput(in);

        OutputAssemblyFunctionType stage3 = generate_output_pipeline(driver);
        stage3(WorkSelectionMask, FinalWorkPlacementMask, Source, TransformedBasis, toolio::outputFD());
    } else if (SeparatedPipelineStages == 4) {
        SourceInputFunctionType stage0 = source_input_pipeline(driver);
        kernel::StreamSetPtr ByteStream;
        kernel::StreamSetPtr BasisBits;
        stage0(ByteStream, BasisBits, in.useMMap, in.fd);
        aborted = reportUTF8Abort(in);
        toolio::closeInput(in);

        NFD_FilterFunctionType stage1 = NFD_filter_pipeline(driver);
        kernel::StreamSetPtr WorkSelectionMask;
        kernel::StreamSetPtr FinalWorkPlacementMask;
        kernel::StreamSetPtr WorkingBasis;
        stage1(ByteStream, BasisBits, WorkSelectionMask, FinalWorkPlacementMask, WorkingBasis);

        NFD_TransformFunctionType stage2 = NFD_transform_pipeline(driver);
        kernel::StreamSetPtr TransformedBasis;
        stage2(WorkingBasis, TransformedBasis);

        OutputAssemblyFunctionType stage3 = generate_output_pipeline(driver);
        stage3(WorkSelectionMask, FinalWorkPlacementMask, ReintegratesBytes() ? ByteStream : BasisBits, TransformedBasis, toolio::outputFD());
    } else {
        XfrmFunctionType fn = generate_unitary_pipeline(driver);
        fn(in.useMMap, in.fd, toolio::outputFD());
        aborted = reportUTF8Abort(in);
        toolio::closeInput(in);
    }
    return (toolio::finishOutput() && !aborted) ? 0 : 1;
}
