/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

// Test driver for expressions of Vars that are written again before and after an
// assignment to the Var.
//
// PabloBuilder and the Pablo simplifier reuse an earlier statement with the same type
// and operands. An operand that is a Var may have been assigned a value in between,
// in the same scope or in the body of an If or While, and then the earlier statement
// has the value of the expression before the assignment. In the same way, code motion must
// not move a statement that reads a Var past an assignment to the Var, nor into a loop
// that assigns it.
//
// Reads a file, transposes it to 8 basis bit streams, applies a Pablo kernel with one
// case for each output stream, and writes the transposed result to stdout.
// pablo_var_reuse_test.py compares it with a reference.

#include <toolchain/toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <pablo/pablo.h>
#include <llvm/Support/CommandLine.h>
#include <iostream>
#include <fcntl.h>
#include <unistd.h>

using namespace llvm;
using namespace kernel;
using namespace pablo;

static codegen::OptionCategory testOptions("pablo_var_reuse Options", "Test options.");

static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(testOptions));

class VarReuseKernel final : public PabloKernel {
public:
    VarReuseKernel(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output)
    : PabloKernel(ts, "VarReuse",
                  {Binding{"input", input}},
                  {Binding{"output", output}}) {

    }
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> in = getInputStreamSet("input");
        Var * const output = getOutputStreamVar("output");
        PabloAST * const x = in[0];
        PabloAST * const y = in[1];
        PabloAST * const z = in[2];
        PabloAST * const c = in[3];
        PabloAST * const d = in[4];
        PabloAST * const e = in[5];
        auto write = [&](const unsigned i, PabloAST * const value) {
            pb.createAssign(pb.createExtract(output, pb.getInteger(i)), value);
        };
        // v |= (cond advanced by n) & w, of no effect where the If is not taken
        auto update = [](PabloBuilder & b, Var * const v, PabloAST * const cond, const unsigned n, PabloAST * const w) {
            b.createAssign(v, b.createOr(v, b.createAnd(b.createAdvance(cond, n), w)));
        };

        {   // 0: an assignment in the same scope
            Var * const v = pb.createVar("v0", x);
            PabloAST * const before = pb.createOr(v, y);
            pb.createAssign(v, pb.createAnd(before, z));
            write(0, pb.createOr(v, y));
        }
        {   // 1: an assignment in the body of an If
            Var * const v = pb.createVar("v1", x);
            PabloAST * const before = pb.createOr(v, y);
            PabloBuilder body = pb.createScope();
            update(body, v, c, 1, z);
            pb.createIf(c, body);
            write(1, pb.createXor(before, pb.createOr(v, y)));
        }
        {   // 2: assignments in two Ifs, with the expression after each
            Var * const v = pb.createVar("v2", x);
            PabloBuilder body1 = pb.createScope();
            update(body1, v, c, 1, z);
            pb.createIf(c, body1);
            PabloAST * const between = pb.createOr(v, y);
            PabloBuilder body2 = pb.createScope();
            update(body2, v, d, 2, z);
            pb.createIf(d, body2);
            write(2, pb.createXor(between, pb.createOr(v, y)));
        }
        {   // 3: an assignment in a nested If, with the expression made after the bodies
            //    are built but before the If
            Var * const v = pb.createVar("v3", x);
            PabloBuilder outer = pb.createScope();
            PabloBuilder inner = outer.createScope();
            update(inner, v, d, 1, z);
            outer.createIf(d, inner);
            PabloAST * const before = pb.createOr(v, y);
            pb.createIf(d, outer);
            write(3, pb.createXor(before, pb.createOr(v, y)));
        }
        {   // 4: a While whose test is an expression of the Vars it began with
            Var * const test = pb.createVar("test4", x);
            Var * const p = pb.createVar("p4", x);
            Var * const q = pb.createVar("q4", pb.createZeroes());
            Var * const accum = pb.createVar("accum4", x);
            PabloBuilder body = pb.createScope();
            PabloAST * const starts = body.createOr(p, q);
            PabloAST * const next = body.createAnd(body.createAdvance(starts, 1), y);
            PabloAST * const fresh = body.createAnd(next, body.createNot(accum));
            body.createAssign(p, body.createAnd(fresh, z));
            body.createAssign(q, body.createAnd(fresh, body.createNot(z)));
            body.createAssign(accum, body.createOr(accum, next));
            body.createAssign(test, body.createOr(p, q));
            pb.createWhile(test, body);
            write(4, accum);
        }
        // In the cases of code motion, v is first assigned in an If, so that the simplifier
        // cannot replace it by a value.
        auto conditionalVar = [&](const std::string & name) {
            Var * const v = pb.createVar(name, x);
            PabloBuilder body = pb.createScope();
            update(body, v, c, 1, z);
            pb.createIf(c, body);
            return v;
        };
        {   // 5: a statement used only in an If, with an assignment before the If
            Var * const v = conditionalVar("v5");
            Var * const w = pb.createVar("w5", pb.createZeroes());
            PabloAST * const before = pb.createOr(v, y);
            PabloBuilder body1 = pb.createScope();
            update(body1, v, d, 2, e);
            pb.createIf(d, body1);
            PabloBuilder body2 = pb.createScope();
            update(body2, w, c, 1, before);
            // (This use of v keeps the If of d before that of c.)
            update(body2, w, c, 2, v);
            pb.createIf(c, body2);
            write(5, pb.createXor(w, v));
        }
        {   // 6: a statement used only in a While that assigns the Var
            Var * const v = conditionalVar("v6");
            PabloAST * const allowed = pb.createAnd(v, y);
            Var * const p = pb.createVar("p6", x);
            Var * const accum = pb.createVar("accum6", x);
            PabloBuilder body = pb.createScope();
            PabloAST * const next = body.createAnd(body.createAdvance(p, 1), allowed);
            PabloAST * const fresh = body.createAnd(next, body.createNot(accum));
            body.createAssign(v, body.createOr(v, body.createAdvance(p, 2)));
            body.createAssign(accum, body.createOr(accum, next));
            body.createAssign(p, fresh);
            pb.createWhile(p, body);
            write(6, pb.createXor(accum, v));
        }
        {   // 7: an If that reads the Var, followed by one that assigns it
            Var * const v = conditionalVar("v7");
            Var * const w = pb.createVar("w7", pb.createZeroes());
            PabloBuilder body1 = pb.createScope();
            update(body1, w, d, 1, v);
            pb.createIf(d, body1);
            PabloBuilder body2 = pb.createScope();
            update(body2, v, c, 2, e);
            pb.createIf(c, body2);
            write(7, pb.createXor(w, v));
        }
    }
};

typedef void (*TestFunctionType)(uint32_t fd);

static TestFunctionType generatePipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"));
    Scalar * const fileDescriptor = P.getInputScalar("fd");
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ReadSourceKernel>(fileDescriptor, bytes);
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(bytes, basis);
    StreamSet * const cases = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<VarReuseKernel>(basis, cases);
    StreamSet * const result = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(cases, result);
    P.CreateKernelCall<StdOutKernel>(result);
    return P.compile();
}

int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    CPUDriver driver("pablo_var_reuse");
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
