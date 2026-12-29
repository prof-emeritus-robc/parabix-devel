#include "../pipeline_compiler.hpp"
#include <llvm/Support/raw_ostream.h>
#include <cstdlib>

// Suppose T1 and T2 are two pipeline threads where all segment processing
// of kernel Ki in T1 logically happens before Ki in T2.

// Any stateless kernel (or kernel marked as internally synchronized) with
// countable input rates that is not a source, sink or side-effecting can
// be executed in parallel once we've calculated the "future" item count
// position(s). However, T2 may finish before T1 and a Kj>i in T2 could
// attempt to consume unfinished data from T1. So we must ensure that T1
// is always completely finished before T2 may execute Kj.

// For any such kernel, we require two counters. The first marks that T1
// has computed T2's initial processed item counts. The second informs T2
// when T1 has finished writing to its output streams. T2 may begin p
// rocessing once it acquires the first lock but cannot write its output
// until acquiring the second.

// If each stride of output of Ki cannot be guaranteed to be written on
// a cache-aligned boundary, regardless of input state, a temporary output
// buffer is required. After acquiring the second lock, the data
// must be copied to the shared stream set. To minimize redundant copies,
// if at the point of executing Ki,
// we require an additional lock that indicates whether some kernel "owns"
// the actual stream set.

// Even though T1 and T2 process a segment per call, a segment may require
// several iterations (due to buffer contraints, final stride processing,
// etc.) Thus to execute a stateful internally synchronized kernel, we must
// hold both buffer locks until reaching the last partial segment.

// TODO: Fix cycle counter and serialize option for nested pipelines

namespace kernel {

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief __report_pipeline_deadlock
 *
 * Called when a pipeline with one thread finds a synchronization lock not yet at the segment number it waits for:
 * no other thread can release it, so the wait would never end.
 ** ------------------------------------------------------------------------------------------------------------- */
[[noreturn]] static void __report_pipeline_deadlock(const char * kernelName, const char * lockName,
                                                    const size_t segNo, const size_t lockSegNo) {
    llvm::errs() << "Pipeline deadlock: " << kernelName << " waits for its " << lockName
                 << "segment number " << segNo << " but the lock holds " << lockSegNo
                 << ", and the pipeline has no other thread to release it\n";
    llvm::errs().flush();
    std::exit(EXIT_FAILURE);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief linkDeadlockReport
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::linkDeadlockReport(KernelBuilder & b) {
    IntegerType * const sizeTy = b.getSizeTy();
    PointerType * const voidPtrTy = b.getVoidPtrTy();
    FunctionType * const fTy = FunctionType::get(b.getVoidTy(), {voidPtrTy, voidPtrTy, sizeTy, sizeTy}, false);
    b.LinkFunction("__report_pipeline_deadlock", fTy, (void *)&__report_pipeline_deadlock);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief obtainFirstSegmentNumber
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::obtainFirstSegmentNumber(KernelBuilder & b) {

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief obtainCurrentSegmentNumber
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::obtainCurrentSegmentNumber(KernelBuilder & b) {
    if (mIsNestedPipeline) {
        assert (mSegNo == mExternalSegNo && mSegNo);
    } else { // if (PartitionPhaseBoundaries.size() == 2) {
        assert (mCurrentPipelinePhase > 0);
        assert (mCurrentPipelinePhase < PartitionPhaseBoundaries.size());
        Value * const segNoPtr = b.getScalarFieldPtr(PHASE_NEXT_LOGICAL_SEGMENT_NUMBER + std::to_string(mCurrentPipelinePhase)).first;
        // NOTE: this must be atomic or the pipeline will deadlock when some thread
        // fetches a number before the prior one to fetch the same number updates it.
        mSegNo = b.CreateAtomicFetchAndAdd(b.getSize(1), segNoPtr);
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getClaimedEarlierPhaseStreamSets
 *
 * The stream sets produced in earlier phases and consumed in the given phase (after the first), whose items
 * each segment of the phase claims (see claimPhaseSegment), or false if the phase's segments claim nothing:
 * the pipeline has no phase boundaries or is nested, or a producer has no termination signal.
 ** ------------------------------------------------------------------------------------------------------------- */
bool PipelineCompiler::getClaimedEarlierPhaseStreamSets(const unsigned phase, SmallVector<size_t, 16> & streamSets) const {
    streamSets.clear();
    if (phase < 2 || PartitionPhaseBoundaries.size() <= 2 || mIsNestedPipeline) {
        return false;
    }
    const auto firstPartition = PartitionPhaseBoundaries[phase - 1U];
    const auto oneAfterLastPartition = PartitionPhaseBoundaries[phase];
    const auto firstKernel = FirstKernelInPartition[firstPartition];
    const auto oneAfterLastKernel = FirstKernelInPartition[oneAfterLastPartition];
    // as in readEarlierPhaseItemCounts
    for (auto kernel = firstKernel; kernel < oneAfterLastKernel; ++kernel) {
        for (const auto input : make_iterator_range(in_edges(kernel, mBufferGraph))) {
            auto src = source(input, mBufferGraph);
            while (LLVM_UNLIKELY(mBufferGraph[src].isTruncated())) {
                src = getTruncatedStreamSetSourceId(src);
            }
            const BufferNode & bn = mBufferGraph[src];
            if (bn.isConstant() || bn.ProducedPhaseId >= phase) {
                continue;
            }
            const auto producer = source(in_edge(src, mBufferGraph), mBufferGraph);
            if (producer == PipelineInput) {
                continue;
            }
            if (!HasTerminationSignal.test(getTerminationSignalIndex(producer))) {
                streamSets.clear();
                return false;
            }
            if (std::find(streamSets.begin(), streamSets.end(), src) == streamSets.end()) {
                streamSets.push_back(src);
            }
        }
    }
    return !streamSets.empty();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief claimPhaseSegment
 *
 * Whether the thread should claim a segment of the current phase (after the first), and if so, claim the items
 * of the earlier-phase stream sets that the segment may process.
 *
 * A partition root that reads stream sets from an earlier phase has no limit on its strides per segment, so a
 * segment takes every item available when it enters the phase.  The next segment, entering a moment later,
 * then finds nothing new, skips its partitions, and must wait for the previous segment to release their locks.
 * Instead, a thread claims a segment only if the earlier-phase stream sets have grown since the phase's last
 * claim (a compare-and-swap of their total item count, so that no two threads claim the same items) or all of
 * their producers have terminated.  The claimed item counts are kept in thread-local scalars, and the segment
 * sees no more than them (readEarlierPhaseItemCounts.)
 *
 * With --phase-claim-segments=K > 1, a claim also requires the most recent earlier phase that produces these
 * stream sets to have started at least K segments since the last claim, so that each segment of this phase has
 * enough data for all of its partitions; a partition with no data must wait for the previous segment to release
 * it.
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::claimPhaseSegment(KernelBuilder & b) {
    SmallVector<size_t, 16> streamSets;
    const auto enabled = getClaimedEarlierPhaseStreamSets(mCurrentPipelinePhase, streamSets);
    assert (enabled); (void)enabled;

    IntegerType * const sizeTy = b.getSizeTy();
    SmallVector<Value *, 16> produced(streamSets.size());
    Value * allTerminated = b.getTrue();
    for (unsigned i = 0; i < streamSets.size(); ++i) {
        const auto producer = source(in_edge(streamSets[i], mBufferGraph), mBufferGraph);
        Value * const signal = readTerminationSignal(b, getTerminationSignalIndex(producer));
        allTerminated = b.CreateAnd(allTerminated, b.CreateIsNotNull(signal));
    }
    // read the counts after the signals, as in readEarlierPhaseItemCounts
    b.CreateFence(AtomicOrdering::Acquire);
    Value * total = b.getSize(0);
    for (unsigned i = 0; i < streamSets.size(); ++i) {
        const auto f = in_edge(streamSets[i], mBufferGraph);
        const BufferPort & br = mBufferGraph[f];
        const auto prefix = makeBufferName(source(f, mBufferGraph), br.Port);
        const auto name = prefix + (br.isDeferred() ? DEFERRED_ITEM_COUNT_SUFFIX : ITEM_COUNT_SUFFIX);
        produced[i] = b.CreateAlignedLoad(sizeTy, b.getScalarFieldPtr(name).first, SizeTyABIAlignment, true);
        total = b.CreateAdd(total, produced[i]);
    }

    const auto phase = std::to_string(mCurrentPipelinePhase);
    Value * const claimedPtr = b.getScalarFieldPtr(PHASE_CLAIMED_ITEM_TOTAL + phase).first;
    Value * const claimed = b.CreateAlignedLoad(sizeTy, claimedPtr, SizeTyABIAlignment, true);
    Value * grown = b.CreateICmpUGT(total, claimed);
    Value * startedSegments = nullptr;
    Value * claimedSegNoPtr = nullptr;
    if (codegen::PhaseClaimSegments > 1) {
        unsigned producerPhase = 1;
        for (const auto src : streamSets) {
            producerPhase = std::max<unsigned>(producerPhase, mBufferGraph[src].ProducedPhaseId);
        }
        Value * const segNoPtr = b.getScalarFieldPtr(PHASE_NEXT_LOGICAL_SEGMENT_NUMBER + std::to_string(producerPhase)).first;
        startedSegments = b.CreateAlignedLoad(sizeTy, segNoPtr, SizeTyABIAlignment, true);
        claimedSegNoPtr = b.getScalarFieldPtr(PHASE_CLAIMED_SEGMENT_NUMBER + phase).first;
        Value * const claimedSegNo = b.CreateAlignedLoad(sizeTy, claimedSegNoPtr, SizeTyABIAlignment, true);
        Value * const enough = b.CreateICmpUGE(b.CreateSub(startedSegments, claimedSegNo), b.getSize(codegen::PhaseClaimSegments));
        grown = b.CreateAnd(grown, enough);
    }
    Value * const swap = b.CreateAtomicCmpXchg(claimedPtr, claimed, b.CreateSelect(grown, total, claimed), MaybeAlign(SizeTyABIAlignment),
                                               AtomicOrdering::AcquireRelease, AtomicOrdering::Monotonic);
    Value * const swapped = b.CreateAnd(grown, b.CreateExtractValue(swap, {1}));
    Value * const claim = b.CreateOr(swapped, allTerminated);
    if (claimedSegNoPtr) {
        Value * const prior = b.CreateAlignedLoad(sizeTy, claimedSegNoPtr, SizeTyABIAlignment, true);
        b.CreateAlignedStore(b.CreateSelect(swapped, startedSegments, prior), claimedSegNoPtr, SizeTyABIAlignment, true);
    }
    for (unsigned i = 0; i < streamSets.size(); ++i) {
        const auto name = PHASE_CLAIMED_ITEM_COUNT_PREFIX + phase + "_" + std::to_string(streamSets[i]);
        Value * const ptr = b.getScalarFieldPtr(name).first;
        Value * const prior = b.CreateAlignedLoad(sizeTy, ptr, SizeTyABIAlignment);
        b.CreateAlignedStore(b.CreateSelect(claim, produced[i], prior), ptr, SizeTyABIAlignment);
    }
    return claim;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief incrementCurrentSegNo
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::obtainNextSegmentNumber(KernelBuilder & b) {

}

namespace  {

LLVM_READNONE std::string __getSyncLockNameString(const unsigned type) {
    switch (type) {
        case SYNC_LOCK_PRE_INVOCATION: return "pre";
        case SYNC_LOCK_POST_INVOCATION: return "post";
        case SYNC_LOCK_FULL: return "full";
        default: llvm_unreachable("unknown sync lock?");
    }
    return nullptr;
}

LLVM_READNONE Constant * __getSyncLockName(KernelBuilder & b, const unsigned type) {
    switch (type) {
        case SYNC_LOCK_PRE_INVOCATION: return b.GetString("pre-invocation ");
        case SYNC_LOCK_POST_INVOCATION: return b.GetString("post-invocation ");
        case SYNC_LOCK_FULL: return b.GetString("");
        default: llvm_unreachable("unknown sync lock?");
    }
    return nullptr;
}

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief acquireSynchronizationLock
 *
 * Before the segment is processed, this loads the segment number of the kernel state and ensures the previous
 * segment is complete (by checking that the acquired segment number is equal to the desired segment number).
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::acquireSynchronizationLock(KernelBuilder & b, const unsigned kernelId, const unsigned type, Value * const segNo) {
    if (isMultithreaded()) {
        // TODO: make this an function?
        const auto prefix = makeKernelName(kernelId) + ":" + __getSyncLockNameString(type);
        const auto serialize = codegen::DebugOptionIsSet(codegen::SerializeThreads);
        const unsigned waitingOnIdx = serialize ? LastKernel : kernelId;
        Value * const waitingOnPtr = getSynchronizationLockPtrForKernel(b, waitingOnIdx, type);
        #ifdef PRINT_DEBUG_MESSAGES
        debugPrint(b, prefix + ": waiting for %ssegment number %" PRIu64 ", initially %" PRIu64,
                   __getSyncLockName(b, type), segNo, b.CreateAtomicLoadAcquire(b.getSizeTy(), waitingOnPtr));
        #endif
        assert (b.GetInsertBlock());
        BasicBlock * const nextNode = b.GetInsertBlock()->getNextNode();
        BasicBlock * const acquire = b.CreateBasicBlock(prefix + "_LSN_acquire", nextNode);
        BasicBlock * const acquired = b.CreateBasicBlock(prefix + "_LSN_acquired", nextNode);
        b.CreateBr(acquire);

        b.SetInsertPoint(acquire);
        Value * const currentSegNo = b.CreateAtomicLoadAcquire(b.getSizeTy(), waitingOnPtr);
        if (LLVM_UNLIKELY(CheckAssertions())) {
            Value * const pendingOrReady = b.CreateICmpULE(currentSegNo, segNo);
            SmallVector<char, 256> tmp;
            raw_svector_ostream out(tmp);
            out << "%s: acquired %ssegment number is %" PRIu64 " "
                   "but was expected to be no more than %" PRIu64;
            b.CreateAssert(pendingOrReady, out.str(), mKernelName[kernelId], __getSyncLockName(b, type),
                            currentSegNo, segNo);
        }
        Value * const ready = b.CreateICmpEQ(segNo, currentSegNo);
        // With one thread, a lock that is not ready can never become ready: report the deadlock rather than
        // spin forever.  This costs a comparison only when the lock is not ready.  (A nested pipeline or one
        // with dynamic multithreading cannot tell how many threads may hold its locks.)
        Value * const numOfThreads = mNumOfFixedThreads;
        const auto canDetectDeadlock = !mIsNestedPipeline && !mUseDynamicMultithreading && numOfThreads
            && (isa<Constant>(numOfThreads) || (isa<Instruction>(numOfThreads)
                && cast<Instruction>(numOfThreads)->getFunction() == b.GetInsertBlock()->getParent()));
        if (canDetectDeadlock) {
            BasicBlock * const notReady = b.CreateBasicBlock(prefix + "_LSN_notReady", nextNode);
            BasicBlock * const deadlock = b.CreateBasicBlock(prefix + "_LSN_deadlock", nextNode);
            b.CreateLikelyCondBr(ready, acquired, notReady);

            b.SetInsertPoint(notReady);
            Value * const singleThread = b.CreateICmpEQ(numOfThreads, b.getSize(1));
            b.CreateUnlikelyCondBr(singleThread, deadlock, acquire);

            b.SetInsertPoint(deadlock);
            Function * const report = b.getModule()->getFunction("__report_pipeline_deadlock"); assert (report);
            b.CreateCall(report->getFunctionType(), report, {mKernelName[kernelId], __getSyncLockName(b, type), segNo, currentSegNo});
            b.CreateUnreachable();
        } else {
            b.CreateLikelyCondBr(ready, acquired, acquire);
        }

        b.SetInsertPoint(acquired);

        #ifdef PRINT_DEBUG_MESSAGES
        debugPrint(b, "# " + prefix + " acquired %ssegment number %" PRIu64, __getSyncLockName(b, type), segNo);
        #endif
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief acquireSynchronizationLockWithTimingInstrumentation
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::acquireSynchronizationLockWithTimingInstrumentation(KernelBuilder & b, const unsigned kernelId, const unsigned lockType, Value * const segNo) {
    #ifdef ENABLE_PAPI
    if (NumOfPAPIEvents) {
        startPAPIMeasurement(b, PAPIKernelCounter::PAPI_KERNEL_SYNCHRONIZATION);
    }
    #endif
    if (LLVM_UNLIKELY(EnableCycleCounter || mUseDynamicMultithreading)) {
        startCycleCounter(b, CycleCounter::KERNEL_SYNCHRONIZATION);
    }
    acquireSynchronizationLock(b, kernelId, lockType, segNo);
    if (LLVM_UNLIKELY(EnableCycleCounter || mUseDynamicMultithreading)) {
        updateCycleCounter(b, kernelId, CycleCounter::KERNEL_SYNCHRONIZATION);
    }
    #ifdef ENABLE_PAPI
    if (NumOfPAPIEvents) {
        accumPAPIMeasurementWithoutReset(b, kernelId, PAPIKernelCounter::PAPI_KERNEL_SYNCHRONIZATION);
    }
    #endif
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief releaseCurrentSegment
 *
 * After executing the kernel, the segment number must be incremented to release the kernel for the next thread.
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::releaseSynchronizationLock(KernelBuilder & b, const unsigned kernelId, const unsigned type, Value * const segNo) {
    if (isMultithreaded() || TraceProducedItemCounts || TraceUnconsumedItemCounts || TraceIO) {
        Value * const waitingOnPtr = getSynchronizationLockPtrForKernel(b, kernelId, type);
        Value * const nextSegNo = b.CreateAdd(segNo, b.getSize(1));
        if (LLVM_UNLIKELY(CheckAssertions())) {
            auto & DL = b.getModule()->getDataLayout();
            llvm::MaybeAlign align = Align(DL.getTypeStoreSize(nextSegNo->getType()));
            Value * const updated = b.CreateAtomicCmpXchg(waitingOnPtr, segNo, nextSegNo,
                                                           *align,
                                                           AtomicOrdering::Release, AtomicOrdering::Acquire);
            Value * const observed = b.CreateExtractValue(updated, { 0 });
            Value * const success = b.CreateExtractValue(updated, { 1 });
            SmallVector<char, 256> tmp;
            raw_svector_ostream out(tmp);
            out << "%s: released %ssegment number is %" PRIu64
                   " but was expected to be %" PRIu64;
            b.CreateAssert(success, out.str(), mKernelName[kernelId], __getSyncLockName(b, type), observed, segNo);
        } else {
            b.CreateAtomicStoreRelease(nextSegNo, waitingOnPtr);
        }
        #ifdef PRINT_DEBUG_MESSAGES
        const auto prefix = makeKernelName(kernelId) + ":" + __getSyncLockNameString(type);
        debugPrint(b, prefix + ": released %ssegment number %" PRIu64, __getSyncLockName(b, type), segNo);
        #endif
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getSynchronizationLockPtrForKernel
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getSynchronizationLockPtrForKernel(KernelBuilder & b, const unsigned kernelId, const unsigned type) const {
    Value * ptr = getScalarFieldPtr(b, makeKernelName(kernelId) + LOGICAL_SEGMENT_SUFFIX[type]).first;
    ptr->setName(makeKernelName(kernelId) + __getSyncLockNameString(type));
    return ptr;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief releaseSynchronizationLocksByTable
 *
 * Releases the locks of the kernels firstKernel up to (not including) endKernel, as releaseAllSynchronizationLocksFor
 * does one kernel at a time, by a call to a function looping over a table of the locks' offsets in the shared
 * state.  A jump over many kernels (to the end of a phase, say) otherwise releases each lock by a store of its own:
 * in es_419-chr, 24,785 of the compute function's 28,619 atomic stores.  The stores, their order and their
 * ordering are those of the unrolled releases.  (Only with --pipeline-chunk-size, for now: those blocks of stores,
 * their addresses computed in the block when the addresses are used once, make the machine scheduler's cost
 * quadratic; doc/working/split-pipeline-compilation.md.)  Returns false when it does not apply; the caller then
 * releases the locks one by one.
 ** ------------------------------------------------------------------------------------------------------------- */
bool PipelineCompiler::releaseSynchronizationLocksByTable(KernelBuilder & b, const unsigned firstKernel, const unsigned endKernel) {

    constexpr unsigned MinimumNumOfLocks = 4;

    if (codegen::PipelineChunkSize == 0 || !isMultithreaded() || CheckAssertions() || firstKernel >= endKernel) {
        return false;
    }
    if (LLVM_UNLIKELY(StatisticsOptionIsSet(codegen::TraceStridesPerSegment))) {
        return false; // releaseAllSynchronizationLocksFor records the strides of a partition root
    }
    #ifdef PRINT_DEBUG_MESSAGES
    return false;
    #endif

    Module * const m = b.getModule();
    Value * const handle = getHandle();
    IntegerType * const sizeTy = b.getSizeTy();

    if (mLockOffsetTable == nullptr || mLockOffsetTable->getParent() != m) {
        const DataLayout & DL = m->getDataLayout();
        std::vector<Constant *> offsets;
        mLockOffsetIndex.assign(LastKernel - FirstKernel + 2, UINT32_MAX);
        for (auto kernel = FirstKernel; kernel <= LastKernel; ++kernel) {
            SmallVector<unsigned, 2> types;
            if (isDataParallel(kernel)) {
                types.push_back(SYNC_LOCK_PRE_INVOCATION);
                types.push_back(SYNC_LOCK_POST_INVOCATION);
            } else {
                types.push_back(SYNC_LOCK_FULL);
            }
            SmallVector<uint64_t, 2> kernelOffsets;
            for (const auto type : types) {
                const auto name = makeKernelName(kernel) + LOGICAL_SEGMENT_SUFFIX[type];
                if (!hasScalarField(name)) break;
                auto * const gep = dyn_cast<GEPOperator>(getScalarFieldPtr(b, name).first);
                APInt offset(DL.getIndexTypeSizeInBits(handle->getType()), 0);
                if (gep == nullptr || gep->getPointerOperand() != handle || !gep->accumulateConstantOffset(DL, offset)) break;
                kernelOffsets.push_back(offset.getZExtValue());
            }
            if (kernelOffsets.size() == types.size()) {
                mLockOffsetIndex[kernel - FirstKernel] = offsets.size();
                for (const auto o : kernelOffsets) {
                    offsets.push_back(ConstantInt::get(sizeTy, o));
                }
            }
        }
        mLockOffsetIndex[LastKernel - FirstKernel + 1] = offsets.size();
        ArrayType * const tableTy = ArrayType::get(sizeTy, offsets.size());
        mLockOffsetTable = new GlobalVariable(*m, tableTy, true, GlobalValue::InternalLinkage,
                                              ConstantArray::get(tableTy, offsets), mTarget->getName() + "_lockOffsets");
    }

    // every kernel of the range has its locks in the table, in order
    for (auto kernel = firstKernel; kernel < endKernel; ++kernel) {
        if (mLockOffsetIndex[kernel - FirstKernel] == UINT32_MAX) return false;
    }
    const auto from = mLockOffsetIndex[firstKernel - FirstKernel];
    auto to = mLockOffsetIndex.back();
    for (auto kernel = endKernel; kernel <= LastKernel + 1; ++kernel) {
        if (mLockOffsetIndex[kernel - FirstKernel] != UINT32_MAX) {
            to = mLockOffsetIndex[kernel - FirstKernel];
            break;
        }
    }
    if (to < from + MinimumNumOfLocks) {
        return false;
    }

    PointerType * const ptrTy = PointerType::getUnqual(b.getContext());
    const std::string fnName = mTarget->getName() + "_releaseSynchronizationLocks";
    Function * release = m->getFunction(fnName);
    if (release == nullptr) {
        FunctionType * const fty = FunctionType::get(b.getVoidTy(), {ptrTy, sizeTy, sizeTy, sizeTy}, false);
        release = Function::Create(fty, Function::InternalLinkage, fnName, m);
        release->addFnAttr(llvm::Attribute::NoInline);
        release->addFnAttr(llvm::Attribute::NoUnwind);
        const auto ip = b.saveIP();
        auto arg = release->arg_begin();
        Value * const sharedState = &*arg++;
        Value * const nextSegNo = &*arg++;
        Value * const first = &*arg++;
        Value * const end = &*arg++;
        BasicBlock * const entry = BasicBlock::Create(b.getContext(), "entry", release);
        BasicBlock * const loop = BasicBlock::Create(b.getContext(), "loop", release);
        BasicBlock * const exit = BasicBlock::Create(b.getContext(), "exit", release);
        b.SetInsertPoint(entry);
        b.CreateBr(loop);
        b.SetInsertPoint(loop);
        PHINode * const i = b.CreatePHI(sizeTy, 2);
        i->addIncoming(first, entry);
        FixedArray<Value *, 2> idx;
        idx[0] = b.getSize(0);
        idx[1] = i;
        Value * const offset = b.CreateLoad(sizeTy, b.CreateInBoundsGEP(mLockOffsetTable->getValueType(), mLockOffsetTable, idx));
        b.CreateAtomicStoreRelease(nextSegNo, b.CreateInBoundsGEP(b.getInt8Ty(), sharedState, offset));
        Value * const next = b.CreateAdd(i, b.getSize(1));
        i->addIncoming(next, loop);
        b.CreateCondBr(b.CreateICmpULT(next, end), loop, exit);
        b.SetInsertPoint(exit);
        b.CreateRetVoid();
        b.restoreIP(ip);
    }
    FixedArray<Value *, 4> args;
    args[0] = handle;
    args[1] = b.CreateAdd(mSegNo, b.getSize(1));
    args[2] = b.getSize(from);
    args[3] = b.getSize(to);
    b.CreateCall(release->getFunctionType(), release, args);
    return true;
}

}
