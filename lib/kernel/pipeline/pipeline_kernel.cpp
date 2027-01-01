#include <kernel/pipeline/pipeline_kernel.h>
#include <toolchain/toolchain.h>
#include "compiler/pipeline_compiler.hpp"
#include <llvm/IR/Function.h>
#include <kernel/pipeline/pipeline_builder.h>
#include <codegen/LLVMTypeSystemInterface.h>
#include <kernel/core/streamset.h>
#include <llvm/Analysis/ConstantFolding.h>
#include <kernel/illustrator/illustrator.h>
#include <util/bit_math.h>
#ifdef ENABLE_PAPI
#include <papi.h>
#endif


// NOTE: the pipeline kernel is primarily a proxy for the pipeline compiler. Ideally, by making some kernels
// a "family", the pipeline kernel will be compiled once for the lifetime of a program. Thus we can avoid even
// constructing any data structures for the pipeline in normal usage.

using util::is_pow2;

using IDISA::FixedVectorType;

namespace kernel {

#define COMPILER (static_cast<PipelineCompiler *>(b.getCompiler()))

#ifdef ENABLE_PAPI
/** ------------------------------------------------------------------------------------------------------------- *
 * @brief initializePAPI
 ** ------------------------------------------------------------------------------------------------------------- */
Constant * initializePAPI(KernelBuilder & b) {

    SmallVector<int, 8> PAPIEventList;

    const int rvalInit = PAPI_library_init(PAPI_VER_CURRENT);
    if (rvalInit != PAPI_VER_CURRENT) {
        SmallVector<char, 256> tmp;
        raw_svector_ostream out(tmp);
        out << "PAPI Library Init Error: ";
        out << PAPI_strerror(rvalInit);
        report_fatal_error(StringRef(out.str()));
    }

    const auto rvalThreaedInit = PAPI_thread_init(pthread_self);
    if (rvalThreaedInit != PAPI_OK) {
        SmallVector<char, 256> tmp;
        raw_svector_ostream out(tmp);
        out << "PAPI Thread Init Error: ";
        out << PAPI_strerror(rvalThreaedInit);
        report_fatal_error(StringRef(out.str()));
    }

    assert (!codegen::PapiCounterOptions.empty());

    // A comma-separated list of PAPI event names (which need no quoting)
    SmallVector<StringRef, 8> eventNames;
    StringRef(codegen::PapiCounterOptions).split(eventNames, ',');
    for (const StringRef eventName : eventNames) {
        const std::string event = eventName.trim().str();
        int EventCode = PAPI_NULL;
        const int rvalEventNameToCode = PAPI_event_name_to_code(const_cast<char*>(event.c_str()), &EventCode);
        if (LLVM_LIKELY(rvalEventNameToCode == PAPI_OK)) {
            PAPIEventList.push_back(EventCode);
        } else {
            SmallVector<char, 256> tmp;
            raw_svector_ostream out(tmp);
            out << "PAPI Library cannot resolve event name: ";
            out << event.c_str();
            out << "\n";
            out << PAPI_strerror(rvalEventNameToCode);
            report_fatal_error(StringRef(out.str()));
        }
    }

    const auto n = PAPIEventList.size();
    Constant * const initializer = ConstantDataArray::get(b.getContext(), ArrayRef<int>(PAPIEventList.data(), n));
    Constant * gv = new GlobalVariable(*b.getModule(), initializer->getType(), true, GlobalVariable::ExternalLinkage, initializer);
    return gv;

}

void terminatePAPI(KernelBuilder & b) {
    Module * const m = b.getModule();
    Function * const PAPIShutdownFn = m->getFunction("PAPI_shutdown");
    b.CreateCall(PAPIShutdownFn->getFunctionType(), PAPIShutdownFn, {});
}
#endif

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief addInternalKernelProperties
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::addInternalProperties(KernelBuilder & b) {
    COMPILER->addPipelineKernelProperties(b);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateInitializeMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::generateInitializeMethod(KernelBuilder & b) {
    COMPILER->generateInitializeMethod(b);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateInitializeThreadLocalMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::generateInitializeThreadLocalMethod(KernelBuilder & b) {
    COMPILER->generateInitializeThreadLocalMethod(b);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateKernelMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::generateKernelMethod(KernelBuilder & b, llvm::TargetMachine * TM) {
    COMPILER->generateKernelMethod(b, TM);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateFinalizeMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::generateFinalizeMethod(KernelBuilder & b) {
    COMPILER->generateFinalizeMethod(b);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateFinalizeThreadLocalMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::generateFinalizeThreadLocalMethod(KernelBuilder & b) {
    COMPILER->generateFinalizeThreadLocalMethod(b);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateAllocateSharedInternalStreamSetsMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::generateAllocateSharedInternalStreamSetsMethod(KernelBuilder & b, Value * expectedNumOfStrides) {
    COMPILER->generateAllocateSharedInternalStreamSetsMethod(b, expectedNumOfStrides);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateAllocateThreadLocalInternalStreamSetsMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::generateAllocateThreadLocalInternalStreamSetsMethod(KernelBuilder & b, Value * expectedNumOfStrides) {
    COMPILER->generateAllocateThreadLocalInternalStreamSetsMethod(b, expectedNumOfStrides);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief linkExternalMethods
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::linkExternalMethods(KernelBuilder & b) {
    PipelineCompiler::linkPipelineExternalMethods(b);
    StreamSetBuffer::linkFunctions(b);
    for (const auto & k : mKernels) {
        k.Object->linkExternalMethods(b);
    }
    auto & C = b.getContext();
    assert (&C == &b.getContext());
    for (const CallBinding & call : mCallBindings) {
        Type * funcTy = CBuilder::convertTypeToLLVMContext(C, call.Type);
        call.Callee = b.LinkFunction(call.Name, cast<FunctionType>(funcTy), call.FunctionPointer);
    }
    #ifdef ENABLE_PAPI
    if (LLVM_UNLIKELY(codegen::PapiCounterOptions.compare(codegen::OmittedOption) != 0)) {
        PipelineCompiler::linkPAPILibrary(b);
    }
    #endif
    if (LLVM_UNLIKELY(codegen::AnyDebugOptionIsSet())) {
        PipelineCompiler::linkInstrumentationFunctions(b);
        PipelineCompiler::linkHistogramFunctions(b);
        PipelineCompiler::linkDynamicThreadingReport(b);
    }
    Kernel::linkExternalMethods(b);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief addAdditionalFunctions
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::addAdditionalFunctions(KernelBuilder & b) {
    // A kernel called through its family is called by pointer.  Its functions were declared
    // only for their types: without them, the code does not depend on which kernel of the
    // family it was compiled with.
    for (const auto & k : mKernels) {
        if (LLVM_UNLIKELY(k.isFamilyCall())) {
            const auto name = k.Object->getName();
            for (Function & f : make_early_inc_range(*b.getModule())) {
                if (f.isDeclaration() && f.use_empty() && f.getName().starts_with(name)) {
                    f.eraseFromParent();
                }
            }
        }
    }
    // TODO: to ensure that we can pass the correct num of threads, we cannot statically compile the
    // main method until we add the thread count as a parameter. Investigate whether we can make a
    // better "wrapper" method for that that allows easier access to the output scalars.
#if 0
    if (hasAttribute(AttrId::InternallySynchronized) || containsKernelFamilyCalls() || generatesDynamicRepeatingStreamSets()) {
        return;
    }
    addOrDeclareMainFunction(b, Kernel::AddExternal);
#endif
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief namesFamilyKernels
 ** ------------------------------------------------------------------------------------------------------------- */
/* static */ bool PipelineKernel::namesFamilyKernels(const Kernel * const kernel) {
    #ifdef ENABLE_PAPI
    if (LLVM_UNLIKELY(codegen::PapiCounterOptions.compare(codegen::OmittedOption) != 0)) {
        return true;
    }
    #endif
    return codegen::AnyDebugOptionIsSet() || (kernel->getKernelFlags() & KernelFlags::RequiresIllustratorObject) != 0;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief containsKernelFamilies
 ** ------------------------------------------------------------------------------------------------------------- */
unsigned PipelineKernel::getNumOfNestedKernelFamilyCalls() const {
    return mNumOfKernelFamilyCalls;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief addFamilyInitializationArgTypes
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::addAdditionalInitializationArgTypes(KernelBuilder & b, InitArgTypes & argTypes) const {
    const auto n = getNumOfNestedKernelFamilyCalls();
    #ifndef NDEBUG
    unsigned m = 0;
    for (const auto & k : mKernels) {
        // If this is a kernel family call, the "main" will pass in the required pointers.
        // However, a non-family call could still refer to a kernel that has nested family
        // calls of its own. During initialization, we pass in the pointers that that
        if (k.isFamilyCall()) {
            ++m;
        } else {
            m += k.Object->getNumOfNestedKernelFamilyCalls();
        }
    }
    assert ("reported number of nested kernels does not match actual?" && (m == n));
    #endif
    PointerType * const voidPtrTy = b.getVoidPtrTy();
    if (LLVM_LIKELY(n > 0)) {
        argTypes.append(n * 7U, voidPtrTy);
    }
    IntegerType * const sizeTy = b.getSizeTy();
    if (LLVM_UNLIKELY(hasInternallyGeneratedStreamSets())) {
        const auto m = getInternallyGeneratedStreamSets().size();
        argTypes.reserve(m * 2);
        for (unsigned i = 0; i < m; ++i) {
            argTypes.push_back(voidPtrTy);
            argTypes.push_back(sizeTy);
        }
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief recursivelyConstructFamilyKernels
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::recursivelyConstructFamilyKernels(KernelBuilder & b, InitArgs & args, ParamMap & params, NestedStateObjs & toFree) const {
    for (const auto & k : mKernels) {
        const Kernel * const kernel = k.Object;
        if (LLVM_UNLIKELY(k.isFamilyCall())) {
            kernel->constructFamilyKernels(b, args, params, toFree);
        } else if (LLVM_UNLIKELY(kernel->getNumOfNestedKernelFamilyCalls() > 0)) {
            kernel->recursivelyConstructFamilyKernels(b, args, params, toFree);
        }
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief recursivelyListFamilyKernels
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::recursivelyListFamilyKernels(llvm::raw_ostream & familyName) const {
    assert (mKernels.size() > 0);
    for (const auto & k : mKernels) {
        const Kernel * const kernel = k.Object;
        if (LLVM_UNLIKELY(k.isFamilyCall())) {
            familyName << '\n' << kernel->getFamilyName();
        } else if (LLVM_UNLIKELY(kernel->getNumOfNestedKernelFamilyCalls() > 0)) {
            kernel->recursivelyListFamilyKernels(familyName);
        }
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getStageLabel
 ** ------------------------------------------------------------------------------------------------------------- */
StringRef PipelineKernel::getStageLabel(const Kernel * const kernel) const {
    if (mStageLabels.empty()) {
        return StringRef{};
    }
    for (size_t i = 0; i < mKernels.size(); ++i) {
        if (mKernels[i].Object == kernel) {
            StringRef label;
            for (const auto & L : mStageLabels) {
                if (L.second > i) break;
                label = L.first;
            }
            return label;
        }
    }
    return StringRef{};
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getSourceTag
 *
 * The pipeline's code depends on the state types, bindings and family interfaces of its kernels,
 * so their source tags are folded into its own.
 ** ------------------------------------------------------------------------------------------------------------- */
std::string PipelineKernel::getSourceTag() const {
    std::string tags = Kernel::getSourceTag();
    for (const auto & k : mKernels) {
        tags.push_back(',');
        tags.append(k.Object->getSourceTag());
    }
    return getStringHash(tags).substr(0, 16);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief createRepeatingStreamSet
 ** ------------------------------------------------------------------------------------------------------------- */
Kernel::ParamMap::PairEntry PipelineKernel::createRepeatingStreamSet(KernelBuilder & b, const RepeatingStreamSet * ss, const size_t maxStrideLength) const {

    const auto fieldWidth = ss->getFieldWidth();
    const auto numElements = ss->getNumElements();
    const auto blockWidth = b.getBitBlockWidth();

    FixedVectorType * const vecTy = b.getBitBlockType();
    IntegerType * const intTy = cast<IntegerType>(vecTy->getScalarType());
    const auto laneWidth = intTy->getIntegerBitWidth();

    if (LLVM_UNLIKELY(!is_pow2(fieldWidth) || fieldWidth > laneWidth)) {
        report_fatal_error(StringRef("RepeatingStreamSet fieldwidth must be a power of 2 and no more than ") + std::to_string(laneWidth));
    }

    size_t patternLength = 0;
    if (numElements == 1 && ss->isUnaligned()) {
        if (fieldWidth < 8) {
            assert ((8 % fieldWidth) == 0);
            patternLength = 8U / fieldWidth;
        } else {
            patternLength = 1U;
        }
    } else {
        patternLength = blockWidth;
    }

    for (unsigned i = 0; i < numElements; ++i) {
        const auto & vec = ss->getPattern(i);
        const auto L = vec.size();
        if (LLVM_UNLIKELY(L == 0)) {
            report_fatal_error("Zero-length repeating streamset elements are not permitted");
        }

        patternLength = boost::lcm<size_t>(patternLength, L);

        #ifndef NDEBUG
        const auto maxVal = (1ULL << static_cast<size_t>(fieldWidth)) - 1ULL;
        for (auto v : vec) {
            if (LLVM_UNLIKELY(v > maxVal)) {
                SmallVector<char, 256> tmp;
                raw_svector_ostream msg(tmp);
                msg << "Repeating streamset value " << v << " exceeds a " << fieldWidth << "-bit value";
                report_fatal_error(StringRef(msg.str()));
            }
        }
        #endif
    }

    // If this repeating streamset has a single stream element, we only need to ensure we generate a
    // byte-aligned variable since the pipeline can easily use K "memcpys" to splat the value out to
    // the desired length, where K is log2(lcm(L,blockwidth)/lcm(L,8)) and L is the pattern length.
    // However, if we have multiple stream elements, this becomes much harder because streamsets have
    // a "strip-mined" layout. I.e., for each element, BlockWidth number of values are laid out
    // sequentially in memory. Strip-mining promotes better cache utilization but means that we'd end
    // up having many tiny memcpys to reassemble the minimal set of data.

    unsigned runLength = 0;
    unsigned copyableLength = 0;
    // Round up patternLength and maxStrideLength separately, then sum: a consumer accessed
    // via a "virtual base pointer" (see PipelineCompiler::getVirtualBaseAddress) only
    // recomputes that pointer once per doSegment() call, then indexes it linearly for every
    // stride within that call -- so this buffer must physically hold enough padding blocks
    // to cover the worst case, even when maxStrideLength is far smaller than blockWidth.
    // Rounding up the *sum* (patternLength + maxStrideLength) instead, as opposed to each
    // term, can round down relative to this: e.g. patternLength=6, maxStrideLength=4,
    // blockWidth=512 needs ceil(6/512)+ceil(4/512) = 2 blocks, but ceil((6+4)/512) = 1 --
    // one block short, causing out-of-bounds reads (silently wrong data, not a crash) on
    // any stride past the first within such a call -- reproducible via
    // test_repeatingstreamset -nested=1 with an unaligned, single-element streamset.
    if (numElements == 1 && ss->isUnaligned()) {
        runLength = ((patternLength + blockWidth - 1UL) / blockWidth) + ((maxStrideLength + blockWidth - 1UL) / blockWidth);
    } else {
        runLength = (patternLength / blockWidth);
        copyableLength = ((maxStrideLength + blockWidth - 1UL) / blockWidth);
    }

    const auto totalStrides = runLength + copyableLength;

    std::vector<Constant *> dataVectorArray(totalStrides);

    const auto numLanes = blockWidth / laneWidth;
    ArrayType * const elementTy = ArrayType::get(vecTy, fieldWidth);
    ArrayType * const streamSetTy = ArrayType::get(elementTy, numElements);


    SmallVector<Constant *, 16> laneVal(numLanes);
    SmallVector<Constant *, 16> packVal(fieldWidth);
    SmallVector<Constant *, 16> elemVal(numElements);

    SmallVector<uint64_t, 16> elementPos(numElements, 0);

    assert ((laneWidth % fieldWidth) == 0);

    for (unsigned r = 0; r < runLength; ++r) {
        for (unsigned p = 0; p < numElements; ++p) {
            const auto & vec = ss->getPattern(p);
            const auto L = vec.size();
            for (uint64_t i = 0; i < fieldWidth; ++i) {
                for (uint64_t j = 0; j < numLanes; ++j) {
                    uint64_t V = 0;
                    for (uint64_t k = 0; k != laneWidth; k += fieldWidth) {
                        assert (k < laneWidth);
                        auto & pos = elementPos[p];
                        const auto v = vec[pos];
                        V |= (v << k);
                        pos = (pos + 1U) % L;
                    }
                    laneVal[j] = ConstantInt::get(intTy, V, false);
                }
                packVal[i] = ConstantVector::get(laneVal);
            }
            elemVal[p] = ConstantArray::get(elementTy, packVal);
        }
        dataVectorArray[r] = ConstantArray::get(streamSetTy, elemVal);
    }

    for (unsigned r = 0; r < copyableLength; ++r) {
        const auto & v = dataVectorArray[r]; assert (v);
        assert (dataVectorArray[r % runLength] == v);
        assert (dataVectorArray[r + runLength] == nullptr);
        dataVectorArray[r + runLength] = v;
    }

    ArrayType * const arrTy = ArrayType::get(streamSetTy, totalStrides);

    Constant * const patternVec = ConstantArray::get(arrTy, dataVectorArray);

    // PrivateLinkage: this global is only ever read as an LLVM Value* within the
    // same "main" module it's created in (via paramMap, during construction of
    // nested/family kernel calls in this same function). Every pipeline's main
    // module restarts LLVM's anonymous-global numbering from scratch, so leaving
    // this unnamed with ExternalLinkage gave two different pipelines' pattern
    // globals the same auto-generated external symbol name (e.g. "___unnamed_1"),
    // which ORC's linker then rejected as a duplicate definition once both were
    // materialized into the same JITDylib.
    Module & mod = *b.getModule();
    GlobalVariable * const patternData =
        new GlobalVariable(mod, arrTy, true, GlobalValue::PrivateLinkage, patternVec);
    const auto align = blockWidth / 8;
    patternData->setAlignment(MaybeAlign{align});
    return ParamMap::PairEntry{patternData, b.getSize(patternLength)};
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief runOptimizationPasses
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::addOptimizationPasses(KernelBuilder & b, SelectedOptimizationPasses & passes) const {

    // Bracket the builder's "current compiler" for the duration of this call, matching
    // addOrDeclareMainFunction()/Kernel::generateKernel(). This is invoked after
    // generateKernel() returns, and generateKernel() already restored b's compiler to
    // whatever it held before (typically null) by then, so without this bracket
    // COMPILER resolves to null here -- a null-pointer dereference that only actually
    // touches memory (and so only actually crashes) once there are real optimization
    // passes to add, i.e. under an --optimization-level or
    // --backend-optimization-level above none.
    struct CompilerScope {
        const PipelineKernel * const Self;
        KernelBuilder & B;
        KernelCompiler * const Prior;
        CompilerScope(const PipelineKernel * const self, KernelBuilder & b, KernelCompiler * const compiler)
        : Self(self), B(b), Prior(b.getCompiler()) {
            Self->setBuilderCompiler(B, compiler);
        }
        ~CompilerScope() { Self->setBuilderCompiler(B, Prior); }
    } compilerScope(this, b, mCompiler.get());

    COMPILER->addOptimizationPasses(b, passes);
}

#define JOIN3(X,Y,Z) BOOST_JOIN(X,BOOST_JOIN(Y,Z))

#define REPLACE_INTERNAL_KERNEL_BINDINGS(BindingType) \
    const auto * const from = JOIN3(m, BindingType, s)[i].getRelationship(); \
    for (const auto & P : mKernels) { \
        const auto & B = P.Object->JOIN3(get, BindingType, Bindings)(); \
        for (unsigned j = 0; j < B.size(); ++j) { \
            if (LLVM_UNLIKELY(B[j].getRelationship() == from)) { \
                P.Object->JOIN3(set, BindingType, At)(j, value); } } } \
    JOIN3(m, BindingType, s)[i].setRelationship(value);

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief setInputStreamSetAt
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::setInputStreamSetAt(const unsigned i, StreamSet * const value) {
    REPLACE_INTERNAL_KERNEL_BINDINGS(InputStreamSet);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief setOutputStreamSetAt
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::setOutputStreamSetAt(const unsigned i, StreamSet * const value) {
    REPLACE_INTERNAL_KERNEL_BINDINGS(OutputStreamSet);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief setInputScalarAt
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::setInputScalarAt(const unsigned i, Scalar * const value) {
    REPLACE_INTERNAL_KERNEL_BINDINGS(InputScalar);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief setOutputScalarAt
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::setOutputScalarAt(const unsigned i, Scalar * const value) {
    REPLACE_INTERNAL_KERNEL_BINDINGS(OutputScalar);
}

#undef JOIN3
#undef REPLACE_INTERNAL_KERNEL_BINDINGS

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief instantiateKernelCompiler
 ** ------------------------------------------------------------------------------------------------------------- */
std::unique_ptr<KernelCompiler> PipelineKernel::instantiateKernelCompiler(KernelBuilder & b) {
    return std::make_unique<PipelineCompiler>(b, const_cast<PipelineKernel *>(this));
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief isCachable
 ** ------------------------------------------------------------------------------------------------------------- */
bool PipelineKernel::isCachable() const {
    if (codegen::DebugOptionIsSet(codegen::ForcePipelineRecompilation)) {
        return false;
    }
    // A pipeline with internally generated (dynamic repeating) streamsets is cachable:
    // their pattern data is not in its object (the program's "main", compiled anew in
    // each run, makes it), and the "rsl" metadata that main needs, which only a live
    // PipelineCompiler can compute, is kept in the .kernel file and restored from there
    // on a cache hit (loadCachedSubclassMetadata).
    return (getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject) == 0;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief loadCachedSubclassMetadata
 *
 * A pipeline loaded from the object cache: the "rsl" array of its internally generated streamsets,
 * which generateMetaDataForRepeatingStreamSets wrote into its module when it was compiled.
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::loadCachedSubclassMetadata(const Module * m) {
    mCachedRepeatingStreamSetScales.clear();
    if (LLVM_LIKELY(!hasInternallyGeneratedStreamSets())) {
        return;
    }
    const NamedMDNode * const md = m->getNamedMetadata(RSL_METADATA_PREFIX + getName());
    if (LLVM_UNLIKELY(md == nullptr || md->getNumOperands() == 0 || md->getOperand(0)->getNumOperands() == 0)) {
        return; // (reported by writeInternallyGeneratedStreamSetScaleVector)
    }
    const Constant * const ar = cast<ConstantAsMetadata>(md->getOperand(0)->getOperand(0))->getValue();
    const auto n = cast<ArrayType>(ar->getType())->getNumElements();
    mCachedRepeatingStreamSetScales.reserve(n);
    for (unsigned i = 0; i < n; ++i) {
        mCachedRepeatingStreamSetScales.push_back(cast<ConstantInt>(ar->getAggregateElement(i))->getZExtValue());
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief writeInternallyGeneratedStreamSetScaleVector
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::writeInternallyGeneratedStreamSetScaleVector(KernelBuilder & b, const Relationships & R, MetadataScaleVector & V, const size_t scale) const {
    assert (hasInternallyGeneratedStreamSets());

    Module * const M = b.getModule();
    // Named per this kernel (RSL_METADATA_PREFIX + getName()), not a shared "rsl": a nested
    // pipeline kernel's recursive call below can land in the same module as an outer one
    // that already (re)wrote its own metadata there (e.g. addOrDeclareMainFunction()
    // regenerating the outer kernel's "rsl" into materializeMain's "main" module before
    // recursing into a nested kernel that also has internally generated streamsets). An
    // unqualified, shared name would let this lookup find the outer kernel's array --
    // present, so never regenerated -- and silently misread it as this kernel's own,
    // producing a far-too-small scale factor for any nested kernel beyond the first level.
    const auto mdName = RSL_METADATA_PREFIX + getName();
    NamedMDNode * msl = M->getNamedMetadata(mdName);
    if (LLVM_UNLIKELY(msl == nullptr)) {
        // The metadata is normally written once, into the module current when
        // addPipelineKernelProperties() ran (during kernel property declaration). But
        // this function can also be reached from addOrDeclareMainFunction() against a
        // different, later module (e.g. materializeMain's "main" module) that never
        // went through that pass, so write it here if it's missing: from the array
        // recorded in the object cache, for a pipeline loaded from there (which never
        // went through declareStateTypes, so has no PipelineCompiler), or else by
        // regenerating it, which needs a live PipelineCompiler (COMPILER, bracketed to
        // mCompiler by addOrDeclareMainFunction's CompilerScope for the outermost
        // kernel, and by this kernel's own declareStateTypes()/generateKernel() bracket
        // otherwise).
        if (!mCachedRepeatingStreamSetScales.empty()) {
            const auto n = mCachedRepeatingStreamSetScales.size();
            std::vector<Constant *> values(n);
            for (unsigned i = 0; i < n; ++i) {
                values[i] = b.getSize(mCachedRepeatingStreamSetScales[i]);
            }
            Constant * const cached = ConstantArray::get(ArrayType::get(b.getSizeTy(), n), values);
            msl = M->getOrInsertNamedMetadata(mdName);
            msl->addOperand(MDNode::get(M->getContext(), {ConstantAsMetadata::get(cached)}));
        } else {
            if (LLVM_UNLIKELY(COMPILER == nullptr)) {
                report_fatal_error(Twine("PipelineKernel::writeInternallyGeneratedStreamSetScaleVector: "
                                   "cannot regenerate \"") + mdName + "\" metadata without a live "
                                   "PipelineCompiler (a cached pipeline whose .kernel file lacks it? "
                                   "rerun with -ForcePipelineRecompilation)");
            }
            COMPILER->generateMetaDataForRepeatingStreamSets(b);
            msl = M->getNamedMetadata(mdName);
        }
    }
    assert (msl);
    assert (msl->getNumOperands() > 0);
    assert (msl->getOperand(0)->getNumOperands() > 0);
    ConstantAsMetadata * const c = cast<ConstantAsMetadata>(msl->getOperand(0)->getOperand(0));
    Constant * ar = c->getValue();
    const auto m = mKernels.size();

    auto getJthOffset = [&](const unsigned j) -> size_t {
        FixedArray<unsigned, 1> off;
        off[0] = j;
        const Constant * const v = ConstantFoldExtractValueInstruction(ar, off);
        return (cast<ConstantInt>(v)->getLimitedValue() * scale);
    };

    unsigned j = 0;

    for (unsigned i = 0; i != m; ++i) {
        const Kernel * const kernel = mKernels[i].Object;
        if (LLVM_UNLIKELY(kernel->hasInternallyGeneratedStreamSets())) {
            // COMPILER (see the macro above) resolves to b.getCompiler(), whichever
            // PipelineCompiler is currently installed on b -- normally this kernel's own,
            // for the duration of its own compile. If the recursive call below needs to
            // regenerate its metadata (see the mdName lookup above), it must find *its
            // own* PipelineCompiler there, or generateMetaDataForRepeatingStreamSets runs
            // against the wrong mTarget and (re)writes this (outer) kernel's own data
            // under the nested kernel's name instead. Swap in the nested kernel's own
            // compiler for the duration of its call. hasInternallyGeneratedStreamSets()
            // only returns true for PipelineKernel. A nested pipeline loaded from the
            // object cache has no compiler (null here), and uses the array recorded in
            // its .kernel file instead (see the mdName lookup above).
            const auto * const nested = cast<PipelineKernel>(kernel);
            KernelCompiler * const savedCompiler = b.getCompiler();
            b.setCompiler(nested->mCompiler.get());
            nested->writeInternallyGeneratedStreamSetScaleVector(b, R, V, getJthOffset(j++));
            b.setCompiler(savedCompiler);
        }
    }

    const auto & S = getInternallyGeneratedStreamSets();
    const auto n = S.size();
    for (unsigned i = 0; i != n; ++i) {
        const auto f = std::find(R.begin(), R.end(), S[i]);
        assert (f != R.end());
        const auto k = std::distance(R.begin(), f);
        // More than one nested pipeline could require the same repeating
        // streamset yet those pipelines may have different periods for them.
        // Pick the largest one.
        V[k] = std::max<size_t>(V[k], getJthOffset(j++));
    }

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief addOrDeclareMainFunction
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineKernel::setBuilderCompiler(KernelBuilder & b, KernelCompiler * const compiler) const {
    b.setCompiler(compiler);
}

Function * PipelineKernel::addOrDeclareMainFunction(KernelBuilder & b, const MainMethodGenerationType method) const {

    // Bracket the builder's "current compiler" for the duration of this call, matching
    // how Kernel::generateKernel()/declareStateTypes() do it. Some codegen below (via
    // the COMPILER macro, e.g. regenerating repeating-streamset metadata for whichever
    // module `b` is currently pointed at) needs b.getCompiler() to resolve to this
    // pipeline's own compiler. addOrDeclareMainFunction is invoked directly (not
    // through generateKernel), and can run against a fresh module -- e.g.
    // materializeMain's "main" module -- that never went through a path that set this,
    // so without this bracket COMPILER resolves to whatever was last left on `b`.
    struct CompilerScope {
        const PipelineKernel * const Self;
        KernelBuilder & B;
        KernelCompiler * const Prior;
        CompilerScope(const PipelineKernel * const self, KernelBuilder & b, KernelCompiler * const compiler)
        : Self(self), B(b), Prior(b.getCompiler()) {
            Self->setBuilderCompiler(B, compiler);
        }
        ~CompilerScope() { Self->setBuilderCompiler(B, Prior); }
    } compilerScope(this, b, mCompiler.get());

    unsigned suppliedArgs = 1; // segment size
    if (LLVM_LIKELY(mSharedStateType)) {
        suppliedArgs += 1;
    }
    if (LLVM_LIKELY(mThreadLocalStateType)) {
        suppliedArgs += 1;
    }
    const auto tdb = allocatesInternalStreamSets() && codegen::StatisticsOptionIsSet(codegen::TraceDynamicBuffers);
    if (LLVM_UNLIKELY(tdb)) {
        suppliedArgs += 2;
    }

    Module * const m = b.getModule();
    Function * const doSegment = getDoSegmentFunction(b, true, GlobalValue::ExternalLinkage);
    assert (doSegment->arg_size() >= suppliedArgs);
   //  const auto numOfDoSegArgs = doSegment->arg_size() - suppliedArgs;
    Function * const terminate = getFinalizeFunction(b, true, GlobalValue::ExternalLinkage);

    const auto numOfStreamSets = mInputStreamSets.size() + mOutputStreamSets.size();

    // maintain consistency with the Kernel interface by passing first the stream sets
    // and then the scalars.
    SmallVector<Type *, 32> params;
    params.reserve(getNumOfScalarInputs() + numOfStreamSets);

    StructType * streamSetTy = nullptr;
    PointerType * voidPtrTy = b.getVoidPtrTy();
    IntegerType * int64Ty = b.getInt64Ty();
    IntegerType * sizeTy = b.getSizeTy();
    PointerType * unqualPtrTy = PointerType::getUnqual(b.getContext());
    if (numOfStreamSets) {
        // must match streamsetptr.h
        FixedArray<Type *, 2> fields;
        fields[0] = voidPtrTy;
        fields[1] = int64Ty;
        streamSetTy = StructType::get(b.getContext(), fields);
    }

    // The initial params of doSegment are its shared handle, thread-local handle and numOfStrides.
    // (assuming the kernel has both handles). The remaining are the stream set params.

    for (unsigned i = 0; i < numOfStreamSets; ++i) {
        params.push_back(unqualPtrTy);
    }
    for (const auto & input : getInputScalarBindings()) {
        if (isa<CommandLineScalar>(input.getRelationship())) {
            continue;
        }
        Type * ty = CBuilder::convertTypeToLLVMContext(b.getContext(), input.getType());
        params.push_back(ty);
    }

    Function * createIllustrator = nullptr;
    Function * displayCapturedData = nullptr;
    Function * destroyIllustrator = nullptr;
    if (LLVM_UNLIKELY(getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject)) {
        PointerType * voidPtrTy = b.getVoidPtrTy();
        createIllustrator = b.LinkFunction("__createStreamDataIllustrator", FunctionType::get(voidPtrTy, false), (void*)&createStreamDataIllustrator);
        BEGIN_SCOPED_REGION
        FixedArray<Type *, 2> args;
        args[0] = voidPtrTy;
        args[1] = b.getSizeTy();
        FunctionType * funTy = FunctionType::get(b.getVoidTy(), args, false);
        displayCapturedData = b.LinkFunction("__displayCapturedData", funTy, (void*)&illustratorDisplayCapturedData);
        END_SCOPED_REGION
        BEGIN_SCOPED_REGION
        FixedArray<Type *, 1> args;
        args[0] = voidPtrTy;
        FunctionType * funTy = FunctionType::get(b.getVoidTy(), args, false);
        destroyIllustrator = b.LinkFunction("__destroyStreamDataIllustrator", funTy, (void*)&destroyStreamDataIllustrator);
        END_SCOPED_REGION
    }

    std::string tmp;
    raw_string_ostream funcNameGen(tmp);
    funcNameGen << getName() << "_main";
    const auto funcName = funcNameGen.str();

    Function * main = m->getFunction(funcName);
    if (LLVM_LIKELY(main == nullptr)) {
        // get the finalize method output type and set its return type as this function's return type
        FunctionType * const mainFunctionType = FunctionType::get(terminate->getReturnType(), params, false);
        main = Function::Create(mainFunctionType, Function::ExternalLinkage, funcName, m);
        main->setVisibility(GlobalValue::DefaultVisibility);
    }

    assert (main->getName().size() > 0);

    assert (main->getName().size() == funcName.length());

    assert (main->getName().compare(funcName) == 0);

    assert (main->getName().data() != funcName.data());

    // declaration only; exit
    if (method == DeclareExternal) {
        return main;
    }

    assert (main->empty());

    b.SetInsertPoint(BasicBlock::Create(b.getContext(), "entry", main));
    auto arg = main->arg_begin();
    auto nextArg = [&]() -> Value * {
        assert (arg != main->arg_end());
        Value * const v = &*arg;
        assert (&v->getContext() == &b.getContext());
        std::advance(arg, 1);
        return v;
    };

    SmallVector<Value *, 16> segmentArgs(doSegment->arg_size());
    auto segmentArgCount = suppliedArgs;


    if (LLVM_UNLIKELY(numOfStreamSets > 0)) {

        ConstantInt * const i32_ZERO = b.getInt32(0);
        ConstantInt * const i32_ONE = b.getInt32(1);

        Value * const sz_ZERO = b.getSize(0);

        FixedArray<Value *, 2> fields;
        fields[0] = i32_ZERO;

        const auto checkStreamSet = codegen::AssertionIsEnabled(codegen::StreamAsserts);

        for (auto i = mInputStreamSets.size(); i--; ) {
            Value * const streamSetArg = nextArg();
            // virtual base input address
            fields[1] = i32_ZERO;
            Value * const vbaPtr = b.CreateGEP(streamSetTy, streamSetArg, fields);
            assert ((segmentArgCount + 3) <= doSegment->arg_size());
            segmentArgs[segmentArgCount++] = b.CreateLoad(voidPtrTy, vbaPtr);
            // processed input items
            fields[1] = i32_ONE;
            Value * const processedPtr = b.CreateAllocaAtEntryPoint(b.getSizeTy());
            b.CreateStore(sz_ZERO, processedPtr);
            segmentArgs[segmentArgCount++] = processedPtr; // updatable
            // accessible input items
            Value * accessible = b.CreateLoad(int64Ty, b.CreateGEP(streamSetTy, streamSetArg, fields));
            segmentArgs[segmentArgCount++] = accessible;
            if (LLVM_UNLIKELY(checkStreamSet)) {
                // TODO: how best should this be fixed? we can't trust the user to properly allocate an array that meets
                // the needs of the internal kernels when overflows are needed?
                Value * capacity = b.CreateAdd(accessible, b.getSize(b.getBitBlockWidth()));
                segmentArgs[segmentArgCount++] = b.CreateRoundUpRational(capacity, b.getBitBlockWidth()); // capacity
            }
        }

        for (auto i = mOutputStreamSets.size(); i--; ) {

            Value * const streamSetArg = nextArg();
            // shared dynamic buffer handle or virtual base output address
            fields[1] = i32_ZERO;
            assert (segmentArgCount < doSegment->arg_size());

            segmentArgs[segmentArgCount++] = b.CreateGEP(streamSetTy, streamSetArg, fields);
            // produced output items
//            assert (canSetTerminateSignal());
            fields[1] = i32_ONE;
            Value * const itemPtr = b.CreateGEP(streamSetTy, streamSetArg, fields);
            assert (segmentArgCount < doSegment->arg_size());
            segmentArgs[segmentArgCount++] = itemPtr;
            const auto isLocal = isLocalBuffer(mOutputStreamSets[i]);
            assert (!isLocal.isShared());
            if (LLVM_UNLIKELY(isLocal.any())) {
                assert (segmentArgCount < doSegment->arg_size());
                segmentArgs[segmentArgCount++] = b.getSize(0);
                if (LLVM_UNLIKELY(checkStreamSet)) {
                    assert (segmentArgCount < doSegment->arg_size());
                    // TODO: keep this in array to read out
                    segmentArgs[segmentArgCount++] = b.CreateAllocaAtEntryPoint(sizeTy, nullptr);
                }
            } else {
                Value * writeable = b.CreateLoad(int64Ty, itemPtr);
                assert (segmentArgCount < doSegment->arg_size());
                segmentArgs[segmentArgCount++] = writeable; // writable
                if (LLVM_UNLIKELY(checkStreamSet)) {
                    assert (segmentArgCount < doSegment->arg_size());
                    Value * capacity = b.CreateAdd(writeable, b.getSize(b.getBitBlockWidth()));
                    segmentArgs[segmentArgCount++] = b.CreateRoundUpRational(capacity, b.getBitBlockWidth()); // capacity
                }
            }
        }
    }

    assert (segmentArgCount == doSegment->arg_size());

    Value * sharedHandle = nullptr;
    NestedStateObjs toFree;
    ParamMap paramMap;

    // construct any repeating streamsets and add them to the map
    if (hasInternallyGeneratedStreamSets()) {
        const auto & I = getInternallyGeneratedStreamSets();
        MetadataScaleVector scaleVector(I.size(), 0U);
        writeInternallyGeneratedStreamSetScaleVector(b, I, scaleVector, 1U);
        const auto n = I.size();
        for (unsigned i = 0; i < n; ++i) {
            assert (scaleVector[i] > 0);
            const auto rs = cast<RepeatingStreamSet>(I[i]);
            paramMap.set(rs, createRepeatingStreamSet(b, rs, scaleVector[i]));
        }
    }

    #ifdef ENABLE_PAPI
    Constant * eventSetList = nullptr;
    if (LLVM_UNLIKELY(codegen::PapiCounterOptions.compare(codegen::OmittedOption) != 0)) {
        eventSetList = initializePAPI(b);
        PipelineCompiler::linkPAPILibrary(b);
    }
    #endif

    Value * illustratorObj = nullptr;

    for (const auto & input : getInputScalarBindings()) {
        const auto scalar = input.getRelationship(); assert (scalar);
        Value * value = nullptr;
        if (isa<CommandLineScalar>(scalar)) {
            using C = CommandLineScalarType;
            switch (cast<CommandLineScalar>(scalar)->getCLType()) {
                case C::MinThreadCount:
                    // the buffers are for no more than SegmentThreads
                    value = b.getSize(std::min(codegen::SegmentThreads, 2U));
                    break;
                case C::MaxThreadCount:
                    value = b.getSize(codegen::SegmentThreads);
                    break;
                case C::DynamicMultithreadingPeriod:
                    value = b.getSize(codegen::DynamicMultithreadingPeriod);
                    break;
                case C::BufferSegmentLength:
                    value = b.getSize(codegen::BufferSegments); assert (false);
                    break;
                case C::DynamicMultithreadingAddSynchronizationThreshold:
                    value = ConstantFP::get(b.getFloatTy(), codegen::DynamicMultithreadingAddThreshold); // %
                    break;
                case C::DynamicMultithreadingRemoveSynchronizationThreshold:
                    value = ConstantFP::get(b.getFloatTy(), codegen::DynamicMultithreadingRemoveThreshold); // %
                    break;
                case C::ParabixIllustratorObject:
                    assert (createIllustrator);
                    assert (illustratorObj == nullptr);
                    illustratorObj = b.CreateCall(createIllustrator->getFunctionType(), createIllustrator);
                    value = illustratorObj;
                    break;
                #ifdef ENABLE_PAPI
                case C::PAPIEventList:
                    value = eventSetList;
                    break;
                #endif
                default:
                    llvm_unreachable("unknown command line scalar");
            }
        } else {
            value = nextArg();
        }
        paramMap.set(scalar, value);
    }

    InitArgs args;
    sharedHandle = constructFamilyKernels(b, args, paramMap, toFree);
    assert (((mSharedStateType) != 0) == (sharedHandle != nullptr));

    size_t argCount = 0;
    if (LLVM_LIKELY(mSharedStateType)) {
        segmentArgs[argCount++] = sharedHandle;
    }
    Value * threadLocalHandle = nullptr;
    if (LLVM_LIKELY(mThreadLocalStateType)) {
        SmallVector<Value *, 2> args;
        if (LLVM_LIKELY(mSharedStateType)) {
            args.push_back(sharedHandle);
        }
        args.push_back(ConstantPointerNull::get(unqualPtrTy));
        threadLocalHandle = initializeThreadLocalInstance(b, args);
        segmentArgs[argCount++] = threadLocalHandle;
        toFree.push_back(threadLocalHandle);
    }

    // TODO: this is being compiled into the kernel, not passed in

    const auto segLength = (codegen::SegmentSize + getStride()  - 1U) / getStride();

    segmentArgs[argCount++] = b.getSize(segLength);

    if (LLVM_UNLIKELY(tdb)) {
        Constant * const nil = ConstantPointerNull::get(unqualPtrTy);
        segmentArgs[argCount++] = nil;
        segmentArgs[argCount++] = nil;
    }

    assert (argCount == suppliedArgs);

    if (LLVM_UNLIKELY(hasAttribute(AttrId::InternallySynchronized))) {
        report_fatal_error(StringRef(doSegment->getName()) + " cannot be externally synchronized");
    }

    // allocate any internal stream sets
    if (LLVM_LIKELY(allocatesInternalStreamSets())) {

        ConstantInt * const sz_BufferSize = b.getSize(segLength * codegen::BufferSegments);

        Function * const allocShared = getAllocateSharedInternalStreamSetsFunction(b, true, GlobalValue::ExternalLinkage);
        SmallVector<Value *, 4> allocArgs;
        if (LLVM_LIKELY(mSharedStateType)) {
            allocArgs.push_back(sharedHandle);
        }
        // pass in the desired number of segments
        allocArgs.push_back(sz_BufferSize);
        if (LLVM_UNLIKELY(codegen::StatisticsOptionIsSet(codegen::TraceDynamicBuffers))) {
            Constant * nil = ConstantPointerNull::get(unqualPtrTy);
            allocArgs.push_back(nil);
            allocArgs.push_back(nil);
        }
        b.CreateCall(allocShared->getFunctionType(), allocShared, allocArgs);
        if (LLVM_LIKELY(mThreadLocalStateType)) {
            Function * const allocThreadLocal = getAllocateThreadLocalInternalStreamSetsFunction(b, true, GlobalValue::ExternalLinkage);
            SmallVector<Value *, 3> allocArgs;
            if (LLVM_LIKELY(mSharedStateType)) {
                allocArgs.push_back(sharedHandle);
            }
            allocArgs.push_back(threadLocalHandle);
            allocArgs.push_back(sz_BufferSize);
            b.CreateCall(allocThreadLocal->getFunctionType(), allocThreadLocal, allocArgs);
        }
    }

    PHINode * successPhi = nullptr;
    if (LLVM_UNLIKELY(codegen::AnyAssertionOptionIsSet())) {
        BasicBlock * const handleCatch = b.CreateBasicBlock("");
        BasicBlock * const handleDeallocation = b.CreateBasicBlock("");

        IntegerType * const int32Ty = b.getInt32Ty();
        PointerType * const int8PtrTy = b.getInt8PtrTy();
        LLVMContext & C = b.getContext();
        StructType * const caughtResultType = StructType::get(C, { int8PtrTy, int32Ty });
        Function * const personalityFn = b.getDefaultPersonalityFunction();
        main->setPersonalityFn(personalityFn);

        BasicBlock * const beforeInvoke = b.GetInsertBlock();
        b.CreateInvoke(doSegment, handleDeallocation, handleCatch, segmentArgs);

        b.SetInsertPoint(handleCatch);
        LandingPadInst * const caughtResult = b.CreateLandingPad(caughtResultType, 0);
        caughtResult->addClause(ConstantPointerNull::get(int8PtrTy));
        Function * catchFn = b.getBeginCatch();
        Function * catchEndFn = b.getEndCatch();
        b.CreateCall(catchFn->getFunctionType(), catchFn, {b.CreateExtractValue(caughtResult, 0)});
        b.CreateCall(catchEndFn->getFunctionType(), catchEndFn, {});
        BasicBlock * const afterCatch = b.GetInsertBlock();
        b.CreateBr(handleDeallocation);

        b.SetInsertPoint(handleDeallocation);
        successPhi = b.CreatePHI(b.getInt1Ty(), 2);
        successPhi->addIncoming(b.getTrue(), beforeInvoke);
        successPhi->addIncoming(b.getFalse(), afterCatch);
    } else {
        b.CreateCall(doSegment->getFunctionType(), doSegment, segmentArgs);
    }
    if (LLVM_UNLIKELY(getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject)) {
        BEGIN_SCOPED_REGION
        FixedArray<Value *, 2> args;
        args[0] = illustratorObj;
        args[1] = b.getSize(b.getBitBlockWidth());
        b.CreateCall(displayCapturedData->getFunctionType(), displayCapturedData, args);
        END_SCOPED_REGION
        BEGIN_SCOPED_REGION
        FixedArray<Value *, 1> args;
        args[0] = illustratorObj;
        b.CreateCall(destroyIllustrator->getFunctionType(), destroyIllustrator, args);
        END_SCOPED_REGION
    }
    SmallVector<Value *, 3> finalizeArgs;
    if (LLVM_LIKELY(mSharedStateType)) {
        finalizeArgs.push_back(sharedHandle);
    }
    if (LLVM_LIKELY(mThreadLocalStateType)) {
        finalizeArgs.push_back(threadLocalHandle);
        finalizeArgs.push_back(threadLocalHandle);
        finalizeThreadLocalInstance(b, finalizeArgs);
        finalizeArgs.pop_back();
    }
    Value * const result = finalizeInstance(b, finalizeArgs);
    for (Value * stateObj : toFree) {
        b.CreateFree(stateObj);
    }
    #ifdef ENABLE_PAPI
    if (LLVM_UNLIKELY(eventSetList != nullptr)) {
        terminatePAPI(b);
    }
    #endif
    b.CreateRet(result);
    return main;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief annotateKernelNameWithPipelineFlags
 ** ------------------------------------------------------------------------------------------------------------- */
/* static */ std::string PipelineKernel::annotateSignatureWithPipelineFlags(std::string && name) {
    raw_string_ostream out(name);
    switch (codegen::PipelineCompilationMode) {
        case codegen::PipelineCompilationModeOptions::DefaultFast:
            out << 'F';
            break;
        case codegen::PipelineCompilationModeOptions::Expensive:
            out << 'X';
            break;
    }

    if (codegen::EnableDynamicMultithreading) {
        out << "+DM";
    }
    if (codegen::PipelineChunkSize) {
        out << "+CH" << codegen::PipelineChunkSize;
    }
    if (codegen::MaxSegmentStridesFactor) {
        out << "+MSF" << codegen::MaxSegmentStridesFactor;
    }
    if (!codegen::ThreadLocalPermittedOptions.empty()) {
        out << "+TLP:" << codegen::ThreadLocalPermittedOptions;
    }
    if (!codegen::PreserveAllStreamSetDataOptions.empty()) {
        out << "+PAS:" << codegen::PreserveAllStreamSetDataOptions;
    }
    if (!codegen::DoubleStreamSetSizeOptions.empty()) {
        out << "+DSS:" << codegen::DoubleStreamSetSizeOptions;
    }
    if (LLVM_UNLIKELY(codegen::AnyDebugOptionIsSet())) {
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::EnableCycleCounter))) {
            out << "+CYC";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::EnableBlockingIOCounter))) {
            out << "+BIC";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::TraceBlockedIO))) {
            out << "+TBIO";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::TraceDynamicBuffers))) {
            out << "+TDB";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::TraceDynamicMultithreading))) {
            out << "+TDM";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::TraceProducedItemCounts))) {
            out << "+TPIC";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::TraceUnconsumedItemCounts))) {
            out << "+TUIC";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::TraceStridesPerSegment))) {
            out << "+TSS";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::GenerateTransferredItemCountHistogram))) {
            out << "+GTH";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::GenerateDeferredItemCountHistogram))) {
            out << "+GDH";
        }
        if (LLVM_UNLIKELY(DebugOptionIsSet(codegen::DisableThreadLocalStreamSets))) {
            out << "-TL";
        }
        if (LLVM_UNLIKELY(DebugOptionIsSet(codegen::DisableInOutAttributes))) {
            out << "-IO";
        }
        if (LLVM_UNLIKELY(DebugOptionIsSet(codegen::SerializeThreads))) {
            out << "+SER";
        }
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::TraceCounts))) {
            out << "+TC";
        }
    }
    #ifdef ENABLE_PAPI
    const auto & S = codegen::PapiCounterOptions;
    if (LLVM_UNLIKELY(S.compare(codegen::OmittedOption) != 0)) {
        out << "+PAPI";
        out << (std::count_if(S.begin(), S.end(), [](std::string::value_type c){return c == ',';}) + 1);
        if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::DisplayPAPICounterThreadTotalsOnly))) {
            out << "+T";
        }
    }
    #endif
    out.flush();
    return std::move(name);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief makePipelineHashName
 ** ------------------------------------------------------------------------------------------------------------- */
/* static */ std::string PipelineKernel::makePipelineHashName(const std::string & signature) {
    std::string tmp;
    tmp.reserve(32);
    raw_string_ostream name(tmp);
    name << 'P' << Kernel::getStringHash(signature);
    name.flush();
    return tmp;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief constructor
 ** ------------------------------------------------------------------------------------------------------------- */
PipelineKernel::PipelineKernel(LLVMTypeSystemInterface & ts,
                               std::string && signature,
                               const unsigned numOfKernelFamilyCalls,
                               Kernels && kernels, CallBindings && callBindings,
                               Bindings && stream_inputs, Bindings && stream_outputs,
                               Bindings && scalar_inputs, Bindings && scalar_outputs,
                               Relationships && internallyGenerated,
                               LengthAssertions && lengthAssertions,
                               PhaseBoundaries && layerBoundaries)
: PipelineKernel(Internal{}
, ts
, annotateSignatureWithPipelineFlags(std::move(signature))
, numOfKernelFamilyCalls
, std::move(kernels)
, std::move(callBindings)
, std::move(stream_inputs)
, std::move(stream_outputs)
, std::move(scalar_inputs)
, std::move(scalar_outputs)
, std::move(internallyGenerated)
, std::move(lengthAssertions)
, std::move(layerBoundaries)
) {


}

PipelineKernel::PipelineKernel(Internal, LLVMTypeSystemInterface & ts,
               std::string && signature,
               const unsigned numOfKernelFamilyCalls,
               Kernels && kernels, CallBindings && callBindings,
               Bindings && stream_inputs, Bindings && stream_outputs,
               Bindings && scalar_inputs, Bindings && scalar_outputs,
               Relationships && internallyGenerated,
               LengthAssertions && lengthAssertions,
               PhaseBoundaries && layerBoundaries)
: Kernel(ts, TypeId::Pipeline,
         makePipelineHashName(signature),
         std::move(stream_inputs), std::move(stream_outputs),
         std::move(scalar_inputs), std::move(scalar_outputs),
         {} /* Internal scalars are generated by the PipelineCompiler */,
         KernelFlags::HasInternallyManagedStreamSet)
, mNumOfKernelFamilyCalls(numOfKernelFamilyCalls)
, mSignature(std::move(signature))
, mInternallyGeneratedStreamSets(std::move(internallyGenerated))
, mKernels(std::move(kernels))
, mCallBindings(std::move(callBindings))
, mLengthAssertions(std::move(lengthAssertions))
, mPhaseBoundaries(std::move(layerBoundaries)){

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief constructor
 ** ------------------------------------------------------------------------------------------------------------- */
PipelineKernel::PipelineKernel(LLVMTypeSystemInterface & ts,
               std::string && signature,
               AttributeSet && attributes,
               Bindings && stream_inputs, Bindings && stream_outputs,
               Bindings && scalar_inputs, Bindings && scalar_outputs)
: Kernel(ts, TypeId::Pipeline,
         std::move(attributes),
         std::move(stream_inputs), std::move(stream_outputs),
         std::move(scalar_inputs), std::move(scalar_outputs),
         KernelFlags::HasInternallyManagedStreamSet)
, mSignature(std::move(signature)) {
    setStride(ts.getBitBlockWidth());
}

PipelineKernel::~PipelineKernel() {

}

}
