/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

// Test driver for the finite-state scan (BlockPrefixMaps, BlockEntryScan).
//
// Each byte of the input is the transition map of its position for 4 states
// with codes of 2 bits: bits 2i and 2i + 1 are the code of the state after
// the position for state i before it (basis stream 2i + k is stream
// i * 2 + k of the map).  The output has a byte for each position, the digit
// of the state after it ('0' to '3'), from state 0 before the first.
// state_scan_test.py checks it against a reference.

#include <toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/state_scan.h>
#include <pablo/pablo.h>
#include <llvm/Support/CommandLine.h>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>

using namespace llvm;
using namespace kernel;
using namespace pablo;

static codegen::OptionCategory testOptions("state_scan Options", "Test options.");

static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(testOptions));

//  The basis bits of the digit of each state code ('0' + code).
class StateDigits final : public PabloKernel {
public:
    StateDigits(LLVMTypeSystemInterface & ts, StreamSet * const codes, StreamSet * const digits)
    : PabloKernel(ts, "StateDigits", {Binding{"codes", codes}}, {Binding{"digits", digits}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> c = getInputStreamSet("codes");
        PabloAST * const any = pb.createInFile(pb.createOnes());
        std::vector<PabloAST *> out(8, pb.createZeroes());
        out[0] = c[0];
        out[1] = c[1];
        out[4] = any;
        out[5] = any;
        writeOutputStreamSet("digits", out);
    }
};

typedef void (*TestFunctionType)(uint32_t fd);

static TestFunctionType generatePipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"));
    Scalar * const fileDescriptor = P.getInputScalar("fd");
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ReadSourceKernel>(fileDescriptor, bytes);
    StreamSet * const maps = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(bytes, maps);
    StreamSet * const prefix = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<BlockPrefixMaps>(4, 2, maps, prefix);
    StreamSet * const after = P.CreateStreamSet(2, 1);
    P.CreateKernelCall<BlockEntryScan>(4, 2, prefix, after);
    StreamSet * const digits = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<StateDigits>(after, digits);
    StreamSet * const result = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(digits, result);
    P.CreateKernelCall<StdOutKernel>(result);
    return P.compile();
}

int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    CPUDriver driver("state_scan");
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
