/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

// Test driver for kernels that read a stream from a partition advancing in larger steps than their own.
//
// The bytes of a file with bit 7 set are kept (so that the items B available in a segment are not a
// multiple of any step).  Then
//     A = a copy of bit 0 of B, which is also the mask of a FilterByMask: the popcount kernel the pipeline
//         adds for it, with a stride of 512 items, shares the partition of the copy
//     L = B at the next position
//     X = L ^ A
// L and X have the same rates, so X was placed in the partition of L.  That advances by single blocks, and
// so ahead of A: X was then short of input, stayed behind L, and lost its last blocks at the end of the text.
//     Y = X at the next position
// The bytes of Y are written to stdout, and the number of bits of B filtered by A to stderr;
// partition_lag_test.py checks both.

#include <toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/stream_select.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <grep/grep_kernel.h>
#include <pablo/pablo.h>
#include <llvm/Support/CommandLine.h>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>

using namespace llvm;
using namespace kernel;
using namespace pablo;

static codegen::OptionCategory testOptions("partition_lag Options", "Test options.");

static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(testOptions));

class CopyFirst final : public PabloKernel {
public:
    CopyFirst(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output)
    : PabloKernel(ts, "PartitionLagCopyFirst", {Binding{"input", input}}, {Binding{"output", output}}) { }
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const first = getInputStreamSet("input")[0];
        // (not a copy the compiler could replace by its input)
        PabloAST * const copy = pb.createNot(pb.createNot(first));
        pb.createAssign(pb.createExtract(getOutputStreamVar("output"), pb.getInteger(0)), pb.createInFile(copy));
    }
};

class NextItem final : public PabloKernel {
public:
    NextItem(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output)
    : PabloKernel(ts, "PartitionLagNextItem", {Binding{"input", input, FixedRate(1), LookAhead(1)}},
                  {Binding{"output", output}}) { }
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> in = getInputStreamSet("input");
        for (unsigned i = 0; i < in.size(); ++i) {
            pb.createAssign(pb.createExtract(getOutputStreamVar("output"), pb.getInteger(i)),
                            pb.createLookahead(in[i], 1));
        }
    }
};

class XorFirst final : public PabloKernel {
public:
    XorFirst(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const other, StreamSet * const output)
    : PabloKernel(ts, "PartitionLagXorFirst", {Binding{"input", input}, Binding{"other", other}},
                  {Binding{"output", output}}) { }
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> in = getInputStreamSet("input");
        PabloAST * const other = getInputStreamSet("other")[0];
        for (unsigned i = 0; i < in.size(); ++i) {
            pb.createAssign(pb.createExtract(getOutputStreamVar("output"), pb.getInteger(i)), pb.createXor(in[i], other));
        }
    }
};

typedef uint64_t (*TestFunctionType)(uint32_t fd);

static TestFunctionType generatePipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"), Output<uint64_t>("count"));
    Scalar * const fileDescriptor = P.getInputScalar("fd");
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ReadSourceKernel>(fileDescriptor, bytes);
    StreamSet * const basis = P.CreateStreamSet(8);
    P.CreateKernelCall<S2PKernel>(bytes, basis);
    StreamSet * const B = P.CreateStreamSet(8);
    FilterByMask(P, streamutils::Select(P, basis, 7), basis, B);
    StreamSet * const A = P.CreateStreamSet(1);
    P.CreateKernelCall<CopyFirst>(B, A);
    StreamSet * const filtered = P.CreateStreamSet(1);
    FilterByMask(P, A, streamutils::Select(P, B, 1), filtered);
    P.CreateKernelCall<PopcountKernel>(filtered, P.getOutputScalar("count"));
    StreamSet * const L = P.CreateStreamSet(8);
    P.CreateKernelCall<NextItem>(B, L);
    StreamSet * const X = P.CreateStreamSet(8);
    P.CreateKernelCall<XorFirst>(L, A, X);
    StreamSet * const result = P.CreateStreamSet(1, 8);
    // (The output kernels advance in steps of several blocks: they are to be in a partition of their own.)
    StreamSet * const Y = P.CreateStreamSet(8);
    P.CreateKernelCall<NextItem>(X, Y);
    P.CreateKernelCall<P2SKernel>(Y, result);
    P.CreateKernelCall<StdOutKernel>(result);
    return P.compile();
}

int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    CPUDriver driver("partition_lag");
    auto fn = generatePipeline(driver);
    const int fd = open(inputFile.c_str(), O_RDONLY);
    if (fd == -1) {
        std::cerr << "Error: cannot open " << inputFile << "\n";
        return 1;
    }
    std::cerr << fn(fd) << "\n";
    close(fd);
    return 0;
}
