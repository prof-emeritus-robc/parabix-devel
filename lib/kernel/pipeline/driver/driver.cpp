#include <kernel/pipeline/driver/driver.h>
#include <kernel/pipeline/driver/jit_coverage.h>

#include <optional>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <llvm/IR/Module.h>
#include <toolchain/toolchain.h>
#include <toolchain/filter_regex.h>
#include <objcache/object_cache.h>
#include <srchash/source_hash.h>
#include <llvm/Support/raw_ostream.h>

#include <llvm/IR/Verifier.h>

#include <llvm/Analysis/AliasAnalysis.h>
#include <llvm/Analysis/AssumptionCache.h>
#include <llvm/Analysis/BlockFrequencyInfo.h>
#include <llvm/Analysis/BranchProbabilityInfo.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/Analysis/MemoryDependenceAnalysis.h>
#include <llvm/Analysis/MemorySSA.h>
#include <llvm/Analysis/OptimizationRemarkEmitter.h>
#include <llvm/Analysis/PhiValues.h>
#include <llvm/Analysis/PostDominators.h>
#include <llvm/Analysis/ProfileSummaryInfo.h>
#include <llvm/Analysis/TargetLibraryInfo.h>
#include <llvm/Analysis/TargetTransformInfo.h>

#include <llvm/IR/Dominators.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/MDBuilder.h>
#include <llvm/IR/PassManager.h>
#include <llvm/IR/LegacyPassManager.h>

#include <llvm/Passes/PassBuilder.h>
#include <llvm/Target/TargetMachine.h>             // for TargetMachine, Tar...
#include <llvm/Target/TargetOptions.h>             // for TargetOptions
#include <llvm/Transforms/AggressiveInstCombine/AggressiveInstCombine.h>
#include <llvm/Transforms/IPO.h>
#include <llvm/Transforms/InstCombine/InstCombine.h>
#include <llvm/Transforms/Scalar.h>
#include <llvm/Transforms/Scalar/DCE.h>
#include <llvm/Transforms/Scalar/EarlyCSE.h>
#include <llvm/Transforms/Scalar/GVN.h>
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wattributes"
#include <llvm/Transforms/Scalar/SROA.h>
#pragma GCC diagnostic pop
#include <llvm/Transforms/Scalar/MemCpyOptimizer.h>
#include <llvm/Transforms/Scalar/NewGVN.h>
#include <llvm/Transforms/Scalar/SimplifyCFG.h>
#include <llvm/Transforms/Scalar/Reassociate.h>
#include <llvm/Transforms/Utils.h>
#include <llvm/Transforms/Utils/Cloning.h>
#include <llvm/Transforms/Utils/Local.h>
#include <llvm/Transforms/Utils/PromoteMemToReg.h>

#include <llvm/IRPrinter/IRPrintingPasses.h>
#if LLVM_VERSION_INTEGER >= LLVM_VERSION_CODE(19, 0, 0)
#include <llvm/IR/PassInstrumentation.h>
#endif

#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/FileSystem.h>

using namespace kernel;
using namespace llvm;

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief CreateStreamSet
 ** ------------------------------------------------------------------------------------------------------------- */
StreamSet * BaseDriver::CreateStreamSet(const unsigned NumElements, const unsigned FieldWidth) noexcept {
    return new StreamSet(mBuilder->getContext(), NumElements, FieldWidth);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief CreateRepeatingStreamSet
 ** ------------------------------------------------------------------------------------------------------------- */
RepeatingStreamSet * BaseDriver::CreateRepeatingStreamSet(const unsigned FieldWidth, std::vector<std::vector<uint64_t>> && stringSet, const bool isDynamic) noexcept {
    // TODO: the stringSet will probably cause a memleak
    return new RepeatingStreamSet(mBuilder->getContext(), FieldWidth, std::move(stringSet), isDynamic, false);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief CreateUnalignedRepeatingStreamSet
 ** ------------------------------------------------------------------------------------------------------------- */
RepeatingStreamSet * BaseDriver::CreateUnalignedRepeatingStreamSet(const unsigned FieldWidth, std::vector<std::vector<uint64_t>> && stringSet, const bool isDynamic) noexcept {
    // TODO: the stringSet will probably cause a memleak
    return new RepeatingStreamSet(mBuilder->getContext(), FieldWidth, std::move(stringSet), isDynamic, true);
}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief CreateTruncatedStreamSet
 ** ------------------------------------------------------------------------------------------------------------- */
TruncatedStreamSet * BaseDriver::CreateTruncatedStreamSet(const StreamSet * data) noexcept {
    return new TruncatedStreamSet(mBuilder->getContext(), data);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief CreateConstant
 ** ------------------------------------------------------------------------------------------------------------- */
Scalar * BaseDriver::CreateScalar(not_null<Type *> scalarType) noexcept {
    return new Scalar(scalarType);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief CreateConstant
 ** ------------------------------------------------------------------------------------------------------------- */
Scalar * BaseDriver::CreateConstant(not_null<Constant *> value) noexcept {
    return new ScalarConstant(value);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief CreateCommandLineScalar
 ** ------------------------------------------------------------------------------------------------------------- */
Scalar * BaseDriver::CreateCommandLineScalar(CommandLineScalarType type) noexcept {
    Type * scalarTy = nullptr;
    switch (type) {

        #ifdef ENABLE_PAPI
        case CommandLineScalarType::PAPIEventList:
            scalarTy = PointerType::getUnqual(mBuilder->getContext()); break;
        #endif
        case CommandLineScalarType::ParabixIllustratorObject:
            scalarTy = mBuilder->getVoidPtrTy(); break;
        case CommandLineScalarType::DynamicMultithreadingAddSynchronizationThreshold:
        case CommandLineScalarType::DynamicMultithreadingRemoveSynchronizationThreshold:
            scalarTy = mBuilder->getFloatTy(); break;
        default:
            scalarTy = mBuilder->getSizeTy(); break;
    }


    return new CommandLineScalar(type, scalarTy);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief addKernel
 ** ------------------------------------------------------------------------------------------------------------- */
void BaseDriver::addKernel(not_null<Kernel *> kernel) {

    // Verify the I/O relationships were properly set / defaulted in.

    for (Binding & input : kernel->getInputScalarBindings()) {
        if (LLVM_UNLIKELY(input.getRelationship() == nullptr)) {
            report_fatal_error(StringRef(kernel->getName()) + "." + input.getName() + " must be set upon construction");
        }
    }

    if (LLVM_UNLIKELY(kernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject)) {
        // TODO: temporary design choice; need to rethink how we should handle implicit scalars
        auto illustratorObject = CreateCommandLineScalar(CommandLineScalarType::ParabixIllustratorObject);
        kernel->getInputScalarBindings().emplace_back(KERNEL_ILLUSTRATOR_CALLBACK_OBJECT, illustratorObject);
    }

    for (Binding & input : kernel->getInputStreamSetBindings()) {
        if (LLVM_UNLIKELY(input.getRelationship() == nullptr)) {
            report_fatal_error(StringRef(kernel->getName()) + "." + input.getName() + " must be set upon construction");
        }
    }
    for (Binding & output : kernel->getOutputStreamSetBindings()) {
        if (LLVM_UNLIKELY(output.getRelationship() == nullptr)) {
            report_fatal_error(StringRef(kernel->getName()) + "." + output.getName() + " must be set upon construction");
        }
    }
    for (Binding & output : kernel->getOutputScalarBindings()) {
        if (output.getRelationship() == nullptr) {
            output.setRelationship(CreateScalar(output.getType()));
        }
    }

    // A preserved kernel may be added again (e.g. reused as a family call in a
    // later pipeline).  Transfer its ownership rather than taking a second one,
    // which would delete it twice once preserved kernels are released.
    for (auto i = mPreservedKernel.rbegin(); i != mPreservedKernel.rend(); ++i) {
        if (i->get() == kernel) {
            i->release();
            mPreservedKernel.erase(std::next(i).base());
            break;
        }
    }

    mUncachedKernel.emplace_back(kernel);

}

class RemoveRedundantAllocaAndGEPInstructions : public PassInfoMixin<RemoveRedundantAllocaAndGEPInstructions> {
public:
    /// Run the pass over the function.
    PreservedAnalyses run(Function &F, AnalysisManager<Function> &AM);
};

class PHICanonicalizerPass : public PassInfoMixin<PHICanonicalizerPass> {
public:
    /// Run the pass over the function.
    PreservedAnalyses run(Function &F, AnalysisManager<Function> &AM);
};


class TracePass : public PassInfoMixin<TracePass> {
public:
    TracePass(KernelBuilder & b) : b(b), TraceFilter(std::make_shared<const Regex>(codegen::compileFilterRegex(codegen::TraceOption, "trace"))) {}
    PreservedAnalyses run(Function &F, AnalysisManager<Function> &AM);
private:
    KernelBuilder & b;
    // Shared: passes are copied, and a Regex cannot be
    std::shared_ptr<const Regex> TraceFilter;
};


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief AssertionBranchPass
 *
 * CBuilder::CreateAssert writes a call of the module's assert function, to which it passes the condition and
 * the arguments of the message. This replaces each by a branch on the condition to a block of its own, never
 * expected to be entered, that makes the call and does not return.
 *
 * The code between assertions is then in short blocks and without calls, which would end the lifetime of every
 * value in a vector register and could, for all that the optimizer knows, write any memory. (Thousands of calls
 * in one block also made the code generator of LLVM 23 overflow its stack.) As the condition is known to hold
 * after the branch, GVN removes later assertions of the same condition.
 *
 * CreateAssert cannot write the branch itself: its callers hold on to the block they are in, e.g. as the
 * incoming block of a PHI node.
 ** ------------------------------------------------------------------------------------------------------------- */
struct AssertionBranchPass : public PassInfoMixin<AssertionBranchPass> {

    PreservedAnalyses run(Function & F, FunctionAnalysisManager &) {
        Function * const assertFunc = F.getParent()->getFunction("assert");
        if (assertFunc == nullptr || assertFunc == &F) {
            return PreservedAnalyses::all();
        }
        SmallVector<CallInst *, 64> calls;
        for (BasicBlock & BB : F) {
            for (Instruction & I : BB) {
                if (CallInst * const ci = dyn_cast<CallInst>(&I)) {
                    if (ci->getCalledFunction() == assertFunc) {
                        calls.push_back(ci);
                    }
                }
            }
        }
        if (calls.empty()) {
            return PreservedAnalyses::all();
        }
        LLVMContext & C = F.getContext();
        MDNode * const unlikely = MDBuilder(C).createBranchWeights(1U << 20, 1);
        // From the last call of a block to the first, so that each split moves only the
        // instructions up to the next one.
        for (CallInst * const ci : reverse(calls)) {
            Value * const condition = ci->getArgOperand(0);
            BasicBlock * const BB = ci->getParent();
            BasicBlock * const passed = BB->splitBasicBlock(std::next(ci->getIterator()), "assert_passed");
            BasicBlock * const failed = BasicBlock::Create(C, "assert_failed", &F);
            BB->getTerminator()->eraseFromParent();
            ci->removeFromParent();
            IRBuilder<> builder(BB);
            builder.CreateCondBr(condition, passed, failed, unlikely);
            builder.SetInsertPoint(failed);
            builder.Insert(ci);
            ci->setArgOperand(0, builder.getFalse());
            ci->addFnAttr(llvm::Attribute::Cold);
            ci->setDoesNotReturn();
            builder.CreateUnreachable();
        }
        return PreservedAnalyses::none();
    }

    static bool isRequired() { return true; }
};

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief FilteredPrintFunctionPass
 ** ------------------------------------------------------------------------------------------------------------- */
class FilteredPrintFunctionPass : public PrintFunctionPass {
public:
    FilteredPrintFunctionPass(raw_ostream & OS,
                  const std::string & Banner = "")
    : PrintFunctionPass(OS, Banner)
    , RegexFilter(std::make_shared<const Regex>(codegen::compileFilterRegex(codegen::ShowIRFilter, "ToShow"))) {

    }

    PreservedAnalyses run(Function &F, AnalysisManager<Function> & A) {
        if (LLVM_UNLIKELY(RegexFilter->match(F.getName()))) {
            return PrintFunctionPass::run(F, A);
        } else {
            return PreservedAnalyses::all();
        }
    }

    static bool isRequired() { return true; }
private:
    std::shared_ptr<const Regex> RegexFilter;
};


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief runAllOptimizationPasses
 ** ------------------------------------------------------------------------------------------------------------- */
void BaseDriver::runAllOptimizationPasses(KernelBuilder & b,
                                          Kernel::SelectedOptimizationPasses & passes,
                                          TargetMachine * TM,
                                          SmallVector<char, 0> & UnoptimizedIROutput,
                                          SmallVector<char, 0> & OptimizedIROutput) {


    PassInstrumentationCallbacks PIC;

    CGSCCAnalysisManager CGAM;
    FunctionAnalysisManager FAM;
    ModuleAnalysisManager MAM;

    CGAM.registerPass([&] { return PassInstrumentationAnalysis(&PIC); });

    #ifndef NDEBUG
    #define ADD_VERIFY_IR_PASS true
    #else
    const auto __verifyIR = codegen::DebugOptionIsSet(codegen::VerifyIR);
    #define ADD_VERIFY_IR_PASS  LLVM_UNLIKELY(__verifyIR)
    #endif

    if (ADD_VERIFY_IR_PASS) {
        MAM.registerPass([&] { return VerifierAnalysis(); });
    }
    MAM.registerPass([&] { return ProfileSummaryAnalysis(); });
    MAM.registerPass([&] { return PassInstrumentationAnalysis(&PIC); });
    MAM.registerPass([&] { return InlineAdvisorAnalysis(); });
    MAM.registerPass([&] { return LazyCallGraphAnalysis(); });


    FAM.registerPass([&] { return PassInstrumentationAnalysis(&PIC); });
    FAM.registerPass([&] { return TargetIRAnalysis(); });

    FAM.registerPass([&] { return AssumptionAnalysis(); });
    FAM.registerPass([&] { return DominatorTreeAnalysis(); });
    FAM.registerPass([&] { return PostDominatorTreeAnalysis(); });
    FAM.registerPass([&] { return TargetLibraryAnalysis(); });
    FAM.registerPass([&] { return AAManager(); });

    FAM.registerPass([&] { return LoopAnalysis(); });
    FAM.registerPass([&] { return PhiValuesAnalysis(); });
    FAM.registerPass([&] { return MemoryDependenceAnalysis(); });
    FAM.registerPass([&] { return MemorySSAAnalysis(); });
    FAM.registerPass([&] { return OptimizationRemarkEmitterAnalysis(); });

    FAM.registerPass([&] { return BranchProbabilityAnalysis(); });
    FAM.registerPass([&] { return BlockFrequencyAnalysis(); });


    CGAM.registerPass([&] { return FunctionAnalysisManagerCGSCCProxy(); });
    CGAM.registerPass([&] { return ModuleAnalysisManagerCGSCCProxy(MAM); });

    MAM.registerPass([&] { return FunctionAnalysisManagerModuleProxy(FAM); });
    MAM.registerPass([&] { return CGSCCAnalysisManagerModuleProxy(CGAM); });

    FAM.registerPass([&] { return ModuleAnalysisManagerFunctionProxy(MAM); });
    FAM.registerPass([&] { return CGSCCAnalysisManagerFunctionProxy(CGAM); });

    // The passes above (in particular ModuleInlinerPass, added below) can depend on
    // additional analyses that vary by LLVM version and are otherwise easy to miss
    // registering by hand; a stale/missing registration corrupts silently in a
    // Release build since AnalysisManager::lookUpPass only asserts in debug builds.
    // PassBuilder::register*Analyses only fills in analyses that aren't already
    // registered above, so our explicit choices (e.g. PassInstrumentationAnalysis
    // bound to our own PIC) are preserved.
    LoopAnalysisManager LAM;
    PassBuilder PB(TM, PipelineTuningOptions(), std::nullopt, &PIC);
    PB.registerModuleAnalyses(MAM);
    PB.registerCGSCCAnalyses(CGAM);
    PB.registerFunctionAnalyses(FAM);
    PB.registerLoopAnalyses(LAM);
    PB.crossRegisterProxies(LAM, FAM, CGAM, MAM);

    ModulePassManager MPM;
    FunctionPassManager FPM;

    Module & M = *b.getModule();

    // PrintFunctionPass/FilteredPrintFunctionPass only store a raw_ostream&, and the
    // passes aren't actually run until MPM.run() at the end of this function, so the
    // backing raw_svector_ostream must outlive that call -- it cannot be scoped to
    // just the "if" block that constructs it.
    std::optional<raw_svector_ostream> unoptimizedIROut;
    std::optional<raw_svector_ostream> optimizedIROut;

    if (LLVM_UNLIKELY(codegen::ShowUnoptimizedIROption != codegen::OmittedOption)) {
        UnoptimizedIROutput.reserve(M.getInstructionCount() * 256);
        unoptimizedIROut.emplace(UnoptimizedIROutput);
        if (codegen::ShowIRFilter.empty()) {
            FPM.addPass(PrintFunctionPass(*unoptimizedIROut));
        } else {
            FPM.addPass(FilteredPrintFunctionPass(*unoptimizedIROut));
        }
    }
    if (ADD_VERIFY_IR_PASS) {
        MPM.addPass(VerifierPass());
    }
    if (LLVM_UNLIKELY(!codegen::TraceOption.empty())) {
        FPM.addPass(TracePass(b));
    }
    if (LLVM_UNLIKELY(codegen::AnyAssertionOptionIsSet())) {
        FPM.addPass(AssertionBranchPass());
    }
    if (codegen::EnableModuleInliner) {
        MPM.addPass(ModuleInlinerPass());
    }

    FPM.addPass(RemoveRedundantAllocaAndGEPInstructions());
    FPM.addPass(SimplifyCFGPass());
    FPM.addPass(SROAPass(SROAOptions::ModifyCFG));
    // A kernel can opt out of InstCombine by adding the NoInstCombinePass marker.
    const bool kernelSkipsInstCombine =
        std::find(passes.begin(), passes.end(), Kernel::OptimizationPass::NoInstCombinePass) != passes.end();
    if (!kernelSkipsInstCombine) {
    #if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
        FPM.addPass(llvm::InstCombinePass());
    #else
        llvm::InstCombineOptions Opts;
        //Opts.VerifyFixpoint = false;
        FPM.addPass(llvm::InstCombinePass(Opts));
    #endif
    }
    FPM.addPass(DCEPass());
    FPM.addPass(ReassociatePass());
    FPM.addPass(GVNPass());

    using P = Kernel::OptimizationPass;

    for (const P pass : passes) {
        switch (pass) {
             case P::AggressiveInstCombinePass:
                FPM.addPass(AggressiveInstCombinePass());
                break;
            case P::DCEPass:
                FPM.addPass(DCEPass());
                break;
            case P::EarlyCSEPass:
                FPM.addPass(EarlyCSEPass());
                break;
            case P::MemCpyOptPass:
                FPM.addPass(MemCpyOptPass());
                break;
            case P::NewGVNPass:
                FPM.addPass(NewGVNPass());
                break;
            case P::SimplifyCFGPass:
                FPM.addPass(SimplifyCFGPass());
                break;
            case P::PHICanonicalizerPass:
                FPM.addPass(PHICanonicalizerPass());
                break;
            case P::NoInstCombinePass:   // marker only, handled above
                break;
        }
    }

    // ShowIRFilter
    if (LLVM_UNLIKELY(codegen::ShowIROption != codegen::OmittedOption)) {
        OptimizedIROutput.reserve(M.getInstructionCount() * 256);
        optimizedIROut.emplace(OptimizedIROutput);
        if (codegen::ShowIRFilter.empty()) {
            FPM.addPass(PrintFunctionPass(*optimizedIROut));
        } else {
            FPM.addPass(FilteredPrintFunctionPass(*optimizedIROut));
        }
    }

    // Last, so that the edges are those of the optimized code, and not shown by --ShowIR.
    if (LLVM_UNLIKELY(!codegen::JITCoverageFile.empty())) {
        FPM.addPass(JITCoveragePass());
    }

    MPM.addPass(createModuleToFunctionPassAdaptor(std::move(FPM)));

    if (ADD_VERIFY_IR_PASS) {
        MPM.addPass(VerifierPass());
    }

    #undef ADD_VERIFY_IR_PASS

    MPM.run(M, MAM);

}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief constructor
 ** ------------------------------------------------------------------------------------------------------------- */
BaseDriver::BaseDriver(std::string && moduleName)
: mContext(new LLVMContext())
, mMainModule(new Module(moduleName, *mContext))
, mBuilder(nullptr)
, mObjectCache(nullptr) {
    // For a program that made a driver without parsing a command line: thread
    // counts of 0 (automatic) are resolved here.
    codegen::resolveThreadCounts();
    if (LLVM_UNLIKELY(codegen::EnableObjectCache)) {
        mObjectCache.reset(new ParabixObjectCache(parabix::getKernelCompilerHash()));
    }
}

BaseDriver::~BaseDriver() {

}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief RemoveRedundantAllocaAndGEPInstructions::run
 ** ------------------------------------------------------------------------------------------------------------- */
PreservedAnalyses RemoveRedundantAllocaAndGEPInstructions::run(Function &F,
                                                 FunctionAnalysisManager &AM) {

    assert (!F.empty());


    SmallVector<AllocaInst *, 32> allocas;

    BasicBlock & bb = F.getEntryBlock();

#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
    Instruction * inst = bb.getFirstNonPHIOrDbgOrLifetime();
    while (inst) {
        #ifndef NDEBUG
        for (unsigned i = 0; i < inst->getNumOperands(); ++i) {
            Value * const op = inst->getOperand(i);
            if (op == nullptr) {
                report_fatal_error("null operand");
            }
        }
        #endif
        Instruction * const nextNode = inst->getNextNode();
        if (isa<AllocaInst>(inst) || isa<GetElementPtrInst>(inst)) {
            if (LLVM_UNLIKELY(inst->getNumUses() == 0)) {
                inst->eraseFromParent();
                inst = nextNode;
                continue;
            }
        }
        if (isa<AllocaInst>(inst)) {
            if (isAllocaPromotable(cast<AllocaInst>(inst))) {
                allocas.push_back(cast<AllocaInst>(inst));
            }
        }
        inst = nextNode;
    }
#else
    BasicBlock::iterator it = bb.getFirstNonPHIOrDbgOrLifetime();
    while (it != bb.end()) {
        Instruction &inst = *it++;

        if (isa<AllocaInst>(inst) || isa<GetElementPtrInst>(inst)) {
            if (LLVM_UNLIKELY(inst.use_empty())) {
                inst.eraseFromParent();
                continue;
            }
        }

        if (auto *allocaInst = dyn_cast<AllocaInst>(&inst)) {
            if (isAllocaPromotable(allocaInst)) {
                allocas.push_back(allocaInst);
            }
        }
    }
#endif

    if (!allocas.empty()) {
        auto &DT = AM.getResult<DominatorTreeAnalysis>(F);
        PromoteMemToReg(allocas, DT);
    }

    return PreservedAnalyses::all();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief PHICanonicalizerPass::run
 ** ------------------------------------------------------------------------------------------------------------- */
PreservedAnalyses PHICanonicalizerPass::run(Function &F, FunctionAnalysisManager &AM) {

    assert (!F.empty());

    // LLVM is not aggressive enough with how it deals with phi nodes. To ensure that
    // we collapse every phi node in which all incoming values are identical into the
    // incoming value, we execute the following mini optimization pass.

    // TODO: check the newer versions of LLVM to see if any can do this now.

    SmallVector<BasicBlock *, 16> preds;
    SmallVector<Value *, 16> value;
    SmallVector<bool, 16> taken;

    bool anyPhis = false;

    for (BasicBlock & bb : F) {

        preds.assign(pred_begin(&bb), pred_end(&bb));
        const auto n = preds.size();
        value.resize(n);

        Instruction * inst = &bb.front();
        while (isa<PHINode>(inst)) {
            PHINode * const phi = cast<PHINode>(inst);
            #ifndef NDEBUG
            if (LLVM_UNLIKELY(phi->getNumIncomingValues() != n || n == 0)) {
                bb.print(errs(), nullptr, true, false);
                errs() << "\n\nIllegal PHINode: ";
                phi->print(errs(), true);
            }
            #endif
            inst = inst->getNextNode();
            if (LLVM_LIKELY(phi->hasNUsesOrMore(1))) {
                Value * const value = phi->getIncomingValue(0);
                assert (value);
                const auto n = phi->getNumIncomingValues();
                for (unsigned i = 1; i != n; ++i) {
                    Value * const op = phi->getIncomingValue(i);
                    assert (op);
                    if (LLVM_LIKELY(op != value)) {
                        goto keep_phi_node;
                    }
                }
                phi->replaceAllUsesWith(value);
            }

            RecursivelyDeleteDeadPHINode(phi);
            continue;
            // ----------------------------------------------------------------------------------
            //  canonicalize the phi node ordering for the eliminate duplicate phi node function
            // ----------------------------------------------------------------------------------
keep_phi_node:
            // A block can have several edges from one predecessor (a switch with several cases to it); the phi
            // then has one entry per edge, so each entry takes the first predecessor slot of its block not yet taken.
            bool canonicalize = false;
            taken.assign(n, false);
            for (unsigned i = 0; i != n; ++i) {
                unsigned j = 0;
                while (j != n && (taken[j] || preds[j] != phi->getIncomingBlock(i))) ++j;
                assert ("phi-node has invalid incoming block?" && j != n);
                if (LLVM_UNLIKELY(j == n)) { canonicalize = false; break; }
                taken[j] = true;
                canonicalize |= (j != i);
                value[j] = phi->getIncomingValue(i);
            }
            if (canonicalize) {
                for (unsigned i = 0; i != n; ++i) {
                    phi->setIncomingBlock(i, preds[i]);
                    phi->setIncomingValue(i, value[i]);
                }
            }
            anyPhis = true;
        }
        if (LLVM_LIKELY(anyPhis)) {
            EliminateDuplicatePHINodes(&bb);
        }
    }

    // No changes, all analyses are preserved.
    return PreservedAnalyses::all();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief TracePass::run
 ** ------------------------------------------------------------------------------------------------------------- */
PreservedAnalyses TracePass::run(Function &F, FunctionAnalysisManager & AM) {

    SmallVector<Instruction *, 16> toTrace;
    for (auto & B : F) {

        assert (toTrace.empty());

        for (Instruction & inst : B) {
            if (LLVM_UNLIKELY(TraceFilter->match(inst.getName()))) {
                toTrace.push_back(&inst);
            }
        }

        if (LLVM_LIKELY(toTrace.empty())) {
            continue;
        }

        for (Instruction * I : toTrace) {
#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(20, 0, 0)
            Instruction * N = I;
            if (LLVM_UNLIKELY(isa<PHINode>(I))) {
                N = B.getFirstNonPHIOrDbgOrLifetime();
            } else if (LLVM_LIKELY(I != B.getTerminator())) {
                assert (I->getNextNode());
                N = I->getNextNode();
            }
#else
            BasicBlock::iterator N = I->getIterator();
            if (LLVM_UNLIKELY(isa<PHINode>(I))) {
                N = B.getFirstNonPHIOrDbgOrLifetime();
            } else if (LLVM_LIKELY(I != B.getTerminator())) {
                assert(N != B.end() && "Iterator out of bounds unexpectedly");
                ++N;
            }
#endif
            b.SetInsertPoint(N);
            const Type *ty = I->getType();
            if (ty->isIntOrPtrTy()) {
                b.CallPrintInt(I->getName(), I);
            } else if (ty->isVectorTy()) {
                b.CallPrintRegister(I->getName(), I);
            }
        }
        toTrace.clear();
    }


    // No changes, all analyses are preserved.
    return PreservedAnalyses::all();

}
