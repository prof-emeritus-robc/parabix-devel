/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

// Test driver for nested pipelines whose outputs are longer than their inputs
// (issue #31: xlit's transforms as nested pipeline kernels).
//
// Reads a file and writes each of its bytes -expand times to stdout.  With
// -nested (the default), the expansion is done by a nested pipeline kernel
// whose output has an UnknownRate (with -bounded, a BoundedRate(0, k); with
// -fixed, a FixedRate(k)), as
// a transform invoked by a rule would be: the inner kernel writes the expanded
// bytes, and a copy kernel writes them to the nested pipeline's output (unless
// -copy=false).  With
// -nested=false, the same kernels are called in the outer pipeline (the
// reference).  -managed and -sync choose ManagedBuffer() for the output and
// InternallySynchronized() for the nested pipeline.  -stages=n then copies the
// bytes through n more nested pipelines (inline with -nested=false) of
// -stage-kernels distinct kernels each: the warm runs of the two compare the cost
// of loading cached nested pipelines.  nested_pipeline_outputs_test.py checks the
// outputs.

#include <toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <llvm/Support/CommandLine.h>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>
#include <pthread.h>
#include <cstdio>

using namespace llvm;
using namespace kernel;

static codegen::OptionCategory testOptions("nested_pipeline_outputs Options", "Test options.");

static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(testOptions));
static cl::opt<unsigned> Expand("expand", cl::desc("The number of copies of each byte"), cl::init(6), cl::cat(testOptions));
static cl::opt<bool> Nested("nested", cl::desc("Expand in a nested pipeline kernel"), cl::init(true), cl::cat(testOptions));
static cl::opt<bool> Bounded("bounded", cl::desc("Declare the nested output BoundedRate(0, expand), not UnknownRate()"), cl::init(false), cl::cat(testOptions));
static cl::opt<bool> Managed("managed", cl::desc("Declare the nested output ManagedBuffer()"), cl::init(true), cl::cat(testOptions));
static cl::opt<bool> Fixed("fixed", cl::desc("Declare the nested output FixedRate(expand)"), cl::init(false), cl::cat(testOptions));
static cl::opt<bool> Copy("copy", cl::desc("Write the nested output by a copy kernel after the expansion"), cl::init(true), cl::cat(testOptions));
static cl::opt<bool> Sync("sync", cl::desc("Declare the nested pipeline InternallySynchronized()"), cl::init(true), cl::cat(testOptions));
static cl::opt<unsigned> Stages("stages", cl::desc("Then copy the bytes through this many more nested pipelines (inline with -nested=false), "
                                "each of -stage-kernels distinct copy kernels: to measure the cost of nested pipelines"),
                                cl::init(0), cl::cat(testOptions));
static cl::opt<unsigned> StageKernels("stage-kernels", cl::desc("The number of copy kernels of each -stages pipeline"), cl::init(4), cl::cat(testOptions));

static cl::opt<bool> Trace("trace-expansions", cl::desc("Report each invocation of an expansion kernel (thread, k, entry/exit, processed) on stderr"), cl::init(false), cl::cat(testOptions));

extern "C" void nested_pipeline_outputs_trace(const uint64_t k, const uint64_t exit, const uint64_t processed, const uint64_t n) {
    fprintf(stderr, "%s t=%p k=%llu processed=%llu n=%llu\n", exit ? "EXIT " : "ENTER", (void *)pthread_self(),
            (unsigned long long)k, (unsigned long long)processed, (unsigned long long)n);
}

//  Each byte of the input, k times.
class ExpandBytes final : public MultiBlockKernel {
public:
    ExpandBytes(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output, const unsigned k, const std::string & tag = "")
    : MultiBlockKernel(ts, "ExpandBytes" + std::to_string(k) + (Trace ? "T" : "") + tag,
                       {Binding{"input", input}},
                       {Binding{"output", output, FixedRate(k)}},
                       {}, {}, {})
    , mK(k) {}
protected:
    void generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) override {
        BasicBlock * const entry = b.GetInsertBlock();
        BasicBlock * const loop = b.CreateBasicBlock("loop");
        BasicBlock * const exit = b.CreateBasicBlock("exit");
        Value * const processed = b.getProcessedItemCount("input");
        Value * const produced = b.getProducedItemCount("output");
        Value * const in = b.getRawInputPointer("input", processed);
        Value * const out = b.getRawOutputPointer("output", produced);
        Value * const n = b.CreateMul(numOfStrides, b.getSize(getStride()));
        auto trace = [&](const unsigned exit) {
            if (Trace) {
                Type * const i64 = b.getInt64Ty();
                FunctionType * const fTy = FunctionType::get(b.getVoidTy(), {i64, i64, i64, i64}, false);
                Function * const f = b.LinkFunction("nested_pipeline_outputs_trace", fTy, (void *)nested_pipeline_outputs_trace);
                b.CreateCall(fTy, f, {b.getInt64(mK), b.getInt64(exit), b.CreateZExtOrTrunc(processed, i64), b.CreateZExtOrTrunc(n, i64)});
            }
        };
        trace(0);
        b.CreateCondBr(b.CreateICmpEQ(n, b.getSize(0)), exit, loop);
        b.SetInsertPoint(loop);
        PHINode * const i = b.CreatePHI(b.getSizeTy(), 2);
        i->addIncoming(b.getSize(0), entry);
        Value * const c = b.CreateLoad(b.getInt8Ty(), b.CreateGEP(b.getInt8Ty(), in, i));
        for (unsigned j = 0; j < mK; ++j) {
            Value * const pos = b.CreateAdd(b.CreateMul(i, b.getSize(mK)), b.getSize(j));
            b.CreateStore(c, b.CreateGEP(b.getInt8Ty(), out, pos));
        }
        Value * const next = b.CreateAdd(i, b.getSize(1));
        i->addIncoming(next, b.GetInsertBlock());
        b.CreateCondBr(b.CreateICmpULT(next, n), loop, exit);
        b.SetInsertPoint(exit);
        trace(1);
    }
private:
    const unsigned mK;
};

typedef void (*TestFunctionType)(uint32_t fd);

static TestFunctionType generatePipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"));
    Scalar * const fileDescriptor = P.getInputScalar("fd");
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ReadSourceKernel>(fileDescriptor, bytes);
    StreamSet * const expanded = P.CreateStreamSet(1, 8);
    if (Nested) {
        auto build = [&](auto && N) {
            if (Copy) {
                StreamSet * const inner = N.CreateStreamSet(1, 8);
                N.template CreateKernelCall<ExpandBytes>(N.getInputStreamSet(0), inner, Expand);
                N.template CreateKernelCall<ExpandBytes>(inner, N.getOutputStreamSet(0), 1);
            } else {
                N.template CreateKernelCall<ExpandBytes>(N.getInputStreamSet(0), N.getOutputStreamSet(0), Expand);
            }
            P.AddKernelCall(N.makeKernel());
        };
        //  (The rate and the attributes of a binding are template arguments.)
        auto withOutput = [&](auto out) {
            if (Sync) {
                build(CreatePipeline(driver, Input<streamset_t>{"in", bytes}, out, InternallySynchronized()));
            } else {
                build(CreatePipeline(driver, Input<streamset_t>{"in", bytes}, out));
            }
        };
        if (Fixed) {
            withOutput(Output<streamset_t>{"out", expanded, FixedRate(static_cast<unsigned>(Expand))});
        } else if (Bounded) {
            if (Managed) {
                withOutput(Output<streamset_t>{"out", expanded, BoundedRate(0, Expand), ManagedBuffer()});
            } else {
                withOutput(Output<streamset_t>{"out", expanded, BoundedRate(0, Expand)});
            }
        } else if (Managed) {
            withOutput(Output<streamset_t>{"out", expanded, UnknownRate(), ManagedBuffer()});
        } else {
            withOutput(Output<streamset_t>{"out", expanded, UnknownRate()});
        }
    } else {
        StreamSet * const inner = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<ExpandBytes>(bytes, inner, Expand);
        P.CreateKernelCall<ExpandBytes>(inner, expanded, 1);
    }
    //  (Each kernel of the stages has a name of its own, so that the cache holds one object for each.)
    StreamSet * text = expanded;
    for (unsigned i = 0; i < Stages; ++i) {
        StreamSet * const out = P.CreateStreamSet(1, 8);
        auto chain = [&](auto && B, StreamSet * in, StreamSet * const result) {
            for (unsigned j = 0; j < StageKernels; ++j) {
                StreamSet * const next = (j + 1 == StageKernels) ? result : B.CreateStreamSet(1, 8);
                B.template CreateKernelCall<ExpandBytes>(in, next, 1, "_" + std::to_string(i) + "_" + std::to_string(j));
                in = next;
            }
        };
        if (Nested) {
            auto N = CreatePipeline(driver, Input<streamset_t>{"in", text}, Output<streamset_t>{"out", out}, InternallySynchronized());
            chain(N, N.getInputStreamSet(0), N.getOutputStreamSet(0));
            P.AddKernelCall(N.makeKernel());
        } else {
            chain(P, text, out);
        }
        text = out;
    }
    P.CreateKernelCall<StdOutKernel>(text);
    return P.compile();
}

int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    CPUDriver driver("nested_pipeline_outputs");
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
