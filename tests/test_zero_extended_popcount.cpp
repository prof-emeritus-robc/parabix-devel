/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  A zero-extended input at the rate PopcountOf(mask) that has fewer items than the mask has 1 bits.
//  The stride in which the input ran out was refused, so the kernel was given its final stride with
//  more than a stride of the mask left, and the rest of its output was never written.
//
//  Two outputs are checked: that of a kernel that sets every position of the strides it is given, and
//  that of SpreadByMask with zeroExtend, which has 0s at the 1 bits of the mask that have no item.

#include <kernel/bitwise/bixlogic.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamsetptr.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/spreadbymask.h>
#include <llvm/Support/raw_ostream.h>
#include <testing/assert.h>
#include <toolchain/toolchain.h>
#include <util/aligned_allocator.h>
#include <algorithm>
#include <random>
#include <vector>

using namespace kernel;
using namespace llvm;

//  Sets every position of the strides that it is given.
class SetPositions final : public MultiBlockKernel {
public:
    SetPositions(LLVMTypeSystemInterface & ts, StreamSet * mask, StreamSet * source, StreamSet * output)
    : MultiBlockKernel(ts, "ZeroExtendedPopcountSetPositions",
                       {Bind("mask", mask, Principal()), Bind("source", source, PopcountOf("mask"), ZeroExtended())},
                       {Binding{"output", output}}, {}, {}, {}) {
        setStride(BlocksPerStride * ts.getBitBlockWidth());
    }
protected:
    void generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) override {
        BasicBlock * const entry = b.GetInsertBlock();
        BasicBlock * const loop = b.CreateBasicBlock("loop");
        BasicBlock * const done = b.CreateBasicBlock("done");
        Value * const numOfBlocks = b.CreateMul(numOfStrides, b.getSize(BlocksPerStride));
        b.CreateBr(loop);
        b.SetInsertPoint(loop);
        PHINode * const blockNo = b.CreatePHI(b.getSizeTy(), 2);
        blockNo->addIncoming(b.getSize(0), entry);
        b.storeOutputStreamBlock("output", b.getInt32(0), blockNo, b.allOnes());
        Value * const next = b.CreateAdd(blockNo, b.getSize(1));
        blockNo->addIncoming(next, loop);
        b.CreateCondBr(b.CreateICmpNE(next, numOfBlocks), loop, done);
        b.SetInsertPoint(done);
    }
private:
    static constexpr unsigned BlocksPerStride = 4;
};

using Bits = std::vector<uint64_t, AlignedAllocator<uint64_t, 64>>;

//  (with 0s after the end, which a kernel may read)
static Bits bits(const size_t length) { return Bits(((length + 511) / 512 + 8) * 8, 0); }
static void setBit(Bits & v, const size_t i) { v[i / 64] |= uint64_t(1) << (i % 64); }

typedef void (*TestFunctionType)(const StreamSetPtr & mask, const StreamSetPtr & source, const StreamSetPtr & all,
                                 const StreamSetPtr & spread, uint32_t & notAll, uint32_t & notSpread, uint32_t & notSpread2);

int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {});
    CPUDriver driver("test");
    const size_t blockWidth = driver.getMainBuilder()->getBitBlockWidth();

    auto P = CreatePipeline(driver, Input<streamset_t>{"mask", 1, 1}, Input<streamset_t>{"source", 1, 1},
                            Input<streamset_t>{"all", 1, 1}, Input<streamset_t>{"spread", 1, 1},
                            Input<uint32_t &>{"notAll"}, Input<uint32_t &>{"notSpread"},
                            Input<uint32_t &>{"notSpread2"});
    StreamSet * const mask = P.getInputStreamSet("mask");
    StreamSet * const source = P.getInputStreamSet("source");
    StreamSet * const positions = P.CreateStreamSet(1);
    P.CreateKernelCall<SetPositions>(mask, source, positions);
    P.CreateKernelCall<StreamEquivalenceKernel>(StreamEquivalenceKernel::Mode::EQ, positions,
                                                P.getInputStreamSet("all"), P.getInputScalar("notAll"));
    StreamSet * const spread = P.CreateStreamSet(1);
    SpreadByMask(P, mask, source, spread, 0, true);
    P.CreateKernelCall<StreamEquivalenceKernel>(StreamEquivalenceKernel::Mode::EQ, spread,
                                                P.getInputStreamSet("spread"), P.getInputScalar("notSpread"));
    //  The same, of a source that the pipeline makes, in a buffer of its own.
    StreamSet * const made = P.CreateStreamSet(1);
    AndCombine(P, source, source, made);
    StreamSet * const spread2 = P.CreateStreamSet(1);
    SpreadByMask(P, mask, made, spread2, 0, true);
    P.CreateKernelCall<StreamEquivalenceKernel>(StreamEquivalenceKernel::Mode::EQ, spread2,
                                                P.getInputStreamSet("spread"), P.getInputScalar("notSpread2"));
    auto f = reinterpret_cast<TestFunctionType>(P.compile());

    std::default_random_engine rng(1);
    unsigned failures = 0;
    //  The 1 bits of the mask without an item, the mean distance of the 1 bits, and the blocks of 0s at
    //  the end of the mask.
    for (const size_t missing : {0, 1, 2, 700}) {
        for (const size_t distance : {2, 40, 900}) {
            for (const size_t zeroBlocks : {0, 1, 4, 7, 40}) {
                for (const size_t markedBlocks : {1, 4, 6, 33, 600}) {
                    const size_t length = (markedBlocks + zeroBlocks) * blockWidth;
                    Bits m = bits(length), s = bits(length), all = bits(length), expected = bits(length);
                    std::vector<size_t> marks;
                    for (size_t i = 0; i < markedBlocks * blockWidth; ++i) {
                        if (rng() % distance == 0) { marks.push_back(i); setBit(m, i); }
                    }
                    const size_t items = marks.size() - std::min(marks.size(), missing);
                    for (size_t i = 0; i < items; ++i) {
                        if (rng() % 2) { setBit(s, i); setBit(expected, marks[i]); }
                    }
                    //  (What follows the source in memory is no part of it.)
                    for (size_t i = items; i < s.size() * 64; ++i) setBit(s, i);
                    for (size_t i = 0; i < length; ++i) setBit(all, i);
                    uint32_t notAll = 0, notSpread = 0, notSpread2 = 0;
                    f(StreamSetPtr{m.data(), length}, StreamSetPtr{s.data(), items}, StreamSetPtr{all.data(), length},
                      StreamSetPtr{expected.data(), length}, notAll, notSpread, notSpread2);
                    if (notAll || notSpread || notSpread2) {
                        ++failures;
                        errs() << "failed:" << (notAll ? " positions not written" : "") << (notSpread ? " wrong spread" : "")
                               << (notSpread2 ? " wrong spread of a source made in the pipeline" : "")
                               << ", " << items << " items for " << marks.size() << " 1 bits in " << markedBlocks
                               << " blocks, then " << zeroBlocks << " blocks of 0s\n";
                    }
                }
            }
        }
    }
    return failures ? 1 : 0;
}
