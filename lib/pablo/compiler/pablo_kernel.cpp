/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <pablo/compiler/pablo_kernel.h>
#include <pablo/ast/codegenstate.h>
#include <pablo/compiler/pablo_compiler.h>
#include <pablo/ast/pe_var.h>
#include <pablo/ast/pe_zeroes.h>
#include <pablo/ast/pe_ones.h>
#include <pablo/passes/passes.h>
#include <pablo/passes/carryextent.hpp>
#include <pablo/compiler/printer_pablos.h>

#include <pablo/toolchain/pablo_toolchain.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamset.h>
#include <toolchain/toolchain.h>
#include <toolchain/filter_regex.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/ErrorHandling.h>
#include <pablo/ast/branch.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <llvm/Support/raw_ostream.h>

#include <llvm/Transforms/Scalar.h>
#include <llvm/Transforms/Utils/Local.h>
#include <llvm/Transforms/IPO.h>
#include <llvm/Transforms/InstCombine/InstCombine.h>
#include <llvm/Transforms/AggressiveInstCombine/AggressiveInstCombine.h>
#include <llvm/Transforms/Scalar/DCE.h>
// #include <llvm/Transforms/Scalar/EarlyCSE.h>
#include <llvm/Transforms/Scalar/NewGVN.h>
#include <llvm/Analysis/AssumptionCache.h>
#include <llvm/Analysis/OptimizationRemarkEmitter.h>
#include <llvm/Analysis/TargetTransformInfo.h>
#include <llvm/Analysis/TargetLibraryInfo.h>
#include <llvm/Analysis/AliasAnalysis.h>
#include <llvm/Analysis/LoopInfo.h>
#include <llvm/Analysis/MemorySSA.h>

#include <llvm/IR/PassManager.h>
#ifndef NDEBUG
#include <llvm/IR/Verifier.h>
#endif

#include <codegen/LLVMTypeSystemInterface.h>
#include <kernel/illustrator/illustrator.h>

#define BEGIN_SCOPED_REGION {
#define END_SCOPED_REGION }

using namespace kernel;
using namespace IDISA;
using namespace llvm;

namespace pablo {

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief instantiateKernelCompiler
 ** ------------------------------------------------------------------------------------------------------------- */
std::unique_ptr<KernelCompiler> PabloKernel::instantiateKernelCompiler(KernelBuilder & /* b */) {
    return std::make_unique<PabloCompiler>(const_cast<PabloKernel *>(this));
}

Var * PabloKernel::getInputStreamVar(const std::string & name) {
    const auto port = mPabloCompiler->getStreamPort(name);
    assert (port.Type == PortType::Input);
    Var * const input = mInputs[port.Number];
    assert (&input->getType()->getContext() == mContext);
    return input;
}

std::vector<PabloAST *> PabloKernel::getInputStreamSet(const std::string & name) {
    const auto port = mPabloCompiler->getStreamPort(name);
    assert (port.Type == PortType::Input);
    const Binding & input = getInputStreamSetBinding(port.Number);
    const auto numOfStreams = IDISA::getNumOfStreams(input.getType());
    std::vector<PabloAST *> inputSet(numOfStreams);
    for (unsigned i = 0; i < numOfStreams; i++) {
        Var * const input = mInputs[port.Number];
        assert (&input->getType()->getContext() == mContext);
        inputSet[i] = mEntryScope->createExtract(input, mEntryScope->getInteger(i));
    }
    return inputSet;
}

template void PabloKernel::writeOutputStreamSet(const std::string & name, std::vector<Var *> s);
template void PabloKernel::writeOutputStreamSet(const std::string & name, std::vector<PabloAST *> s);

template <class T> void PabloKernel::writeOutputStreamSet(const std::string & name, std::vector<T *> s) {
    const auto port = mPabloCompiler->getStreamPort(name);
    assert (port.Type == PortType::Output);
    Var * outputVar = mOutputs[port.Number];
    assert (&outputVar->getType()->getContext() == mContext);
    for (unsigned i = 0; i < s.size(); i++) {
        mEntryScope->createAssign(mEntryScope->createExtract(outputVar, mEntryScope->getInteger(i)), s[i]);
    }
}

Var * PabloKernel::getOutputStreamVar(const std::string & name) {
    const auto port = mPabloCompiler->getStreamPort(name);
    assert (port.Type == PortType::Output);
    Var * const output = mOutputs[port.Number];
    assert (&output->getType()->getContext() == mContext);
    return output;
}

Var * PabloKernel::getOutputScalarVar(const std::string & name) {
    for (Var * out : mScalarOutputVars) {
        if (out->getName().compare(name) == 0) {
            assert (&out->getType()->getContext() == mContext);
            return out;
        }
    }
    report_fatal_error("Kernel does not contain scalar " + StringRef(name));
}

Var * PabloKernel::makeVariable(const String * const name, Type * const type) {
    assert (type && &type->getContext() == mContext);
    for (Var * const var : mVariables) {
        if (var->getClassTypeId() == ClassTypeId::Var) {
            if (LLVM_UNLIKELY(&var->getName() == name)) {
                assert (&var->getType()->getContext() == mContext);
                return var;
            }
        }
    }
    Var * const var = new Var(type, name);
    mVariables.push_back(var);
    return var;
}

Extract * PabloKernel::makeExtract(Var * const array, PabloAST * const index) {
    assert (array && &array->getType()->getContext() == mContext);
    assert (array && &array->getType()->getContext() == mContext);
    for (Var * const var : mVariables) {
        if (var->getClassTypeId() == ClassTypeId::Extract) {
            Extract * const ext = cast<Extract>(var);
            assert (&ext->getType()->getContext() == mContext);
            if (ext->getArray() == array && ext->getIndex() == index) {
                return ext;
            }
        }
    }
    Type * type = array->getType(); assert (type);
    assert (&type->getContext() == mContext);
    if (LLVM_LIKELY(isa<ArrayType>(type))) {
        type = cast<ArrayType>(type)->getArrayElementType();
    } else {
        std::string tmp;
        raw_string_ostream out(tmp);
        out << "cannot extract element from ";
        array->print(out);
        out << ": ";
        type->print(out);
        out << " is not an array type";
        throw std::runtime_error(out.str());
    }
    Extract * const ext = new Extract(type, array, index);
    for (auto const & user : array->users()) {
        if (isa<PabloKernel>(user)) {
            ext->addUser(this);
            break;
        }
    }
    mVariables.push_back(ext);
    return ext;
}

Zeroes * PabloKernel::getNullValue(Type * type) {
    if (LLVM_LIKELY(type == nullptr)) {
        type = getStreamTy();
    }
    assert (&type->getContext() == mContext);
    for (PabloAST * constant : mConstants) {
        if (isa<Zeroes>(constant) && constant->getType() == type) {
            return cast<Zeroes>(constant);
        }
    }
    Zeroes * value = new Zeroes(type);
    mConstants.push_back(value);
    return value;
}

Ones * PabloKernel::getAllOnesValue(Type * type) {
    if (LLVM_LIKELY(type == nullptr)) {
        type = getStreamTy();
    }
    assert (&type->getContext() == mContext);
    for (PabloAST * constant : mConstants) {
        if (isa<Ones>(constant) && constant->getType() == type) {
            return cast<Ones>(constant);
        }
    }
    Ones * value = new Ones(type);
    mConstants.push_back(value);
    return value;
}

void PabloKernel::addInternalProperties(KernelBuilder & b) {
    // A Pablo kernel is driven by its input streams: without any, it has no
    // number of items to process, and its final block (where the EOF marks
    // are set) cannot be compiled.  (A kernel of a stream computed from
    // nothing, such as the positions of the text, takes the text as an input.)
    // (Checked here, when the kernel is compiled: some kernels bind their
    // inputs after the PabloKernel is constructed.)
    if (LLVM_UNLIKELY(getNumOfStreamInputs() == 0)) {
        report_fatal_error(llvm::StringRef("PabloKernel ") + getName() + ": a Pablo kernel must have an input stream set");
    }
    mPabloCompiler = reinterpret_cast<PabloCompiler *>(b.getCompiler());
    auto & C = b.getContext();
    mContext = &C;
    mSizeTy = b.getSizeTy();
    mStreamTy = b.getStreamTy();
    mSymbolTable.reset(new SymbolGenerator());
    mEntryScope = new PabloBlock(this);


    for (const Binding & ss : mInputStreamSets) {
        Type * ty = CBuilder::convertTypeToLLVMContext(C, ss.getType());
        Var * param = new Var(ty, makeName(ss.getName()), Var::KernelInputStream);
        param->addUser(this);
        mInputs.push_back(param);
        mVariables.push_back(param);
    }
    for (const Binding & ss : mOutputStreamSets) {
        Type * ty = CBuilder::convertTypeToLLVMContext(C, ss.getType());
        Var * result = new Var(ty, makeName(ss.getName()), Var::KernelOutputStream);
        result->addUser(this);
        mOutputs.push_back(result);
        mVariables.push_back(result);
    }
    for (const Binding & ss : mOutputScalars) {
        Type * ty = CBuilder::convertTypeToLLVMContext(C, ss.getType());
        Var * result = new Var(ty, makeName(ss.getName()), Var::KernelOutputScalar);
        result->addUser(this);
        mOutputs.push_back(result);
        mVariables.push_back(result);
        mScalarOutputVars.push_back(result);
    }
    generatePabloMethod();
    pablo_function_passes(this);
    checkCarryExtent(b);
    mPabloCompiler->initializeKernelData(b);
    mPabloCompiler = nullptr;
    mSizeTy = nullptr;
    mStreamTy = nullptr;
}

bool PabloKernel::hasLocalCarries() const {
    //  (Not while counting While iterations: the counts are kernel state, which a
    //  kernel rebuilding its carries could update from concurrent segments.)
    return EnableLocalCarries && !mCountWhileIterations && hasAttribute(kernel::Attribute::KindId::LocalCarries);
}

bool countsWhileIterations(const std::string & kernelName) {
    return !PabloCountWhileRegEx.empty() && codegen::compileFilterRegex(PabloCountWhileRegEx, "pablo-count-while-iterations").match(kernelName);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getCarryRebuildStrides
 *
 * The strides to reprocess cover the declared CarryExtent, or one stride if none is declared.
 ** ------------------------------------------------------------------------------------------------------------- */
unsigned PabloKernel::getCarryRebuildStrides() const {
    if (LLVM_LIKELY(!hasLocalCarries())) {
        return 0;
    }
    const auto declared = findAttribute(kernel::Attribute::KindId::LocalCarries).amount();
    const auto stride = getStride();
    return (declared == 0) ? 1 : (declared + stride - 1) / stride;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief checkCarryExtent
 *
 * Verify that the CarryExtent of a kernel that rebuilds its carries is within its declared amount.
 ** ------------------------------------------------------------------------------------------------------------- */
void PabloKernel::checkCarryExtent(KernelBuilder & b) const {
    const auto rebuild = hasLocalCarries();
    if (LLVM_LIKELY(!rebuild && !ShowCarryExtent)) {
        return;
    }
    const auto result = CarryExtent::analyze(this);
    if (LLVM_UNLIKELY(ShowCarryExtent)) {
        std::string tmp;
        raw_string_ostream out(tmp);
        out << getName() << ": ";
        if (result.Qualifies) {
            out << "CarryExtent " << result.Extent;
        } else {
            out << "no CarryExtent: ";
            PabloPrinter::print(result.Disqualifier, out);
        }
        out << "\n";
        errs() << out.str();
    }
    if (rebuild) {
        const auto declared = findAttribute(kernel::Attribute::KindId::LocalCarries).amount();
        const auto limit = getCarryRebuildStrides() * b.getBitBlockWidth();
        if (LLVM_UNLIKELY(!result.Qualifies || result.Extent > limit)) {
            std::string tmp;
            raw_string_ostream out(tmp);
            out << getName() << ": LocalCarries";
            if (declared) {
                out << "(" << declared << ")";
            }
            if (result.Qualifies) {
                out << " exceeded: the CarryExtent is " << result.Extent << ", more than " << limit;
            } else {
                out << " requires Advances to be the only carry-generating operations, but found: ";
                PabloPrinter::print(result.Disqualifier, out);
            }
            report_fatal_error(StringRef(out.str()));
        }
    }
}

void PabloKernel::addAutomaticAttributes() {
    // The strides reprocessed to rebuild the carries precede the segment, so they must
    // remain in the input buffers.
    if (const auto strides = getCarryRebuildStrides()) {
        for (Binding & input : mInputStreamSets) {
            const auto items = strides * getStride() * ceiling(input.getRate().getUpperBound());
            if (input.hasAttribute(kernel::Attribute::KindId::LookBehind)) {
                const auto current = input.findAttribute(kernel::Attribute::KindId::LookBehind).amount();
                input.findOrAddAttribute(kernel::Attribute::KindId::LookBehind, std::max<size_t>(current, items));
            } else {
                input.addAttribute(LookBehind(items));
            }
        }
    }
    // A provisional stride writes into the next segment's output, so its kernel cannot run
    // segments concurrently: that would undo the point of rebuilding the carries.
    if (!EnableProvisionalLookAheadStride || hasLocalCarries() || (mFlags & Kernel::KernelFlags::RequiresIllustratorObject)) {
        return;
    }
    bool hasLookAhead = false;
    for (const Binding & input : mInputStreamSets) {
        hasLookAhead |= input.hasLookahead();
    }
    if (hasLookAhead && meetsProvisionalLookAheadStrideRequirements()) {
        setProvisionalLookAheadStride();
    }
}

bool PabloKernel::isCachable() const {
    // (The progress checks of the Whiles are not in the kernels' names: not cached.)
    return (mFlags & Kernel::KernelFlags::RequiresIllustratorObject) == 0 && !CheckWhileProgress;
}

void PabloKernel::linkExternalMethods(KernelBuilder & b) {
    if (LLVM_UNLIKELY(mFlags & Kernel::KernelFlags::RequiresIllustratorObject)) {
        BEGIN_SCOPED_REGION
        FixedArray<Type *, 2> params;
        params[0] = b.getVoidPtrTy();
        params[1] = b.getVoidPtrTy();
        FunctionType * funTy = FunctionType::get(b.getVoidTy(), params, false);
        b.LinkFunction(KERNEL_ILLUSTRATOR_ENTER_KERNEL, funTy, (void*)&illustratorEnterKernel);
        b.LinkFunction(KERNEL_ILLUSTRATOR_ENTER_LOOP, funTy, (void*)&illustratorEnterLoop);
        b.LinkFunction(KERNEL_ILLUSTRATOR_ITERATE_LOOP, funTy, (void*)&illustratorIterateLoop);
        b.LinkFunction(KERNEL_ILLUSTRATOR_EXIT_LOOP, funTy, (void*)&illustratorExitLoop);
        b.LinkFunction(KERNEL_ILLUSTRATOR_EXIT_KERNEL, funTy, (void*)&illustratorExitKernel);
        END_SCOPED_REGION
    }
    Kernel::linkExternalMethods(b);
}

void PabloKernel::generateInitializeMethod(KernelBuilder & b) {
    if (LLVM_UNLIKELY(mFlags & Kernel::KernelFlags::RequiresIllustratorObject)) {
        auto & C = b.getContext();
        mContext = &C;
        mPabloCompiler = reinterpret_cast<PabloCompiler *>(b.getCompiler());
        mPabloCompiler->initializeIllustrator(b);
        mPabloCompiler = nullptr;
    }
}

void PabloKernel::generateDoBlockMethod(KernelBuilder & b) {
    auto & C = b.getContext();
    mContext = &C;
    mPabloCompiler = reinterpret_cast<PabloCompiler *>(b.getCompiler());
    mSizeTy = b.getSizeTy();
    mStreamTy = b.getStreamTy();
    mPabloCompiler->compile(b);
    mPabloCompiler = nullptr;
    mSizeTy = nullptr;
    mStreamTy = nullptr;
}

void PabloKernel::generateCarryRebuildMethod(KernelBuilder & b) {
    auto & C = b.getContext();
    mContext = &C;
    mPabloCompiler = reinterpret_cast<PabloCompiler *>(b.getCompiler());
    mSizeTy = b.getSizeTy();
    mStreamTy = b.getStreamTy();
    mPabloCompiler->compileCarryRebuild(b);
    mPabloCompiler = nullptr;
    mSizeTy = nullptr;
    mStreamTy = nullptr;
}

void PabloKernel::generateFinalBlockMethod(KernelBuilder & b, Value * const remainingBytes) {
    // Standard Pablo convention for final block processing: set a bit marking
    // the position just past EOF, as well as a mask marking all positions past EOF.
    auto & C = b.getContext();
    mContext = &C;
    assert (remainingBytes);
    assert (&remainingBytes->getType()->getContext() == mContext);
    assert (remainingBytes->getType()->isIntegerTy());
    if (LLVM_UNLIKELY(mFlags & Kernel::KernelFlags::RequiresIllustratorObject)) {
        b.setScalarField("EOFUnnecessaryData", b.CreateSub(b.getSize(b.getBitBlockWidth()), remainingBytes));
    }
    b.setScalarField("EOFbit", b.bitblock_set_bit(remainingBytes));
    b.setScalarField("EOFmask", b.bitblock_mask_from(remainingBytes));
    RepeatDoBlockLogic(b);
}

void PabloKernel::generateFinalizeMethod(KernelBuilder & b) {
    auto & C = b.getContext();
    mContext = &C;
    mPabloCompiler = reinterpret_cast<PabloCompiler *>(b.getCompiler());
    mPabloCompiler->releaseKernelData(b);
    if (LLVM_UNLIKELY(mCountWhileIterations)) {
        //  The counts of each While that ran, to stderr.
        Function * const dprintf = b.GetDprintf();
        Value * const fd = b.getInt32(2);
        IntegerType * const i64 = b.getInt64Ty();
        auto at = [&](const char * scalar, std::vector<unsigned> index) -> Value * {
            Value * ptr; Type * ty;
            std::tie(ptr, ty) = b.getScalarFieldPtr(scalar);
            std::vector<Value *> gep{b.getInt32(0)};
            for (unsigned i : index) gep.push_back(b.getInt32(i));
            return b.CreateLoad(i64, b.CreateGEP(ty, ptr, gep));
        };
        for (unsigned w = 0; w < MaxCountedWhiles; w++) {
            Value * const blocks = at(WhileBlocksScalar, {w});
            BasicBlock * const report = b.CreateBasicBlock("whileCountReport");
            BasicBlock * const next = b.CreateBasicBlock("whileCountNext");
            b.CreateCondBr(b.CreateICmpNE(blocks, b.getInt64(0)), report, next);
            b.SetInsertPoint(report);
            b.CreateCall(dprintf, {fd, b.GetString("While iterations: %s, While %u: %" PRIu64 " blocks, %" PRIu64
                                                   " iterations, max %" PRIu64 "; blocks by iterations:"),
                                   b.GetString(getName()), b.getInt32(w), blocks,
                                   at(WhileIterationsScalar, {w}), at(WhileMaxScalar, {w})});
            for (unsigned k = 0; k < WhileCountBuckets; k++) {
                Value * const n = at(WhileHistogramScalar, {w, k});
                BasicBlock * const show = b.CreateBasicBlock("whileCountBucket");
                BasicBlock * const after = b.CreateBasicBlock("whileCountBucketNext");
                b.CreateCondBr(b.CreateICmpNE(n, b.getInt64(0)), show, after);
                b.SetInsertPoint(show);
                const std::string format = (k + 1 == WhileCountBuckets) ? " %u+:%" PRIu64 : " %u:%" PRIu64;
                b.CreateCall(dprintf, {fd, b.GetString(format), b.getInt32(k), n});
                b.CreateBr(after);
                b.SetInsertPoint(after);
            }
            b.CreateCall(dprintf, {fd, b.GetString("\n")});
            b.CreateBr(next);
            b.SetInsertPoint(next);
        }
    }
    if (CompileOptionIsSet(PabloCompilationFlags::EnableProfiling)) {

        SmallVector<char, 256> tmp;
        raw_svector_ostream out(tmp);
        out << "./" << getName() << ".profile";

        Value * const fd = b.CreateOpenCall(b.GetString(out.str()),
                                             b.getInt32(O_WRONLY | O_CREAT | O_TRUNC),
                                             b.getInt32(S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH));

        Function * dprintf = b.GetDprintf();

        Value * profile; Type * profileTy;

        std::tie(profile, profileTy) = b.getScalarFieldPtr("profile");


        unsigned branchCount = 0;

        for (const auto bb : mPabloCompiler->mBasicBlock) {

            std::string tmp;
            raw_string_ostream str(tmp);
            str << "%lu\t";
            str << bb->getName();
            str << "\n";

            Value * taken = b.CreateLoad(profileTy, b.CreateGEP(profileTy, profile, {b.getInt32(0), b.getInt32(branchCount++)}));
            b.CreateCall(dprintf, {fd, b.GetString(str.str()), taken});

        }

        b.CreateCloseCall(fd);
    }
    mPabloCompiler = nullptr;
}

bool PabloKernel::requiresExplicitPartialFinalStride() const {
    return true;
}

String * PabloKernel::makeName(const llvm::StringRef prefix) const {
    return mSymbolTable->makeString(getContext(), prefix);
}

Integer * PabloKernel::getInteger(const int64_t value, unsigned intWidth) const {
    return mSymbolTable->getInteger(getContext(), value, intWidth);
}

llvm::IntegerType * PabloKernel::getInt1Ty() const {
    return IntegerType::getInt1Ty(getContext());
}

std::string && annotateKernelNameWithPabloDebugFlags(std::string && name) {
    assert (name.length() > 0);
    const bool countWhiles = countsWhileIterations(name);
    //if (DebugOptionIsSet(DumpTrace)) {
    //    name += "+Dump";
    //}
    if (CompileOptionIsSet(Flatten)) {
        name += "+Flatten";
    }
    if (CompileOptionIsSet(EnableProfiling)) {
        name += "+BranchP";
    }
    if (CompileOptionIsSet(DisableSimplification)) {
        name += "-Simp";
    }
    if (CompileOptionIsSet(DisableCodeMotion)) {
        name += "-CodeM";
    }
    if (CompileOptionIsSet(EnableDistribution)) {
        name += "+Dist";
    }
    if (CompileOptionIsSet(EnableSchedulingPrePass)) {
        name += "+Sched";
    }
    if (CompileOptionIsSet(EnableTernaryOpt)) {
        name += "+TerOpt";
    }
    if (codegen::CCCOption == "ternary") {
        name += "+ternary";
    }
    switch (CarryMode) {
    case PabloCarryMode::BitBlock:
        name += "+CMBitBlock";
        break;
    case PabloCarryMode::Compressed:
        name += "+CMCompressed";
        break;
    default:
        llvm_unreachable("Illegal PabloCarryMode");
    }
    if (CompileOptionIsSet(PabloUseLLVMOptimizationPasses)) {
        name += "+LLVM-opt";
    }
    if (!EnableLocalCarries) {
        name += "-LocalCarries";
    }
    if (countWhiles) {
        name += "+WhileCounts";
    }
    return std::move(name);
}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief runOptimizationPasses
 ** ------------------------------------------------------------------------------------------------------------- */
void PabloKernel::addOptimizationPasses(KernelBuilder & b, SelectedOptimizationPasses & passes) const {
    if (CompileOptionIsSet(PabloUseLLVMOptimizationPasses)) {
        passes.push_back(OptimizationPass::EarlyCSEPass);
        passes.push_back(OptimizationPass::AggressiveInstCombinePass);
        passes.push_back(OptimizationPass::NewGVNPass);
        passes.push_back(OptimizationPass::DCEPass);
    }
}


PabloKernel::PabloKernel(LLVMTypeSystemInterface & ts,
                         std::string && kernelName,
                         std::vector<Binding> stream_inputs,
                         std::vector<Binding> stream_outputs,
                         std::vector<Binding> scalar_parameters,
                         std::vector<Binding> scalar_outputs)
: BlockOrientedKernel(ts, annotateKernelNameWithPabloDebugFlags(std::move(kernelName)),
                      std::move(stream_inputs), std::move(stream_outputs),
                      std::move(scalar_parameters), std::move(scalar_outputs), {},
                      PabloIllustrateBitstreamRegEx.empty() && PabloIllustrateKernelRegEx.empty() ? 0 : Kernel::KernelFlags::RequiresIllustratorObject)
, PabloAST(PabloAST::ClassTypeId::Kernel, nullptr)
, mPabloCompiler()
, mSymbolTable()
, mEntryScope(nullptr)
, mSizeTy(nullptr)
, mStreamTy(nullptr)
, mContext(nullptr) {
    addNonPersistentScalar(ts.getBitBlockType(), "EOFbit");
    addNonPersistentScalar(ts.getBitBlockType(), "EOFmask");
    if (LLVM_UNLIKELY(mFlags & Kernel::KernelFlags::RequiresIllustratorObject)) {
        addNonPersistentScalar(ts.getSizeTy(), "EOFUnnecessaryData");
        addInternalScalar(ts.getSizeTy(), KERNEL_ILLUSTRATOR_STRIDE_NUM);
    }
    //  (-pablo-count-while-iterations: as annotated in the name.)
    const std::string & name = getName();
    const std::string countSuffix = "+WhileCounts";
    mCountWhileIterations = name.size() >= countSuffix.size()
                            && name.compare(name.size() - countSuffix.size(), countSuffix.size(), countSuffix) == 0;
    if (LLVM_UNLIKELY(mCountWhileIterations)) {
        IntegerType * const i64 = IntegerType::getInt64Ty(ts.getSizeTy()->getContext());
        ArrayType * const perWhile = ArrayType::get(i64, MaxCountedWhiles);
        addInternalScalar(perWhile, WhileBlocksScalar);
        addInternalScalar(perWhile, WhileIterationsScalar);
        addInternalScalar(perWhile, WhileMaxScalar);
        addInternalScalar(ArrayType::get(ArrayType::get(i64, WhileCountBuckets), MaxCountedWhiles), WhileHistogramScalar);
    }
}

PabloKernel::~PabloKernel() { }

}
