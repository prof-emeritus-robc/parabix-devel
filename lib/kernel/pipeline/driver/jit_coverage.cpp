/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#include <kernel/pipeline/driver/jit_coverage.h>

#include <cstdint>
#include <cstdlib>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>
#include <llvm/ADT/SmallVector.h>
#include <llvm/ADT/StringExtras.h>
#include <llvm/IR/Constants.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Instructions.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/raw_ostream.h>
#include <toolchain/toolchain.h>

using namespace llvm;

namespace kernel {

namespace {

struct FunctionEdges {
    std::string Module;
    std::string Function;
    std::vector<std::pair<unsigned, unsigned>> Edges;   // (branch, successor)
    std::unique_ptr<uint8_t[]> Taken;                   // set by the generated code
};

// Kernels are compiled by several threads. Never deleted: generated code may still run on exit.
struct Registry {
    std::mutex Lock;
    std::vector<FunctionEdges> Functions;
};

void writeJITCoverage();

Registry & registry() {
    static Registry * const R = [] {
        std::atexit(writeJITCoverage);
        return new Registry();
    }();
    return *R;
}

void writeJITCoverage() {
    Registry & R = registry();
    std::lock_guard<std::mutex> L(R.Lock);
    std::error_code EC;
    raw_fd_ostream file(codegen::JITCoverageFile, EC, sys::fs::OF_Append);
    if (EC) {
        errs() << "cannot write the JIT coverage file " << codegen::JITCoverageFile << ": " << EC.message() << "\n";
        return;
    }
    // One write, since other processes may append to the file.
    std::string buffer;
    raw_string_ostream out(buffer);
    out << "# parabix-jit-coverage 1\n";
    for (const FunctionEdges & F : R.Functions) {
        out << "M ";
        printEscapedString(F.Module, out);
        out << "\nF " << F.Edges.size() << ' ';
        printEscapedString(F.Function, out);
        out << '\n';
        for (size_t i = 0; i < F.Edges.size(); ++i) {
            if (F.Taken[i]) {
                out << F.Edges[i].first << ':' << F.Edges[i].second << '\n';
            }
        }
    }
    out.flush();
    file.SetUnbuffered();
    file << buffer;
}

}

PreservedAnalyses JITCoveragePass::run(Function & F, FunctionAnalysisManager &) {

    // Tested by the number of successors: the classes of the branch instructions differ by LLVM version.
    SmallVector<Instruction *, 64> branches;
    size_t numEdges = 0;
    for (BasicBlock & BB : F) {
        Instruction * const T = BB.getTerminator();
        if (T->getNumSuccessors() > 1 && !T->isSpecialTerminator() && !isa<IndirectBrInst>(T)) {
            branches.push_back(T);
            numEdges += T->getNumSuccessors();
        }
    }

    FunctionEdges record;
    record.Module = F.getParent()->getModuleIdentifier();
    record.Function = F.getName().str();
    record.Edges.reserve(numEdges);
    record.Taken = std::make_unique<uint8_t[]>(numEdges);

    LLVMContext & C = F.getContext();
    Type * const int8Ty = Type::getInt8Ty(C);
    Type * const int64Ty = Type::getInt64Ty(C);
    PointerType * const ptrTy = PointerType::getUnqual(C);

    for (unsigned b = 0; b < branches.size(); ++b) {
        Instruction * const T = branches[b];
        BasicBlock * const from = T->getParent();
        for (unsigned s = 0; s < T->getNumSuccessors(); ++s) {
            BasicBlock * const to = T->getSuccessor(s);
            const auto address = reinterpret_cast<uintptr_t>(&record.Taken[record.Edges.size()]);
            record.Edges.emplace_back(b, s);
            BasicBlock * const edge = BasicBlock::Create(C, "jit_coverage", &F, to);
            IRBuilder<> builder(edge);
            // Threads store the same value to the same byte: atomic, at the cost of a plain store.
            StoreInst * const store = builder.CreateAlignedStore(
                ConstantInt::get(int8Ty, 1), ConstantExpr::getIntToPtr(ConstantInt::get(int64Ty, address), ptrTy), Align(1));
            store->setAtomic(AtomicOrdering::Monotonic);
            builder.CreateBr(to);
            T->setSuccessor(s, edge);
            // A phi node has one entry per edge: this edge takes the first still from the branch's block
            // (the values of several edges from one block are the same).
            for (PHINode & phi : to->phis()) {
                const int i = phi.getBasicBlockIndex(from);
                assert (i >= 0);
                phi.setIncomingBlock(i, edge);
            }
        }
    }

    Registry & R = registry();
    std::lock_guard<std::mutex> L(R.Lock);
    R.Functions.push_back(std::move(record));

    return numEdges ? PreservedAnalyses::none() : PreservedAnalyses::all();
}

}
