/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

// Test driver for S2P_PabloKernel (and so for PackL and PackH of Pablo) over 8, 16, 32 and 64 bit code units.
//
// The input file is read as code units of -width bits and transposed to basis bit streams.  P2SKernel
// (width 8) or P2S16Kernel (16 basis bit streams, from stream -first) transposes them back, and the
// code units are written to stdout.  s2p_pablo_test.py checks the output against a reference.

#include <toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/stream_select.h>
#include <llvm/Support/CommandLine.h>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>

using namespace llvm;
using namespace kernel;

static codegen::OptionCategory testOptions("s2p_pablo Options", "Test options.");

static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(testOptions));

static cl::opt<unsigned> Width("width", cl::desc("Bits of a code unit: 8, 16, 32 or 64"), cl::init(16), cl::cat(testOptions));

static cl::opt<unsigned> First("first", cl::desc("First of the 16 basis bit streams written (widths over 16)"),
                               cl::init(0), cl::cat(testOptions));

typedef void (*TestFunctionType)(uint32_t fd);

static TestFunctionType generatePipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"));
    Scalar * const fileDescriptor = P.getInputScalar("fd");
    StreamSet * const codeUnits = P.CreateStreamSet(1, Width);
    P.CreateKernelCall<ReadSourceKernel>(fileDescriptor, codeUnits);
    StreamSet * const basis = P.CreateStreamSet(Width, 1);
    P.CreateKernelCall<S2P_PabloKernel>(codeUnits, basis);
    if (Width == 8) {
        StreamSet * const result = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<P2SKernel>(basis, result);
        P.CreateKernelCall<StdOutKernel>(result);
    } else {
        StreamSet * const selected = (Width == 16) ? basis : streamutils::Select(P, basis, streamutils::Range(First, First + 16));
        StreamSet * const result = P.CreateStreamSet(1, 16);
        P.CreateKernelCall<P2S16Kernel>(selected, result);
        P.CreateKernelCall<StdOutKernel>(result);
    }
    return P.compile();
}

int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    if ((Width != 8 && Width != 16 && Width != 32 && Width != 64) || (First != 0 && First + 16 > Width)) {
        std::cerr << "Error: invalid -width or -first\n";
        return 1;
    }
    CPUDriver driver("s2p_pablo");
    auto fn = generatePipeline(driver);
    const int fd = open(inputFile.c_str(), O_RDONLY);
    if (fd == -1) {
        std::cerr << "Error: cannot open " << inputFile << "\n";
        return 1;
    }
    fn(fd);
    close(fd);
    return 0;
}
