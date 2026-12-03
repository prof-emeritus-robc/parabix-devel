/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  thai_break: ICU's Any-BreakInternal under Thai-Latin's filter, by the
//  bitstream kernels of kernel.unicode.thai (doc/thai-break-plan.md): the
//  UTF-8 input with a space inserted at each Thai word break.  For testing
//  the kernels against QA/thai_break_ref.py (QA/thai_break_check.py --tool).
//
//  Usage: thai_break [options] <input file>

#include <kernel/basis/p2s_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/unicode/thai/thai_break.h>
#include <llvm/Support/CommandLine.h>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>

using namespace llvm;
using namespace kernel;

static cl::OptionCategory thaiFlags("Command Flags", "thai_break options");
static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::cat(thaiFlags));
static toolio::RegisterInputOptions InputOptions;
static toolio::RegisterOutputOptions OutputOptions;

typedef void (*ThaiBreakFunctionType)(uint32_t useMMap, uint32_t fd, uint32_t outputFD);

static ThaiBreakFunctionType pipelineGen(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<uint32_t>{"useMMap"}, Input<uint32_t>{"fileDescriptor"}, Input<uint32_t>{"outputFD"});
    StreamSet * const ByteStream = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<FDSourceKernel>(P.getInputScalar("useMMap"), P.getInputScalar("fileDescriptor"), ByteStream);
    StreamSet * const Basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(ByteStream, Basis);
    StreamSet * const BasisOut = P.CreateStreamSet(8);
    ThaiBreakPipeline(P, ByteStream, Basis, BasisOut);
    StreamSet * const OutBytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(BasisOut, OutBytes);
    P.CreateKernelCall<FDSinkKernel>(P.getInputScalar("outputFD"), OutBytes);
    return P.compile();
}

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&thaiFlags, &toolio::InputOutputOptions, &codegen::JIT_InfoOptions,
                                                  &codegen::InstrumentationOptions});
    toolio::Input in;
    if (!toolio::openInput(inputFile, in) || !toolio::openOutput()) return 1;
    CPUDriver driver("thai_break");
    ThaiBreakFunctionType fn = pipelineGen(driver);
    fn(in.useMMap, in.fd, toolio::outputFD());
    toolio::closeInput(in);
    return toolio::finishOutput() ? 0 : 1;
}
