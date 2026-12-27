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
// of loading cached nested pipelines.  -runtime makes the nested pipelines with
// the run-time form of CreatePipeline, and -stage-extra=m then gives each stage m
// more streams in and out, copies of the text (the last is written);
// -stage-unknown declares their outputs UnknownRate(), ManagedBuffer().
// nested_pipeline_outputs_test.py checks the outputs.

#include <toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/streamutils/filterbymask.h>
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
static cl::opt<bool> Delete("delete", cl::desc("Then delete each byte 'a' of the expanded bytes (S2P, FilterByMask, P2S), in "
                            "the nested pipeline (inline with -nested=false)"), cl::init(false), cl::cat(testOptions));
static cl::opt<bool> DeferredInput("deferred-input", cl::desc("With -runtime, declare the input of the expansion pipeline GreedyRate(1), "
                                   "Deferred(): it returns the items it processed (as it must, with -delete)"),
                                  cl::init(false), cl::cat(testOptions));
static cl::opt<bool> Runtime("runtime", cl::desc("Make the nested pipelines with the run-time form of CreatePipeline (a PipelineConfig)"),
                             cl::init(false), cl::cat(testOptions));
static cl::opt<bool> StageUnknown("stage-unknown", cl::desc("Declare the outputs of the -stages pipelines UnknownRate(), ManagedBuffer() "
                                  "(with -runtime)"), cl::init(false), cl::cat(testOptions));
static cl::opt<bool> StageDeferred("stage-deferred", cl::desc("Declare the inputs of the -stages pipelines GreedyRate(1) (the "
                                   "first) or GreedyRate(), and Deferred() (with -runtime)"), cl::init(false), cl::cat(testOptions));
static cl::opt<unsigned> StageExtra("stage-extra", cl::desc("Each -stages pipeline also copies this many more streams, each a copy of the "
                                    "text (with -runtime or -nested=false); the last of them is written"), cl::init(0), cl::cat(testOptions));

static cl::opt<unsigned> WideStride("wide", cl::desc("First copy the bytes by a kernel with a stride of this many blocks, in the "
                                    "nested pipeline (inline with -nested=false)"), cl::init(0), cl::cat(testOptions));
static cl::opt<unsigned> Ahead("ahead", cl::desc("First replace each byte by the one this many positions ahead (NUL past the end), by a "
                               "kernel with LookAhead, in the nested pipeline (inline with -nested=false)"), cl::init(0), cl::cat(testOptions));

static cl::opt<bool> Trace("trace-expansions", cl::desc("Report each invocation of an expansion kernel (thread, k, entry/exit, processed) on stderr"), cl::init(false), cl::cat(testOptions));

//  (static: the JIT can find it only as ExpandBytes links it, not among the symbols of the process.)
static void nested_pipeline_outputs_trace(const uint64_t k, const uint64_t exit, const uint64_t processed, const uint64_t n,
                                          const uint64_t produced, const uint8_t * out) {
    fprintf(stderr, "%s t=%p k=%llu processed=%llu n=%llu produced=%llu out=%p out[0]=%d\n", exit ? "EXIT " : "ENTER", (void *)pthread_self(),
            (unsigned long long)k, (unsigned long long)processed, (unsigned long long)n, (unsigned long long)produced, (const void *)out, out[0]);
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
    //  (Not in generateMultiBlockLogic, which is not run when the kernel is loaded from the object cache.)
    void linkExternalMethods(KernelBuilder & b) override {
        if (Trace) {
            b.LinkFunction("nested_pipeline_outputs_trace", nested_pipeline_outputs_trace);
        }
        MultiBlockKernel::linkExternalMethods(b);
    }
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
                Function * const f = b.getModule()->getFunction("nested_pipeline_outputs_trace");
                b.CreateCall(f->getFunctionType(), f, {b.getInt64(mK), b.getInt64(exit), b.CreateZExtOrTrunc(processed, i64),
                                                       b.CreateZExtOrTrunc(n, i64), b.CreateZExtOrTrunc(produced, i64), b.CreatePointerCast(out, b.getInt8PtrTy())});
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

//  Each byte of the input replaced by the one ahead positions on, by strides of strideBlocks blocks.
class CopyBytesAhead final : public MultiBlockKernel {
public:
    CopyBytesAhead(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output, const unsigned strideBlocks, const unsigned ahead)
    : MultiBlockKernel(ts, "CopyBytesAhead" + std::to_string(strideBlocks) + "_" + std::to_string(ahead),
                       {ahead ? Binding{"input", input, FixedRate(1), LookAhead(ahead)} : Binding{"input", input}},
                       {Binding{"output", output}},
                       {}, {}, {})
    , mAhead(ahead) {
        setStride(ts.getBitBlockWidth() * strideBlocks);
    }
protected:
    void generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) override {
        BasicBlock * const entry = b.GetInsertBlock();
        BasicBlock * const loop = b.CreateBasicBlock("loop");
        BasicBlock * const exit = b.CreateBasicBlock("exit");
        Value * const in = b.getRawInputPointer("input", b.getProcessedItemCount("input"));
        Value * const out = b.getRawOutputPointer("output", b.getProducedItemCount("output"));
        Value * const n = b.CreateMul(numOfStrides, b.getSize(getStride()));
        b.CreateCondBr(b.CreateICmpEQ(n, b.getSize(0)), exit, loop);
        b.SetInsertPoint(loop);
        PHINode * const i = b.CreatePHI(b.getSizeTy(), 2);
        i->addIncoming(b.getSize(0), entry);
        Value * const c = b.CreateLoad(b.getInt8Ty(), b.CreateGEP(b.getInt8Ty(), in, b.CreateAdd(i, b.getSize(mAhead))));
        b.CreateStore(c, b.CreateGEP(b.getInt8Ty(), out, i));
        Value * const next = b.CreateAdd(i, b.getSize(1));
        i->addIncoming(next, b.GetInsertBlock());
        b.CreateCondBr(b.CreateICmpULT(next, n), loop, exit);
        b.SetInsertPoint(exit);
    }
private:
    const unsigned mAhead;
};

//  The positions of the bytes other than 'a', as a bit stream.
class NotByteA final : public MultiBlockKernel {
public:
    NotByteA(LLVMTypeSystemInterface & ts, StreamSet * const bytes, StreamSet * const mask)
    : MultiBlockKernel(ts, "NotByteA", {Binding{"bytes", bytes}}, {Binding{"mask", mask}}, {}, {}, {}) {}
protected:
    void generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) override {
        BasicBlock * const entry = b.GetInsertBlock();
        BasicBlock * const loop = b.CreateBasicBlock("loop");
        BasicBlock * const exit = b.CreateBasicBlock("exit");
        Value * const processed = b.getProcessedItemCount("bytes");
        Value * const in = b.getRawInputPointer("bytes", processed);
        Value * const out = b.CreatePointerCast(b.getRawOutputPointer("mask", processed), b.getInt8PtrTy());
        //  (A stride is a block: a whole number of bytes of the mask.)
        Value * const n = b.CreateUDiv(b.CreateMul(numOfStrides, b.getSize(getStride())), b.getSize(8));
        b.CreateCondBr(b.CreateICmpEQ(n, b.getSize(0)), exit, loop);
        b.SetInsertPoint(loop);
        PHINode * const j = b.CreatePHI(b.getSizeTy(), 2);
        j->addIncoming(b.getSize(0), entry);
        Value * bits = b.getInt8(0);
        for (unsigned k = 0; k < 8; ++k) {
            Value * const c = b.CreateLoad(b.getInt8Ty(), b.CreateGEP(b.getInt8Ty(), in, b.CreateAdd(b.CreateMul(j, b.getSize(8)), b.getSize(k))));
            Value * const keep = b.CreateZExt(b.CreateICmpNE(c, b.getInt8('a')), b.getInt8Ty());
            bits = b.CreateOr(bits, b.CreateShl(keep, k));
        }
        b.CreateStore(bits, b.CreateGEP(b.getInt8Ty(), out, j));
        Value * const next = b.CreateAdd(j, b.getSize(1));
        j->addIncoming(next, b.GetInsertBlock());
        b.CreateCondBr(b.CreateICmpULT(next, n), loop, exit);
        b.SetInsertPoint(exit);
    }
};

//  The bytes other than 'a' of bytes, in result.
template <typename Builder>
static void deleteByteA(Builder & B, StreamSet * const bytes, StreamSet * const result) {
    StreamSet * const basis = B.CreateStreamSet(8, 1);
    B.template CreateKernelCall<S2PKernel>(bytes, basis);
    StreamSet * const mask = B.CreateStreamSet(1, 1);
    B.template CreateKernelCall<NotByteA>(bytes, mask);
    StreamSet * const filtered = B.CreateStreamSet(8, 1);
    FilterByMask(B, mask, basis, filtered);
    B.template CreateKernelCall<P2SKernel>(filtered, result);
}

//  The bytes to expand: with -wide or -ahead, copied by CopyBytesAhead.
template <typename Builder>
static StreamSet * prepareBytes(Builder & B, StreamSet * const bytes) {
    if (WideStride == 0 && Ahead == 0) return bytes;
    StreamSet * const copied = B.CreateStreamSet(1, 8);
    B.template CreateKernelCall<CopyBytesAhead>(bytes, copied, std::max<unsigned>(WideStride, 1), Ahead);
    return copied;
}

typedef void (*TestFunctionType)(uint32_t fd);

static TestFunctionType generatePipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"));
    Scalar * const fileDescriptor = P.getInputScalar("fd");
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ReadSourceKernel>(fileDescriptor, bytes);
    StreamSet * const expanded = P.CreateStreamSet(1, 8);
    if (Nested) {
        auto build = [&](auto && N) {
            StreamSet * const text = prepareBytes(N, N.getInputStreamSet(0));
            if (Delete) {
                StreamSet * const inner = N.CreateStreamSet(1, 8);
                N.template CreateKernelCall<ExpandBytes>(text, inner, Expand);
                StreamSet * const kept = Copy ? N.CreateStreamSet(1, 8) : N.getOutputStreamSet(0);
                deleteByteA(N, inner, kept);
                if (Copy) N.template CreateKernelCall<ExpandBytes>(kept, N.getOutputStreamSet(0), 1);
            } else if (Copy) {
                StreamSet * const inner = N.CreateStreamSet(1, 8);
                N.template CreateKernelCall<ExpandBytes>(text, inner, Expand);
                N.template CreateKernelCall<ExpandBytes>(inner, N.getOutputStreamSet(0), 1);
            } else {
                N.template CreateKernelCall<ExpandBytes>(text, N.getOutputStreamSet(0), Expand);
            }
            P.AddKernelCall(N.makeKernel());
        };
        //  (The rate and the attributes of a binding are template arguments of the typed
        //  form, and values of the run-time form.)
        auto withOutput = [&](auto out) {
            if (Sync) {
                build(CreatePipeline(driver, Input<streamset_t>{"in", bytes}, out, InternallySynchronized()));
            } else {
                build(CreatePipeline(driver, Input<streamset_t>{"in", bytes}, out));
            }
        };
        if (Runtime) {
            PipelineConfig config;
            if (DeferredInput) {
                config.InputStreamSets.emplace_back("in", bytes, GreedyRate(1), Deferred());
            } else {
                config.InputStreamSets.emplace_back("in", bytes);
            }
            if (Fixed) {
                config.OutputStreamSets.emplace_back("out", expanded, FixedRate(static_cast<unsigned>(Expand)));
            } else {
                const ProcessingRate rate = Bounded ? BoundedRate(0, Expand) : UnknownRate();
                if (Managed) {
                    config.OutputStreamSets.emplace_back("out", expanded, rate, ManagedBuffer());
                } else {
                    config.OutputStreamSets.emplace_back("out", expanded, rate);
                }
            }
            if (Sync) {
                config.Attributes.addAttribute(InternallySynchronized());
            }
            build(CreatePipeline(driver, std::move(config)));
        } else if (Fixed) {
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
        P.CreateKernelCall<ExpandBytes>(prepareBytes(P, bytes), inner, Expand);
        if (Delete) {
            deleteByteA(P, inner, expanded);
        } else {
            P.CreateKernelCall<ExpandBytes>(inner, expanded, 1);
        }
    }
    //  (Each kernel of the stages has a name of its own, so that the cache holds one object for each.)
    //  (Stream 0 is the text, and streams 1 to -stage-extra its copies.)
    if (StageExtra > 0 && Nested && !Runtime) {
        std::cerr << "Error: -stage-extra needs -runtime or -nested=false\n";
        exit(1);
    }
    //  (A stream set may be given to only one input of a pipeline: each copy is a stream set of its own.)
    std::vector<StreamSet *> text(1 + StageExtra, expanded);
    for (unsigned s = 1; s < text.size(); ++s) {
        text[s] = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<ExpandBytes>(expanded, text[s], 1, "_x" + std::to_string(s));
    }
    for (unsigned i = 0; i < Stages; ++i) {
        std::vector<StreamSet *> out(text.size());
        for (auto & o : out) o = P.CreateStreamSet(1, 8);
        auto chain = [&](auto && B, StreamSet * in, StreamSet * const result, const unsigned s) {
            for (unsigned j = 0; j < StageKernels; ++j) {
                StreamSet * const next = (j + 1 == StageKernels) ? result : B.CreateStreamSet(1, 8);
                B.template CreateKernelCall<ExpandBytes>(in, next, 1, "_" + std::to_string(i) + "_" + std::to_string(j) + (s ? "_" + std::to_string(s) : ""));
                in = next;
            }
        };
        if (Nested) {
            auto copyAll = [&](auto && N) {
                for (unsigned s = 0; s < text.size(); ++s) {
                    chain(N, N.getInputStreamSet(s), N.getOutputStreamSet(s), s);
                }
                P.AddKernelCall(N.makeKernel());
            };
            if (Runtime) {
                PipelineConfig config;
                for (unsigned s = 0; s < text.size(); ++s) {
                    if (StageDeferred) {
                        config.InputStreamSets.emplace_back("in" + std::to_string(s), text[s], s == 0 ? GreedyRate(1) : GreedyRate(), Deferred());
                    } else {
                        config.InputStreamSets.emplace_back("in" + std::to_string(s), text[s]);
                    }
                    if (StageUnknown) {
                        config.OutputStreamSets.emplace_back("out" + std::to_string(s), out[s], UnknownRate(), ManagedBuffer());
                    } else {
                        config.OutputStreamSets.emplace_back("out" + std::to_string(s), out[s]);
                    }
                }
                config.Attributes.addAttribute(InternallySynchronized());
                copyAll(CreatePipeline(driver, std::move(config)));
            } else {
                copyAll(CreatePipeline(driver, Input<streamset_t>{"in0", text[0]}, Output<streamset_t>{"out0", out[0]}, InternallySynchronized()));
            }
        } else {
            for (unsigned s = 0; s < text.size(); ++s) {
                chain(P, text[s], out[s], s);
            }
        }
        text = out;
    }
    P.CreateKernelCall<StdOutKernel>(text.back());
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
