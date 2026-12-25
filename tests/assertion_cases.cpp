/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

// Test driver for the cases of --asserts: runs a kernel that breaks the rule of the
// assertion named by -fault, in a way that is harmless if it is not checked.  The first
// byte of the input is the variable index of the faults that depend on data: the others
// are known when the code is generated.  assertion_cases_test.py checks which cases
// report each fault.

#include <toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/io/source_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <llvm/Support/CommandLine.h>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>

using namespace llvm;
using namespace kernel;

static codegen::OptionCategory testOptions("assertion_cases Options", "Test options.");

enum class Fault { None, StreamIndex, BitPosition, Overlap, StackVariable, StackConstant, AlignVariable, AlignConstant, AlignLoop, AlignLoopPointer };

static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(testOptions));
static cl::opt<Fault> FaultOption("fault", cl::desc("The fault"), cl::init(Fault::None), cl::cat(testOptions),
    cl::values(clEnumValN(Fault::None, "none", "valid accesses only"),
               clEnumValN(Fault::StreamIndex, "stream-index", "a stream index past the stream set"),
               clEnumValN(Fault::BitPosition, "bit-position", "a bit position past the block"),
               clEnumValN(Fault::Overlap, "overlap", "memcpy of overlapping ranges"),
               clEnumValN(Fault::StackVariable, "stack-variable", "a load past a stack variable, at a variable index"),
               clEnumValN(Fault::StackConstant, "stack-constant", "a load past a stack variable, at a constant index"),
               clEnumValN(Fault::AlignVariable, "align-variable", "a misaligned load, at a variable index"),
               clEnumValN(Fault::AlignConstant, "align-constant", "a misaligned load, at a constant index"),
               clEnumValN(Fault::AlignLoop, "align-loop", "a load misaligned from the second iteration of a loop on, at its index"),
               clEnumValN(Fault::AlignLoopPointer, "align-loop-pointer", "the same, at a pointer advanced by the loop")));

class FaultKernel final : public SegmentOrientedKernel {
public:
    FaultKernel(LLVMTypeSystemInterface & ts, StreamSet * const bytes, const Fault fault)
    : SegmentOrientedKernel(ts, "FaultKernel" + std::to_string(static_cast<unsigned>(fault)),
                            {Binding{"bytes", bytes}}, {}, {}, {}, {})
    , mFault(fault) {
        addAttribute(SideEffecting());
    }
protected:
    void generateDoSegmentMethod(KernelBuilder & b) override {
        IntegerType * const i8 = b.getInt8Ty();
        IntegerType * const i32 = b.getInt32Ty();
        // The stack variable accessed, within a larger one, so that the faults stay in it.
        ArrayType * const pair = ArrayType::get(i8, 16);
        Value * const guard = b.CreateAlignedAllocaAtEntryPoint(ArrayType::get(i8, 256), 64);
        Value * const small = b.CreateAlignedAllocaAtEntryPoint(pair, 16);
        Value * const guard2 = b.CreateAlignedAllocaAtEntryPoint(ArrayType::get(i8, 256), 64);
        Value * const first = b.CreateLoad(i8, b.getRawInputPointer("bytes", b.getSize(0)));
        Value * const index = b.CreateZExt(first, b.getSizeTy());
        auto load = [&](Type * type, Value * base, Value * at, const unsigned align) {
            Value * const v = b.CreateAlignedLoad(type, b.CreateGEP(i8, base, at), align);
            b.CreateAlignedStore(b.CreateTrunc(v, i8), b.CreateGEP(i8, guard2, b.getSize(3)), 1);
        };
        // Valid accesses, at constant offsets and at variable ones.
        load(i32, small, b.getSize(12), 4);
        load(i8, small, b.CreateAnd(index, b.getSize(15)), 1);
        load(i32, guard, b.CreateAnd(index, b.getSize(124)), 4);
        switch (mFault) {
            case Fault::None:
                break;
            case Fault::StreamIndex:
                b.loadInputStreamBlock("bytes", b.getSize(2));
                break;
            case Fault::BitPosition:
                b.bitblock_mask_from(b.CreateAdd(index, b.getSize(b.getBitBlockWidth())), true);
                break;
            case Fault::Overlap:
                b.CreateMemCpy(guard, guard, b.CreateAdd(index, b.getSize(1)), 1);
                break;
            case Fault::StackVariable:
                load(i8, small, b.CreateOr(index, b.getSize(16)), 1);
                break;
            case Fault::StackConstant:
                load(i32, small, b.getSize(13), 1);
                break;
            case Fault::AlignVariable:
                load(i32, guard, b.CreateOr(b.CreateAnd(index, b.getSize(127)), b.getSize(1)), 4);
                break;
            case Fault::AlignConstant:
                load(i32, guard, b.getSize(6), 4);
                break;
            case Fault::AlignLoop:
            case Fault::AlignLoopPointer: {
                // The PHI nodes have only their (aligned) entry values when the load is written.
                BasicBlock * const entry = b.GetInsertBlock();
                BasicBlock * const loop = b.CreateBasicBlock("loop");
                BasicBlock * const exit = b.CreateBasicBlock("exit");
                b.CreateBr(loop);
                b.SetInsertPoint(loop);
                PHINode * const i = b.CreatePHI(b.getSizeTy(), 2);
                i->addIncoming(b.getSize(0), entry);
                PHINode * const p = b.CreatePHI(guard->getType(), 2);
                p->addIncoming(guard, entry);
                if (mFault == Fault::AlignLoop) {
                    load(i32, guard, i, 4);
                } else {
                    load(i32, p, b.getSize(0), 4);
                }
                Value * const next = b.CreateAdd(i, b.getSize(1));
                BasicBlock * const loopEnd = b.GetInsertBlock();
                i->addIncoming(next, loopEnd);
                p->addIncoming(b.CreateGEP(i8, p, b.getSize(1)), loopEnd);
                b.CreateCondBr(b.CreateICmpULT(next, b.getSize(4)), loop, exit);
                b.SetInsertPoint(exit);
                break;
            }
        }
    }
private:
    const Fault mFault;
};

typedef void (*TestFunctionType)(uint32_t fd);

int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    CPUDriver driver("assertion_cases");
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"));
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ReadSourceKernel>(P.getInputScalar("fd"), bytes);
    P.CreateKernelCall<FaultKernel>(bytes, FaultOption);
    TestFunctionType fn = P.compile();
    const int fd = open(inputFile.c_str(), O_RDONLY);
    if (fd == -1) {
        std::cerr << "Error: cannot open " << inputFile << "\n";
        return 1;
    }
    fn(fd);
    close(fd);
    std::cout << "completed\n";
    return 0;
}
