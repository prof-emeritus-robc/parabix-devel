/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

// Test driver for the Pablo operations on streams of 8 to 64 bit items: Add and Subtract, their use as
// operands of other operations, and the assignment of such streams to an output.
//
// The input file is read as items x of -width bits.  With -op=bits or -op=local, 8 bit streams computed from x are
// transposed to bytes; the other operations give items of -width bits (pack: half of it).  The result is
// written to stdout, and pablo_wide_ops_test.py checks it against a reference.

#include <toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/pipeline/program_builder.h>
#include <pablo/pablo.h>
#include <llvm/Support/CommandLine.h>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>

using namespace llvm;
using namespace kernel;
using namespace pablo;

static codegen::OptionCategory testOptions("pablo_wide_ops Options", "Test options.");

static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(testOptions));

static cl::opt<unsigned> Width("width", cl::desc("Bits of an item: 8, 16, 32 or 64"), cl::init(16), cl::cat(testOptions));

static cl::opt<std::string> Op("op", cl::desc("add, sub, double, nested, copy, fill, pack, bits or local"),
                               cl::init("add"), cl::cat(testOptions));

// The constant operand (as in pablo_wide_ops_test.py)
static const uint64_t K = 0x35;

class WideOpKernel final : public PabloKernel {
public:
    WideOpKernel(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output)
    : PabloKernel(ts, "WideOp" + std::to_string(input->getFieldWidth()) + Op,
                  {Binding{"input", input}},
                  {Binding{"output", output}}) { }
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const x = getInputStreamSet("input")[0];
        PabloAST * const k = pb.createRepeat(Width, pb.getInteger(K, Width));
        PabloAST * r = nullptr;
        if (Op == "add") {
            r = pb.createAdd(x, k);
        } else if (Op == "sub") {
            r = pb.createSubtract(x, k);
        } else if (Op == "double") {
            r = pb.createAdd(x, x);
        } else if (Op == "nested") {    // x + (k - (x + x))
            r = pb.createAdd(x, pb.createSubtract(k, pb.createAdd(x, x)));
        } else if (Op == "copy") {
            r = x;
        } else if (Op == "fill") {
            r = k;
        } else {    // pack
            r = pb.createPackL(Width, pb.createAdd(x, k));
        }
        pb.createAssign(pb.createExtract(getOutputStreamVar("output"), pb.getInteger(0)), r);
    }
};

// -op=local: with LocalCarries, the outputs are also computed while the carries are rebuilt, into scratch
// memory.  (PackL and PackH are not permitted there.)
class WideBitsKernel final : public PabloKernel {
public:
    WideBitsKernel(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const wide, StreamSet * const output)
    : PabloKernel(ts, "WideBits" + std::to_string(input->getFieldWidth()) + Op,
                  {Binding{"input", input}},
                  {Binding{"wide", wide}, Binding{"output", output}}) {
        if (Op == "local") {
            addAttribute(LocalCarries(1));
        }
    }
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const x = getInputStreamSet("input")[0];
        PabloAST * const k = pb.createRepeat(Width, pb.getInteger(K, Width));
        PabloAST * const c = pb.createRepeat(Width, pb.getInteger(1ULL << (Width - 2), Width));
        PabloAST * const sum = pb.createAdd(x, k);
        PabloAST * const diff = pb.createSubtract(x, k);
        PabloAST * const less = pb.createLessThan(sum, c);
        PabloAST * lowBit = less;
        PabloAST * highBit = less;
        if (Op != "local") {
            lowBit = sum;
            highBit = diff;
            for (unsigned fw = Width; fw > 1; fw /= 2) {
                lowBit = pb.createPackL(fw, lowBit);
                highBit = pb.createPackH(fw, highBit);
            }
        }
        std::vector<PabloAST *> bits = {
            less,
            pb.createEquals(pb.createSubtract(sum, x), k),
            pb.createLessThan(x, sum),
            pb.createAdvance(less, 1),
            lowBit,
            highBit,
            pb.createLessThan(c, diff),
            pb.createEquals(sum, c)
        };
        Var * const output = getOutputStreamVar("output");
        for (unsigned i = 0; i < 8; ++i) {
            pb.createAssign(pb.createExtract(output, pb.getInteger(i)), bits[i]);
        }
        pb.createAssign(pb.createExtract(getOutputStreamVar("wide"), pb.getInteger(0)), sum);
    }
};

typedef void (*TestFunctionType)(uint32_t fd);

static TestFunctionType generatePipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"));
    Scalar * const fileDescriptor = P.getInputScalar("fd");
    StreamSet * const items = P.CreateStreamSet(1, Width);
    P.CreateKernelCall<ReadSourceKernel>(fileDescriptor, items);
    StreamSet * result = nullptr;
    if (Op == "bits" || Op == "local") {
        StreamSet * const wide = P.CreateStreamSet(1, Width);
        StreamSet * const bits = P.CreateStreamSet(8, 1);
        P.CreateKernelCall<WideBitsKernel>(items, wide, bits);
        result = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<P2SKernel>(bits, result);
    } else {
        result = P.CreateStreamSet(1, Op == "pack" ? Width / 2 : Width);
        P.CreateKernelCall<WideOpKernel>(items, result);
    }
    P.CreateKernelCall<StdOutKernel>(result);
    return P.compile();
}

int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    CPUDriver driver("pablo_wide_ops");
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
