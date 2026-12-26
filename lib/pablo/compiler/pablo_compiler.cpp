/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <pablo/compiler/pablo_compiler.h>
#include <pablo/compiler/pablo_kernel.h>
#include <pablo/ast/codegenstate.h>
#include <pablo/ast/boolean.h>
#include <pablo/ast/arithmetic.h>
#include <pablo/ast/branch.h>
#include <pablo/ast/pablo_intrinsic.h>
#include <pablo/ast/pe_advance.h>
#include <pablo/ast/pe_debugprint.h>
#include <pablo/ast/pe_lookahead.h>
#include <pablo/ast/pe_matchstar.h>
#include <pablo/ast/pe_scanthru.h>
#include <pablo/ast/pe_infile.h>
#include <pablo/ast/pe_count.h>
#include <pablo/ast/pe_everynth.h>
#include <pablo/ast/pe_integer.h>
#include <pablo/ast/pe_string.h>
#include <pablo/ast/pe_zeroes.h>
#include <pablo/ast/pe_ones.h>
#include <pablo/ast/pe_repeat.h>
#include <pablo/ast/pe_pack.h>
#include <pablo/ast/pe_var.h>
#include <pablo/ast/pe_illustrator.h>
#include <pablo/ast/ps_assign.h>
#include <pablo/ast/ps_terminate.h>
#include <pablo/compiler/carry_manager.h>
#include <pablo/compiler/compressed_carry_manager.h>
#include <pablo/toolchain/pablo_toolchain.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamset.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Type.h>
#include <llvm/Support/raw_os_ostream.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/ADT/STLExtras.h> // for make_unique
#include <llvm/ADT/SmallPtrSet.h>
#include <kernel/core/streamset.h>
#include <pablo/compiler/printer_pablos.h>
#include <tuple>

using namespace llvm;
using namespace kernel;

namespace pablo {

using TypeId = PabloAST::ClassTypeId;
using IllustratorTypeId = Illustrate::IllustratorTypeId;

// The phi nodes of a branch are made in this order, so it must not depend on addresses:
// a set ordered by pointer made the generated IR differ from run to run, and the
// object cache's -VerifyCache report entries as stale.
using Vars = SmallVector<const Var *, 16>;

template <typename T>
using Vec = SmallVector<T, 64>;

inline static unsigned getAlignment(const Type * const type) {
    return type->getPrimitiveSizeInBits() / 8;
}

inline static unsigned getAlignment(const Value * const expr) {
    return getAlignment(expr->getType());
}

// Pablo stream types are zero-width placeholder vectors: a block of a stream of N-bit items is N bit blocks.
inline static unsigned getBitBlocksPerStreamBlock(const Type * type) {
    if (type->isArrayTy() && type->getArrayNumElements() == 1) {
        type = type->getArrayElementType();
    }
    if (type->isVectorTy()) {
        return cast<FixedVectorType>(type)->getElementType()->getIntegerBitWidth();
    }
    return 1;
}

void PabloCompiler::initializeKernelData(KernelBuilder & b) {
    mBranchCount = 0;
    examineBlock(b, mKernel->getEntryScope());
    mCarryManager->initializeCarryData(b, mKernel);
    if (CompileOptionIsSet(PabloCompilationFlags::EnableProfiling)) {
        const auto count = (mBranchCount * 2) + 1;
        mKernel->addInternalScalar(ArrayType::get(mKernel->getSizeTy(), count), "profile");
        mBasicBlock.reserve(count);
    }
}

void PabloCompiler::releaseKernelData(KernelBuilder & b) {
    mCarryManager->releaseCarryData(b);
}

void PabloCompiler::clearCarryData(KernelBuilder & b) {
    mCarryManager->clearCarryData(b);
}

void PabloCompiler::initializeIllustrator(KernelBuilder & b) {
    SmallVector<size_t, 8> loopIds;
    loopIds.push_back(1);
    size_t loopId = 1;
    if (identifyIllustratedValues(b, mKernel->getEntryScope(), loopIds, loopId)) {
        mContainsIllustratedValue.push_back(nullptr); // add a fake entry for the entry scope
    }
    assert (loopIds.size() == 1 && loopIds[0] == 1);
}

bool PabloCompiler::identifyIllustratedValues(KernelBuilder & b, const PabloBlock * const block, SmallVector<size_t, 8> & loopIds, size_t & currentLoopId) {
    bool containsAnyIllustratedValue = false;
    for (const Statement * statement : *block) {
        if (const Illustrate * il = dyn_cast<Illustrate>(statement)) {
            Constant * kernelName = b.GetString(getName());
            Constant * streamName = b.GetString(il->getName());
            Type * ty = il->getExpr()->getType();
            size_t rowCount = 1;
            if (LLVM_LIKELY(isa<ArrayType>(ty))) {
                rowCount = ty->getArrayNumElements();
                ty = ty->getArrayElementType();
            }
            if (LLVM_LIKELY(isa<VectorType>(ty))) {
                ty = cast<VectorType>(ty)->getElementType();
            }

            const size_t fieldWidth = ty->getPrimitiveSizeInBits();
            registerIllustrator(b, b.getScalarField(KERNEL_ILLUSTRATOR_CALLBACK_OBJECT),
                                kernelName, streamName, getHandle(),
                                rowCount, 1, fieldWidth, MemoryOrdering::RowMajor,
                                il->getIllustratorType(), il->getReplacementCharacter(0), il->getReplacementCharacter(1),
                                loopIds);

            containsAnyIllustratedValue = true;

        } else if (isa<Branch>(statement)) {
            const auto origLoopId = currentLoopId;
            loopIds.push_back(++currentLoopId);
            const bool any = identifyIllustratedValues(b, cast<Branch>(statement)->getBody(), loopIds, currentLoopId);
            if (LLVM_UNLIKELY(any)) {
                if (isa<While>(statement)) {
                    mContainsIllustratedValue.push_back(cast<While>(statement));
                }
            } else {
                currentLoopId = origLoopId;
            }
            loopIds.pop_back();
            containsAnyIllustratedValue |= any;
        }
    }
    return containsAnyIllustratedValue;
}

void PabloCompiler::compile(KernelBuilder & b) {
    assert (mCarryManager);
    mCarryManager->initializeCodeGen(b);
    assert (mKernel);
    PabloBlock * const entryBlock = mKernel->getEntryScope(); assert (entryBlock);
    // The kernel logic is compiled a second time when it rebuilds its carries.
    mMarker.clear();
    mMarker.emplace(entryBlock->createZeroes(), b.allZeroes());
    mMarker.emplace(entryBlock->createOnes(), b.allOnes());
    mBranchCount = 0;
    mWhileCount = 0;
    addBranchCounter(b);
    mEntryBlock = b.GetInsertBlock();
    if (LLVM_UNLIKELY(mKernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject && !mContainsIllustratedValue.empty())) {
        Value * ptr; Type * ty;
        std::tie(ptr, ty) = b.getScalarFieldPtr(KERNEL_ILLUSTRATOR_STRIDE_NUM);
        mIllustratorStrideNum = b.CreateLoad(ty, ptr);
        Value * val = b.CreateAdd(mIllustratorStrideNum, b.getSize(1));
        b.CreateStore(val, ptr);
        Function * enterKernel = b.getModule()->getFunction(KERNEL_ILLUSTRATOR_ENTER_KERNEL);
        FixedArray<Value *, 2> args;
        args[0] = b.getScalarField(KERNEL_ILLUSTRATOR_CALLBACK_OBJECT);
        args[1] = getHandle();
        b.CreateCall(enterKernel, args);
    }
    compileBlock(b, entryBlock);
    mCarryManager->finalizeCodeGen(b);
    if (LLVM_UNLIKELY(mKernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject && !mContainsIllustratedValue.empty())) {
        Function * exitKernel = b.getModule()->getFunction(KERNEL_ILLUSTRATOR_EXIT_KERNEL);
        FixedArray<Value *, 2> args;
        args[0] = b.getScalarField(KERNEL_ILLUSTRATOR_CALLBACK_OBJECT);
        args[1] = getHandle();
        b.CreateCall(exitKernel, args);
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief compileCarryRebuild
 ** ------------------------------------------------------------------------------------------------------------- */
void PabloCompiler::compileCarryRebuild(KernelBuilder & b) {
    assert (!mRebuildingCarries);
    mRebuildingCarries = true;
    compile(b);
    mRebuildingCarries = false;
    mCarryRebuildScratch.clear();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getCarryRebuildScratchPtr
 *
 * While rebuilding carries, the outputs of the kernel are written to scratch memory,
 * which LLVM removes along with the logic that only computes outputs.
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PabloCompiler::getCarryRebuildScratchPtr(KernelBuilder & b, const Var * var, Value * index1, Value * index2) {
    assert (mRebuildingCarries && var->isKernelParameter() && var->isReadNone());
    Type * type = CBuilder::convertTypeToLLVMContext(b.getContext(), var->getType());
    unsigned n = 1;
    if (type->isArrayTy()) {
        n = type->getArrayNumElements();
        type = type->getArrayElementType();
    }
    // Pablo stream types are zero-width placeholder vectors; store full bit blocks.
    if (type->isVectorTy()) {
        const auto m = getBitBlocksPerStreamBlock(type);
        type = b.getBitBlockType();
        if (LLVM_UNLIKELY(m > 1)) {
            type = ArrayType::get(type, m);
        }
    }
    ArrayType * const scratchTy = ArrayType::get(type, n);
    Value * scratch = nullptr;
    const auto f = mCarryRebuildScratch.find(var);
    if (f == mCarryRebuildScratch.end()) {
        scratch = b.CreateAllocaAtEntryPoint(scratchTy, nullptr, "carryRebuildScratch");
        mCarryRebuildScratch.emplace(var, scratch);
    } else {
        scratch = f->second;
    }
    if (LLVM_UNLIKELY(index2 != nullptr)) {
        report_fatal_error(StringRef(mKernel->getName() + ": rebuilding carries does not support writing output packs"));
    }
    if (var->isScalar()) {
        return scratch;
    }
    return b.CreateGEP(scratchTy, scratch, {b.getInt32(0), index1});
}

const Var * PabloCompiler::findInputParam(const Statement * const stmt, const Var * const param) const {
    const Var * expr = param;
    while (isa<Extract>(expr)) {
        expr = cast<Extract>(expr)->getArray();
    }
    const Var * const var = cast<Var>(expr);
    if (LLVM_LIKELY(var->isKernelParameter())) {
        return param;
    } else { // has an input been assigned to a Var?
        for (const PabloAST * const user : var->users()) {
            if (const Assign * const assign = dyn_cast<Assign>(user)) {
                if (assign->getVariable() == var) {
                    const PabloAST * const ref = assign->getValue();
                    if (LLVM_LIKELY(isa<Var>(ref) && dominates(assign, stmt))) {
                        const Var * expr = cast<Var>(ref);
                        while (isa<Extract>(expr)) {
                            expr = cast<Extract>(expr)->getArray();
                        }
                        for (unsigned i = 0; i < mKernel->getNumOfInputs(); ++i) {
                            if (expr == mKernel->getInput(i)) {
                                // found a matching assign/ref to an input var
                                return cast<Var>(ref);
                            }
                        }
                    }
                }
            }
        }
    }
    return nullptr;
}

void PabloCompiler::examineBlock(KernelBuilder & b, const PabloBlock * const block) {
    for (const Statement * stmt : *block) {
        if (LLVM_UNLIKELY(isa<Lookahead>(stmt))) {
            const Lookahead * const la = cast<Lookahead>(stmt);
            auto e = la->getExpression();
            if (LLVM_UNLIKELY(!isa<Var>(e))) {
                report_fatal_error("Lookahead " + stmt->getName() + " can only be performed on an input streamset");
            }
            const PabloAST * array = findInputParam(stmt, cast<Var>(e));
            while (array && isa<Extract>(array)) {
                array = cast<Extract>(array)->getArray();
            }
            bool notFound = true;
            for (unsigned i = 0; i < mKernel->getNumOfInputs(); ++i) {
                const Var * const input = mKernel->getInput(i);
                if (array == input) {
                    const auto & binding = mKernel->getInputStreamSetBinding(i);
                    size_t maxLookAhead = 0;
                    for (const auto & attr : binding.getAttributes()) {
                        if (attr.getKind() == kernel::Attribute::KindId::LookAhead) {
                            maxLookAhead = std::max(maxLookAhead, attr.amount());
                        }
                    }
                    if (LLVM_UNLIKELY(maxLookAhead < la->getAmount())) {
                        std::string tmp;
                        raw_string_ostream out(tmp);
                        array->print(out);
                        out << " must have a lookahead attribute of at least " << la->getAmount();
                        report_fatal_error(StringRef(out.str()));
                    }
                    notFound = false;
                    break;
                }
            }
            if (LLVM_UNLIKELY(notFound)) {
                report_fatal_error("Lookahead " + stmt->getName() + " can only be performed on an input streamset");
            }
        } else if (LLVM_UNLIKELY(isa<Branch>(stmt))) {
            ++mBranchCount;
            examineBlock(b, cast<Branch>(stmt)->getBody());
        } else if (LLVM_UNLIKELY(isa<Count>(stmt))) {
            Type * const type = CBuilder::convertTypeToLLVMContext(b.getContext(), stmt->getType());
            mKernel->addInternalScalar(type, stmt->getName().str());
        } else if (LLVM_UNLIKELY(isa<EveryNth>(stmt))) {
            const auto fieldWidth = b.getSizeTy()->getBitWidth();
            mKernel->addInternalScalar(b.getIntNTy(fieldWidth), stmt->getName().str());
        }
    }
}

void PabloCompiler::addBranchCounter(KernelBuilder & b) {
    if (CompileOptionIsSet(PabloCompilationFlags::EnableProfiling)) {
        Value * ptr; Type * ty;
        std::tie(ptr, ty) = b.getScalarFieldPtr("profile");
        assert (mBasicBlock.size() < ty->getArrayNumElements());
        ptr = b.CreateGEP(ty, ptr, {b.getInt32(0), b.getInt32(mBasicBlock.size())});
        const auto alignment = getAlignment(ty->getArrayElementType());
        Value * value = b.CreateAlignedLoad(ty->getArrayElementType(), ptr, alignment, false, "branchCounter");
        value = b.CreateAdd(value, ConstantInt::get(cast<IntegerType>(value->getType()), 1));
        b.CreateAlignedStore(value, ptr, alignment);
        mBasicBlock.push_back(b.GetInsertBlock());
    }
}

inline void PabloCompiler::compileBlock(KernelBuilder & b, const PabloBlock * const block) {
    for (const Statement * statement : *block) {
        compileStatement(b, statement);
    }
}

// The root Vars of the branch's escaped Vars, each once, in the order of getEscaped (the
// kernel's order of its variables).
Vars getRootVars(const Branch * const branch) {
    Vars vars;
    SmallPtrSet<const Var *, 16> seen;
    for (Var * var : branch->getEscaped()) {
        while (isa<Extract>(var)) {
            var = cast<Extract>(var)->getArray();
        }
        if (seen.insert(var).second) {
            vars.push_back(var);
        }
    }
    return vars;
}

void PabloCompiler::compileIf(KernelBuilder & b, const If * const ifStatement) {

    //
    //  The If-ElseZero stmt:
    //  if <predicate:expr> then <body:stmt>* elsezero <defined:var>* endif
    //  If the value of the predicate is nonzero, then determine the values of variables
    //  <var>* by executing the given statements.  Otherwise, the value of the
    //  variables are all zero.  Requirements: (a) no variable that is defined within
    //  the body of the if may be accessed outside unless it is explicitly
    //  listed in the variable list, (b) every variable in the defined list receives
    //  a value within the body, and (c) the logical consequence of executing
    //  the statements in the event that the predicate is zero is that the
    //  values of all defined variables indeed work out to be 0.
    //
    //  Simple Implementation with Phi nodes:  a phi node in the if exit block
    //  is inserted for each variable in the defined variable list.  It receives
    //  a zero value from the ifentry block and the defined value from the if
    //  body.
    //

    using IncomingVec = Vec<std::pair<const Var *, Value *>>;

    BasicBlock * const ifEntryBlock = b.GetInsertBlock();
    ++mBranchCount;
    BasicBlock * const ifBodyBlock = b.CreateBasicBlock("if.body_" + std::to_string(mBranchCount));
    BasicBlock * const ifEndBlock = b.CreateBasicBlock("if.end_" + std::to_string(mBranchCount));

    IncomingVec incoming;

    const auto escaped = getRootVars(ifStatement);

    for (const Var * var : escaped) {
        if (LLVM_UNLIKELY(var->isKernelParameter())) {
            compileExpression(b, var, false);
        } else {
            auto f = mMarker.find(var);
            if (LLVM_UNLIKELY(f == mMarker.end())) {
                std::string tmp;
                raw_string_ostream out(tmp);
                var->print(out);
                out << " is uninitialized prior to entering ";
                ifStatement->print(out);
                report_fatal_error(StringRef(out.str()));
            }
            incoming.emplace_back(var, f->second);
        }
    }

    mCarryManager->enterIfScope(b);

    Value * condition = compileExpression(b, ifStatement->getCondition());
    Value * const cond = mCarryManager->generateEntrySummaryTest(b, condition);
    auto ifBranch = b.CreateCondBr(cond, ifBodyBlock, ifEndBlock);
    if (const auto weight = mKernel->ifBodyUnlikelyWeight()) {
        ifBranch->setMetadata(LLVMContext::MD_prof, MDBuilder(b.getContext()).createBranchWeights(1, weight));
    }

    // Entry processing is complete, now handle the body of the if.
    b.SetInsertPoint(ifBodyBlock);

    mCarryManager->enterIfBody(b, ifEntryBlock);

    addBranchCounter(b);

    compileBlock(b, ifStatement->getBody());

    mCarryManager->leaveIfBody(b, b.GetInsertBlock());

    BasicBlock * ifExitBlock = b.GetInsertBlock();

    b.CreateBr(ifEndBlock);

    ifEndBlock->moveAfter(ifExitBlock);

    //End Block
    b.SetInsertPoint(ifEndBlock);

    mCarryManager->leaveIfScope(b, ifEntryBlock, ifExitBlock);

    for (const auto & i : incoming) {
        const Var * var; Value * incoming;
        std::tie(var, incoming) = i;

        auto f = mMarker.find(var);
        if (LLVM_UNLIKELY(f == mMarker.end())) {
            std::string tmp;
            raw_string_ostream out(tmp);
            out << "PHINode creation error: ";
            var->print(out);
            out << " was not assigned an outgoing value.";
            report_fatal_error(StringRef(out.str()));
        }

        Value * const outgoing = f->second;
        if (LLVM_UNLIKELY(incoming == outgoing)) {
            continue;
        }

        if (LLVM_UNLIKELY(incoming->getType() != outgoing->getType())) {
            std::string tmp;
            raw_string_ostream out(tmp);
            out << "PHINode creation error: incoming type of ";
            var->print(out);
            out << " (";
            incoming->getType()->print(out);
            out << ") differs from the outgoing type (";
            outgoing->getType()->print(out);
            out << ") within ";
            ifStatement->print(out);
            report_fatal_error(StringRef(out.str()));
        }
        SmallVector<char, 64> tmp;
        raw_svector_ostream name(tmp);
        PabloPrinter::print(var, name);
        PHINode * phi = b.CreatePHI(incoming->getType(), 2, name.str());
        phi->addIncoming(incoming, ifEntryBlock);
        phi->addIncoming(outgoing, ifExitBlock);
        f->second = phi;
    }

    addBranchCounter(b);
}

void PabloCompiler::compileWhile(KernelBuilder & b, const While * const whileStatement) {

    using IncomingVec = Vec<std::tuple<const Var *, Value *, Value *>>;

    BasicBlock * const whileEntryBlock = b.GetInsertBlock();

    const auto escaped = getRootVars(whileStatement);

#ifdef ENABLE_BOUNDED_WHILE
    PHINode * bound_phi = nullptr;  // Needed for bounded while loops.
#endif
    // On entry to the while structure, proceed to execute the first iteration
    // of the loop body unconditionally. The while condition is tested at the end of
    // the loop.

    for (const Var * var : escaped) {
        if (LLVM_UNLIKELY(var->isKernelParameter())) {
            mMarker.insert({var, compileExpression(b, var, false)});
        }
    }

    Value * illustratorObj = nullptr;

    if (LLVM_UNLIKELY(mKernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject)) {
        const auto f = std::find(mContainsIllustratedValue.begin(), mContainsIllustratedValue.end(), whileStatement);
        if (LLVM_UNLIKELY(f != mContainsIllustratedValue.end())) {
            illustratorObj = b.getScalarField(KERNEL_ILLUSTRATOR_CALLBACK_OBJECT);
            Function * fIllustratorEnterLoop = b.getModule()->getFunction(KERNEL_ILLUSTRATOR_ENTER_LOOP);
            FixedArray<Value *, 2> args;
            args[0] = illustratorObj;
            args[1] = getHandle();
            b.CreateCall(fIllustratorEnterLoop, args);
        }
    }

    mCarryManager->enterLoopScope(b);

    BasicBlock * whileBodyBlock = b.CreateBasicBlock("while.body_" + std::to_string(mBranchCount));
    BasicBlock * whileEndBlock = b.CreateBasicBlock("while.end_" + std::to_string(mBranchCount));
    ++mBranchCount;

    const PabloAST * const cond = whileStatement->getCondition();
    Value * outerCondition = compileExpression(b, cond);
    Value * const outerCond = mCarryManager->generateEntrySummaryTest(b, outerCondition);

    // (-CheckWhileProgress: the position of the lowest bit of a condition, the
    // block width if none, and whether it has none. The condition on entry is not
    // compared: it is often an initial value unrelated to what an iteration adds,
    // such as all the positions that may change, while the first iteration's new
    // bits also come from the carries of the previous block. So the first
    // iteration's condition is the first one compared, with the next one's.)
    auto lowestOf = [&](Value * const condition) -> std::pair<Value *, Value *> {
        const auto width = condition->getType()->getPrimitiveSizeInBits();
        Value * const bits = b.CreateBitCast(condition, b.getIntNTy(width));
        Value * const low = b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(bits), b.getInt64Ty());
        return {low, b.CreateIsNull(bits)};
    };
    b.CreateCondBr(outerCond, whileBodyBlock, whileEndBlock);

    b.SetInsertPoint(whileBodyBlock);
    //  (-pablo-count-while-iterations: the iterations so far, in this block.)
    const bool countIterations = mKernel->countsWhileIterations();
    const unsigned whileIndex = std::min(mWhileCount++, PabloKernel::MaxCountedWhiles - 1);
    PHINode * iterPhi = nullptr;
    if (LLVM_UNLIKELY(countIterations)) {
        iterPhi = b.CreatePHI(b.getInt64Ty(), 2, "while.iterations");
        iterPhi->addIncoming(b.getInt64(0), whileEntryBlock);
    }
    PHINode * lowPhi = nullptr;
    if (LLVM_UNLIKELY(CheckWhileProgress)) {
        // -1 (as a signed number, below every position): no earlier iteration.
        lowPhi = b.CreatePHI(b.getInt64Ty(), 2, "while.low");
        lowPhi->addIncoming(b.getInt64(-1), whileEntryBlock);
    }

    //
    // There are 3 sets of Phi nodes for the while loop.
    // (1) Carry-ins: (a) incoming carry data first iterations, (b) zero thereafter
    // (2) Carry-out accumulators: (a) zero first iteration, (b) |= carry-out of each iteration
    // (3) Next nodes: (a) values set up before loop, (b) modified values calculated in loop.
#ifdef ENABLE_BOUNDED_WHILE
    // (4) The loop bound, if any.
#endif

    IncomingVec variants;

    // for any Next nodes in the loop body, initialize to (a) pre-loop value.
    for (const auto var : escaped) {
        if (LLVM_UNLIKELY(!var->isKernelParameter())) {
            auto f = mMarker.find(var);
            if (LLVM_UNLIKELY(f == mMarker.end())) {
                std::string tmp;
                raw_string_ostream out(tmp);
                out << "PHINode creation error: ";
                var->print(out);
                out << " is uninitialized prior to entering ";
                whileStatement->print(out);
                report_fatal_error(StringRef(out.str()));
            }
            Value * entryValue = f->second;
            SmallVector<char, 64> tmp;
            raw_svector_ostream name(tmp);
            PabloPrinter::print(var, name);
            PHINode * const phi = b.CreatePHI(entryValue->getType(), 2, name.str());
            phi->addIncoming(entryValue, whileEntryBlock);
            f->second = phi;
            assert(mMarker[var] == phi);
            variants.emplace_back(var, phi, entryValue);
        }
    }
#ifdef ENABLE_BOUNDED_WHILE
    if (whileStatement->getBound()) {
        bound_phi = b.CreatePHI(b.getSizeTy(), 2, "while_bound");
        bound_phi->addIncoming(b.getSize(whileStatement->getBound()), whileEntryBlock);
    }
#endif

//    const auto f = mMarker.find(cond);
//    if (LLVM_LIKELY(f != mMarker.end())) {
//        mMarker.erase(f);
//    }

    mCarryManager->enterLoopBody(b, whileEntryBlock);
    addBranchCounter(b);
    if (LLVM_UNLIKELY(illustratorObj)) {
        Function * fIllustratorIterateLoop = b.getModule()->getFunction(KERNEL_ILLUSTRATOR_ITERATE_LOOP);
        assert (fIllustratorIterateLoop);
        FixedArray<Value *, 2> args;
        args[0] = illustratorObj;
        args[1] = getHandle();
        b.CreateCall(fIllustratorIterateLoop, args);
    }
    compileBlock(b, whileStatement->getBody());
    mCarryManager->leaveLoopBody(b);
    // After the whileBody has been compiled, we may be in a different basic block.
    BasicBlock * const whileExitBlock = b.GetInsertBlock();

#ifdef ENABLE_BOUNDED_WHILE
    if (whileStatement->getBound()) {
        Value * new_bound = b.CreateSub(bound_phi, b.getSize(1));
        bound_phi->addIncoming(new_bound, whileExitBlock);
        condition = b.CreateAnd(condition, b.CreateICmpUGT(new_bound, ConstantInt::getNullValue(b.getSizeTy())));
    }
#endif

    // and for any variant nodes in the loop body
    for (auto & variant : variants) {
        const Var * var; Value * incomingPhi;
        std::tie(var, incomingPhi, std::ignore) = variant;
        const auto f = mMarker.find(var);
        if (LLVM_UNLIKELY(f == mMarker.end())) {
            std::string tmp;
            raw_string_ostream out(tmp);
            out << "PHINode creation error: ";
            var->print(out);
            out << " is no longer assigned a value.";
            report_fatal_error(StringRef(out.str()));
        }

        Value * const outgoingValue = f->second;

        if (LLVM_UNLIKELY(incomingPhi->getType() != outgoingValue->getType())) {
            std::string tmp;
            raw_string_ostream out(tmp);
            out << "PHINode creation error: incoming type of ";
            var->print(out);
            out << " (";
            incomingPhi->getType()->print(out);
            out << ") differs from the outgoing type (";
            outgoingValue->getType()->print(out);
            out << ") within ";
            whileStatement->print(out);
            report_fatal_error(StringRef(out.str()));
        }

        // update the final outgoing value for the loop
        std::get<1>(variant) = outgoingValue;
        cast<PHINode>(incomingPhi)->addIncoming(outgoingValue, whileExitBlock);
    }

    // Terminate the while loop body with a conditional branch back.
    Value * const innerCondition = compileExpression(b, cond);
    Value * const exitCond = mCarryManager->generateExitSummaryTest(b, innerCondition);
    if (LLVM_UNLIKELY(CheckWhileProgress)) {
        // Another iteration must start from a later lowest bit than the previous
        // one did (or from none, with only carries pending). After the first
        // iteration, lowPhi is -1 and any position passes.
        const auto next = lowestOf(innerCondition);
        Value * const progress = b.CreateOr(b.CreateNot(exitCond), b.CreateOr(next.second, b.CreateICmpSGT(next.first, lowPhi)));
        std::string condName;
        raw_string_ostream out(condName);
        PabloPrinter::print(cond, out);
        std::string message;
        for (const char c : mKernel->getName() + ": While " + out.str()) {
            message += c;
            if (c == '%') message += '%';
        }
        message += " made no progress: lowest bit at %" PRIu64 ", then at %" PRIu64;
        b.CreateAssert(progress, message, lowPhi, next.first);
        lowPhi->addIncoming(next.first, b.GetInsertBlock());
    }
    Value * iterations = nullptr;
    if (LLVM_UNLIKELY(countIterations)) {
        iterations = b.CreateAdd(iterPhi, b.getInt64(1));
        iterPhi->addIncoming(iterations, b.GetInsertBlock());
    }
    BasicBlock * const whileLatchBlock = b.GetInsertBlock();
    b.CreateCondBr(exitCond, whileBodyBlock, whileEndBlock);

    whileEndBlock->moveAfter(whileExitBlock);

    b.SetInsertPoint(whileEndBlock);
    // phi out any escaped variant
    for (const auto & variant : variants) {
        const Var * var; Value * outgoingValue; Value * incomingValue;
        std::tie(var, outgoingValue, incomingValue) = variant;
        PHINode * const escapedValue = b.CreatePHI(outgoingValue->getType(), 2);
        escapedValue->addIncoming(incomingValue, whileEntryBlock);
        escapedValue->addIncoming(outgoingValue, whileExitBlock);
        auto f = mMarker.find(var);
        assert (f != mMarker.end());
        f->second = escapedValue;
    }
    PHINode * iterationsOut = nullptr;
    if (LLVM_UNLIKELY(countIterations)) {
        iterationsOut = b.CreatePHI(b.getInt64Ty(), 2, "while.iterations.out");
        iterationsOut->addIncoming(b.getInt64(0), whileEntryBlock);
        iterationsOut->addIncoming(iterations, whileLatchBlock);
    }
    mCarryManager->leaveLoopScope(b, whileEntryBlock, whileExitBlock);
    if (LLVM_UNLIKELY(countIterations)) {
        //  The block's count, into the kernel state.
        IntegerType * const i64 = b.getInt64Ty();
        auto fieldPtr = [&](const char * scalar, std::vector<Value *> index) {
            Value * ptr; Type * ty;
            std::tie(ptr, ty) = b.getScalarFieldPtr(scalar);
            index.insert(index.begin(), b.getInt32(0));
            return b.CreateGEP(ty, ptr, index);
        };
        auto add = [&](Value * const ptr, Value * const amount) {
            b.CreateStore(b.CreateAdd(b.CreateLoad(i64, ptr), amount), ptr);
        };
        add(fieldPtr(PabloKernel::WhileBlocksScalar, {b.getInt32(whileIndex)}), b.getInt64(1));
        add(fieldPtr(PabloKernel::WhileIterationsScalar, {b.getInt32(whileIndex)}), iterationsOut);
        Value * const maxPtr = fieldPtr(PabloKernel::WhileMaxScalar, {b.getInt32(whileIndex)});
        Value * const max = b.CreateLoad(i64, maxPtr);
        b.CreateStore(b.CreateSelect(b.CreateICmpUGT(iterationsOut, max), iterationsOut, max), maxPtr);
        Value * const last = b.getInt64(PabloKernel::WhileCountBuckets - 1);
        Value * const bucket = b.CreateSelect(b.CreateICmpUGT(iterationsOut, last), last, iterationsOut);
        add(fieldPtr(PabloKernel::WhileHistogramScalar, {b.getInt32(whileIndex), bucket}), b.getInt64(1));
    }
    if (LLVM_UNLIKELY(illustratorObj)) {
        Module * m = b.getModule();
        Function * fIllustratorExitLoop = m->getFunction(KERNEL_ILLUSTRATOR_EXIT_LOOP);
        assert (fIllustratorExitLoop);
        FixedArray<Value *, 2> args;
        args[0] = illustratorObj;
        args[1] = getHandle();
        b.CreateCall(fIllustratorExitLoop, args);
    }

    addBranchCounter(b);
}

void PabloCompiler::compileStatement(KernelBuilder & b, const Statement * const stmt) {
    if (LLVM_UNLIKELY(isa<If>(stmt))) {
        compileIf(b, cast<If>(stmt));
    } else if (LLVM_UNLIKELY(isa<While>(stmt))) {
        compileWhile(b, cast<While>(stmt));
    } else {
        const PabloAST * expr = stmt;
        Value * value = nullptr;
        if (isa<And>(stmt)) {
            Value * const op0 = compileExpression(b, stmt->getOperand(0));
            Value * const op1 = compileExpression(b, stmt->getOperand(1));
            value = b.simd_and(op0, op1, stmt->getName());
        } else if (isa<Or>(stmt)) {
            Value * const op0 = compileExpression(b, stmt->getOperand(0));
            Value * const op1 = compileExpression(b, stmt->getOperand(1));
            value = b.simd_or(op0, op1, stmt->getName());
        } else if (isa<Xor>(stmt)) {
            Value * const op0 = compileExpression(b, stmt->getOperand(0));
            Value * const op1 = compileExpression(b, stmt->getOperand(1));
            value = b.simd_xor(op0, op1, stmt->getName());
        } else if (const Sel * sel = dyn_cast<Sel>(stmt)) {
            Value* ifMask = compileExpression(b, sel->getCondition());
            Value* ifTrue = b.simd_and(ifMask, compileExpression(b, sel->getTrueExpr()));
            Value* ifFalse = b.simd_and(b.simd_not(ifMask), compileExpression(b, sel->getFalseExpr()));
            value = b.simd_or(ifTrue, ifFalse, stmt->getName());
        } else if (isa<Not>(stmt)) {
            Value * const op = compileExpression(b, stmt->getOperand(0));
            assert (op->getType()->isVectorTy());
            assert (cast<FixedVectorType>(op->getType())->getElementCount().getFixedValue() > 0);
            value = b.simd_not(op, stmt->getName());
        } else if (isa<Advance>(stmt)) {
            const Advance * const adv = cast<Advance>(stmt);
            // If our expr is an Extract op on a mutable Var then we need to pass the index value to the carry
            // manager so that it properly selects the correct carry bit.
            Value * expr = compileExpression(b, adv->getExpression());
            value = mCarryManager->advanceCarryInCarryOut(b, adv, expr);
        } else if (isa<IndexedAdvance>(stmt)) {
            const IndexedAdvance * const adv = cast<IndexedAdvance>(stmt);
            Value * strm = compileExpression(b, adv->getExpression());
            Value * index_strm = compileExpression(b, adv->getIndex());
            // If our expr is an Extract op on a mutable Var then we need to pass the index value to the carry
            // manager so that it properly selects the correct carry bit.
            value = mCarryManager->indexedAdvanceCarryInCarryOut(b, adv, strm, index_strm);
        } else if (const MatchStar * mstar = dyn_cast<MatchStar>(stmt)) {
            Value * const marker = compileExpression(b, mstar->getMarker());
            Value * const cc = compileExpression(b, mstar->getCharClass());
            Value * const marker_and_cc = b.simd_and(marker, cc);
            Value * const sum = mCarryManager->addCarryInCarryOut(b, mstar, marker_and_cc, cc);
            value = b.simd_or(b.simd_xor(sum, cc), marker, mstar->getName());
        } else if (const ScanThru * sthru = dyn_cast<ScanThru>(stmt)) {
            Value * const from = compileExpression(b, sthru->getScanFrom());
            Value * const thru = compileExpression(b, sthru->getScanThru());
            Value * const sum = mCarryManager->addCarryInCarryOut(b, sthru, from, thru);
            value = b.simd_and(sum, b.simd_not(thru), sthru->getName());
        } else if (const ScanTo * sthru = dyn_cast<ScanTo>(stmt)) {
            Value * const marker_expr = compileExpression(b, sthru->getScanFrom());
            Value * const to = b.simd_or(compileExpression(b, sthru->getScanTo()), b.getScalarField("EOFbit"));
            Value * const sum = mCarryManager->addCarryInCarryOut(b, sthru, marker_expr, b.simd_not(to));
            value = b.simd_and(sum, to, sthru->getName());
        } else if (const AdvanceThenScanThru * sthru = dyn_cast<AdvanceThenScanThru>(stmt)) {
            Value * const from = compileExpression(b, sthru->getScanFrom());
            Value * const thru = compileExpression(b, sthru->getScanThru());
            Value * const sum = mCarryManager->addCarryInCarryOut(b, sthru, from, b.simd_or(from, thru));
            value = b.simd_and(sum, b.simd_not(thru), sthru->getName());
        } else if (const AdvanceThenScanTo * sthru = dyn_cast<AdvanceThenScanTo>(stmt)) {
            Value * const from = compileExpression(b, sthru->getScanFrom());
            Value * const to = b.simd_or(compileExpression(b, sthru->getScanTo()), b.getScalarField("EOFbit"));
            Value * const sum = mCarryManager->addCarryInCarryOut(b, sthru, from, b.simd_or(from, b.simd_not(to)));
            value = b.simd_and(sum, to, sthru->getName());
        } else if (const TerminateAt * s = dyn_cast<TerminateAt>(stmt)) {
            Value * signal_strm = compileExpression(b, s->getExpr());
            BasicBlock * signalCallBack = b.CreateBasicBlock("signalCallBack");
            BasicBlock * postSignal = b.CreateBasicBlock("postSignal");
            b.CreateCondBr(b.bitblock_any(signal_strm), signalCallBack, postSignal);
            b.SetInsertPoint(signalCallBack);
            // Perhaps check for handler address and skip call back if none???
            Value * handler = b.getScalarField("handler_address");
            Function * const dispatcher = b.getModule()->getFunction("signal_dispatcher"); assert (dispatcher);
            FunctionType * fTy = dispatcher->getFunctionType();
            b.CreateCall(fTy, dispatcher, {handler, ConstantInt::get(b.getInt32Ty(), s->getSignalCode())});
            //Value * rel_position = b.createCountForwardZeroes(signal_strm);
            //Value * position = b.CreateAdd(b.getProcessedItemCount(), rel_position);
            b.setFatalTerminationSignal();
            b.CreateBr(postSignal);
            b.SetInsertPoint(postSignal);
            value = signal_strm;
        } else if (LLVM_UNLIKELY(isa<Assign>(stmt))) {
            expr = cast<Assign>(stmt)->getVariable();
            const auto n = cast<Var>(expr)->isKernelParameter() ? getBitBlocksPerStreamBlock(expr->getType()) : 1U;
            value = compileExpression(b, cast<Assign>(stmt)->getValue(), n == 1);
            if (LLVM_UNLIKELY(n > 1)) {
                // The value is a pointer to n bit blocks or one bit block that repeats.
                Value * const ptr = compileExpression(b, expr, false);
                Type * const bt = b.getBitBlockType();
                const bool isPtr = value->getType()->isPointerTy();
                for (unsigned i = 0; i < n; ++i) {
                    Value * const v = isPtr ? b.CreateBlockAlignedLoad(bt, b.CreateGEP(bt, value, b.getInt32(i))) : b.bitCast(value);
                    b.CreateBlockAlignedStore(v, b.CreateGEP(bt, ptr, b.getInt32(i)));
                }
                value = ptr;
            } else if (cast<Var>(expr)->isKernelParameter()) {
                Value * const ptr = compileExpression(b, expr, false);
                Type * const type = value->getType();
                auto & dl = b.getModule()->getDataLayout();
                const auto align = dl.getABITypeAlign(type).value();
                b.CreateAlignedStore(value, ptr, align);
                value = ptr;
            }
        } else if (const InFile * e = dyn_cast<InFile>(stmt)) {
            Value * EOFmask = b.getScalarField("EOFmask");
            value = b.simd_and(compileExpression(b, e->getExpr()), b.simd_not(EOFmask), stmt->getName());
        } else if (const AtEOF * e = dyn_cast<AtEOF>(stmt)) {
            Value * EOFbit = b.getScalarField("EOFbit");
            value = b.simd_and(compileExpression(b, e->getExpr()), EOFbit);
        } else if (const Count * c = dyn_cast<Count>(stmt)) {
            Value * EOFbit = b.getScalarField("EOFbit");
            Value * EOFmask = b.getScalarField("EOFmask");
            Value * const to_count = b.simd_and(b.simd_or(b.simd_not(EOFmask), EOFbit), compileExpression(b, c->getExpr()));
            Value * ptr; Type * ty;
            std::tie(ptr, ty) = b.getScalarFieldPtr(stmt->getName().str());
            const auto alignment = getAlignment(ty);
            Value * const countSoFar = b.CreateAlignedLoad(ty, ptr, alignment, c->getName() + "_accumulator");
            const auto fieldWidth = b.getSizeTy()->getBitWidth();
            Value * bitBlockCount = b.simd_popcount(b.getBitBlockWidth(), to_count);
            value = b.CreateAdd(b.mvmd_extract(fieldWidth, bitBlockCount, 0), countSoFar, "countSoFar");
            b.CreateAlignedStore(value, ptr, alignment);
        } else if (const EveryNth * e = dyn_cast<EveryNth>(stmt)) {
            Value * EOFbit = b.getScalarField("EOFbit");
            Value * EOFmask = b.getScalarField("EOFmask");
            Value * const to_count = b.simd_and(b.simd_or(b.simd_not(EOFmask), EOFbit), compileExpression(b, e->getExpr()));
            Value * ptr; Type * ty;
            std::tie(ptr, ty) = b.getScalarFieldPtr(stmt->getName().str());
            const auto alignment = getAlignment(ty);
            Value * const pending = b.CreateAlignedLoad(ty, ptr, alignment, e->getName() + "_accumulator");
            const auto fieldWidth = b.getSizeTy()->getBitWidth();
            const auto blockWidth = b.getBitBlockWidth();
            const auto hiBlock = (blockWidth / fieldWidth) - 1;
            const uint64_t n = e->getN()->value();
            size_t mask = 0x0;
            for (unsigned i = 0; i < sizeof(size_t) * 8; i += n) { mask = (mask << n) | 0x1; }
            Value * const vmask = b.getIntN(fieldWidth, mask);
            Value * const vn = b.getIntN(fieldWidth, n);
            Value * const fieldCounts = b.simd_popcount(fieldWidth, to_count);
            Value * const sumCounts = b.hsimd_partial_sum(fieldWidth, fieldCounts);
            Value * const splatPending = b.simd_fill(fieldWidth, pending);
            Value * const sumCountPend = b.simd_add(fieldWidth, sumCounts, splatPending);
            Value * const splatN = b.simd_fill(fieldWidth, vn);
            Value * const finalSumCounts = b.mvmd_dslli(fieldWidth, sumCountPend, splatPending, 1);
            Value * const shift = b.CreateURem(b.CreateSub(splatN, b.CreateURem(finalSumCounts, splatN)), splatN);
            Value * const splatMask = b.simd_fill(fieldWidth, vmask);
            Value * const finalNthMask = b.simd_sllv(fieldWidth, splatMask, shift);
            value = b.simd_pdep(fieldWidth, finalNthMask, to_count);
            Value * const pendingOut = b.CreateURem(b.mvmd_extract(fieldWidth, sumCountPend, hiBlock), vn);
            b.CreateAlignedStore(pendingOut, ptr, alignment);
        } else if (const Lookahead * l = dyn_cast<Lookahead>(stmt)) {
            const Var * stream = findInputParam(l, cast<Var>(l->getExpression()));
            Value * index = nullptr;
            if (LLVM_UNLIKELY(isa<Extract>(stream))) {
                index = compileExpression(b, cast<Extract>(stream)->getIndex(), true);
                stream = cast<Extract>(stream)->getArray();
            } else {
                index = b.getInt32(0);
            }
            const auto bit_shift = (l->getAmount() % b.getBitBlockWidth());
            const auto block_shift = (l->getAmount() / b.getBitBlockWidth());
            Value * lookAhead = b.loadInputStreamBlock(stream->getName(), index, b.getSize(block_shift));
            if (LLVM_UNLIKELY(bit_shift == 0)) {  // Simple case with no intra-block shifting.
                value = lookAhead;
            } else { // Need to form shift result from two adjacent blocks.
                Value * lookAhead1 = b.loadInputStreamBlock(stream->getName(), index, b.getSize(block_shift + 1));
                value = b.mvmd_dslli(1, lookAhead1, lookAhead, b.getBitBlockWidth() - bit_shift);
                value = b.CreateBitCast(value, b.getBitBlockType());
            }
        } else if (const Repeat * const s = dyn_cast<Repeat>(stmt)) {
            value = compileExpression(b, s->getValue()); 
            Type * const ty = CBuilder::convertTypeToLLVMContext(b.getContext(), s->getType());
            if (LLVM_LIKELY(ty->isVectorTy())) {
                const auto repeatWidth = value->getType()->getIntegerBitWidth();
                value = b.bitCast(b.simd_fill(repeatWidth, value));
            } else {
                value = b.CreateZExtOrTrunc(value, ty);
            }
        } else if (const PackH * const p = dyn_cast<PackH>(stmt)) {
            const auto sourceWidth = cast<FixedVectorType>(p->getValue()->getType())->getElementType()->getIntegerBitWidth();
            const auto packWidth = p->getFieldWidth()->value();
            assert (sourceWidth == packWidth);
            Value * const base = compileExpression(b, p->getValue(), false);
            const auto result_packs = sourceWidth/2;
            Type * bt = b.getBitBlockType();
            if (LLVM_LIKELY(result_packs > 1)) {
                value = b.CreateAllocaAtEntryPoint(ArrayType::get(bt, result_packs));
            }
            // (The packs are successive blocks: a second GEP index would select a field within a block.)
            for (unsigned i = 0; i < result_packs; ++i) {
                Value * A = b.CreateBlockAlignedLoad(bt, b.CreateGEP(bt, base, b.getInt32(i * 2)));
                Value * B = b.CreateBlockAlignedLoad(bt, b.CreateGEP(bt, base, b.getInt32(i * 2 + 1)));
                Value * P = b.bitCast(b.hsimd_packh(packWidth, A, B));
                if (LLVM_UNLIKELY(result_packs == 1)) {
                    value = P;
                    break;
                }
                b.CreateBlockAlignedStore(P, b.CreateGEP(bt, value, b.getInt32(i)));
            }
        } else if (const PackL * const p = dyn_cast<PackL>(stmt)) {   
            const auto sourceWidth = cast<FixedVectorType>(p->getValue()->getType())->getElementType()->getIntegerBitWidth();
            const auto packWidth = p->getFieldWidth()->value();
            assert (sourceWidth == packWidth);
            Value * const base = compileExpression(b, p->getValue(), false);
            const auto result_packs = sourceWidth/2;
            Type * bt = b.getBitBlockType();
            if (LLVM_LIKELY(result_packs > 1)) {
                value = b.CreateAllocaAtEntryPoint(ArrayType::get(bt, result_packs));
            }
            for (unsigned i = 0; i < result_packs; ++i) {
                Value * A = b.CreateBlockAlignedLoad(bt, b.CreateGEP(bt, base, b.getInt32(i * 2)));
                Value * B = b.CreateBlockAlignedLoad(bt, b.CreateGEP(bt, base, b.getInt32(i * 2 + 1)));
                Value * P = b.bitCast(b.hsimd_packl(packWidth, A, B));
                if (LLVM_UNLIKELY(result_packs == 1)) {
                    value = P;
                    break;
                }
                b.CreateBlockAlignedStore(P, b.CreateGEP(bt, value, b.getInt32(i)));
            }
        } else if (const DebugPrint * const d = dyn_cast<DebugPrint>(stmt)) {
          SmallVector<char, 64> tmp;
          raw_svector_ostream name(tmp);
          value = compileExpression(b, stmt->getOperand(0));
          stmt->print(name);
          if (value->getType()->isVectorTy()) {
              b.CallPrintRegister(name.str(), value);
          } else if (value->getType()->isIntegerTy()) {
              b.CallPrintInt(name.str(), value);
          }
        } else if (isa<Ternary>(stmt)) {
            unsigned char const mask = cast<Integer>(stmt->getOperand(0))->value();
            Value * const op0 = compileExpression(b, stmt->getOperand(1));
            Value * const op1 = compileExpression(b, stmt->getOperand(2));
            Value * const op2 = compileExpression(b, stmt->getOperand(3));
            value = b.simd_ternary(mask, op0, op1, op2);
            assert (value->getType() == b.getBitBlockType());
        } else if (const Illustrate * const il = dyn_cast<Illustrate>(stmt)) {
            // Should we use the name as the streamName? what if this is in a loop?
            // TODO: need to fix pablo printer still
            if (LLVM_UNLIKELY(mKernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject)) {
                Value * const op = compileExpression(b, stmt->getOperand(0));
                Constant * const blockWidth = b.getSize(b.getBitBlockWidth());
                Value * const from = b.CreateMul(mIllustratorStrideNum, blockWidth);
                Value * const length = b.CreateSub(blockWidth, b.getScalarField("EOFUnnecessaryData"));
                Value * const to = b.CreateAdd(from, length);

                Constant * kernelName = b.GetString(getName());
                Constant * streamName = b.GetString(il->getName());

                Value * addr = b.CreateAllocaAtEntryPoint(op->getType());
                b.CreateStore(op, addr);
                Value * adjAddr = b.CreateGEP(op->getType(), addr, b.CreateNeg(mIllustratorStrideNum));

                captureStreamData(b, kernelName, streamName, getHandle(),
                                  mIllustratorStrideNum, op->getType(), MemoryOrdering::RowMajor, adjAddr, from, to);
            }
            return;
        } else if (const IntrinsicCall * const call = dyn_cast<IntrinsicCall>(stmt)) {
            const auto n = call->getNumOperands();
            SmallVector<Value *, 2> argv;
            for (unsigned i = 0; i < n; ++i) {
                PabloAST * const arg = call->getOperand(i);
                argv.push_back(compileExpression(b, arg));
            }

            auto assertArgCount = [&](const size_t expectedArgCount) {
                if (LLVM_UNLIKELY(expectedArgCount != n)) {
                    SmallVector<char, 256> tmp;
                    raw_svector_ostream out(tmp);
                    out << "PabloCompiler: intrinsic id "
                        << (uint32_t) call->getIntrinsic() << ": "
                        << "invlaid number of arguments, "
                        << "expected " << expectedArgCount << ","
                        << "got " << argv.size();
                    report_fatal_error(StringRef(out.str()));
                }
            };

            switch (call->getIntrinsic()) {
                case Intrinsic::SpanUpTo:
                    assertArgCount(2);
                    value = mCarryManager->subBorrowInBorrowOut(b, stmt, argv[1], argv[0]);
                    break;
                case Intrinsic::InclusiveSpan:
                    assertArgCount(2);
                    value = b.simd_or(argv[1], mCarryManager->subBorrowInBorrowOut(b, stmt, argv[1], argv[0]));
                    break;
                case Intrinsic::ExclusiveSpan:
                    assertArgCount(2);
                    value = b.simd_and(b.simd_not(argv[0]), mCarryManager->subBorrowInBorrowOut(b, stmt, argv[1], argv[0]));
                    break;
                case Intrinsic::PrintRegister:
                    assertArgCount(1);
                    {
                        SmallVector<char, 256> tmp;
                        raw_svector_ostream out(tmp);
                        PabloPrinter::print(cast<PabloAST>(stmt), out);
                        b.CallPrintRegister(out.str(), argv[0]);
                    }
                    value = argv[0];
                    break;
                default:
                    {
                        SmallVector<char, 256> tmp;
                        raw_svector_ostream out(tmp);
                        out << "PabloCompiler: intrinsic id "
                            << (uint32_t) call->getIntrinsic()
                            << " was not recognized by the compiler";
                        report_fatal_error(StringRef(out.str()));
                    }
                    break;
            }

        } else {
            SmallVector<char, 256> tmp;
            raw_svector_ostream out(tmp);
            out << "PabloCompiler: ";
            stmt->print(out);
            out << " was not recognized by the compiler";
            report_fatal_error(StringRef(out.str()));
        }
        assert (expr);
        assert (value);
        mMarker[expr] = value;
        //if (DebugOptionIsSet(DumpTrace)) {
        //    dumpValueToConsole(b, expr, value);
        //}
    }
}

unsigned getIntegerBitWidth(const Type * ty) {
    if (ty->isArrayTy()) {
        assert (ty->getArrayNumElements() == 1);
        ty = ty->getArrayElementType();
    }
    if (ty->isVectorTy()) {
        assert (cast<FixedVectorType>(ty)->getNumElements() == 0);
        ty = cast<FixedVectorType>(ty)->getElementType();
    }
    return ty->getIntegerBitWidth();
}

Value * PabloCompiler::compileExpression(KernelBuilder & b, const PabloAST * const expr, const bool ensureLoaded) {

    const auto f = mMarker.find(expr);
    Value * value = nullptr;
    if (LLVM_LIKELY(f != mMarker.end())) {
        value = f->second;
    } else {
        if (isa<Integer>(expr)) {
            Type * intTy = CBuilder::convertTypeToLLVMContext(b.getContext(), cast<Integer>(expr)->getType());
            value = ConstantInt::get(intTy, cast<Integer>(expr)->value());
        } else if (isa<Zeroes>(expr)) {
            value = b.allZeroes();
        } else if (LLVM_UNLIKELY(isa<Ones>(expr))) {
            value = b.allOnes();
        } else if (isa<Extract>(expr)) {
            const Extract * const extract = cast<Extract>(expr);
            const Var * const var = extract->getArray();
            Value * const index = compileExpression(b, extract->getIndex());
            value = getPointerToVar(b, var, index);
        } else if (LLVM_UNLIKELY(isa<Var>(expr))) {
            const Var * const var = cast<Var>(expr);
            if (LLVM_LIKELY(var->isKernelParameter())) {
                const auto ip = b.saveIP();
#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
                Instruction * const inst = mEntryBlock->getFirstNonPHI();
                if (inst) {
                    b.SetInsertPoint(mEntryBlock, inst->getIterator());
                }
#else
                BasicBlock::iterator instIt = mEntryBlock->getFirstNonPHIIt();
                b.SetInsertPoint(mEntryBlock, instIt);
                if (instIt != mEntryBlock->end()) {
                    b.SetInsertPoint(mEntryBlock, instIt);
                }
#endif
                if (LLVM_UNLIKELY(mRebuildingCarries && var->isReadNone())) {
                    value = getCarryRebuildScratchPtr(b, var, b.getInt32(0), nullptr);
                } else if (var->isScalar()) {
                    value = b.getScalarFieldPtr(var->getName()).first;
                } else if (var->isReadOnly()) {
                    value = b.getInputStreamBlockPtr(var->getName(), b.getInt32(0));
                } else if (var->isReadNone()) {
                    value = b.getOutputStreamBlockPtr(var->getName(), b.getInt32(0));
                }
#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
                if (inst) {
#else
                if (instIt != mEntryBlock->end()) {
#endif
                    b.restoreIP(ip);
                }
            } else { // use before def error
                SmallVector<char, 128> tmp;
                raw_svector_ostream out(tmp);
                out << "PabloCompiler: ";
                expr->print(out);
                out << " is not a scalar value or was used before definition";
                report_fatal_error(StringRef(out.str()));
            }
        } else if (LLVM_UNLIKELY(isa<Operator>(expr))) {
            const Operator * const op = cast<Operator>(expr);
            const PabloAST * lh = op->getLH();
            const PabloAST * rh = op->getRH();
            if (isa<Var>(lh) || isa<Var>(rh)
                || getBitBlocksPerStreamBlock(lh->getType()) > 1 || getBitBlocksPerStreamBlock(rh->getType()) > 1) {
                if (getIntegerBitWidth(lh->getType()) != getIntegerBitWidth(rh->getType())) {
                    llvm::report_fatal_error("Integer types must be identical!");
                }
                const unsigned intWidth = std::min(getIntegerBitWidth(lh->getType()), getIntegerBitWidth(rh->getType()));
                const unsigned maskWidth = b.getBitBlockWidth() / intWidth;
                IntegerType * const maskTy = b.getIntNTy(maskWidth);
                FixedVectorType * const vTy = b.fwVectorType(intWidth);

                Value * baseLhv = nullptr;
                Value * lhvStreamIndex = nullptr;
                if (isa<Extract>(lh)) {
                    lhvStreamIndex = compileExpression(b, cast<Extract>(lh)->getIndex());
                    lh = cast<Extract>(lh)->getArray();
                } else if (isa<Var>(lh)) {
                    lhvStreamIndex = b.getInt32(0);

                } else {
                    baseLhv = compileExpression(b, lh, false);
                }

                Value * baseRhv = nullptr;
                Value * rhvStreamIndex = nullptr;
                if (isa<Extract>(rh)) {
                    rhvStreamIndex = compileExpression(b, cast<Extract>(rh)->getIndex());
                    rh = cast<Extract>(rh)->getArray();
                } else if (isa<Var>(rh)) {
                    rhvStreamIndex = b.getInt32(0);
                } else {
                    baseRhv = compileExpression(b, rh, false);
                }

                // An operand that is not a stream of the kernel is a pointer to intWidth packs or one pack that repeats.
                auto getPack = [&](Value * const base, llvm::Constant * const index) -> Value * {
                    if (base->getType()->isPointerTy()) {
                        return b.CreateBlockAlignedLoad(vTy, b.CreateGEP(vTy, base, index));
                    }
                    return b.CreateBitCast(base, vTy);
                };

                const TypeId typeId = op->getClassTypeId();

                if (LLVM_UNLIKELY(typeId == TypeId::Add || typeId == TypeId::Subtract)) {

                    value = b.CreateAllocaAtEntryPoint(vTy, b.getInt32(intWidth));

                    for (unsigned i = 0; i < intWidth; ++i) {
                        llvm::Constant * const index = b.getInt32(i);
                        Value * lhv = nullptr;
                        if (baseLhv) {
                            lhv = getPack(baseLhv, index);
                        } else {
                            lhv = getPointerToVar(b, cast<Var>(lh), lhvStreamIndex, index);
                            lhv = b.CreateBlockAlignedLoad(vTy, lhv);
                        }


                        Value * rhv = nullptr;
                        if (baseRhv) {
                            rhv = getPack(baseRhv, index);
                        } else {
                            rhv = getPointerToVar(b, cast<Var>(rh), rhvStreamIndex, index);
                            rhv = b.CreateBlockAlignedLoad(vTy, rhv);
                        }


                        Value * result = nullptr;
                        if (typeId == TypeId::Add) {
                            result = b.CreateAdd(lhv, rhv);
                        } else { // if (typeId == TypeId::Subtract) {
                            result = b.CreateSub(lhv, rhv);
                        }
                        b.CreateBlockAlignedStore(result, b.CreateGEP(vTy, value, index));
                    }

                } else {



                    value = UndefValue::get(b.fwVectorType(maskWidth));

                    for (unsigned i = 0; i < intWidth; ++i) {
                        llvm::Constant * const index = b.getInt32(i);
                        Value * lhv = nullptr;
                        if (baseLhv) {
                            lhv = getPack(baseLhv, index);
                        } else {
                            lhv = getPointerToVar(b, cast<Var>(lh), lhvStreamIndex, index);
                            lhv = b.CreateBlockAlignedLoad(vTy, lhv);
                        }


                        Value * rhv = nullptr;
                        if (baseRhv) {
                            rhv = getPack(baseRhv, index);
                        } else {
                            rhv = getPointerToVar(b, cast<Var>(rh), rhvStreamIndex, index);
                            rhv = b.CreateBlockAlignedLoad(vTy, rhv);
                        }

                        Value * comp = nullptr;
                        switch (typeId) {
                            case TypeId::GreaterThanEquals:
                            case TypeId::LessThan:
                                comp = b.simd_ult(intWidth, lhv, rhv);
                                break;
                            case TypeId::Equals:
                            case TypeId::NotEquals:
                                comp = b.simd_eq(intWidth, lhv, rhv);
                                break;
                            case TypeId::LessThanEquals:
                            case TypeId::GreaterThan:
                                comp = b.simd_ugt(intWidth, lhv, rhv);
                                break;
                            default: llvm_unreachable("invalid vector operator id");
                        }
                        Value * const mask = b.CreateZExtOrTrunc(b.hsimd_signmask(intWidth, comp), maskTy);
                        value = b.mvmd_insert(maskWidth, value, mask, i);
                    }
                    value = b.CreateBitCast(value, b.getBitBlockType());
                    switch (typeId) {
                        case TypeId::GreaterThanEquals:
                        case TypeId::LessThanEquals:
                        case TypeId::NotEquals:
                            value = b.CreateNot(value);
                        default: break;
                    }
                }

            } else {
                Value * const lhv = compileExpression(b, lh);
                Value * const rhv = compileExpression(b, rh);
                switch (op->getClassTypeId()) {
                    case TypeId::Add:
                        value = b.CreateAdd(lhv, rhv); break;
                    case TypeId::Subtract:
                        value = b.CreateSub(lhv, rhv); break;
                    case TypeId::LessThan:
                        value = b.CreateICmpULT(lhv, rhv); break;
                    case TypeId::LessThanEquals:
                        value = b.CreateICmpULE(lhv, rhv); break;
                    case TypeId::Equals:
                        value = b.CreateICmpEQ(lhv, rhv); break;
                    case TypeId::GreaterThanEquals:
                        value = b.CreateICmpUGE(lhv, rhv); break;
                    case TypeId::GreaterThan:
                        value = b.CreateICmpUGT(lhv, rhv); break;
                    case TypeId::NotEquals:
                        value = b.CreateICmpNE(lhv, rhv); break;
                    default: llvm_unreachable("invalid scalar operator id");
                }
            }
        } else { // use before def error
            std::string tmp;
            raw_string_ostream out(tmp);
            out << "PabloCompiler: ";
            expr->print(out);
            out << " was used before definition";
            report_fatal_error(StringRef(out.str()));
        }
        assert (value);
        // mMarker.insert({expr, value});
    }
    if (LLVM_UNLIKELY(value->getType()->isPointerTy() && ensureLoaded)) {

        size_t align = 0;
        Type * type = CBuilder::convertTypeToLLVMContext(b.getContext(), expr->getType());
        if (type->isIntegerTy()) {
            align = cast<IntegerType>(type)->getBitWidth() / 8;
        } else {
            type = b.getBitBlockType();
            align = b.getBitBlockWidth() / 8;
        }
        value = b.CreateAlignedLoad(type, value, align);
    }
    return value;
}

Value * PabloCompiler::getPointerToVar(KernelBuilder & b, const Var * var, Value * index1, Value * index2)  {

    assert (var && index1);
    if (LLVM_LIKELY(var->isKernelParameter())) {
        Value * ptr = nullptr;
        const auto ip = b.saveIP();
#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
        Instruction * const inst = mEntryBlock->getFirstNonPHI();
        if (inst) {
            b.SetInsertPoint(mEntryBlock, inst->getIterator());
        }
#else
        BasicBlock::iterator instIt = mEntryBlock->getFirstNonPHIIt();
        b.SetInsertPoint(mEntryBlock, instIt);
        if (instIt != mEntryBlock->end()) {
            b.SetInsertPoint(mEntryBlock, instIt);
        }
#endif
        if (LLVM_UNLIKELY(mRebuildingCarries && var->isReadNone() && !var->isScalar())) {
            ptr = getCarryRebuildScratchPtr(b, var, index1, index2);
        } else if (LLVM_UNLIKELY(var->isScalar())) {
            std::string tmp;
            raw_string_ostream out(tmp);
            out << mKernel->getName();
            out << ": cannot index scalar value ";
            var->print(out);
            report_fatal_error(StringRef(out.str()));
        } else if (var->isReadOnly()) {
            if (index2) {
                ptr = b.getInputStreamPackPtr(var->getName(), index1, index2);
            } else {
                ptr = b.getInputStreamBlockPtr(var->getName(), index1);
            }
        } else if (var->isReadNone()) {
            if (index2) {
                ptr = b.getOutputStreamPackPtr(var->getName(), index1, index2);
            } else {
                ptr = b.getOutputStreamBlockPtr(var->getName(), index1);
            }
        } else {
            std::string tmp;
            raw_string_ostream out(tmp);
            out << mKernel->getName();
            out << ": stream ";
            var->print(out);
            out << " cannot be read from or written to";
            report_fatal_error(StringRef(out.str()));
        }
#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
        if (inst) {
#else
        if (instIt != mEntryBlock->end()) {
#endif
            b.restoreIP(ip);
        }
        return ptr;
    } else {
        Value * const ptr = compileExpression(b, var, false);
        SmallVector<Value *, 3> offsets;
        offsets.push_back(ConstantInt::getNullValue(index1->getType()));
        offsets.push_back(index1);
        if (index2) {
            offsets.push_back(index2);
        }

        Type * type = CBuilder::convertTypeToLLVMContext(b.getContext(), var->getType());
        return b.CreateGEP(type, ptr, offsets);
    }
}

inline std::unique_ptr<CarryManager> makeCarryManager() {
    switch (CarryMode) {
        case PabloCarryMode::BitBlock:
            return std::make_unique<CarryManager>();
        case PabloCarryMode::Compressed:
            return std::make_unique<CompressedCarryManager>();
    }
    llvm_unreachable("Unknown CarryManager type!");
}

PabloCompiler::PabloCompiler(PabloKernel * const kernel)
: BlockKernelCompiler(kernel)
, mKernel(kernel)
, mCarryManager(makeCarryManager())
, mBranchCount(0) {
    assert ("PabloKernel cannot be null!" && kernel);
}

void PabloCompiler::dumpValueToConsole(KernelBuilder & b, const PabloAST * expr, llvm::Value * value) {
    SmallVector<char, 256> tmp;
    raw_svector_ostream name(tmp);
    expr->print(name);
    if (value->getType()->isVectorTy()) {
        b.CallPrintRegister(name.str(), value);
    } else if (value->getType()->isIntegerTy()) {
        b.CallPrintInt(name.str(), value);
    }
}

}
