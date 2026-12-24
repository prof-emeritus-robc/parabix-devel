#include "../pipeline_compiler.hpp"
#include <unordered_set>

namespace kernel {

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief bindAdditionalInitializationArguments
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::bindAdditionalInitializationArguments(KernelBuilder & b, ArgIterator & arg, const ArgIterator & arg_end) {
    bindFamilyInitializationArguments(b, arg, arg_end);
    bindRepeatingStreamSetInitializationArguments(b, arg, arg_end);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief constructImplicitKernelStateTypes
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::constructImplicitKernelStateTypes(KernelBuilder & b) {
    assert (UniqueImplicitKernelInstances.empty());
    // Every implicitly-added kernel instance must run its OWN declareStateTypes(), even
    // when its signature matches an earlier instance: a subclass's own addInternalProperties()
    // override is decided per Kernel object, not once per signature, so skipping it for
    // "duplicate" instances left them with an incomplete mInternalScalars list while still
    // sharing the first instance's (now too-small) compiled state type -- a real, silent,
    // pre-existing bug this refactor's cross-checks surfaced. constructStateTypes()
    // itself already finds and reuses an earlier instance's built LLVM type by name when
    // the freshly recomputed layout actually matches (and asserts loudly if it doesn't),
    // so this still preserves sharing the compiled body below for the common case where
    // every instance's needs are genuinely identical -- it just no longer trusts that
    // blindly.
    std::unordered_set<const Kernel *> declared;
    for (auto i = FirstKernel; i <= LastKernel; ++i) {
        auto & S = mStreamGraph[i];
        if (S.Flags & RelationshipNodeFlag::ImplicitlyAdded) {
            Kernel * const K = const_cast<Kernel *>(getKernel(i));
            if (declared.insert(K).second) {
                K->declareStateTypes(b);
            }
            const auto sig = K->hasSignature() ? K->getSignature() : StringRef{K->getName()};
            UniqueImplicitKernelInstances.insert(std::make_pair(sig, K));
        }
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateImplicitKernels
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::generateImplicitKernels(KernelBuilder & b, llvm::TargetMachine * TM) {
    if (UniqueImplicitKernelInstances.empty()) {
        return;
    }
    auto ip = b.saveIP();
    for (auto & itr : UniqueImplicitKernelInstances) {
        itr.getValue()->generateKernel(b, TM, GlobalValue::InternalLinkage);
    }
    b.restoreIP(ip);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getABIAlignments
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::getABIAlignments(KernelBuilder & b) {
    auto & DL = b.getModule()->getDataLayout();
    SizeTyABIAlignment = DL.getABITypeAlign(b.getSizeTy()).value();
    Int64TyABIAlignment = DL.getABITypeAlign(b.getInt64Ty()).value();
    PtrTyABIAlignment = DL.getABITypeAlign(b.getVoidPtrTy()).value();
    Int32TyABIAlignment = DL.getABITypeAlign(b.getInt32Ty()).value();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief addPipelineKernelProperties
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::addPipelineKernelProperties(KernelBuilder & b) {
    // TODO: look into improving cache locality/false sharing of this struct

    // TODO: create a non-persistent / pass through input scalar type to allow the
    // pipeline to pass an input scalar to a kernel rather than recording it needlessly?
    // Non-family kernels can be contained within the shared state but family ones
    // must be allocated dynamically.

    constructImplicitKernelStateTypes(b);

    IntegerType * const sizeTy = b.getSizeTy();

    #ifdef ENABLE_PAPI
    if (LLVM_LIKELY(NumOfPAPIEvents > 0)) {
        mTarget->addThreadLocalScalar(b.getInt32Ty(), STATISTICS_PAPI_EVENT_SET, 0);
    }
    #endif
    if (LLVM_LIKELY(num_edges(ThreadLocalPlacement) > 0)) {
        PointerType * const int8PtrTy = b.getInt8PtrTy();
        mTarget->addThreadLocalScalar(int8PtrTy, BASE_THREAD_LOCAL_STREAMSET_MEMORY, 0);
        mTarget->addThreadLocalScalar(sizeTy, BASE_THREAD_LOCAL_STREAMSET_MEMORY_BYTES, 0);
    }
    // NOTE: both the shared and thread local objects are parameters to the kernel.
    // They get automatically set by reading in the appropriate params.

    mKernelId = 0;
    mKernel = mTarget;
    auto currentPartitionId = -1U;
    addBufferHandlesToPipelineKernel(b, PipelineInput, 0);
    addConsumerKernelProperties(b, PipelineInput);

    const auto numOfPhases = PartitionPhaseBoundaries.size(); assert (numOfPhases >= 2);

    const auto trackIOSummary = StatisticsOptionIsSet(codegen::EnableBlockingIOCounter);
    const auto trackIOHistory = StatisticsOptionIsSet(codegen::TraceBlockedIO);

    for (size_t phase = 1; phase < numOfPhases; ++phase) {

        const auto firstPartition = PartitionPhaseBoundaries[phase - 1];
        const auto oneAfterLastPartition = PartitionPhaseBoundaries[phase];
        const auto firstKernelInCurrentPhase = std::max(FirstKernelInPartition[firstPartition], FirstKernel);
        const auto oneAfterLastKernelInCurrentPhase = FirstKernelInPartition[oneAfterLastPartition];
        assert (oneAfterLastKernelInCurrentPhase <= PipelineOutput);

        mTarget->addInternalScalar(sizeTy, PHASE_NEXT_LOGICAL_SEGMENT_NUMBER + std::to_string(phase), getCacheLineGroupId(firstKernelInCurrentPhase));

        if (numOfPhases != 2) {
            mTarget->addThreadLocalScalar(sizeTy, PHASE_ITERATION_SEGMENT_LIMIT_STEP + std::to_string(phase), getCacheLineGroupId(firstKernelInCurrentPhase));
            SmallVector<size_t, 16> claimed;
            if (getClaimedEarlierPhaseStreamSets(phase, claimed)) {
                mTarget->addInternalScalar(sizeTy, PHASE_CLAIMED_ITEM_TOTAL + std::to_string(phase), getCacheLineGroupId(firstKernelInCurrentPhase));
                mTarget->addInternalScalar(sizeTy, PHASE_CLAIMED_SEGMENT_NUMBER + std::to_string(phase), getCacheLineGroupId(firstKernelInCurrentPhase));
                for (const auto streamSet : claimed) {
                    mTarget->addThreadLocalScalar(sizeTy, PHASE_CLAIMED_ITEM_COUNT_PREFIX + std::to_string(phase) + "_" + std::to_string(streamSet), 0);
                }
            }
        }

        for (auto i = firstKernelInCurrentPhase; i < oneAfterLastKernelInCurrentPhase; ++i) {
            const auto partitionId = KernelPartitionId[i];
            const bool isRoot = (partitionId != currentPartitionId);
            currentPartitionId = partitionId;
            addInternalKernelProperties(b, i, isRoot);
            #ifdef ENABLE_PAPI
            addPAPIEventCounterKernelProperties(b, i, isRoot);
            #endif
            addProducedItemCountDeltaProperties(b, i);
            addUnconsumedItemCountProperties(b, i);
            if (LLVM_UNLIKELY(EnableCycleCounter)) {
                addCycleCounterProperties(b, i, ((i + 1) == oneAfterLastKernelInCurrentPhase) | isRoot, isRoot, i);
            }
            if (LLVM_UNLIKELY(trackIOSummary)) {
                addTrackBlockingIOSummaryProperties(b, i, i);
            }
            if (LLVM_UNLIKELY(trackIOHistory)) {
                addTrackBlockingIOHistoryProperties(b, i, i);
            }
        }
    }

    if (LLVM_UNLIKELY(EnableCycleCounter)) {
        addCycleCounterProperties(b, PipelineOutput, true, false, PipelineOutput);
        mTarget->addThreadLocalScalar(b.getInt64Ty(), STATISTICS_CYCLE_COUNT_TOTAL,
                                      getCacheLineGroupId(PipelineOutput), ThreadLocalScalarAccumulationRule::Sum);
    }

    addRepeatingStreamSetBufferProperties(b);
    generateMetaDataForRepeatingStreamSets(b);
    #ifdef ENABLE_PAPI
    addPAPIEventCounterPipelineProperties(b);
    #endif
    if (LLVM_UNLIKELY(TraceDynamicMultithreading && mUseDynamicMultithreading)) {
        addDynamicThreadingReportProperties(b, getCacheLineGroupId(PipelineOutput + 1));
    }
    addZeroInputStructProperties(b);
    addLocalDynamicBufferStructs(b);

}



/** ------------------------------------------------------------------------------------------------------------- *
 * @brief addInternalKernelProperties
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::addInternalKernelProperties(KernelBuilder & b, const unsigned kernelId, const bool isRoot) {

    if (LLVM_UNLIKELY(FirstKernel == PipelineInput)) {
        assert (LastKernel == PipelineInput);
        return;
    }

    assert (FirstKernel <= kernelId && kernelId <= LastKernel);
    mKernelId = kernelId;
    mKernel = getKernel(kernelId);


    bool allowDataParallelExecution = false;

    #ifndef DISABLE_ALL_DATA_PARALLEL_SYNCHRONIZATION
    if (LLVM_UNLIKELY(isKernelStateFree(b, kernelId))) {
        if (LLVM_LIKELY((mKernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject) == 0)) {
            allowDataParallelExecution = true;
            mIsStatelessKernel.set(kernelId);
        }
    }
    #endif

    const auto isInternallySynchronized = mKernel->hasAttribute(AttrId::InternallySynchronized);
    if (LLVM_UNLIKELY(isInternallySynchronized)) {
        mIsInternallySynchronized.set(kernelId);
    }

    auto & C = b.getContext();

    IntegerType * const sizeTy = IntegerType::getIntNTy(C, sizeof(size_t) * 8);

    const auto groupId = getCacheLineGroupId(kernelId);

    addTerminationProperties(b, kernelId, groupId);

    const auto name = makeKernelName(kernelId);

    const auto syncLockType = allowDataParallelExecution ? SYNC_LOCK_PRE_INVOCATION : SYNC_LOCK_FULL;
    mTarget->addInternalScalar(sizeTy, name + LOGICAL_SEGMENT_SUFFIX[syncLockType], groupId);
    addConsumerKernelProperties(b, kernelId);

    const auto isStateFree = allowDataParallelExecution & !isInternallySynchronized;

    for (const auto e : make_iterator_range(in_edges(kernelId, mBufferGraph))) {
        const BufferPort & br = mBufferGraph[e];
        // If this is relative, the processed and produced counts can be computed from the original stream
        if (LLVM_UNLIKELY(br.isRelative())) {
            continue;
        }
        const auto prefix = makeBufferName(kernelId, br.Port);
        mTarget->addInternalScalar(sizeTy, prefix + ITEM_COUNT_SUFFIX, groupId);
        if (LLVM_UNLIKELY(isStateFree)) {
            mTarget->addInternalScalar(sizeTy, prefix + STATE_FREE_INTERNAL_ITEM_COUNT_SUFFIX, groupId);
        }
        if (LLVM_UNLIKELY(br.isDeferred())) {
            mTarget->addInternalScalar(sizeTy, prefix + DEFERRED_ITEM_COUNT_SUFFIX, groupId);
        }
    }

    for (const auto e : make_iterator_range(out_edges(kernelId, mBufferGraph))) {
        const BufferPort & br = mBufferGraph[e];
        if (LLVM_UNLIKELY(br.isRelative())) {
            continue;
        }
        const auto prefix = makeBufferName(kernelId, br.Port);
        mTarget->addInternalScalar(sizeTy, prefix + ITEM_COUNT_SUFFIX, groupId);
        if (LLVM_UNLIKELY(isStateFree)) {
            mTarget->addInternalScalar(sizeTy, prefix + STATE_FREE_INTERNAL_ITEM_COUNT_SUFFIX, groupId);
        }
        if (LLVM_UNLIKELY(br.isDeferred())) {
            mTarget->addInternalScalar(sizeTy, prefix + DEFERRED_ITEM_COUNT_SUFFIX, groupId);
        }
    }

    addBufferHandlesToPipelineKernel(b, kernelId, groupId);

    addFamilyKernelProperties(b, kernelId, groupId);

    if (isRoot) {
        addThreadLocalPartitionProperties(b, KernelPartitionId[kernelId], groupId);
    }

    if (LLVM_UNLIKELY(isInternallySynchronized || (mKernel->getKernelFlags() & Kernel::KernelFlags::RequiresIllustratorObject) || kernelHasAnyPipelineIllustratedStreamSet(kernelId))) {
        // TODO: only needed if its possible to loop back or if we are not guaranteed that this kernel will always fire
        mTarget->addInternalScalar(sizeTy, name + INTERNALLY_SYNCHRONIZED_SUB_SEGMENT_SUFFIX, groupId);
    }

    if (LLVM_LIKELY(mKernel->getSharedStateType())) {
        Type * sharedStateTy = nullptr;
        if (LLVM_UNLIKELY(isKernelFamilyCall(kernelId))) {
            sharedStateTy = PointerType::getUnqual(C);
        } else {
            sharedStateTy = mKernel->getSharedStateType(b.getContext());
            assert (sharedStateTy);
            assert (!cast<StructType>(sharedStateTy)->isLiteral());
            assert (!cast<StructType>(sharedStateTy)->isOpaque());
        }
        mTarget->addInternalScalar(sharedStateTy, name, groupId);
    }

    if (mKernel->getThreadLocalStateType()) {
        // we cannot statically allocate a "family" thread local object.
        Type * localStateTy = nullptr;
        if (LLVM_UNLIKELY(isKernelFamilyCall(kernelId))) {
            localStateTy = PointerType::getUnqual(C);
        } else {
            localStateTy = mKernel->getThreadLocalStateType(b.getContext());
            assert (localStateTy);
            assert (!cast<StructType>(localStateTy)->isLiteral());
            assert (!cast<StructType>(localStateTy)->isOpaque());
        }
        mTarget->addThreadLocalScalar(localStateTy, name + KERNEL_THREAD_LOCAL_SUFFIX, groupId);
    }

    if (LLVM_UNLIKELY(allowDataParallelExecution)) {
        mTarget->addInternalScalar(sizeTy, name + LOGICAL_SEGMENT_SUFFIX[SYNC_LOCK_POST_INVOCATION], groupId);
    }

    if (LLVM_UNLIKELY(mGenerateTransferredItemCountHistogram || mGenerateDeferredItemCountHistogram)) {
        addHistogramProperties(b, kernelId, groupId);
    }

    if (LLVM_UNLIKELY(isRoot && StatisticsOptionIsSet(codegen::TraceStridesPerSegment))) {
//        FixedArray<Type *, 2> recordStruct;
//        recordStruct[0] = sizeTy; // segment num
//        recordStruct[1] = sizeTy; // # of strides
        FixedArray<Type *, 4> traceStruct;
        traceStruct[0] = sizeTy; // last num of strides (to avoid unnecessary loads of the trace
                                 // log and simplify the logic for first stride)
        traceStruct[1] = PointerType::getUnqual(C); // pointer to trace log
        traceStruct[2] = sizeTy; // trace length
        traceStruct[3] = sizeTy; // trace capacity (for realloc)

        mTarget->addInternalScalar(StructType::get(C, traceStruct),
                                           name + STATISTICS_STRIDES_PER_SEGMENT_SUFFIX, groupId);
    }

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateInitializeMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::generateInitializeMethod(KernelBuilder & b) {

    // TODO: if we detect a fatal error at init, we should not execute
    // the pipeline loop.

    if (LLVM_UNLIKELY(FirstKernel == PipelineInput)) {
        assert (LastKernel == PipelineInput);
        return;
    }

    getABIAlignments(b);

    initializeScalarValues(b);

    initializeStaticRepeatingStreamSets(b);

    initializeKernelAssertions(b);

    Constant * const unterminated = getTerminationSignal(b, TerminationSignal::None);
    Constant * const aborted = getTerminationSignal(b, TerminationSignal::Aborted);

    Value * terminated = nullptr;
    auto partitionId = KernelPartitionId[PipelineInput];

    for (auto i = FirstKernel; i <= LastKernel; ++i) {
        const auto curPartitionId = KernelPartitionId[i];
        const auto isRoot = (curPartitionId != partitionId);
        partitionId = curPartitionId;
        // Family kernels must be initialized in the "main" method.
        setActiveKernel(b, i, false);

        assert (mKernelId == i);
        if (isRoot) {
            initializeStridesPerSegment(b);
        }

        if (LLVM_LIKELY(!isKernelFamilyCall(i))) {
            ArgVec args;

            if (LLVM_UNLIKELY(codegen::DebugOptionIsSet(codegen::EnableAsserts))) {

                StructType * sharedStateTy = mKernel->getSharedStateType();

                Constant * sharedStateTySize = nullptr;
                if (sharedStateTy) {
                    sharedStateTySize = b.getTypeSize(sharedStateTy);
                } else {
                    sharedStateTySize = ConstantInt::getAllOnesValue(b.getSizeTy());
                }
                args.push_back(sharedStateTySize);

                StructType * threadLocalStateTy = mKernel->getThreadLocalStateType();

                Constant * threadLocalTySize = nullptr;
                if (threadLocalStateTy) {
                    threadLocalTySize = b.getTypeSize(threadLocalStateTy);
                } else {
                    threadLocalTySize = ConstantInt::getAllOnesValue(b.getSizeTy());
                }
                args.push_back(threadLocalTySize);
            }
            if (LLVM_LIKELY(mKernelSharedHandle)) {
                args.push_back(mKernelSharedHandle);
            }
            #ifndef NDEBUG
            unsigned expected = 0;
            #endif
            for (const auto e : make_iterator_range(in_edges(i, mScalarGraph))) {
                assert (mScalarGraph[e].Type == PortType::Input);
                assert (expected++ == mScalarGraph[e].Number);
                const auto scalar = source(e, mScalarGraph);
                Value * const scalarVal = getScalar(b, scalar);
                assert (&scalarVal->getContext() == &b.getContext());
                args.push_back(scalarVal);
            }
            addFamilyCallInitializationArguments(b, i, args);
            addRepeatingStreamSetInitializationArguments(i, args);
            #ifndef NDEBUG
            for (unsigned j = 0; j != args.size(); ++j) {
                assert (isFromCurrentFunction(b, args[j], false));
            }
            #endif

            Value * const signal = callKernelInitializeFunction(b, args);
            Value * const terminatedOnInit = b.CreateICmpNE(signal, unterminated);

            if (terminated) {
                terminated = b.CreateOr(terminated, terminatedOnInit);
            } else {
                terminated = terminatedOnInit;
            }
        }

        for (const auto e : make_iterator_range(out_edges(i, mBufferGraph))) {
            const BufferPort & br = mBufferGraph[e];
            if (LLVM_UNLIKELY(br.isIllustrated())) {
                registerStreamSetIllustrator(b, target(e, mBufferGraph));
            }
        }

        // Is this the last kernel in a partition? If so, store the accumulated
        // termination signal.
        if (terminated && HasTerminationSignal.test(mKernelId)) {
            Value * const signal = b.CreateSelect(terminated, aborted, unterminated);
            writeTerminationSignal(b, mKernelId, signal);
            terminated = nullptr;
        }
    }



    if (LLVM_UNLIKELY(TraceDynamicMultithreading)) {
        initDynamicThreadingReportProperties(b);
    }
    resetInternalBufferHandles();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateAllocateInternalStreamSetsMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::generateAllocateSharedInternalStreamSetsMethod(KernelBuilder & b, Value * const segmentSize) {
    if (LLVM_UNLIKELY(FirstKernel == PipelineInput)) {
        assert (FirstKernel == LastKernel);
        return;
    }
    getABIAlignments(b);

    assert (PartitionPhaseBoundaries.size() >= 2);

    bool getInputSize = false;

    if (PartitionPhaseBoundaries.size() > 2) {
        getInputSize = true;
    } else {
        for (const auto output : make_iterator_range(in_edges(PipelineOutput, mBufferGraph))) {
            const auto streamSet = source(output, mBufferGraph);
            const BufferNode & bn = mBufferGraph[streamSet];
            if (LLVM_UNLIKELY(bn.isReturned())) {
                if (getReturnedBufferScaleFactor(streamSet) > 0) {
                    getInputSize = true;
                    break;
                }
            }
        }
    }

    Value * expectedSourceOutputSize = nullptr;
    if (LLVM_UNLIKELY(getInputSize)) {
        Value * bufferScaling = nullptr;
        for (auto kernel = FirstKernel; kernel <= LastKernel; ++kernel) {
            if (LLVM_UNLIKELY(in_degree(kernel, mBufferGraph) == 0)) {
                setActiveKernel(b, kernel, false);
                FixedArray<Value *, 1> args;
                args[0] = mKernelSharedHandle;
                Value * eosVal = callKernelExpectedSourceOutputSizeFunction(b, args);
                bufferScaling = b.CreateUMax(eosVal, bufferScaling);
            }
        }
        if (bufferScaling) {
            // Where the length is a multiple of the block width, the final block of
            // the kernels is an empty one, for which they write a whole block of
            // output also: a returned buffer needs the space for it.
            expectedSourceOutputSize = b.CreateAdd(b.CreateUDiv(bufferScaling, b.getSize(b.getBitBlockWidth())), b.getSize(1));
            // A source with no estimate (e.g., a pipe with no data waiting yet) expects 0
            Value * const noEstimate = b.CreateIsNull(bufferScaling);
            expectedSourceOutputSize = b.CreateSelect(noEstimate, segmentSize, expectedSourceOutputSize);
        } else {
            expectedSourceOutputSize = segmentSize;
        }
    }

    const Rational T{mTarget->getStride(), b.getBitBlockWidth()};
    Value * allocScale = b.CreateCeilUMulRational(segmentSize, T);
    if (LLVM_LIKELY(!mIsNestedPipeline)) {
        allocScale = b.CreateMul(allocScale, b.getScalarField(MAXIMUM_NUM_OF_THREADS));
    }
    allocateOwnedBuffers(b, allocScale, expectedSourceOutputSize, true);
    resetInternalBufferHandles();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateInitializeThreadLocalMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::generateInitializeThreadLocalMethod(KernelBuilder & b) {
    if (LLVM_UNLIKELY(FirstKernel == PipelineInput)) {
        assert (FirstKernel == LastKernel);
        return;
    }

    getABIAlignments(b);

    const auto numOfPhases = PartitionPhaseBoundaries.size(); assert (numOfPhases >= 2);

    for (size_t phase = 1; phase < numOfPhases; ++phase) {

        const auto firstPartition = PartitionPhaseBoundaries[phase - 1];
        const auto oneAfterLastPartition = PartitionPhaseBoundaries[phase];
        const auto firstKernelInCurrentPhase = std::max(FirstKernelInPartition[firstPartition], FirstKernel);
        const auto oneAfterLastKernelInCurrentPhase = FirstKernelInPartition[oneAfterLastPartition];
        assert (oneAfterLastKernelInCurrentPhase <= PipelineOutput);

        if (numOfPhases != 2) {
            // TODO: is there a way to predict better initial phase segment limits?
            b.setScalarField(PHASE_ITERATION_SEGMENT_LIMIT_STEP + std::to_string(phase), b.getSize(codegen::PhaseSegmentLimit));
        }

        for (auto i = firstKernelInCurrentPhase; i < oneAfterLastKernelInCurrentPhase; ++i) {
            const Kernel * const kernel = getKernel(i);
            if (kernel->getThreadLocalStateType()) {
                setActiveKernel(b, i, true);
                assert (mKernel == kernel);
                callKernelInitializeThreadLocalFunction(b);
            }
        }
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateAllocateThreadLocalInternalStreamSetsMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::generateAllocateThreadLocalInternalStreamSetsMethod(KernelBuilder & b, Value * const segmentSize) {
    if (LLVM_UNLIKELY(FirstKernel == PipelineInput)) {
        assert (FirstKernel == LastKernel);
        return;
    }
    getABIAlignments(b);
    assert (LastStreamSet >= FirstStreamSet);
    assert (PartitionCount > 0);
    initializeThreadLocalMemory(b, segmentSize);
    const Rational T{mTarget->getStride(), b.getBitBlockWidth()};
    allocateOwnedBuffers(b,  b.CreateCeilUMulRational(segmentSize, T), nullptr, false);
    resetInternalBufferHandles();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateKernelMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::generateKernelMethod(KernelBuilder & b, llvm::TargetMachine * TM) {
    if (LLVM_UNLIKELY(FirstKernel == PipelineInput)) {
        assert (FirstKernel == LastKernel);
        return;
    }
    getABIAlignments(b);
    generateImplicitKernels(b, TM);
    initializeKernelAssertions(b);
    initializeScalarValues(b);
    if (mIsNestedPipeline) {
        generateSingleThreadKernelMethod(b);
    } else {
        generateMultiThreadKernelMethod(b);
    }
    resetInternalBufferHandles();
    SizeTyABIAlignment = 0;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateFinalizeMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::generateFinalizeMethod(KernelBuilder & b) {
    if (LLVM_UNLIKELY(FirstKernel == PipelineInput)) {
        assert (LastKernel == PipelineInput);
        return;
    }

    getABIAlignments(b);
    if (LLVM_UNLIKELY(codegen::AnyDebugOptionIsSet() || NumOfPAPIEvents > 0)) {
        printOptionalCycleCounter(b);
        #ifdef ENABLE_PAPI
        printPAPIReportIfRequested(b);
        #endif
        printOptionalBlockingIOStatistics(b);
        printOptionalBlockedIOPerSegment(b);
        printOptionalBufferExpansionHistory(b);
        printOptionalStridesPerSegment(b);
        printProducedItemCountDeltas(b);
        printUnconsumedItemCounts(b);
        if (mGenerateTransferredItemCountHistogram) {
            printHistogramReport(b, HistogramReportType::TransferredItems);
        }
        if (mGenerateDeferredItemCountHistogram) {
            printHistogramReport(b, HistogramReportType::DeferredItems);
        }
        if (TraceDynamicMultithreading) {
            printDynamicThreadingReport(b);
        }
    }

    initializeScalarValues(b);
    for (unsigned i = FirstKernel; i <= LastKernel; ++i) {
        setActiveKernel(b, i, true);
        SmallVector<Value *, 1> args;
        if (LLVM_LIKELY(mKernelSharedHandle)) {
            args.push_back(mKernelSharedHandle);
        }
        if (LLVM_UNLIKELY(mKernelThreadLocalHandle)) {
            args.push_back(mKernelThreadLocalHandle);
        }
        mScalarValue[i] = callKernelFinalizeFunction(b, args);
    }

    if (LLVM_UNLIKELY(mGenerateTransferredItemCountHistogram || mGenerateDeferredItemCountHistogram)) {
        freeHistogramProperties(b);
    }

    deallocateRepeatingBuffers(b);
    releaseOwnedBuffers(b);
    resetInternalBufferHandles();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief generateFinalizeThreadLocalMethod
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::generateFinalizeThreadLocalMethod(KernelBuilder & b) {

    if (LLVM_UNLIKELY(FirstKernel == PipelineInput)) {
        assert (FirstKernel == LastKernel);
        return;
    }

    getABIAlignments(b);

    for (unsigned i = FirstKernel; i <= LastKernel; ++i) {
        setActiveKernel(b, i, true, true);
        if (mKernelThreadLocalHandle) {
            SmallVector<Value *, 2> args;
            if (LLVM_LIKELY(mKernelSharedHandle != nullptr)) {
                args.push_back(mKernelSharedHandle);
            }
            args.push_back(mKernelCommonThreadLocalHandle); assert (mKernelCommonThreadLocalHandle);
            args.push_back(mKernelThreadLocalHandle); assert (mKernelThreadLocalHandle);
            callKernelFinalizeThreadLocalFunction(b, args);
//            if (LLVM_UNLIKELY(isKernelFamilyCall(i))) {
//                b.CreateFree(mKernelThreadLocalHandle);
//            }
        }
    }

    // Since all of the nested kernels thread local state is contained within
    // this pipeline thread's thread local state, freeing the pipeline's will
    // also free the inner kernels.
    if (LLVM_LIKELY(num_edges(ThreadLocalPlacement) > 0)) {
        Value * tlptr = b.getScalarField(BASE_THREAD_LOCAL_STREAMSET_MEMORY);
        b.CreateFree(tlptr);
    }
    freeZeroedInputBuffers(b);
}

}
