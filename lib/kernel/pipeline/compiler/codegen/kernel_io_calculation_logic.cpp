#include "../pipeline_compiler.hpp"

#define WRITE_POPCOUNT_VALUES_TO_STDERR

// TODO: add in assertions to prove whether all countable rate pipeline I/O was satisfied in the single iteration
// Is it sufficient to verify symbolic rate of the pipeline matches the rate of the I/O?

// TODO: if a popcount ref stream is zero extended, the current partial sum replacement would not work correctly
// since the equivalent for it would be to repeat the final number infinitely.

namespace kernel {


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief checkForSufficientIO
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::checkForSufficientIO(KernelBuilder & b) {

    // TODO: rework the loop structure to move an initial I/O check here and rely on the loopback only
    // to determine whether there is sufficient I/O for another subsegment

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief determineNumOfLinearStrides
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::determineNumOfLinearStrides(KernelBuilder & b) {

    // If this kernel does not have an explicit do final segment, then we want to know whether this stride will
    // be the final stride of the kernel. (i.e., that it will be flagged as terminated after executing the kernel
    // code.) For this to occur, at least one of the inputs must be closed and we must pass all of the data from
    // that closed input stream to the kernel. It is possible for a stream to be closed but to have more data
    // left to process (either due to some data being divided across a buffer boundary or because another stream
    // has less data (relatively speaking) than the closed stream.

    if (LLVM_UNLIKELY(TraceIO && mMayHaveInsufficientIO)) {
        mBranchToLoopExit = b.getFalse();
    }

    // If this kernel is the root of a partition, we'll use the available input to compute how many strides the
    // kernels within the partition will execute. Otherwise we begin by bounding the kernel by the expected number
    // of strides w.r.t. its partition's root.

    mHasZeroExtendedInput = nullptr;
    mStrideCapReached = nullptr;

    if (mIsPartitionRoot) {
        mPartitionExternalInputsClosed = partitionExternalInputsClosed(b);
    }

    for (const auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & port = mBufferGraph[input];
        if (port.canModifySegmentLength()) {
            const auto streamSet = source(input, mBufferGraph);
            checkForSufficientInputData(b, port, streamSet);
        } else { // make sure we have read/initialized the accessible item count
            getAccessibleInputItems(b, port);
        }
    }



    // if we've exhausted a closed input source, reduce the stride step size to 1 to ensure
    // we correctly creep up on the final partial stride

    /// TODO: this logic doesn't correctly support circular buffers. To allow for them, we
    /// need to calculate the number of strides we could process and if we can perform a
    /// full stride step, allow it to single strides when necessary when the buffer does
    /// not support a full step before wrapping around. Resize the overflow appropriately.


    ConstantInt * const sz_ONE = b.getSize(1);
    if (mStrideStepSize) {
        assert (mHasExhaustedClosedInput);
        mStrideStepSize = b.CreateSelect(mHasExhaustedClosedInput, sz_ONE, mStrideStepSize);
    } else {
        mStrideStepSize = sz_ONE;
    }

    for (const auto output : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const BufferPort & port = mBufferGraph[output];
        if (port.canModifySegmentLength()) {
            const auto streamSet = target(output, mBufferGraph);
            checkForSufficientOutputSpace(b, port, streamSet);
        }
    }

    Value * numOfNonConstantCountableStrides = nullptr;
    bool hasStaticMax = false;
    if (mIsPartitionRoot) {
        // TODO: how should we handle a nested pipeline that takes external input but also has a source kernel?
        // If we made the wrong estimate for how much input it required to process, we'd wrongly throttle the
        // entire pipeline. We effectively need a demand-driven request for input from it.

        // We only set a max stride count for a partition root if all of its inputs are from constant streamsets.
        // NOTE: this includes source kernels without any inputs.

        for (const auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
            const auto streamSet = source(input, mBufferGraph);
            const BufferNode & bn = mBufferGraph[streamSet];
            if (LLVM_LIKELY(!bn.isConstant() || bn.isTruncated())) {
                goto no_static_max;
            }
        }
        hasStaticMax = true;
        const auto factor = calculateBufferScalingFactor(mKernelId);
        numOfNonConstantCountableStrides = b.CreateCeilUMulRational(mExpectedNumOfStridesMultiplier, factor);
        if (LLVM_UNLIKELY(in_degree(mKernelId, mBufferGraph) > 0)) {
             numOfNonConstantCountableStrides = b.CreateSub(numOfNonConstantCountableStrides, mCurrentNumOfStridesAtLoopEntryPhi);
        }
    } else {
        assert (in_degree(mKernelId, mBufferGraph) > 0);
        const Rational ratio{StrideStepLength[mKernelId], StrideStepLength[mCurrentPartitionRoot]};
        const auto factor = ratio / mPartitionStrideRateScalingFactor;
        assert (factor.numerator() > 0);
        Value * const maximumNumOfStrides = b.CreateMulRational(mNumOfPartitionStrides, factor);
        numOfNonConstantCountableStrides = b.CreateSub(maximumNumOfStrides, mCurrentNumOfStridesAtLoopEntryPhi);
    }

no_static_max:

    Value * numOfNonCountableStrides = nullptr;

    if (LLVM_LIKELY(hasAtLeastOneNonGreedyInput())) {
        for (const auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
            const BufferPort & port = mBufferGraph[input];
            if (port.canModifySegmentLength()) {
                Value * const strides = getNumOfAccessibleStrides(b, port, numOfNonConstantCountableStrides);
                const BufferNode & bn = mBufferGraph[source(input, mBufferGraph)];
                if (LLVM_UNLIKELY(bn.isConstant())) {
                    numOfNonCountableStrides = b.CreateUMin(numOfNonCountableStrides, strides);
                } else  if (isCountable(port.Binding)) {
                    numOfNonConstantCountableStrides = b.CreateUMin(numOfNonConstantCountableStrides, strides);
                } else {
                    numOfNonCountableStrides = b.CreateUMin(numOfNonCountableStrides, strides);
                }
            }
        }

    } else if (in_degree(mKernelId, mBufferGraph) > 0) {
        Value * const exhausted = checkIfInputIsExhausted(b, InputExhaustionReturnType::Conjunction);
        numOfNonConstantCountableStrides = b.CreateZExt(b.CreateNot(exhausted), b.getSizeTy());
    }

    // it might be worth it to expand for a bounded rate limit since we can memcpy the outputs and only need to update
    // the offsets

    for (const auto output : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const BufferPort & port = mBufferGraph[output];
        if (LLVM_UNLIKELY(port.canModifySegmentLength())) {
            Value * const strides = getNumOfWritableStrides(b, port, numOfNonConstantCountableStrides);
            if (isCountable(port.Binding)) {
                numOfNonConstantCountableStrides = b.CreateUMin(numOfNonConstantCountableStrides, strides);
            } else {
                numOfNonCountableStrides = b.CreateUMin(numOfNonCountableStrides, strides);
            }
        }
    }

    Value * maxNumOfStrides = numOfNonConstantCountableStrides;
    mHasMoreInput = nullptr;
    if (LLVM_UNLIKELY(numOfNonCountableStrides)) {
        maxNumOfStrides = b.CreateUMin(maxNumOfStrides, numOfNonCountableStrides);
        if (LLVM_LIKELY(numOfNonConstantCountableStrides)) {
            mHasMoreInput = b.CreateICmpNE(maxNumOfStrides, numOfNonConstantCountableStrides);
            maxNumOfStrides = b.CreateSelect(mHasMoreInput, maxNumOfStrides, numOfNonConstantCountableStrides);
        }
    }

    assert (maxNumOfStrides);

    // With --max-segment-strides-factor=K, a partition root with inputs and no static maximum takes at
    // most K times its expected strides per segment (the segment's strides times its repetition count),
    // so that a backlog is drained over several segments, which other threads can take, rather than in
    // one (doc/normalization.md §6).  A capped root is not in its final segment and does not
    // loop back for the input it leaves.  At least one stride is always allowed.
    const bool mayCap = (codegen::MaxSegmentStridesFactor > 0) && mIsPartitionRoot && !hasStaticMax
        && in_degree(mKernelId, mBufferGraph) > 0 && !mKernelIsInternallySynchronized && !mIsOptimizationBranch
        && !mIsNestedPipeline && !mUseDynamicMultithreading;
    if (LLVM_UNLIKELY(mayCap)) {
        const auto factor = codegen::MaxSegmentStridesFactor * StrideStepLength[mKernelId];
        Value * const cap = b.CreateMul(mExpectedNumOfStridesMultiplier, b.getSize(factor));
        Value * const taken = b.CreateUMin(cap, mCurrentNumOfStridesAtLoopEntryPhi);
        Value * const capRemaining = b.CreateUMax(b.CreateSub(cap, taken), b.getSize(1));
        mStrideCapReached = b.CreateICmpUGT(maxNumOfStrides, capRemaining);
        maxNumOfStrides = b.CreateSelect(mStrideCapReached, capRemaining, maxNumOfStrides);
    }

    if (LLVM_UNLIKELY(mIsOptimizationBranch)) {
        maxNumOfStrides = checkOptimizationBranchSpanLength(b, maxNumOfStrides);
    }

    mNumOfLinearStrides = calculateTransferableItemCounts(b, maxNumOfStrides, numOfNonConstantCountableStrides, numOfNonCountableStrides);

    //bool isFirstLock = true;

    for (const auto e : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const BufferPort & port = mBufferGraph[e];
        if (LLVM_LIKELY(!port.canModifySegmentLength())) {
            const auto streamSet = target(e, mBufferGraph);
            Value * const produced = mCurrentProducedItemCountPhi[port.Port];
            Value * required = mLinearOutputItemsPhi[port.Port];
            if (port.isFixed()) {
                // The final stride has fewer output items, or none (where the input ends at a
                // stride boundary), but the kernel may write whole blocks for it: a full
                // buffer must be expanded then too.
                required = b.CreateUMax(required, getOutputStrideLength(b, port, "reserve"));
            }
            if (LLVM_UNLIKELY(isProvisionalStrideKernel())) {
                // the provisional stride writes one stride past the full strides
                required = b.CreateAdd(required, b.getSize(mKernel->getStride()));
            }
            if (LLVM_UNLIKELY(port.ProvisionalOverflow > 0)) {
                // the space a consumer's provisional stride reads past the produced items
                // (which getWritableOutputItems leaves free)
                required = b.CreateAdd(required, b.getSize(port.ProvisionalOverflow));
            }
            if (Value * const heldBack = getHeldBackDeferredOutputItems(b, port)) {
                required = b.CreateAdd(required, heldBack);
            }
            ensureSufficientOutputSpace(b, port, streamSet, produced, required, getWritableOutputItems(b, port), true);
        }
    }

    if (mIsPartitionRoot) {
        allocateThreadLocalMemoryForMaximumNumOfStrides(b, numOfNonConstantCountableStrides, numOfNonCountableStrides);
    }
    if (mHasZeroExtendedInput) {
        updateZeroExtendedInputVirtualBaseAddresses(b);
    }
    mUpdatedNumOfStrides = b.CreateAdd(mCurrentNumOfStridesAtLoopEntryPhi, mNumOfLinearStrides);



}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief calculateTransferableItemCounts
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::calculateTransferableItemCounts(KernelBuilder & b,
                                                          Value * const numOfLinearStrides,
                                                          Value * const maxNumOfStrides,
                                                          Value * const potentialNumOfStrides) {

    const auto numOfInputs = in_degree(mKernelId, mBufferGraph);
    const auto numOfOutputs = out_degree(mKernelId, mBufferGraph);

    // --- lambda function start
    auto phiOutItemCounts = [&](const Vec<Value *> & accessibleItems,
                               const Vec<Value *> & inputBufferCapacity,
                               const Vec<Value *> & inputVirtualBaseAddress,
                               const Vec<Value *> & writableItems,

                               Value * const fixedRateFactor,
                               Value * const terminationSignal,
                               Value * const numOfLinearStrides,
                               Value * const fixedRatePartialStrideRemainder,

                               Value * const isInPenultimateSubSegment,

                               const bool isFinalStride) {
        BasicBlock * const exitBlock = b.GetInsertBlock();
        for (auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {

            const auto & bp = mBufferGraph[input];
            const auto port = bp.Port;
            assert (mLinearInputItemsPhi[port] && accessibleItems[port.Number]);
            mLinearInputItemsPhi[port]->addIncoming(accessibleItems[port.Number], exitBlock);
            if (LLVM_UNLIKELY(mCheckStreamSets)) {
                mInputBufferCapacityPhi[port]->addIncoming(inputBufferCapacity[port.Number], exitBlock);
            }
            assert (mInputVirtualBaseAddressPhi[port] && inputVirtualBaseAddress[port.Number]);
            mInputVirtualBaseAddressPhi[port]->addIncoming(inputVirtualBaseAddress[port.Number], exitBlock);
            if (mExhaustedInputPortPhi[port]) {
                Value * exhausted = nullptr;
                if (isFinalStride) {
                    exhausted = mExhaustedInputPort[port]; assert (exhausted);
                } else {
                    exhausted = b.getFalse();
                }
                mExhaustedInputPortPhi[port]->addIncoming(exhausted, exitBlock);
            }
        }
        for (unsigned i = 0; i < numOfOutputs; ++i) {
            const auto port = StreamSetPort{ PortType::Output, i };
            assert (writableItems[i]);
            mLinearOutputItemsPhi[port]->addIncoming(writableItems[i], exitBlock);
        }
        if (mFixedRateFactorPhi) { assert (fixedRateFactor);
            mFixedRateFactorPhi->addIncoming(fixedRateFactor, exitBlock);
        }
        mIsFinalInvocationPhi->addIncoming(terminationSignal, exitBlock);
        mNumOfLinearStridesPhi->addIncoming(numOfLinearStrides, exitBlock);
        if (mIsPartitionRoot) {
            mFinalPartialStrideFixedRateRemainderPhi->addIncoming(fixedRatePartialStrideRemainder, exitBlock);
        }
        mPenultimateSubSegmentPhi->addIncoming(isInPenultimateSubSegment, exitBlock);
    };

    // --- lambda function end

    ConstantInt * const sz_ZERO = b.getSize(0);

    Constant * const i1_False = b.getFalse();

    Constant * const i1_True = b.getTrue();

    Vec<Value *> accessibleItems(numOfInputs);

    Vec<Value *> inputBufferCapacity(numOfInputs, nullptr);
    Vec<Value *> inputVirtualBaseAddress(numOfInputs, nullptr);

    Vec<Value *> writableItems(numOfOutputs);

    Constant * const unterminated = getTerminationSignal(b, TerminationSignal::None);

    getInputVirtualBaseAddresses(b, inputVirtualBaseAddress);

    Value * nonFinalNumOfLinearStrides = b.CreateRoundDown(numOfLinearStrides, mStrideStepSize);
    Value * inPenultimateSubSegment = i1_False;

    if (LLVM_LIKELY(in_degree(mKernelId, mBufferGraph) > 0)) {

        const auto prefix = makeKernelName(mKernelId);
        BasicBlock * const enteringFinalSegment = b.CreateBasicBlock(prefix + "_finalSegment", mKernelCheckOutputSpace);

        BasicBlock * const enteringNonFinalSegment = b.CreateBasicBlock(prefix + "_nonFinalSegment", mKernelCheckOutputSpace);

        /// -------------------------------------------------------------------------------------
        /// HANDLE ZERO EXTENSION
        /// -------------------------------------------------------------------------------------

        Value * isFinalSegment = nullptr;
        if (mIsPartitionRoot) {
            isFinalSegment = mAnyClosed ? mAnyClosed : i1_False;
            if (LLVM_UNLIKELY(mStrideCapReached != nullptr)) {
                // a root that leaves input to a later segment is not in its final segment
                isFinalSegment = b.CreateAnd(isFinalSegment, b.CreateNot(mStrideCapReached));
            }
        } else {
            isFinalSegment = mFinalPartitionSegment;
        }

        BasicBlock * const nonZeroExtendExit = b.GetInsertBlock();

        BasicBlock * afterNonFinalZeroExtendExit = nullptr;

        if (LLVM_UNLIKELY(mCheckStreamSets)) {
            for (const auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
                const auto streamSet = source(input, mBufferGraph);
                assert (FirstStreamSet <= streamSet && streamSet <= LastStreamSet);
                const BufferPort & port = mBufferGraph[input];
                const BufferNode & bn = mBufferGraph[streamSet];
                Value * max = nullptr;
                if (LLVM_UNLIKELY(bn.isConstant())) {
                    Value * pos = nullptr;
                    if (LLVM_UNLIKELY(port.isDeferred())) {
                        pos = mCurrentProcessedDeferredItemCountPhi[port.Port];
                    } else {
                        pos = mCurrentProcessedItemCountPhi[port.Port];
                    }
                    max = b.CreateAdd(pos, b.getSize(getGuaranteedRepeatingStreamSetLength(b, streamSet, true)));
                } else {
                    Value * pos = nullptr;
                    if (bn.isThreadLocal()) {
                        pos = mInitiallyProcessedItemCount[port.Port];
                    } else {
                        pos = readConsumedItemCount(b, streamSet);
                    }
                    max = b.CreateAdd(pos, bn.Buffer->getInternalCapacity(b));
                }
                // An EmptyReadOverflow input may be read a block past the end, and a zero-extended one that runs
                // out within a stride, to the end of the stride.  Space is reserved for it, unless the buffer is
                // the caller's (see annotateBufferGraphWithAddAttributes).
                if (LLVM_UNLIKELY(port.EmptyOverflow > 0 && !bn.isUnowned())) {
                    const size_t space = port.EmptyOverflow;
                    max = b.CreateAdd(max, b.getSize(port.isZeroExtended() ? space : std::min<size_t>(space, b.getBitBlockWidth())));
                }
                inputBufferCapacity[port.Port.Number] = max;
            }
        }

        b.CreateUnlikelyCondBr(isFinalSegment, enteringFinalSegment, enteringNonFinalSegment);

        /// -------------------------------------------------------------------------------------
        /// KERNEL ENTERING FINAL OR ZERO-EXTENDED SEGMENT
        /// -------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringFinalSegment);
        Value * const isFinal = b.CreateICmpEQ(numOfLinearStrides, sz_ZERO);
        BasicBlock * const enteringPenultimateSubSegment = b.CreateBasicBlock(prefix + "_penultimateSubSegment", mKernelCheckOutputSpace);
        BasicBlock * const enteringFinalStride = b.CreateBasicBlock(prefix + "_finalStride", mKernelCheckOutputSpace);
        b.CreateUnlikelyCondBr(isFinal, enteringFinalStride, enteringPenultimateSubSegment);

        /// -------------------------------------------------------------------------------------
        /// KERNEL ENTERING FINAL STRIDE
        /// -------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringFinalStride);
        Value * fixedItemFactor = nullptr;
        Value * partialPartitionStride = nullptr;
        calculateFinalItemCounts(b, accessibleItems, writableItems, fixedItemFactor, partialPartitionStride);
        Constant * const completed = getTerminationSignal(b, TerminationSignal::Completed);

        Vec<Value *> truncatedInputVirtualBaseAddress(inputVirtualBaseAddress);
        Vec<Value *> truncatedInputBufferCapacity(inputBufferCapacity);
        zeroInputAfterFinalItemCount(b, accessibleItems, truncatedInputBufferCapacity, truncatedInputVirtualBaseAddress, true);
        phiOutItemCounts(accessibleItems, truncatedInputBufferCapacity, truncatedInputVirtualBaseAddress, writableItems,
                         fixedItemFactor, completed, sz_ZERO, partialPartitionStride, i1_False, true);
        b.CreateBr(mKernelCheckOutputSpace);

        /// -------------------------------------------------------------------------------------
        /// KERNEL IN FINAL SEGMENT
        /// -------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringPenultimateSubSegment);
        Value * penultimateNumOfStrides = numOfLinearStrides;
        if (mIsPartitionRoot) {
            inPenultimateSubSegment = mHasZeroExtendedInput ? isFinalSegment : i1_True;
            if (mHasExhaustedClosedInput) {
                inPenultimateSubSegment = b.CreateAnd(inPenultimateSubSegment, mHasExhaustedClosedInput);
                if (numOfLinearStrides != nonFinalNumOfLinearStrides) {
                    penultimateNumOfStrides = b.CreateSelect(mHasExhaustedClosedInput, numOfLinearStrides, nonFinalNumOfLinearStrides);
                }
            }
            if (mIsPartitionRoot && (penultimateNumOfStrides != maxNumOfStrides) && maxNumOfStrides) {
                Value * finalPenultimateSegment = b.CreateICmpEQ(penultimateNumOfStrides, maxNumOfStrides);
                inPenultimateSubSegment = b.CreateAnd(finalPenultimateSegment, inPenultimateSubSegment);
            }
        } else {
            inPenultimateSubSegment = isFinalSegment;
        }
        BasicBlock * const penultimateSegmentExit = b.GetInsertBlock();
        b.CreateBr(enteringNonFinalSegment);

        /// -------------------------------------------------------------------------------------
        /// KERNEL ENTERING NON-FINAL SEGMENT
        /// ------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringNonFinalSegment);
        if (nonFinalNumOfLinearStrides != penultimateNumOfStrides) {
            PHINode * const nonFinalNumOfLinearStridesPhi = b.CreatePHI(numOfLinearStrides->getType(), 3);
            nonFinalNumOfLinearStridesPhi->addIncoming(nonFinalNumOfLinearStrides, nonZeroExtendExit);
            if (afterNonFinalZeroExtendExit) {
                nonFinalNumOfLinearStridesPhi->addIncoming(nonFinalNumOfLinearStrides, afterNonFinalZeroExtendExit);
            }
            nonFinalNumOfLinearStridesPhi->addIncoming(penultimateNumOfStrides, penultimateSegmentExit);
            nonFinalNumOfLinearStrides = nonFinalNumOfLinearStridesPhi;
        }

        PHINode * const inPenultimateSegmentPhi = b.CreatePHI(b.getInt1Ty(), 3);
        inPenultimateSegmentPhi->addIncoming(i1_False, nonZeroExtendExit);
        if (afterNonFinalZeroExtendExit) {
            inPenultimateSegmentPhi->addIncoming(i1_False, afterNonFinalZeroExtendExit);
        }
        inPenultimateSegmentPhi->addIncoming(inPenultimateSubSegment, penultimateSegmentExit);
        inPenultimateSubSegment = inPenultimateSegmentPhi;

        #if defined(PRINT_DEBUG_MESSAGES) && !defined(PRINT_DEBUG_MESSAGES_NO_ADDRESS_DISPLAY)
        for (unsigned i = 0; i != numOfInputs; ++i) {
            const auto prefix = makeBufferName(mKernelId, StreamSetPort{PortType::Input, i});
            debugPrint(b, prefix + "_inputVirtualBaseAddress = %" PRIx64, inputVirtualBaseAddress[i]);
        }
        #endif
    }

    /// -------------------------------------------------------------------------------------
    /// KERNEL CALCULATE NON-FINAL INPUT COUNT
    /// -------------------------------------------------------------------------------------

    Value * fixedRateFactor = nullptr;
    if (mFixedRateFactorPhi) {
        const Rational stride(mKernel->getStride());
        fixedRateFactor  = b.CreateMulRational(nonFinalNumOfLinearStrides, stride * mFixedRateLCM);
        if (LLVM_UNLIKELY(isProvisionalStrideKernel())) {
            // The kernel processes the full strides and then a provisional stride over any
            // further data; the processed and produced item counts still reflect only the
            // full strides.  (A final invocation takes the final stride path instead.)
            fixedRateFactor = calculateProvisionalFixedRateFactor(b, nonFinalNumOfLinearStrides);
        }
    } else {
        fixedRateFactor = sz_ZERO;
    }

    for (const auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & br = mBufferGraph[e];
        accessibleItems[br.Port.Number] = calculateNumOfLinearItems(b, br, nonFinalNumOfLinearStrides, "calculateNonFinal");
    }

    for (const auto e : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const BufferPort & br = mBufferGraph[e];
        writableItems[br.Port.Number] = calculateNumOfLinearItems(b, br, nonFinalNumOfLinearStrides, "calculateNonFinal");
    }

    if (LLVM_UNLIKELY(mHasZeroExtendedInput != nullptr)) {
        zeroInputAfterFinalItemCount(b, accessibleItems, inputBufferCapacity, inputVirtualBaseAddress, false);
    }

    phiOutItemCounts(accessibleItems, inputBufferCapacity, inputVirtualBaseAddress, writableItems,
                     fixedRateFactor, unterminated, nonFinalNumOfLinearStrides, sz_ZERO, inPenultimateSubSegment, false);

    b.CreateBr(mKernelCheckOutputSpace);

    b.SetInsertPoint(mKernelCheckOutputSpace);

    assert (mPenultimateSubSegmentPhi);
    if (mHasMoreInput) {
        mHasMoreInput = b.CreateOr(mHasMoreInput, mPenultimateSubSegmentPhi);
    } else if (potentialNumOfStrides && !mKernelIsInternallySynchronized) {
        assert (maxNumOfStrides == nullptr);
        mHasMoreInput = b.CreateICmpEQ(mIsFinalInvocationPhi, sz_ZERO);
    } else {
        mHasMoreInput = mPenultimateSubSegmentPhi;
    }
    if (LLVM_UNLIKELY(mStrideCapReached != nullptr)) {
        // the input a capped root leaves goes to a later segment, which another thread may take
        mHasMoreInput = b.CreateAnd(mHasMoreInput, b.CreateNot(mStrideCapReached));
    }


    return mNumOfLinearStridesPhi;
}


#if 0

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief calculateTransferableItemCounts
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::calculateTransferableItemCounts(KernelBuilder & b,
                                                          Value * const numOfLinearStrides,
                                                          Value * const maxNumOfStrides,
                                                          Value * const potentialNumOfStrides) {

    const auto numOfInputs = in_degree(mKernelId, mBufferGraph);
    const auto numOfOutputs = out_degree(mKernelId, mBufferGraph);

    // --- lambda function start
    auto phiOutItemCounts = [&](const Vec<Value *> & accessibleItems,
                               const Vec<Value *> & inputBufferCapacity,
                               const Vec<Value *> & inputVirtualBaseAddress,
                               const Vec<Value *> & writableItems,

                               Value * const fixedRateFactor,
                               Value * const terminationSignal,
                               Value * const numOfLinearStrides,
                               Value * const fixedRatePartialStrideRemainder,

                               Value * const isInPenultimateSubSegment,

                               const bool isFinalStride) {
        BasicBlock * const exitBlock = b.GetInsertBlock();
        for (auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {

            const auto & bp = mBufferGraph[input];
            const auto port = bp.Port;
            assert (mLinearInputItemsPhi[port] && accessibleItems[port.Number]);
            mLinearInputItemsPhi[port]->addIncoming(accessibleItems[port.Number], exitBlock);
            if (LLVM_UNLIKELY(mCheckStreamSets)) {
                mInputBufferCapacityPhi[port]->addIncoming(inputBufferCapacity[port.Number], exitBlock);
            }
            assert (mInputVirtualBaseAddressPhi[port] && inputVirtualBaseAddress[port.Number]);
            mInputVirtualBaseAddressPhi[port]->addIncoming(inputVirtualBaseAddress[port.Number], exitBlock);
            if (mExhaustedInputPortPhi[port]) {
                Value * exhausted = nullptr;
                if (isFinalStride) {
                    exhausted = mExhaustedInputPort[port]; assert (exhausted);
                } else {
                    exhausted = b.getFalse();
                }
                mExhaustedInputPortPhi[port]->addIncoming(exhausted, exitBlock);
            }
        }
        for (unsigned i = 0; i < numOfOutputs; ++i) {
            const auto port = StreamSetPort{ PortType::Output, i };
            assert (writableItems[i]);
            mLinearOutputItemsPhi[port]->addIncoming(writableItems[i], exitBlock);
        }
        if (mFixedRateFactorPhi) { assert (fixedRateFactor);
            mFixedRateFactorPhi->addIncoming(fixedRateFactor, exitBlock);
        }
        mIsFinalInvocationPhi->addIncoming(terminationSignal, exitBlock);
        mNumOfLinearStridesPhi->addIncoming(numOfLinearStrides, exitBlock);
        if (mIsPartitionRoot) {
            mFinalPartialStrideFixedRateRemainderPhi->addIncoming(fixedRatePartialStrideRemainder, exitBlock);
        }
        mPenultimateSubSegmentPhi->addIncoming(isInPenultimateSubSegment, exitBlock);
    };

    // --- lambda function end

    ConstantInt * const sz_ZERO = b.getSize(0);

    Constant * const i1_False = b.getFalse();

    Constant * const i1_True = b.getTrue();

    Vec<Value *> accessibleItems(numOfInputs);

    Vec<Value *> inputBufferCapacity(numOfInputs, nullptr);
    Vec<Value *> inputVirtualBaseAddress(numOfInputs, nullptr);

    Vec<Value *> writableItems(numOfOutputs);

    Constant * const unterminated = getTerminationSignal(b, TerminationSignal::None);

    getInputVirtualBaseAddresses(b, inputVirtualBaseAddress);

    Value * nonFinalNumOfLinearStrides = b.CreateRoundDown(numOfLinearStrides, mStrideStepSize);
    Value * inPenultimateSubSegment = i1_False;

    if (LLVM_LIKELY(in_degree(mKernelId, mBufferGraph) > 0)) {

        const auto prefix = makeKernelName(mKernelId);
        BasicBlock * const enteringFinalSegment = b.CreateBasicBlock(prefix + "_finalSegment", mKernelCheckOutputSpace);

        BasicBlock * const enteringNonFinalSegment = b.CreateBasicBlock(prefix + "_nonFinalSegment", mKernelCheckOutputSpace);

        /// -------------------------------------------------------------------------------------
        /// HANDLE ZERO EXTENSION
        /// -------------------------------------------------------------------------------------

        Value * isFinalSegment = nullptr;
        if (mIsPartitionRoot) {
            isFinalSegment = mAnyClosed ? mAnyClosed : i1_False;
        } else {
            isFinalSegment = mFinalPartitionSegment;
        }

        BasicBlock * const nonZeroExtendExit = b.GetInsertBlock();

        BasicBlock * afterNonFinalZeroExtendExit = nullptr;

        if (LLVM_UNLIKELY(mCheckStreamSets)) {
            for (const auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
                const auto streamSet = source(input, mBufferGraph);
                assert (FirstStreamSet <= streamSet && streamSet <= LastStreamSet);
                const BufferPort & port = mBufferGraph[input];
                const BufferNode & bn = mBufferGraph[streamSet];
                Value * max = nullptr;
                if (LLVM_UNLIKELY(bn.isConstant())) {
                    Value * pos = nullptr;
                    if (LLVM_UNLIKELY(port.isDeferred())) {
                        pos = mCurrentProcessedDeferredItemCountPhi[port.Port];
                    } else {
                        pos = mCurrentProcessedItemCountPhi[port.Port];
                    }
                    max = b.CreateAdd(pos, b.getSize(getGuaranteedRepeatingStreamSetLength(b, streamSet, true)));
                } else {
                    Value * pos = nullptr;
                    if (bn.isThreadLocal()) {
                        pos = mInitiallyProcessedItemCount[port.Port];
                    } else {
                        pos = readConsumedItemCount(b, streamSet);
                    }
                    max = b.CreateAdd(pos, bn.Buffer->getInternalCapacity(b));
                }
                inputBufferCapacity[port.Port.Number] = max;
            }
        }

        Vec<Value *> zeroExtendedInputVirtualBaseAddress(inputVirtualBaseAddress);

        Vec<Value *> zeroExtendedInputBufferCapacity(inputBufferCapacity);

        if (mHasZeroExtendedInput) {
            BasicBlock * const checkFinal = b.CreateBasicBlock(prefix + "_checkFinal", enteringNonFinalSegment);
            Value * const isFinalOrZeroExtended = b.CreateOr(mHasZeroExtendedInput, isFinalSegment);
            b.CreateUnlikelyCondBr(isFinalOrZeroExtended, checkFinal, enteringNonFinalSegment);

            b.SetInsertPoint(checkFinal);
            getZeroExtendedInputVirtualBaseAddresses(b, inputVirtualBaseAddress, zeroExtendedInputVirtualBaseAddress);
            afterNonFinalZeroExtendExit = b.GetInsertBlock();
        }

        b.CreateUnlikelyCondBr(isFinalSegment, enteringFinalSegment, enteringNonFinalSegment);

        /// -------------------------------------------------------------------------------------
        /// KERNEL ENTERING FINAL OR ZERO-EXTENDED SEGMENT
        /// -------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringFinalSegment);
        // if we have a potentially zero-extended buffer, use that; otherwise select the normal buffer
        Vec<Value *> truncatedInputVirtualBaseAddress(zeroExtendedInputVirtualBaseAddress);

        Value * const isFinal = b.CreateICmpEQ(numOfLinearStrides, sz_ZERO);

        BasicBlock * const enteringPenultimateSubSegment = b.CreateBasicBlock(prefix + "_penultimateSubSegment", mKernelCheckOutputSpace);
        BasicBlock * const enteringFinalStride = b.CreateBasicBlock(prefix + "_finalStride", mKernelCheckOutputSpace);
        b.CreateUnlikelyCondBr(isFinal, enteringFinalStride, enteringPenultimateSubSegment);

        /// -------------------------------------------------------------------------------------
        /// KERNEL ENTERING FINAL STRIDE
        /// -------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringFinalStride);
        Value * fixedItemFactor = nullptr;
        Value * partialPartitionStride = nullptr;
        calculateFinalItemCounts(b, accessibleItems, writableItems, fixedItemFactor, partialPartitionStride);
        Constant * const completed = getTerminationSignal(b, TerminationSignal::Completed);

        Vec<Value *> truncatedInputBufferCapacity(zeroExtendedInputBufferCapacity);
        zeroInputAfterFinalItemCount(b, accessibleItems, truncatedInputBufferCapacity, truncatedInputVirtualBaseAddress, true);
        phiOutItemCounts(accessibleItems, truncatedInputBufferCapacity, truncatedInputVirtualBaseAddress, writableItems,
                         fixedItemFactor, completed, sz_ZERO, partialPartitionStride, i1_False, true);
        b.CreateBr(mKernelCheckOutputSpace);

        /// -------------------------------------------------------------------------------------
        /// KERNEL IN FINAL SEGMENT
        /// -------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringPenultimateSubSegment);
        Value * penultimateNumOfStrides = numOfLinearStrides;
        if (mIsPartitionRoot) {
            inPenultimateSubSegment = mHasZeroExtendedInput ? isFinalSegment : i1_True;
            if (mHasExhaustedClosedInput) {
                inPenultimateSubSegment = b.CreateAnd(inPenultimateSubSegment, mHasExhaustedClosedInput);
                if (numOfLinearStrides != nonFinalNumOfLinearStrides) {
                    penultimateNumOfStrides = b.CreateSelect(mHasExhaustedClosedInput, numOfLinearStrides, nonFinalNumOfLinearStrides);
                }
            }
            if (mIsPartitionRoot && (penultimateNumOfStrides != maxNumOfStrides) && maxNumOfStrides) {
                Value * finalPenultimateSegment = b.CreateICmpEQ(penultimateNumOfStrides, maxNumOfStrides);
                inPenultimateSubSegment = b.CreateAnd(finalPenultimateSegment, inPenultimateSubSegment);
            }
        } else {
            inPenultimateSubSegment = isFinalSegment;
        }
        BasicBlock * const penultimateSegmentExit = b.GetInsertBlock();
        b.CreateBr(enteringNonFinalSegment);

        /// -------------------------------------------------------------------------------------
        /// KERNEL ENTERING NON-FINAL SEGMENT
        /// ------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringNonFinalSegment);
        if (nonFinalNumOfLinearStrides != penultimateNumOfStrides) {
            PHINode * const nonFinalNumOfLinearStridesPhi = b.CreatePHI(numOfLinearStrides->getType(), 3);
            nonFinalNumOfLinearStridesPhi->addIncoming(nonFinalNumOfLinearStrides, nonZeroExtendExit);
            if (afterNonFinalZeroExtendExit) {
                nonFinalNumOfLinearStridesPhi->addIncoming(nonFinalNumOfLinearStrides, afterNonFinalZeroExtendExit);
            }
            nonFinalNumOfLinearStridesPhi->addIncoming(penultimateNumOfStrides, penultimateSegmentExit);
            nonFinalNumOfLinearStrides = nonFinalNumOfLinearStridesPhi;
        }

        PHINode * const inPenultimateSegmentPhi = b.CreatePHI(b.getInt1Ty(), 3);
        inPenultimateSegmentPhi->addIncoming(i1_False, nonZeroExtendExit);
        if (afterNonFinalZeroExtendExit) {
            inPenultimateSegmentPhi->addIncoming(i1_False, afterNonFinalZeroExtendExit);
        }
        inPenultimateSegmentPhi->addIncoming(inPenultimateSubSegment, penultimateSegmentExit);
        inPenultimateSubSegment = inPenultimateSegmentPhi;

        for (size_t port = 0; port < numOfInputs; ++port) {
            Value * const ba = inputVirtualBaseAddress[port];
            Value * const ze = zeroExtendedInputVirtualBaseAddress[port];
            if (LLVM_UNLIKELY(ba != ze)) {
                PHINode * const phi = b.CreatePHI(ba->getType(), 3, "vbaPhi");
                phi->addIncoming(ba, nonZeroExtendExit);
                if (afterNonFinalZeroExtendExit) {
                    phi->addIncoming(ze, afterNonFinalZeroExtendExit);
                }
                phi->addIncoming(ze, penultimateSegmentExit);
                inputVirtualBaseAddress[port] = phi;
            }
            if (LLVM_UNLIKELY(mCheckStreamSets)) {
                Value * const bc = inputBufferCapacity[port];
                Value * const zc = zeroExtendedInputBufferCapacity[port];
                if (LLVM_UNLIKELY(bc != zc)) {
                    PHINode * const phi = b.CreatePHI(b.getSizeTy(), 3, "bufferCapacityPhi");
                    phi->addIncoming(bc, nonZeroExtendExit);
                    if (afterNonFinalZeroExtendExit) {
                        phi->addIncoming(zc, afterNonFinalZeroExtendExit);
                    }
                     phi->addIncoming(zc, penultimateSegmentExit);
                    inputBufferCapacity[port] = phi;
                }
            }
        }

        #if defined(PRINT_DEBUG_MESSAGES) && !defined(PRINT_DEBUG_MESSAGES_NO_ADDRESS_DISPLAY)
        for (unsigned i = 0; i != numOfInputs; ++i) {
            const auto prefix = makeBufferName(mKernelId, StreamSetPort{PortType::Input, i});
            debugPrint(b, prefix + "_inputVirtualBaseAddress = %" PRIx64, inputVirtualBaseAddress[i]);
        }
        #endif
    }

    /// -------------------------------------------------------------------------------------
    /// KERNEL CALCULATE NON-FINAL INPUT COUNT
    /// -------------------------------------------------------------------------------------

    Value * fixedRateFactor = nullptr;
    if (mFixedRateFactorPhi) {
        const Rational stride(mKernel->getStride());
        fixedRateFactor  = b.CreateMulRational(nonFinalNumOfLinearStrides, stride * mFixedRateLCM);
    } else {
        fixedRateFactor = sz_ZERO;
    }

    for (const auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & br = mBufferGraph[e];
        accessibleItems[br.Port.Number] = calculateNumOfLinearItems(b, br, nonFinalNumOfLinearStrides, "calculateNonFinal");
    }

    for (const auto e : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const BufferPort & br = mBufferGraph[e];
        writableItems[br.Port.Number] = calculateNumOfLinearItems(b, br, nonFinalNumOfLinearStrides, "calculateNonFinal");
    }

    phiOutItemCounts(accessibleItems, inputBufferCapacity, inputVirtualBaseAddress, writableItems,
                     fixedRateFactor, unterminated, nonFinalNumOfLinearStrides, sz_ZERO, inPenultimateSubSegment, false);

    b.CreateBr(mKernelCheckOutputSpace);

    b.SetInsertPoint(mKernelCheckOutputSpace);

    assert (mPenultimateSubSegmentPhi);
    if (mHasMoreInput) {
        mHasMoreInput = b.CreateOr(mHasMoreInput, mPenultimateSubSegmentPhi);
    } else if (potentialNumOfStrides && !mKernelIsInternallySynchronized) {
        assert (maxNumOfStrides == nullptr);
        mHasMoreInput = b.CreateICmpEQ(mIsFinalInvocationPhi, sz_ZERO);
    } else {
        mHasMoreInput = mPenultimateSubSegmentPhi;
    }


    return mNumOfLinearStridesPhi;
}

#endif

#if 0

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief calculateTransferableItemCounts
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::calculateTransferableItemCounts(KernelBuilder & b,
                                                          Value * const numOfLinearStrides,
                                                          Value * const maxNumOfStrides,
                                                          Value * const potentialNumOfStrides) {

    const auto numOfInputs = in_degree(mKernelId, mBufferGraph);
    const auto numOfOutputs = out_degree(mKernelId, mBufferGraph);

    // --- lambda function start
    auto phiOutItemCounts = [&](const Vec<Value *> & accessibleItems,
                               const Vec<Value *> & inputBufferCapacity,
                               const Vec<Value *> & inputVirtualBaseAddress,
                               const Vec<Value *> & writableItems,

                               Value * const fixedRateFactor,
                               Value * const terminationSignal,
                               Value * const numOfLinearStrides,
                               Value * const fixedRatePartialStrideRemainder,

                               Value * const isInPenultimateSubSegment,

                               const bool isFinalStride) {
        BasicBlock * const exitBlock = b.GetInsertBlock();
        for (auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {

            const auto & bp = mBufferGraph[input];
            const auto port = bp.Port;
            assert (mLinearInputItemsPhi[port] && accessibleItems[port.Number]);
            mLinearInputItemsPhi[port]->addIncoming(accessibleItems[port.Number], exitBlock);
            if (LLVM_UNLIKELY(mCheckStreamSets)) {
                mInputBufferCapacityPhi[port]->addIncoming(inputBufferCapacity[port.Number], exitBlock);
            }
            assert (mInputVirtualBaseAddressPhi[port] && inputVirtualBaseAddress[port.Number]);
            mInputVirtualBaseAddressPhi[port]->addIncoming(inputVirtualBaseAddress[port.Number], exitBlock);
            if (mExhaustedInputPortPhi[port]) {
                Value * exhausted = nullptr;
                if (isFinalStride) {
                    exhausted = mExhaustedInputPort[port]; assert (exhausted);
                } else {
                    exhausted = b.getFalse();
                }
                mExhaustedInputPortPhi[port]->addIncoming(exhausted, exitBlock);
            }
        }
        for (unsigned i = 0; i < numOfOutputs; ++i) {
            const auto port = StreamSetPort{ PortType::Output, i };
            assert (writableItems[i]);
            mLinearOutputItemsPhi[port]->addIncoming(writableItems[i], exitBlock);
        }
        if (mFixedRateFactorPhi) { assert (fixedRateFactor);
            mFixedRateFactorPhi->addIncoming(fixedRateFactor, exitBlock);
        }
        mIsFinalInvocationPhi->addIncoming(terminationSignal, exitBlock);
        mNumOfLinearStridesPhi->addIncoming(numOfLinearStrides, exitBlock);
        if (mIsPartitionRoot) {
            mFinalPartialStrideFixedRateRemainderPhi->addIncoming(fixedRatePartialStrideRemainder, exitBlock);
        }
        mPenultimateSubSegmentPhi->addIncoming(isInPenultimateSubSegment, exitBlock);
    };

    // --- lambda function end

    ConstantInt * const sz_ZERO = b.getSize(0);

    ConstantInt * const sz_ONE = b.getSize(1);

    Constant * const i1_False = b.getFalse();

    Constant * const i1_True = b.getTrue();

    Vec<Value *> accessibleItems(numOfInputs);

    Vec<Value *> inputBufferCapacity(numOfInputs, nullptr);
    Vec<Value *> inputVirtualBaseAddress(numOfInputs, nullptr);

    Vec<Value *> writableItems(numOfOutputs);

    Constant * const unterminated = getTerminationSignal(b, TerminationSignal::None);

    getInputVirtualBaseAddresses(b, inputVirtualBaseAddress);

    Value * nonFinalNumOfLinearStrides = b.CreateRoundDown(numOfLinearStrides, mStrideStepSize);
    Value * inPenultimateSubSegment = i1_False;

    if (LLVM_LIKELY(in_degree(mKernelId, mBufferGraph) > 0)) {

        const auto prefix = makeKernelName(mKernelId);
        BasicBlock * const enteringFinalSegment = b.CreateBasicBlock(prefix + "_finalSegment", mKernelCheckOutputSpace);

        BasicBlock * const enteringNonFinalSegment = b.CreateBasicBlock(prefix + "_nonFinalSegment", mKernelCheckOutputSpace);

        /// -------------------------------------------------------------------------------------
        /// HANDLE ZERO EXTENSION
        /// -------------------------------------------------------------------------------------

        Value * isFinalSegment = nullptr;
        if (mIsPartitionRoot) {
            isFinalSegment = mAnyClosed ? mAnyClosed : i1_False;
        } else {
            isFinalSegment = mFinalPartitionSegment;
        }

        BasicBlock * const nonZeroExtendExit = b.GetInsertBlock();

        BasicBlock * afterNonFinalZeroExtendExit = nullptr;

        if (LLVM_UNLIKELY(mCheckStreamSets)) {
            for (const auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
                const auto streamSet = source(input, mBufferGraph);
                assert (FirstStreamSet <= streamSet && streamSet <= LastStreamSet);
                const BufferPort & port = mBufferGraph[input];
                const BufferNode & bn = mBufferGraph[streamSet];
                Value * max = nullptr;
                if (LLVM_UNLIKELY(bn.isConstant())) {
                    Value * pos = nullptr;
                    if (LLVM_UNLIKELY(port.isDeferred())) {
                        pos = mCurrentProcessedDeferredItemCountPhi[port.Port];
                    } else {
                        pos = mCurrentProcessedItemCountPhi[port.Port];
                    }
                    max = b.CreateAdd(pos, b.getSize(getGuaranteedRepeatingStreamSetLength(b, streamSet, true)));
                } else {
                    Value * pos = nullptr;
                    if (bn.isThreadLocal()) {
                        pos = mInitiallyProcessedItemCount[port.Port];
                    } else {
                        pos = readConsumedItemCount(b, streamSet);
                    }
                    max = b.CreateAdd(pos, bn.Buffer->getInternalCapacity(b));
                }
                inputBufferCapacity[port.Port.Number] = max;
            }
        }

        Vec<Value *> zeroExtendedInputVirtualBaseAddress(inputVirtualBaseAddress);

        Vec<Value *> zeroExtendedInputBufferCapacity(inputBufferCapacity);

        Value * isFinalOrZeroExtended = isFinalSegment;
        if (mHasZeroExtendedInput) {
            isFinalOrZeroExtended = b.CreateOr(mHasZeroExtendedInput, isFinalSegment);
        }
        b.CreateUnlikelyCondBr(isFinalOrZeroExtended, enteringFinalSegment, enteringNonFinalSegment);

        /// -------------------------------------------------------------------------------------
        /// KERNEL ENTERING FINAL OR ZERO-EXTENDED SEGMENT
        /// -------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringFinalSegment);
        // if we have a potentially zero-extended buffer, use that; otherwise select the normal buffer
        Vec<Value *> truncatedInputVirtualBaseAddress(zeroExtendedInputVirtualBaseAddress);

        Value * const isFinal = b.CreateICmpEQ(numOfLinearStrides, sz_ZERO);

        BasicBlock * const enteringPenultimateSubSegment = b.CreateBasicBlock(prefix + "_penultimateSubSegment", mKernelCheckOutputSpace);
        BasicBlock * const enteringFinalStride = b.CreateBasicBlock(prefix + "_finalStride", mKernelCheckOutputSpace);

        BasicBlock * checkZeroExtension = nullptr;
        if (mHasZeroExtendedInput) {
            checkZeroExtension = b.CreateBasicBlock(prefix + "_checkFinal", enteringNonFinalSegment);
            b.CreateUnlikelyCondBr(isFinal, checkZeroExtension, enteringPenultimateSubSegment);
        } else {
            b.CreateUnlikelyCondBr(isFinal, enteringFinalStride, enteringPenultimateSubSegment);
        }

        /// -------------------------------------------------------------------------------------
        /// KERNEL IN FINAL SEGMENT
        /// -------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringPenultimateSubSegment);
        Value * penultimateNumOfStrides = numOfLinearStrides;
        if (mIsPartitionRoot) {
            inPenultimateSubSegment = mHasZeroExtendedInput ? isFinalSegment : i1_True;
            if (mHasExhaustedClosedInput) {
                inPenultimateSubSegment = b.CreateAnd(inPenultimateSubSegment, mHasExhaustedClosedInput);
                if (numOfLinearStrides != nonFinalNumOfLinearStrides) {
                    penultimateNumOfStrides = b.CreateSelect(mHasExhaustedClosedInput, numOfLinearStrides, nonFinalNumOfLinearStrides);
                }
            }
            if (mIsPartitionRoot && (penultimateNumOfStrides != maxNumOfStrides) && maxNumOfStrides) {
                Value * finalPenultimateSegment = b.CreateICmpEQ(penultimateNumOfStrides, maxNumOfStrides);
                inPenultimateSubSegment = b.CreateAnd(finalPenultimateSegment, inPenultimateSubSegment);
            }
        } else {
            inPenultimateSubSegment = isFinalSegment;
        }
        BasicBlock * const penultimateSegmentExit = b.GetInsertBlock();
        if (mHasZeroExtendedInput) {
            b.CreateCondBr(mHasZeroExtendedInput, checkZeroExtension, enteringNonFinalSegment);
        } else {
            b.CreateBr(enteringNonFinalSegment);
        }

        /// -------------------------------------------------------------------------------------
        /// KERNEL ZERO EXTENDSION CHECK
        /// -------------------------------------------------------------------------------------

        if (mHasZeroExtendedInput) {
            b.SetInsertPoint(checkZeroExtension);
            PHINode * const numOfLinearStridesPhi = b.CreatePHI(numOfLinearStrides->getType(), 2);
            numOfLinearStridesPhi->addIncoming(sz_ZERO, enteringFinalSegment);
            numOfLinearStridesPhi->addIncoming(penultimateNumOfStrides, penultimateSegmentExit);

            if (mIsPartitionRoot) {
                allocateThreadLocalMemoryForMaximumNumOfStrides(b, numOfLinearStridesPhi, potentialNumOfStrides);
            }

            getZeroExtendedInputVirtualBaseAddresses(b, inputVirtualBaseAddress, zeroExtendedInputVirtualBaseAddress);


        }

        /// -------------------------------------------------------------------------------------
        /// KERNEL ENTERING FINAL STRIDE
        /// -------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringFinalStride);
        Value * fixedItemFactor = nullptr;
        Value * partialPartitionStride = nullptr;
        calculateFinalItemCounts(b, accessibleItems, writableItems, fixedItemFactor, partialPartitionStride);
        Constant * const completed = getTerminationSignal(b, TerminationSignal::Completed);

        Vec<Value *> truncatedInputBufferCapacity(zeroExtendedInputBufferCapacity);
        zeroInputAfterFinalItemCount(b, accessibleItems, truncatedInputBufferCapacity, truncatedInputVirtualBaseAddress, true);
        phiOutItemCounts(accessibleItems, truncatedInputBufferCapacity, truncatedInputVirtualBaseAddress, writableItems,
                         fixedItemFactor, completed, sz_ZERO, partialPartitionStride, i1_False, true);
        b.CreateBr(mKernelCheckOutputSpace);





        if (mHasZeroExtendedInput) {
            BasicBlock * const checkFinal = b.CreateBasicBlock(prefix + "_checkFinal", enteringNonFinalSegment);
            Value * const isFinalOrZeroExtended = b.CreateOr(mHasZeroExtendedInput, isFinalSegment);
            b.CreateUnlikelyCondBr(isFinalOrZeroExtended, checkFinal, enteringNonFinalSegment);

            b.SetInsertPoint(checkFinal);
            getZeroExtendedInputVirtualBaseAddresses(b, inputVirtualBaseAddress, zeroExtendedInputVirtualBaseAddress);
            afterNonFinalZeroExtendExit = b.GetInsertBlock();
        }


        /// -------------------------------------------------------------------------------------
        /// KERNEL ENTERING NON-FINAL SEGMENT
        /// ------------------------------------------------------------------------------------

        b.SetInsertPoint(enteringNonFinalSegment);
        if (nonFinalNumOfLinearStrides != penultimateNumOfStrides) {
            PHINode * const nonFinalNumOfLinearStridesPhi = b.CreatePHI(numOfLinearStrides->getType(), 3);
            nonFinalNumOfLinearStridesPhi->addIncoming(nonFinalNumOfLinearStrides, nonZeroExtendExit);
            if (afterNonFinalZeroExtendExit) {
                nonFinalNumOfLinearStridesPhi->addIncoming(nonFinalNumOfLinearStrides, afterNonFinalZeroExtendExit);
            }
            nonFinalNumOfLinearStridesPhi->addIncoming(penultimateNumOfStrides, penultimateSegmentExit);
            nonFinalNumOfLinearStrides = nonFinalNumOfLinearStridesPhi;
        }

        PHINode * const inPenultimateSegmentPhi = b.CreatePHI(b.getInt1Ty(), 3);
        inPenultimateSegmentPhi->addIncoming(i1_False, nonZeroExtendExit);
        if (afterNonFinalZeroExtendExit) {
            inPenultimateSegmentPhi->addIncoming(i1_False, afterNonFinalZeroExtendExit);
        }
        inPenultimateSegmentPhi->addIncoming(inPenultimateSubSegment, penultimateSegmentExit);
        inPenultimateSubSegment = inPenultimateSegmentPhi;

        for (size_t port = 0; port < numOfInputs; ++port) {
            Value * const ba = inputVirtualBaseAddress[port];
            Value * const ze = zeroExtendedInputVirtualBaseAddress[port];
            if (LLVM_UNLIKELY(ba != ze)) {
                PHINode * const phi = b.CreatePHI(ba->getType(), 3, "vbaPhi");
                phi->addIncoming(ba, nonZeroExtendExit);
                if (afterNonFinalZeroExtendExit) {
                    phi->addIncoming(ze, afterNonFinalZeroExtendExit);
                }
                phi->addIncoming(ze, penultimateSegmentExit);
                inputVirtualBaseAddress[port] = phi;
            }
            if (LLVM_UNLIKELY(mCheckStreamSets)) {
                Value * const bc = inputBufferCapacity[port];
                Value * const zc = zeroExtendedInputBufferCapacity[port];
                if (LLVM_UNLIKELY(bc != zc)) {
                    PHINode * const phi = b.CreatePHI(b.getSizeTy(), 3, "bufferCapacityPhi");
                    phi->addIncoming(bc, nonZeroExtendExit);
                    if (afterNonFinalZeroExtendExit) {
                        phi->addIncoming(zc, afterNonFinalZeroExtendExit);
                    }
                     phi->addIncoming(zc, penultimateSegmentExit);
                    inputBufferCapacity[port] = phi;
                }
            }
        }

        #if defined(PRINT_DEBUG_MESSAGES) && !defined(PRINT_DEBUG_MESSAGES_NO_ADDRESS_DISPLAY)
        for (unsigned i = 0; i != numOfInputs; ++i) {
            const auto prefix = makeBufferName(mKernelId, StreamSetPort{PortType::Input, i});
            debugPrint(b, prefix + "_inputVirtualBaseAddress = %" PRIx64, inputVirtualBaseAddress[i]);
        }
        #endif
    }

    /// -------------------------------------------------------------------------------------
    /// KERNEL CALCULATE NON-FINAL INPUT COUNT
    /// -------------------------------------------------------------------------------------

    Value * fixedRateFactor = nullptr;
    if (mFixedRateFactorPhi) {
        const Rational stride(mKernel->getStride());
        fixedRateFactor  = b.CreateMulRational(nonFinalNumOfLinearStrides, stride * mFixedRateLCM);
    } else {
        fixedRateFactor = sz_ZERO;
    }

    for (const auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & br = mBufferGraph[e];
        accessibleItems[br.Port.Number] = calculateNumOfLinearItems(b, br, nonFinalNumOfLinearStrides, "calculateNonFinal");
    }

    for (const auto e : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const BufferPort & br = mBufferGraph[e];
        writableItems[br.Port.Number] = calculateNumOfLinearItems(b, br, nonFinalNumOfLinearStrides, "calculateNonFinal");
    }

    phiOutItemCounts(accessibleItems, inputBufferCapacity, inputVirtualBaseAddress, writableItems,
                     fixedRateFactor, unterminated, nonFinalNumOfLinearStrides, sz_ZERO, inPenultimateSubSegment, false);

    b.CreateBr(mKernelCheckOutputSpace);

    b.SetInsertPoint(mKernelCheckOutputSpace);

    assert (mPenultimateSubSegmentPhi);
    if (mHasMoreInput) {
        mHasMoreInput = b.CreateOr(mHasMoreInput, mPenultimateSubSegmentPhi);
    } else if (potentialNumOfStrides && !mKernelIsInternallySynchronized) {
        assert (maxNumOfStrides == nullptr);
        mHasMoreInput = b.CreateICmpEQ(mIsFinalInvocationPhi, sz_ZERO);
    } else {
        mHasMoreInput = mPenultimateSubSegmentPhi;
    }


    return mNumOfLinearStridesPhi;
}

#endif

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief partitionExternalInputsClosed
 *
 * Whether every input that a kernel of the current partition, other than its root, takes from another
 * partition is closed (nullptr if there are none). The kernels of a partition terminate with its root:
 * they share its termination signal, and a partition whose root has terminated is skipped. So the root's
 * final invocation must wait for these inputs as well; otherwise a kernel of the partition fed by a
 * partition that finishes later (e.g. one doing fewer strides per segment) never processes its final
 * partial stride (issue #44).
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::partitionExternalInputsClosed(KernelBuilder & b) {
    assert (mIsPartitionRoot);
    const auto partitionId = KernelPartitionId[mKernelId];
    const auto end = FirstKernelInPartition[partitionId + 1U];
    Value * allClosed = nullptr;
    for (auto kernel = mKernelId + 1U; kernel < end; ++kernel) {
        for (const auto input : make_iterator_range(in_edges(kernel, mBufferGraph))) {
            const auto streamSet = source(input, mBufferGraph);
            const BufferNode & bn = mBufferGraph[streamSet];
            if (LLVM_UNLIKELY(bn.isConstant())) continue;
            const auto producer = parent(streamSet, mBufferGraph);
            if (producer != PipelineInput && KernelPartitionId[producer] == partitionId) continue;
            Value * const closed = isClosed(b, streamSet);
            allClosed = allClosed ? b.CreateAnd(allClosed, closed) : closed;
        }
    }
    return allClosed;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief checkForSufficientInputData
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::checkForSufficientInputData(KernelBuilder & b, const BufferPort & port, const unsigned streamSet) {

    const auto inputPort = port.Port;
    assert (inputPort.Type == PortType::Input);

    // Only the partition root dictates how many strides this kernel will end up doing. All other kernels
    // simply have to trust that the root determined the correct number or we'd be forced to have an
    // under/overflow capable of containing an entire segment rather than a single stride.

    Value * processed = mCurrentProcessedItemCountPhi[port.Port];

    Value * const strideLength = calculateStrideLength(b, port, processed, mStrideStepSize, "hasSufficient");

    const auto prefix = makeBufferName(mKernelId, inputPort);

    Value * const accessible = getAccessibleInputItems(b, port); assert (accessible);

    Value * closed = isClosed(b, streamSet); assert (closed->getType() == b.getInt1Ty());
    // A root's input counts as closed only once the inputs that the other kernels of its partition
    // take from other partitions are closed too (see partitionExternalInputsClosed).
    if (mIsPartitionRoot && mPartitionExternalInputsClosed) {
        closed = b.CreateAnd(closed, mPartitionExternalInputsClosed);
    }
    Value * minimum = strideLength;

    Value * const required = addLookahead(b, port, minimum); assert (required);

    #ifdef PRINT_DEBUG_MESSAGES
    debugPrint(b, prefix + "_requiredInput (%" PRIu64 ") = %" PRIu64, b.getSize(streamSet), required);
    debugPrint(b, prefix + "_accessible (%" PRIu64 ") = %" PRIu64, b.getSize(streamSet), accessible);
    debugPrint(b, prefix + "_closed = %" PRIu8, b.CreateSelect(closed, b.getInt8(1), b.getInt8(0)));
    #endif

    Value * hasEnough = b.CreateICmpUGE(accessible, required);

    if (LLVM_LIKELY(mIsPartitionRoot)) { // && !port.isZeroExtended()
        if (mAnyClosed) {
            // Inputs at related rates end together, so the first to close starts the final segment.
            // Greedy inputs need not: a kernel whose inputs are all Greedy (a nested pipeline's) is in
            // its final segment only once all of them are closed. With any one, it was given one
            // stride after another in the same segment, with no input to take, while the producer of
            // another could close only in a later segment (doc/known-bugs.md, nested pipelines).
            if (LLVM_UNLIKELY(!hasAtLeastOneNonGreedyInput())) {
                mAnyClosed = b.CreateAnd(mAnyClosed, closed);
            } else {
                mAnyClosed = b.CreateOr(mAnyClosed, closed);
            }
        } else {
            mAnyClosed = closed;
        }
    }

    Value * const isExhausted = b.CreateAnd(closed, b.CreateNot(hasEnough));

    if (LLVM_UNLIKELY(mKernelIsInternallySynchronized)) {
        if (LLVM_UNLIKELY(port.getRate().isGreedy())) {
            mExhaustedInputPort[inputPort] = closed;
        } else {
            // (The lookahead, past the end of a closed input, is not waited for: with less than a stride
            // and its lookahead left, the kernel is still given a full stride before its final one, and
            // a nested pipeline told then that its input is exhausted would end before the final one.)
            mExhaustedInputPort[inputPort] = b.CreateAnd(closed, b.CreateICmpULT(accessible, strideLength));
        }
        assert (mExhaustedInputPort[inputPort]);
    }

    if (mHasExhaustedClosedInput) {
        mHasExhaustedClosedInput = b.CreateOr(mHasExhaustedClosedInput, isExhausted);
    } else {
        mHasExhaustedClosedInput = isExhausted;
    }


    Value * sufficientInput = b.CreateOr(hasEnough, closed);
    BasicBlock * const hasInputData = b.CreateBasicBlock(prefix + "_hasInputData", mKernelCheckOutputSpace);

    BasicBlock * recordBlockedIO = nullptr;
    BasicBlock * insufficentIO = mKernelInsufficientInput;
    assert (mKernelInsufficientInput);
    Value * hasEnoughOrIsClosed = sufficientInput;
    Value * insufficient = mBranchToLoopExit;


    if (LLVM_UNLIKELY(port.Flags & (BufferPortType::TrackBlockedIO | BufferPortType::TrackBlockedIOSummary))) {
        assert (mBufferGraph[streamSet].isNonThreadLocal());
        recordBlockedIO = b.CreateBasicBlock(prefix + "_recordBlockedIO", hasInputData);
        insufficentIO = recordBlockedIO;
        // do not record the block if this not the first execution of the
        // kernel but ensure that the system knows at least one failed.
        hasEnoughOrIsClosed = sufficientInput;
        if (mExecutedAtLeastOnceAtLoopEntryPhi) {
            hasEnoughOrIsClosed = b.CreateOr(hasEnoughOrIsClosed, mExecutedAtLeastOnceAtLoopEntryPhi);
        }
        insufficient = b.CreateOr(mBranchToLoopExit, b.CreateNot(sufficientInput));
    }

    #ifdef PRINT_DEBUG_MESSAGES
    debugPrint(b, prefix + "_hasInputData = %" PRIu8, hasEnoughOrIsClosed);
    #endif

    b.CreateLikelyCondBr(hasEnoughOrIsClosed, hasInputData, insufficentIO);

    // When tracing blocking I/O, test all I/O streams but do not execute
    // the kernel if any stream is insufficient.
    if (LLVM_UNLIKELY(recordBlockedIO)) {
        BasicBlock * const entryBlock = b.GetInsertBlock();

        b.SetInsertPoint(recordBlockedIO);
        recordBlockingIO(b, port);
        BasicBlock * const exitBlock = b.GetInsertBlock();
        b.CreateBr(hasInputData);

        b.SetInsertPoint(hasInputData);
        IntegerType * const boolTy = b.getInt1Ty();

        PHINode * const anyInsufficient = b.CreatePHI(boolTy, 2, "anyInsufficient");
        anyInsufficient->addIncoming(insufficient, entryBlock);
        anyInsufficient->addIncoming(b.getTrue(), exitBlock);
        mBranchToLoopExit = anyInsufficient;
    }

    b.SetInsertPoint(hasInputData);
}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief checkForSufficientOutputSpace
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::checkForSufficientOutputSpace(KernelBuilder & b, const BufferPort & outputPort, const unsigned streamSet) {


    // Any buffer that is managed by a nested kernel will be a dynamic buffer (or otherwise capable
    // of producing the output for any given input.) Just ignore them.

    const BufferNode & bn = mBufferGraph[streamSet];
    if (LLVM_UNLIKELY(bn.isUnowned() || bn.isThreadLocal() || bn.hasZeroElementsOrWidth())) {
        assert (!bn.Buffer->isDynamic());
        return;
    }

    Value * const writable = getWritableOutputItems(b, outputPort);
    Value * const required = getOutputStrideLength(b, outputPort, "getSufficient");
    const auto prefix = makeBufferName(mKernelId, outputPort.Port);
    #ifdef PRINT_DEBUG_MESSAGES
    debugPrint(b, prefix + "_checkWritable = %" PRIu64, writable);
    debugPrint(b, prefix + "_checkRequired = %" PRIu64, required);
    #endif
    Value * hasEnough = b.CreateICmpULE(required, writable, prefix + "_hasEnough");

    if (LLVM_UNLIKELY(bn.isTruncated())) {
        const auto id = getTruncatedStreamSetSourceId(streamSet);
        Value * closed = isClosed(b, id);
        hasEnough = b.CreateOr(hasEnough, closed);
    }

    BasicBlock * const target = b.CreateBasicBlock(prefix + "_hasOutputSpace", mKernelLoopCall);
    assert (mKernelInsufficientInput);
    b.CreateCondBr(hasEnough, target, mKernelInsufficientInput);

    b.SetInsertPoint(target);

}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief checkIfInputIsExhausted
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::checkIfInputIsExhausted(KernelBuilder & b, InputExhaustionReturnType returnValType) {
    if (LLVM_UNLIKELY(in_degree(mKernelId, mBufferGraph) == 0)) {
        if (mIsNestedPipeline) {
            return b.isFinal();
        } else {
            return b.getFalse();
        }
    }
    if (mIsPartitionRoot) {
        Value * resultVal = nullptr;
        for (const auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
            const auto streamSet = source(e, mBufferGraph);
            const BufferNode & bn = mBufferGraph[streamSet];
            if (LLVM_UNLIKELY(bn.isConstant())) continue;
            const BufferPort & br =  mBufferGraph[e];
            if (LLVM_UNLIKELY(br.isZeroExtended())) {
                continue;
            }
            Value * const closed = isClosed(b, streamSet); assert (closed);
            if (resultVal) {
                resultVal = b.CreateAnd(resultVal, closed);
            } else {
                resultVal = closed;
            }
        }
        assert (resultVal && "non-zero-extended stream is required");
        return resultVal;
    } else {
        return mFinalPartitionSegment;
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getAccessibleInputItems
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getAccessibleInputItems(KernelBuilder & b, const BufferPort & port) {

    const auto inputPort = port.Port;
    assert (inputPort.Type == PortType::Input);


    Value * const alreadyComputed = mInternalAccessibleInputItems[inputPort];
    if (alreadyComputed) {
        return alreadyComputed;
    }

    const auto input = getInput(mKernelId, inputPort);
    const auto streamSet = source(input, mBufferGraph);

    const BufferNode & bn = mBufferGraph[streamSet];
    if (LLVM_UNLIKELY(bn.isConstant())) {
        Value * const v = b.getSize(getGuaranteedRepeatingStreamSetLength(b, streamSet, false));
        #ifdef PRINT_DEBUG_MESSAGES
        const auto prefix = makeBufferName(mKernelId, inputPort);
        debugPrint(b, prefix + "_available(const) = %" PRIu64, v);
        #endif
        return v;
    }

    Value * const processed = mCurrentProcessedItemCountPhi[inputPort];
    Value * const available = mLocallyAvailableItems[streamSet]; assert (available);
    #ifdef PRINT_DEBUG_MESSAGES
    const auto prefix = makeBufferName(mKernelId, inputPort);
    debugPrint(b, prefix + "_available = %" PRIu64, available);
    debugPrint(b, prefix + "_processed (%" PRIu64 ") = %" PRIu64, b.getSize(streamSet), processed);
    #endif

    Value * accessible = b.CreateSub(available, processed);
    if (LLVM_UNLIKELY(port.Add != 0)) {
        Value * const closed = isClosed(b, streamSet);
        Value * ifClosed = b.CreateAdd(available, b.getSize(port.Add));
        Value * const addedItems = b.CreateSelect(closed, ifClosed, b.getSize(0));
        accessible = b.CreateAdd(accessible, addedItems);
    }

    #ifndef DISABLE_ZERO_EXTEND
    if (LLVM_UNLIKELY(port.isZeroExtended())) {
        // To zero-extend an input stream, we must first exhaust all input for this stream before
        // switching to a "zeroed buffer". The size of the buffer will be determined by the final
        // number of non-zero-extended strides.

        // NOTE: the producer of this stream will zero out all data after its last produced item
        // that can be read by a single iteration of any consuming kernel.

        Value * const deferred = mCurrentProcessedDeferredItemCountPhi[inputPort];
        Value * const itemCount = port.isDeferred() ? deferred : processed;
        Constant * const MAX_INT = ConstantInt::getAllOnesValue(b.getSizeTy());
        Value * const closed = isClosed(b, streamSet);
        Value * const exhausted = b.CreateICmpUGE(itemCount, available);
        Value * const useZeroExtend = b.CreateAnd(closed, exhausted);
        #ifdef PRINT_DEBUG_MESSAGES
        debugPrint(b, prefix + "_useZeroExtend = %" PRIu8, useZeroExtend);
        #endif
        mIsInputZeroExtended[inputPort] = useZeroExtend;
        if (LLVM_LIKELY(mHasZeroExtendedInput == nullptr)) {
            mHasZeroExtendedInput = useZeroExtend;
        } else {
            mHasZeroExtendedInput = b.CreateOr(mHasZeroExtendedInput, useZeroExtend);
        }
        accessible = b.CreateSelect(useZeroExtend, MAX_INT, accessible);
    }
    #endif

    if (LLVM_UNLIKELY(CheckAssertions())) {
        const Binding & inputBinding = port.Binding;
        Value * valid = b.CreateOr(b.CreateICmpULE(processed, available), isClosed(b, streamSet));
        Value * const zeroExtended = mIsInputZeroExtended[inputPort];
        if (zeroExtended) {
            valid = b.CreateOr(valid, zeroExtended);
        }
        b.CreateAssert(valid,
                        "%s.%s: processed count (%" PRIu64 ") exceeds total count (%" PRIu64 ") @ %s",
                        mCurrentKernelName,
                        b.GetString(inputBinding.getName()),
                        processed, available,
                        b.GetString("getAccessibleInputItems"));
    }
    // cache the values for later use
    mInternalAccessibleInputItems[inputPort] = accessible;
    return accessible;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getProvisionalAvailableItemPtr
 *
 * The number of valid items of a streamset produced by a provisional stride kernel, including those beyond its
 * full strides that its provisional stride produced.  Only provisional stride kernels in the same partition
 * read it; every other consumer sees the produced item count of the full strides.
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getProvisionalAvailableItemPtr(KernelBuilder & b, const unsigned streamSet) {
    assert (FirstStreamSet <= streamSet && streamSet <= LastStreamSet);
    AllocaInst *& ptr = mProvisionalAvailableItemPtr[streamSet - FirstStreamSet];
    if (ptr == nullptr || ptr->getFunction() != b.GetInsertBlock()->getParent()) {
        ptr = b.CreateAllocaAtEntryPoint(b.getSizeTy(), nullptr, "provisionalAvail" + std::to_string(streamSet));
    }
    return ptr;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief calculateProvisionalFixedRateFactor
 *
 * All stream I/O of a provisional stride kernel is FixedRate(1), so its accessible items are the same for each
 * input: the full strides plus at most one further stride.  The partition root reads its inputs directly, as do
 * the others those from other partitions; otherwise, a provisional stride kernel reads the items produced by
 * the provisional strides of its producers.
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::calculateProvisionalFixedRateFactor(KernelBuilder & b, Value * const numOfLinearStrides) {
    assert (isProvisionalStrideKernel());
    const auto stride = mKernel->getStride();
    Value * const fullItems = b.CreateMul(numOfLinearStrides, b.getSize(stride));
    Value * accessible = b.CreateAdd(fullItems, b.getSize(stride));
    for (const auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & port = mBufferGraph[e];
        Value * a = nullptr;
        const auto streamSet = source(e, mBufferGraph);
        if (mIsPartitionRoot || KernelPartitionId[parent(streamSet, mBufferGraph)] != mCurrentPartitionId) {
            // (No provisional item count is recorded for a stream of another partition.)
            a = getAccessibleInputItems(b, port);
        } else {
            Value * const produced = mLocallyAvailableItems[streamSet]; assert (produced);
            Value * const provisional = b.CreateAlignedLoad(b.getSizeTy(), getProvisionalAvailableItemPtr(b, streamSet), SizeTyABIAlignment);
            Value * const avail = b.CreateUMax(produced, provisional);
            a = b.CreateUnsignedSaturatingSub(avail, mCurrentProcessedItemCountPhi[port.Port]);
        }
        accessible = b.CreateUMin(accessible, a);
    }
    accessible = b.CreateUMax(accessible, fullItems);
    #ifdef PRINT_DEBUG_MESSAGES
    debugPrint(b, makeKernelName(mKernelId) + "_provisionalAccessible = %" PRIu64, accessible);
    #endif
    return b.CreateMulRational(accessible, mFixedRateLCM);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief resetProvisionalAvailableItemCounts
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::resetProvisionalAvailableItemCounts(KernelBuilder & b) {
    if (LLVM_LIKELY(!isProvisionalStrideKernel())) {
        return;
    }
    for (const auto e : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const auto streamSet = target(e, mBufferGraph);
        b.CreateAlignedStore(b.getSize(0), getProvisionalAvailableItemPtr(b, streamSet), SizeTyABIAlignment);
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief recordProvisionalAvailableItemCounts
 *
 * Called after the kernel call.  The output of the provisional stride is valid up to the accessible input
 * items less the lookahead.
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::recordProvisionalAvailableItemCounts(KernelBuilder & b) {
    if (LLVM_LIKELY(!isProvisionalStrideKernel())) {
        return;
    }
    assert (mCurrentFixedRateFactor);
    assert (mFixedRateLCM == Rational{1});
    unsigned maxLookAhead = 0;
    for (const auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        maxLookAhead = std::max<unsigned>(maxLookAhead, std::max(mBufferGraph[e].LookAhead, 0u));
    }
    Value * const valid = b.CreateUnsignedSaturatingSub(mCurrentFixedRateFactor, b.getSize(maxLookAhead));
    Constant * const unterminated = getTerminationSignal(b, TerminationSignal::None);
    Value * const isFinal = b.CreateICmpNE(mIsFinalInvocation, unterminated);
    for (const auto e : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const BufferPort & port = mBufferGraph[e];
        const auto streamSet = target(e, mBufferGraph);
        Value * const produced = mCurrentProducedItemCountPhi[port.Port];
        Value * const avail = b.CreateSelect(isFinal, b.getSize(0), b.CreateAdd(produced, valid));
        #ifdef PRINT_DEBUG_MESSAGES
        debugPrint(b, makeBufferName(mKernelId, port.Port) + "_provisionalAvail = %" PRIu64, avail);
        #endif
        b.CreateAlignedStore(avail, getProvisionalAvailableItemPtr(b, streamSet), SizeTyABIAlignment);
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief ensureSufficientOutputSpace
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::ensureSufficientOutputSpace(KernelBuilder & b, const BufferPort & port, const unsigned streamSet,
                                                   Value * const produced, Value * const required, Value * const writable,
                                                   const bool postLockSyncNeeded) {

    const BufferNode & bn = mBufferGraph[streamSet];

    if (bn.isThreadLocal() || bn.isUnowned() || bn.isInOutRedirect() || bn.isTruncated() || bn.hasZeroElementsOrWidth()) {
        return;
    }

    const auto outputPort = port.Port;
    assert (outputPort.Type == PortType::Output);
    const auto prefix = makeBufferName(mKernelId, outputPort);
    const StreamSetBuffer * const buffer = bn.Buffer;

    BasicBlock * const noExpansionExit = b.GetInsertBlock();
    BasicBlock * const nextBlock = noExpansionExit->getNextNode();

    BasicBlock * const expandBuffer = b.CreateBasicBlock(prefix + "_expandBuffer", nextBlock);
    BasicBlock * const expanded = b.CreateBasicBlock(prefix + "_resumeAfterPossiblyModifyingBuffer", nextBlock);

    Value * const hasEnoughSpace = b.CreateICmpULE(required, writable);

    #ifdef PRINT_DEBUG_MESSAGES
    debugPrint(b, prefix + "_writable (%" PRIu64 ") = %" PRIu64, b.getSize(streamSet), writable);
    debugPrint(b, prefix + "_required (%" PRIu64 ") = %" PRIu64, b.getSize(streamSet), required);
    debugPrint(b, prefix + "_hasEnoughSpace = %" PRIu64, hasEnoughSpace);
    #endif

    b.CreateLikelyCondBr(hasEnoughSpace, expanded, expandBuffer);

    b.SetInsertPoint(expandBuffer);

    // If this kernel is statefree, we have a potential problem here. Another thread may be actively
    // executing this kernel and writing data but if we perform a copyback or expansion, we can't copy
    // its "unwritten" data. Thus we need to wait for the other thread to finish processing before
    // we can proceed.

    // TODO: if we tracked what post-sync lock was last acquired, we could skip this but it would only be useful if
    // we expect to need to expand multiple buffers in the same (sub)segment.

    if (postLockSyncNeeded) {
        if (LLVM_LIKELY(bn.LockId == 0)) {
            if (LLVM_UNLIKELY(mAllowDataParallelExecution)) {
                acquireSynchronizationLockWithTimingInstrumentation(b, mKernelId, SYNC_LOCK_POST_INVOCATION, mSegNo);
            }
        } else {
            assert (bn.LockId > mKernelId);
            const auto lockType = isDataParallel(bn.LockId) ? SYNC_LOCK_POST_INVOCATION : SYNC_LOCK_FULL;
            acquireSynchronizationLockWithTimingInstrumentation(b, bn.LockId, lockType, mSegNo);
        }
    }

    // The expansion or copy-back is timed from here: the wait for the lock above is
    // kernel synchronization time, counted by its own instrumentation.
    #ifdef ENABLE_PAPI
    if (NumOfPAPIEvents) {
        startPAPIMeasurement(b, {PAPIKernelCounter::PAPI_BUFFER_EXPANSION, PAPIKernelCounter::PAPI_BUFFER_COPY});
    }
    #endif
    if (LLVM_UNLIKELY(EnableCycleCounter)) {
        startCycleCounter(b, {CycleCounter::BUFFER_EXPANSION, CycleCounter::BUFFER_COPY});
    }

    Value * const consumed = mKernelConsumedItemCount[outputPort]; assert (consumed);

    BasicBlock * const afterCopyBackOrExpand = b.CreateBasicBlock(prefix + "_afterCopyBackOrExpand", mKernelLoopCall);

    // TODO: have a delete immediately value when not multithreaded?
    Value * mustExpand = nullptr;
    if (LLVM_UNLIKELY(bn.canTrackBufferExpansionData())) {
        assert (mBufferExpansionFunction);
        Value * sharedHandle = getHandle();
        mustExpand = buffer->reserveCapacity(b, produced, consumed, required, mBufferExpansionFunction, sharedHandle, b.getSize(outputPort.Number));
    } else {
        mustExpand = buffer->reserveCapacity(b, produced, consumed, required, nullptr, nullptr, nullptr);
    }
    b.CreateBr(afterCopyBackOrExpand);

    b.SetInsertPoint(afterCopyBackOrExpand);
    if (LLVM_UNLIKELY(EnableCycleCounter)) {
        if (mustExpand) {
            updateCycleCounter(b, mKernelId, b.CreateIsNotNull(mustExpand), CycleCounter::BUFFER_EXPANSION, CycleCounter::BUFFER_COPY);
        } else {
            updateCycleCounter(b, mKernelId, CycleCounter::BUFFER_EXPANSION);
        }
    }
    #ifdef ENABLE_PAPI
    if (NumOfPAPIEvents) {
        if (mustExpand) {
            accumPAPIMeasurementWithoutReset(b, mKernelId, b.CreateIsNotNull(mustExpand), PAPI_BUFFER_EXPANSION, PAPI_BUFFER_COPY);
        } else {
            accumPAPIMeasurementWithoutReset(b, mKernelId, PAPI_BUFFER_EXPANSION);
        }
    }
    #endif

    Value * const afterExpansion = getWritableOutputItems(b, port, true);
    if (LLVM_UNLIKELY(CheckAssertions())) {
        const Binding & output = getOutputBinding(outputPort);
        Value * const sanityCheck = b.CreateICmpULE(consumed, produced);
        b.CreateAssert(sanityCheck,
                        "%s.%s: required items (%" PRIu64 ") exceeds post-expansion writable items (%" PRIu64 ")",
                        mCurrentKernelName,
                        b.GetString(output.getName()),
                        required, afterExpansion);
    }

    #if defined(PRINT_DEBUG_MESSAGES)
    debugPrint(b, prefix + "_writable' = %" PRIu64, afterExpansion);
    debugPrint(b, prefix + "_capacity' = %" PRIu64, buffer->getCapacity(b));
    #endif

    if (LLVM_UNLIKELY(CheckAssertions())) {
        const Binding & output = getOutputBinding(outputPort);
        b.CreateAssert(b.CreateICmpUGT(afterExpansion, writable),
                       "%s.%s was not expanded correctly?", mCurrentKernelName, b.GetString(output.getName()));
    }

    BasicBlock * const expandBufferExit = b.GetInsertBlock();
    b.CreateBr(expanded);

    b.SetInsertPoint(expanded);
    PHINode * const phi = b.CreatePHI(b.getSizeTy(), 2);
    phi->addIncoming(writable, noExpansionExit);
    phi->addIncoming(afterExpansion, expandBufferExit);
    mInternalWritableOutputItems[outputPort] = phi;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getHeldBackDeferredOutputItems
 *
 * A kernel with a Deferred input may hold back input items that it has processed (its processed count passes
 * them) without releasing them (its deferred processed count does not), and produce the output for them in a
 * later invocation.  The upper bound of a BoundedRate output therefore applies to the held-back items as well as
 * to the items of the current invocation: e.g., a BoundedRate(0,1) output never has more items than its input.
 * Returns the output space required for the held-back items of the FixedRate Deferred inputs (the maximum over
 * them), or nullptr if this output is not BoundedRate or the kernel has no such input.
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getHeldBackDeferredOutputItems(KernelBuilder & b, const BufferPort & outputPort) {
    const ProcessingRate & outputRate = outputPort.getRate();
    if (LLVM_LIKELY(!outputRate.isBounded())) {
        return nullptr;
    }
    Value * heldBackOutput = nullptr;
    for (const auto input : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & inputPort = mBufferGraph[input];
        PHINode * const deferred = mCurrentProcessedDeferredItemCountPhi[inputPort.Port];
        if (deferred == nullptr) {
            continue;
        }
        const ProcessingRate & inputRate = inputPort.getRate();
        if (LLVM_UNLIKELY(!inputRate.isFixed())) {
            continue;
        }
        Value * const processed = mCurrentProcessedItemCountPhi[inputPort.Port]; assert (processed);
        Value * const heldBack = b.CreateSub(processed, deferred);
        Value * const items = b.CreateCeilUMulRational(heldBack, outputRate.getUpperBound() / inputRate.getRate());
        heldBackOutput = heldBackOutput ? b.CreateUMax(heldBackOutput, items) : items;
    }
    #ifdef PRINT_DEBUG_MESSAGES
    if (heldBackOutput) {
        const auto prefix = makeBufferName(mKernelId, outputPort.Port);
        debugPrint(b, prefix + "_heldBackDeferredOutput = %" PRIu64, heldBackOutput);
    }
    #endif
    return heldBackOutput;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getNumOfWritableStrides
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getNumOfWritableStrides(KernelBuilder & b,
                                                  const BufferPort & port,
                                                  Value * const numOfLinearStrides) {

    const auto outputPort = port.Port;
    assert (outputPort.Type == PortType::Output);
    [[maybe_unused]] const auto bufferVertex = getOutputBufferVertex(outputPort);
    assert (mBufferGraph[bufferVertex].isOwned());
    const Binding & output = port.Binding;
    Value * numOfStrides = nullptr;
    if (LLVM_UNLIKELY(output.getRate().isPartialSum())) {
        numOfStrides = getMaximumNumOfPartialSumStrides(b, port, numOfLinearStrides);
    } else {
        Value * writable = getWritableOutputItems(b, port);
        Value * const strideLength = getOutputStrideLength(b, port, "getWritable");
        if (LLVM_UNLIKELY(isProvisionalStrideKernel())) {
            // reserve space for the provisional stride
            writable = b.CreateUnsignedSaturatingSub(writable, strideLength);
        }
        if (Value * const heldBack = getHeldBackDeferredOutputItems(b, port)) {
            // reserve space for the output of held-back deferred input
            writable = b.CreateUnsignedSaturatingSub(writable, heldBack);
        }
        numOfStrides = b.CreateUDiv(writable, strideLength);
    }
    #ifdef PRINT_DEBUG_MESSAGES
    const auto prefix = makeBufferName(mKernelId, outputPort);
    debugPrint(b, "> " + prefix + "_numOfStrides = %" PRIu64, numOfStrides);
    #endif
    return numOfStrides;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getWritableOutputItems
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getWritableOutputItems(KernelBuilder & b, const BufferPort & port, const bool force) {

    const auto outputPort = port.Port;
    assert (outputPort.Type == PortType::Output);

    Value * const alreadyComputed = mInternalWritableOutputItems[outputPort];
    if (alreadyComputed && !force) {
        return alreadyComputed;
    }

    const auto output = getOutput(mKernelId, outputPort);
    const auto streamSet = target(output, mBufferGraph);
    const BufferNode & bn = mBufferGraph[streamSet];
    const StreamSetBuffer * const buffer = bn.Buffer;

    Value * const produced = mCurrentProducedItemCountPhi[outputPort]; assert (produced);

    const auto src = mConsumerGraph[streamSet];

    #ifdef PRINT_DEBUG_MESSAGES
    const auto prefix = makeBufferName(mKernelId, outputPort);
    debugPrint(b, prefix + "_produced%" PRIu64 " = %" PRIu64, b.getSize(src), produced);
    #endif

    Value * writable = nullptr;


    if (LLVM_UNLIKELY(src == 0)) {
        writable = ConstantInt::getAllOnesValue(b.getSizeTy());
   } else  if (LLVM_UNLIKELY(bn.isTruncated() || bn.isInOutRedirect())) {

        Value * const avail = mLocallyAvailableItems[src]; assert (avail);

        #ifdef PRINT_DEBUG_MESSAGES
        debugPrint(b, prefix + "_avail%" PRIu64 " = %" PRIu64, b.getSize(src), avail);
        #endif


        if (LLVM_UNLIKELY(CheckAssertions())) {
            const Binding & output = getOutputBinding(outputPort);
            Value * const sanityCheck = b.CreateICmpULE(produced, avail);
            b.CreateAssert(sanityCheck,
                            "%s.%s: produced count (%" PRIu64 ") exceeds avail count (%" PRIu64 ")",
                            mCurrentKernelName,
                            b.GetString(output.getName()),
                            produced, avail);
        }

        writable = b.CreateUnsignedSaturatingSub(avail, produced);
    } else {

        assert (mConsumerGraph[src] != 0);

        Value * const consumed = mKernelConsumedItemCount[outputPort]; assert (consumed);

        #ifdef PRINT_DEBUG_MESSAGES
        debugPrint(b, prefix + "_consumed%" PRIu64 " = %" PRIu64, b.getSize(src), consumed);
        debugPrint(b, prefix + "_intCapacityd%" PRIu64 " = %" PRIu64, b.getSize(src), buffer->getInternalCapacity(b));
        #endif


        if (LLVM_UNLIKELY(CheckAssertions())) {
            const Binding & output = getOutputBinding(outputPort);
            Value * const sanityCheck = b.CreateICmpULE(consumed, produced);
            b.CreateAssert(sanityCheck,
                            "%s.%s: consumed count (%" PRIu64 ") exceeds produced count (%" PRIu64 ")",
                            mCurrentKernelName,
                            b.GetString(output.getName()),
                            consumed, produced);
        }

        Value * c = consumed;
        if (bn.hasNonFixedRateConsumer() || !port.isFixed()) {
            c = b.CreateRoundDownRational(c, b.getBitBlockWidth());
        }
        Constant * overflow = nullptr;
        const auto reserved = std::max(port.EmptyOverflow, port.ProvisionalOverflow);
        if (LLVM_UNLIKELY(reserved > 0)) {
            overflow = b.getSize(reserved);
        }
        writable = buffer->getLinearlyWritableItems(b, produced, c, overflow);
    }

    // cache the values for later use
    mInternalWritableOutputItems[outputPort] = writable;
    return writable;
}



/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getNumOfAccessibleStrides
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getNumOfAccessibleStrides(KernelBuilder & b,
                                                    const BufferPort & port,
                                                    Value * const numOfLinearStrides) {
    const auto inputPort = port.Port;
    assert (inputPort.Type == PortType::Input);
    const Binding & input = port.Binding;
    const ProcessingRate & rate = input.getRate();
    Value * numOfStrides = nullptr;
    #ifdef PRINT_DEBUG_MESSAGES
    const auto prefix = makeBufferName(mKernelId, inputPort);
    #endif
    Value * const ze = mIsInputZeroExtended[inputPort];
    if (LLVM_UNLIKELY(rate.isPartialSum())) {
        numOfStrides = getMaximumNumOfPartialSumStrides(b, port, numOfLinearStrides);
        if (ze) {
            // Once the input is closed, the stride in which it runs out is a full stride too, with
            // 0s after the last item, as for the rates below.  (It was refused, and with no other
            // stride to run, the kernel was given its final stride with more than a stride of its
            // other inputs left.)
            Value * const potential = b.CreateUMin(b.CreateAdd(numOfStrides, b.getSize(1)), numOfLinearStrides);
            numOfStrides = b.CreateSelect(isClosed(b, port.Port), potential, numOfStrides);
        }
    } else if (LLVM_UNLIKELY(rate.isGreedy())) {
        return nullptr;
    } else {
        Value * const accessible = getAccessibleInputItems(b, port); assert (accessible);
        Value * const strideLength = getInputStrideLength(b, port, "getAccessible"); assert (strideLength);
        #ifdef PRINT_DEBUG_MESSAGES
        debugPrint(b, "< " + prefix + "_accessible = %" PRIu64, accessible);
        debugPrint(b, "< " + prefix + "_strideLength = %" PRIu64, strideLength);
        #endif
        numOfStrides = b.CreateUDiv(subtractLookahead(b, port, accessible), strideLength);
        if (ze) {
            Value * const potential = b.CreateCeilUDiv(accessible, strideLength);
            numOfStrides = b.CreateSelect(isClosed(b, port.Port), potential, numOfStrides);
        }
    }
    if (ze) {
        numOfStrides = b.CreateSelect(ze, numOfLinearStrides, numOfStrides, "numOfZeroExtendedStrides");
    }
    #ifdef PRINT_DEBUG_MESSAGES
    debugPrint(b, "< " + prefix + "_numOfStrides = %" PRIu64, numOfStrides);
    #endif
    return numOfStrides;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief calculateFinalItemCounts
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::calculateFinalItemCounts(KernelBuilder & b,
                                                Vec<Value *> & accessibleItems,
                                                Vec<Value *> & writableItems,
                                                Value *& minFixedRateFactor,
                                                Value *& finalStrideRemainder) {

    Value * principalFixedRateFactor = nullptr;
    size_t principalPartitionId = 0;
    for (auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & port = mBufferGraph[e];
        assert (port.Port.Type == PortType::Input);
        Value * accessible = getAccessibleInputItems(b, port);
        const int k = port.Add;
        if (LLVM_UNLIKELY(k != 0)) {
            Value * selected;
            if (LLVM_LIKELY(k > 0)) {
                selected = b.CreateAdd(accessible, b.getSize(k));
            } else  {
                selected = b.CreateUnsignedSaturatingSub(accessible, b.getSize(-k));
            }
            Value * closed = isClosed(b, port.Port, true);
            accessible = b.CreateSelect(closed, selected, accessible, "accessible");
        }
        if (LLVM_UNLIKELY(port.isPrincipal())) {
            const Binding & input = port.Binding;
            const ProcessingRate & rate = input.getRate();
            assert (rate.isFixed());
            const auto factor = mFixedRateLCM / rate.getRate();
            principalFixedRateFactor = b.CreateMulRational(accessible, factor);
            const auto streamSet = source(e, mBufferGraph);
            assert (FirstStreamSet <= streamSet && streamSet <= LastStreamSet);
            const auto producer = parent(streamSet, mBufferGraph);
            assert (PipelineInput <= producer && producer < mKernelId);
            principalPartitionId = KernelPartitionId[producer];
        }
        accessibleItems[port.Port.Number] = accessible;
    }

    for (auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & port = mBufferGraph[e];
        assert (port.Port.Type == PortType::Input);
        const auto inputPort = port.Port;
        Value * accessible = accessibleItems[inputPort.Number];
        if (LLVM_UNLIKELY(mIsInputZeroExtended[inputPort] != nullptr)) {
            // If this input stream is zero extended, the current input items will be MAX_INT.
            // However, since we're now in the final stride, so we can bound the stream to:

            assert (!port.isPrincipal());

            if (principalFixedRateFactor && port.isFixed()) {
                const Binding & input = port.Binding;
                const ProcessingRate & rate = input.getRate();
                const auto factor = rate.getRate() / mFixedRateLCM;
                accessible = b.CreateCeilUMulRational(principalFixedRateFactor, factor);
            } else {
                Value * maxItems = b.CreateAdd(mCurrentProcessedItemCountPhi[inputPort], getInputStrideLength(b, port, "calculateFinal"));
                // But since we may not necessarily be in our zero extension region, we must first
                // test whether we are:
                accessible = b.CreateSelect(mIsInputZeroExtended[inputPort], maxItems, accessible);
            }
        }
        accessibleItems[inputPort.Number] = accessible;
    }

    if (principalFixedRateFactor) {
        minFixedRateFactor = principalFixedRateFactor;
    } else {
        for (auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
            const BufferPort & port = mBufferGraph[e];
            assert (port.Port.Type == PortType::Input);
            if (port.isFixed()) {
                const Binding & input = port.Binding;
                const ProcessingRate & rate = input.getRate();
                Value * const fixedRateFactor =
                    b.CreateMulRational(accessibleItems[port.Port.Number], mFixedRateLCM / rate.getRate());
                minFixedRateFactor =
                    b.CreateUMin(minFixedRateFactor, fixedRateFactor);
            }
        }
    }

    assert (minFixedRateFactor || mFixedRateFactorPhi == nullptr);

    if (minFixedRateFactor) {
        // truncate any fixed rate input down to the length of the shortest stream
        for (auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
            const BufferPort & port = mBufferGraph[e];
            if (port.isFixed()) {
                const auto inputPort = port.Port;
                assert (inputPort.Type == PortType::Input);
                const Binding & input = port.Binding;
                const ProcessingRate & rate = input.getRate();
                assert (rate.isFixed());
                const auto factor = rate.getRate() / mFixedRateLCM;
                Value * calculated = b.CreateCeilUMulRational(minFixedRateFactor, factor);
                // (A nested pipeline takes this count as the items available to it: the lookahead,
                // past the end of the input, is not part of them.)
                const auto k = mKernelIsInternallySynchronized ? port.Add : std::max(port.Add, port.LookAhead);

                // ... but ensure that it reflects whether it was produced with an
                // Add/Truncate attributed rate.
                if (k) {

                    const auto stride = mKernel->getStride();

                    // (x + (g/h)) * (c/d) = (xh + g) * c/hd
                    Constant * const h = b.getSize(stride);
                    Value * const xh = b.CreateMul(minFixedRateFactor, h);
                    Value * y;
                    if (k > 0) {
                        y = b.CreateAdd(xh, b.getSize(k));
                    } else {
                        y = b.CreateUnsignedSaturatingSub(xh, b.getSize(-k));
                    }
                    const Rational r{factor.numerator(), factor.denominator() * stride}; // := factor / Rational{stride};
                    Value * const z = b.CreateCeilUMulRational(y, r);
                    calculated = b.CreateSelect(isClosed(b, inputPort, true), z, calculated);
                }

                #if 1
                if (principalFixedRateFactor && !port.isPrincipal()) {
                    const auto streamSet = source(e, mBufferGraph);
                    assert (FirstStreamSet <= streamSet && streamSet <= LastStreamSet);
                    const auto producer = parent(streamSet, mBufferGraph);
                    assert (PipelineInput <= producer && producer < mKernelId);
                    const auto inputPartitionId = KernelPartitionId[producer];
                    if (inputPartitionId != principalPartitionId && inputPartitionId != mCurrentPartitionId) {
                        calculated = b.CreateUMin(calculated, accessibleItems[inputPort.Number]);
                    }
                }
                #endif
                accessibleItems[inputPort.Number] = calculated;


                #ifdef PRINT_DEBUG_MESSAGES
                const auto prefix = makeBufferName(mKernelId, inputPort);
                debugPrint(b, prefix + ".accessible' = %" PRIu64, accessibleItems[inputPort.Number]);
                #endif
            }
        }
    }

    finalStrideRemainder = nullptr;
    if (LLVM_LIKELY(mIsPartitionRoot)) {
        if (minFixedRateFactor == nullptr) {
            finalStrideRemainder = b.getSize(0);
        } else {
            finalStrideRemainder = minFixedRateFactor;
        }
        assert (finalStrideRemainder);
    }

    Constant * const sz_ONE = b.getSize(1);

    for (auto e : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const BufferPort & port = mBufferGraph[e];
        const auto outputPort = port.Port;
        assert (outputPort.Type == PortType::Output);
        const Binding & output = port.Binding;

        Value * writable = nullptr;
        if (port.isFixed() && minFixedRateFactor) {
            const ProcessingRate & rate = output.getRate();
            const auto factor = rate.getRate() / mFixedRateLCM;
            writable = b.CreateCeilUMulRational(minFixedRateFactor, factor);
        } else if (output.getRate().isPartialSum()) {
            // The final stride may be partial: the item count is the partial sum at the
            // last accessible item of the reference (0 if it has none in this stride), not
            // at the end of a whole stride, which is past the reference's items.
            const auto ref = getReference(outputPort);
            Value * const refItems = accessibleItems[ref.Number];
            Value * const prior = mCurrentProducedItemCountPhi[outputPort];
            BasicBlock * const entry = b.GetInsertBlock();
            BasicBlock * const readSum = b.CreateBasicBlock("finalPartialSum", mKernelCheckOutputSpace);
            BasicBlock * const sumDone = b.CreateBasicBlock("finalPartialSumDone", mKernelCheckOutputSpace);
            b.CreateCondBr(b.CreateICmpNE(refItems, b.getSize(0)), readSum, sumDone);
            b.SetInsertPoint(readSum);
            Value * const count = getPartialSumItemCount(b, port, prior, refItems, "calculateFinal", true);
            BasicBlock * const readExit = b.GetInsertBlock();
            b.CreateBr(sumDone);
            b.SetInsertPoint(sumDone);
            PHINode * const finalCount = b.CreatePHI(b.getSizeTy(), 2);
            finalCount->addIncoming(b.getSize(0), entry);
            finalCount->addIncoming(count, readExit);
            writable = finalCount;
        } else {
            writable = calculateNumOfLinearItems(b, port, sz_ONE, "calculateFinal");
        }
        const auto k = port.Add;
        if (k > 0) {
            writable = b.CreateAdd(writable, b.getSize(k));
        } else if (k < 0) {
            writable = b.CreateUnsignedSaturatingSub(writable, b.getSize(-k));
        }
        // update the final item counts with any Add/RoundUp attributes
        for (const Attribute & attr : output.getAttributes()) {
            switch (attr.getKind()) {
//                case AttrId::Add:
//                    writable = b.CreateAdd(writable, b.getSize(attr.amount()));
//                    break;
//                case AttrId::Truncate:
//                    writable = b.CreateUnsignedSaturatingSub(writable, b.getSize(attr.amount()));
//                    break;
                case AttrId::RoundUpTo:
                    writable = b.CreateRoundUp(writable, b.getSize(attr.amount()));
                    break;
                default: break;
            }
        }
        writableItems[outputPort.Number] = writable;
        #ifdef PRINT_DEBUG_MESSAGES
        const auto prefix = makeBufferName(mKernelId, outputPort);
        debugPrint(b, prefix + ".writable' = %" PRIu64, writable);
        #endif
    }

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief revertTransitiveAddCalculation
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::revertTransitiveAddCalculation(KernelBuilder & b, const ProcessingRate & rate, Value * expectedItemCount, Value * rejectedTerminationSignal) {

    assert (mFixedRateFactorPhi);
    assert (rate.isFixed());

    const auto factor = rate.getRate() / mFixedRateLCM;
    Value * calculated = b.CreateCeilUMulRational(mFixedRateFactorPhi, factor);
    return b.CreateSelect(rejectedTerminationSignal, calculated, expectedItemCount);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getInputStrideLength
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getInputStrideLength(KernelBuilder & b, const BufferPort & inputPort, const StringRef location) {
    if (mFirstInputStrideLength[inputPort.Port]) {
        return mFirstInputStrideLength[inputPort.Port];
    } else {
        Value * processed = mCurrentProcessedItemCountPhi[inputPort.Port];
        Value * const strideLength = calculateStrideLength(b, inputPort, processed, nullptr, location);
        mFirstInputStrideLength[inputPort.Port] = strideLength;
        return strideLength;
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getOutputStrideLength
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getOutputStrideLength(KernelBuilder & b, const BufferPort & outputPort, const StringRef location) {

    if (mFirstOutputStrideLength[outputPort.Port]) {
        return mFirstOutputStrideLength[outputPort.Port];
    } else {
        Value * produced = mCurrentProducedItemCountPhi[outputPort.Port];
        Value * const strideLength = calculateStrideLength(b, outputPort, produced, nullptr, location);
        mFirstOutputStrideLength[outputPort.Port] = strideLength;
        return strideLength;
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getPopCountStepSize
 ** ------------------------------------------------------------------------------------------------------------- */
unsigned PipelineCompiler::getPopCountStepSize(const StreamSetPort inputRefPort) const {
    const auto streamSet = getInputBufferVertex(mKernelId, inputRefPort);
    const auto p = edge(streamSet, mKernelId, mPartialSumStepFactorGraph);
    assert (p.second);
    return mPartialSumStepFactorGraph[p.first];
}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getPartialSumItemCount
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getPartialSumItemCount(KernelBuilder & b, const BufferPort & partialSumPort, Value * const previouslyTransferred, Value * offset, StringRef location, const bool offsetInItems) const {
    const auto port = partialSumPort.Port;
    const StreamSetPort ref = getReference(mKernelId, port);
    assert (ref.Type == PortType::Input);
    assert (previouslyTransferred);

    ConstantInt * const sz_ZERO = b.getSize(0);
    Value * position = mCurrentProcessedItemCountPhi[ref];

    if (offset) {
        if (LLVM_UNLIKELY(CheckAssertions())) {
            const Binding & binding = partialSumPort.Binding;
            b.CreateAssert(b.CreateICmpNE(offset, sz_ZERO),
                            "%s.%s: partial sum offset must be non-zero",
                            mCurrentKernelName,
                            b.GetString(binding.getName()));
        }

        ConstantInt * const sz_ONE = b.getSize(1);

        const auto step = offsetInItems ? 1U : getPopCountStepSize(ref);

        if (step > 1) {
            ConstantInt * const sz_STEP = b.getSize(step);

            if (LLVM_UNLIKELY(CheckAssertions())) {
                const Binding & binding = partialSumPort.Binding;
                b.CreateAssert(b.CreateICmpEQ(b.CreateURem(position, sz_STEP), sz_ZERO),
                                "%s.%s: partial sum reference processed count must be a multiple of %" PRIu64,
                                mCurrentKernelName,
                                b.GetString(binding.getName()),
                                sz_STEP);
            }

            offset = b.CreateMul(offset, sz_STEP);
        }

        offset = b.CreateSub(offset, sz_ONE);
        position = b.CreateAdd(position, offset);

        if (LLVM_UNLIKELY(CheckAssertions())) {

            const auto streamSet = getInputBufferVertex(mKernelId, ref);
            Value * const total = mLocallyAvailableItems[streamSet];
            const Binding & binding = partialSumPort.Binding;
            Constant * bindingName = b.GetString(binding.getName());

            b.CreateAssert(b.CreateICmpULT(position, total),
                            "%s.%s: attempting to read a partial sum reference position that "
                            "exceeds its available items (%" PRIu64 " vs. %" PRIu64 " with offset %" PRIu64 ") @ %s",
                            mCurrentKernelName,
                            bindingName,
                            position, total, offset, b.GetString(location));



            Value * const alreadyProcessed = mInitiallyProcessedItemCount[ref];

            b.CreateAssert(b.CreateICmpUGE(position, alreadyProcessed),
                            "%s.%s: partial sum reference position is less than its initially processed item count (%" PRIu64 " vs. %" PRIu64 ")",
                            mCurrentKernelName,
                            bindingName,
                            position, alreadyProcessed);

        }

    } else {
        // One stride: its last partial sum.  (A reference shared with a kernel of a smaller
        // stride has several for each stride of this one.  With the first of them, a stride
        // was run with too few items, and the final stride lost the others.)
        const auto step = getPopCountStepSize(ref);
        if (step > 1) {
            position = b.CreateAdd(position, b.getSize(step - 1));
        }
    }


    const auto srcStreamSet = getInputBufferVertex(mKernelId, ref);
    const auto & srcBufferNode = mBufferGraph[srcStreamSet];
    const StreamSetBuffer * const buffer = srcBufferNode.Buffer;

    Value * currentPtr = nullptr;

    if (buffer->isDynamic()) {
        IntegerType * const sizeTy = b.getSizeTy();
        assert (srcBufferNode.ManagedStructId < ManagedBufferStructCount);
        Value * const addr = b.getScalarField(MANAGED_STREAMSET_LOCAL_VIRTUAL_BASE_ADDRESS + std::to_string(srcBufferNode.ManagedStructId));
        currentPtr = b.CreateGEP(sizeTy, addr, position);
    } else {
        currentPtr = buffer->getRawItemPointer(b, sz_ZERO, position);
    }

    Value * current = b.CreateAlignedLoad(b.getSizeTy(), currentPtr, SizeTyABIAlignment);

    #if defined(PRINT_DEBUG_MESSAGES) && defined(WRITE_POPCOUNT_VALUES_TO_STDERR)
    #ifdef PRINT_DEBUG_MESSAGES_NO_ADDRESS_DISPLAY
    debugPrint(b, "%s.%s:  < pos[%" PRIu64 "] = %" PRIu64 "\n",
               mCurrentKernelName,
               b.GetString(partialSumPort.Binding.get().getName()),
               position, current);
    #else
    debugPrint(b, "%s.%s:  < pos[%" PRIu64 "] = %" PRIu64 " (0x%" PRIx64 ")\n",
               mCurrentKernelName,
               b.GetString(partialSumPort.Binding.get().getName()),
               position, current, currentPtr);
    #endif
    #endif

    if (LLVM_UNLIKELY(TraceIO && mMayHaveInsufficientIO)) {
        current = b.CreateSelect(mBranchToLoopExit, previouslyTransferred, current);
    }
    if (LLVM_UNLIKELY(CheckAssertions())) {

        const Binding & binding = partialSumPort.Binding;
        b.CreateAssert(b.CreateICmpULE(previouslyTransferred, current),
                        "%s.%s: partial sum is not non-decreasing at %" PRIu64
                        " (prior %" PRIu64 " > current %" PRIu64 ") @ %s",
                        mCurrentKernelName,
                        b.GetString(binding.getName()),
                        position, previouslyTransferred, current,
                        b.GetString(location));


    }
    return b.CreateSub(current, previouslyTransferred);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getMaximumNumOfPartialSumStrides
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::getMaximumNumOfPartialSumStrides(KernelBuilder & b,
                                                           const BufferPort & partialSumPort,
                                                           Value * const numOfLinearStrides) {

    IntegerType * const sizeTy = b.getSizeTy();
    Constant * const sz_ZERO = b.getSize(0);
    Constant * const sz_ONE = b.getSize(1);

    Value * initialItemCount = nullptr;
    Value * sourceItemCount = nullptr;

    const auto port = partialSumPort.Port;

    if (port.Type == PortType::Input) {
        initialItemCount = mCurrentProcessedItemCountPhi[port];
        Value * const accessible = getAccessibleInputItems(b, partialSumPort);
        sourceItemCount = b.CreateAdd(initialItemCount, accessible);
        sourceItemCount = subtractLookahead(b, partialSumPort, sourceItemCount);
    } else { // if (port.Type == PortType::Output) {
        initialItemCount = mCurrentProducedItemCountPhi[port];
        Value * const writable = getWritableOutputItems(b, partialSumPort);
        sourceItemCount = b.CreateAdd(initialItemCount, writable);
    }

    const auto ref = getReference(port);
    assert (ref.Type == PortType::Input);
    const auto prefix = makeBufferName(mKernelId, ref) + "_readPartialSum";
    const auto refBufferVertex = getInputBufferVertex(ref);
    const auto & bn = mBufferGraph[refBufferVertex];
    const StreamSetBuffer * const popCountBuffer = bn.Buffer;

    Value * inputBaseAddr = nullptr;

    if (popCountBuffer->isDynamic()) {
        assert (bn.ManagedStructId < ManagedBufferStructCount);
        inputBaseAddr = b.getScalarField(MANAGED_STREAMSET_LOCAL_VIRTUAL_BASE_ADDRESS + std::to_string(bn.ManagedStructId));
    }

    //  The partial sums are non-decreasing, so the most strides whose items the
    //  source holds (the largest k <= numOfLinearStrides with partialSum(k) <=
    //  sourceItemCount, where partialSum(0) = 0 always fits) is found by a binary
    //  search, after a check of the last stride (the usual case: they all fit).
    //  A linear walk back from the last stride was quadratic in the input when the
    //  reference runs far ahead of the source, as a repeating stream set can.

    // get the popcount kernel's input rate so we can calculate the
    // step factor for this kernel's usage of pop count partial sum
    // stream.
    const auto step = getPopCountStepSize(ref);

    //  The partial sum at the end of the k-th stride (k >= 1).
    auto partialSumAt = [&](Value * const k) -> Value * {
        Value * offset = nullptr;
        if (LLVM_UNLIKELY(step > 1)) {
            offset = b.CreateSub(b.CreateMul(k, b.getSize(step)), sz_ONE);
        } else {
            offset = b.CreateSub(k, sz_ONE);
        }
        Value * const pos = b.CreateAdd(mCurrentProcessedItemCountPhi[ref], offset);
        if (LLVM_UNLIKELY(CheckAssertions())) {
            const Binding & binding = partialSumPort.Binding;
            Constant * bindingName = b.GetString(binding.getName());
            b.CreateAssert(b.CreateICmpUGE(pos, mInitiallyProcessedItemCount[ref]),
                            "%s.%s: partial sum reference offset (%" PRIu64 ") is less than the initial processed count (%" PRIu64 ")",
                            mCurrentKernelName, bindingName, pos, mInitiallyProcessedItemCount[ref]);
        }
        Value * ptr = nullptr;
        if (inputBaseAddr) {
            ptr = b.CreateGEP(sizeTy, inputBaseAddr, pos);
        } else {
            ptr = popCountBuffer->getRawItemPointer(b, sz_ZERO, pos);
        }
        return b.CreateAlignedLoad(b.getSizeTy(), ptr, SizeTyABIAlignment);
    };

    BasicBlock * const checkLast =
        b.CreateBasicBlock(prefix + "CheckLast", mKernelCheckOutputSpace);
    BasicBlock * const searchEntry =
        b.CreateBasicBlock(prefix + "SearchEntry", mKernelCheckOutputSpace);
    BasicBlock * const searchLoop =
        b.CreateBasicBlock(prefix + "Search", mKernelCheckOutputSpace);
    BasicBlock * const popCountLoopExit =
        b.CreateBasicBlock(prefix + "LoopExit", mKernelCheckOutputSpace);

    BasicBlock * const popCountEntry = b.GetInsertBlock();

    assert (numOfLinearStrides);
    b.CreateLikelyCondBr(b.CreateICmpNE(numOfLinearStrides, sz_ZERO), checkLast, popCountLoopExit);

    b.SetInsertPoint(checkLast);
    Value * const lastRequired = partialSumAt(numOfLinearStrides);
    Value * const allFit = b.CreateICmpULE(lastRequired, sourceItemCount);
    BasicBlock * const checkLastExit = b.GetInsertBlock();
    //  Not all fit: search (lo, hi) = (0, numOfLinearStrides), where lo fits and hi does not.
    b.CreateLikelyCondBr(allFit, popCountLoopExit, searchEntry);

    b.SetInsertPoint(searchEntry);
    Value * const searchNeeded = b.CreateICmpUGT(numOfLinearStrides, sz_ONE);
    b.CreateCondBr(searchNeeded, searchLoop, popCountLoopExit);

    b.SetInsertPoint(searchLoop);
    PHINode * const loPhi = b.CreatePHI(sizeTy, 2);
    loPhi->addIncoming(sz_ZERO, searchEntry);
    PHINode * const hiPhi = b.CreatePHI(sizeTy, 2);
    hiPhi->addIncoming(numOfLinearStrides, searchEntry);
    Value * const mid = b.CreateAdd(loPhi, b.CreateLShr(b.CreateSub(hiPhi, loPhi), sz_ONE));
    Value * const requiredItems = partialSumAt(mid);
    if (LLVM_UNLIKELY(CheckAssertions())) {
        const Binding & input = getInputBinding(ref);
        Value * const inputName = b.GetString(input.getName());
        b.CreateAssert(b.CreateICmpULE(requiredItems, lastRequired),
                        "%s.%s: partial sum is not non-decreasing at stride %" PRIu64
                        " (%" PRIu64 " > %" PRIu64 " at the last stride) @ getMaximumNumOfPartialSumStrides",
                        mCurrentKernelName, inputName,
                        mid, requiredItems, lastRequired);
    }
    Value * const fits = b.CreateICmpULE(requiredItems, sourceItemCount);
    Value * const nextLo = b.CreateSelect(fits, mid, loPhi);
    Value * const nextHi = b.CreateSelect(fits, hiPhi, mid);
    BasicBlock * const searchLoopExit = b.GetInsertBlock();
    loPhi->addIncoming(nextLo, searchLoopExit);
    hiPhi->addIncoming(nextHi, searchLoopExit);
    b.CreateCondBr(b.CreateICmpUGT(b.CreateSub(nextHi, nextLo), sz_ONE), searchLoop, popCountLoopExit);

    b.SetInsertPoint(popCountLoopExit);
    PHINode * const finalNumOfStrides = b.CreatePHI(sizeTy, 4);
    finalNumOfStrides->addIncoming(sz_ZERO, popCountEntry);
    finalNumOfStrides->addIncoming(numOfLinearStrides, checkLastExit);
    finalNumOfStrides->addIncoming(sz_ZERO, searchEntry);
    finalNumOfStrides->addIncoming(nextLo, searchLoopExit);

    if (LLVM_UNLIKELY(CheckAssertions())) {
        b.CreateAssert(b.CreateICmpULE(finalNumOfStrides, numOfLinearStrides),
                        "%s: partial sum strides (%" PRIu64 ") exceed the linear strides (%" PRIu64 ")",
                        mCurrentKernelName, finalNumOfStrides, numOfLinearStrides);
    }
    return finalNumOfStrides;
}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief splatMultiStepPartialSumValues
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::splatMultiStepPartialSumValues(KernelBuilder & b) {

    // For each PopCount rate, a PopCountKernel is created that generates a sequence of partial sum values.
    // These partial sum streams can be shared amongst multiple kernels whose reference is the same streamset
    // but when the stride length of the consuming kernel(s) differs from from the stride length of the
    // PopCountKernel, a step factor must be applied to read the correct value.

    // Upon termination of a PopCountKernel, we must ensure that every step factor will read the same
    // "final" value but since the PopCountKernel is unaware of the step factor, the pipeline becomes
    // responsible for splat-ing this value to the appropriate slots.

    if (LLVM_LIKELY(out_degree(mKernelId, mPartialSumStepFactorGraph) == 0)) {
        return;
    }

    ConstantInt * const sz_ZERO = b.getSize(0);
    ConstantInt * const sz_ONE = b.getSize(1);

    const auto bw = b.getBitBlockWidth();
    const auto fw = b.getSizeTy()->getIntegerBitWidth();
    assert ((bw % fw) == 0 && bw >= fw);
    const auto stepsPerBlock = bw / fw;

    ConstantInt * const sz_stepsPerBlock = b.getSize(stepsPerBlock);

    for (const auto e : make_iterator_range(out_edges(mKernelId, mPartialSumStepFactorGraph))) {

        const auto streamSet = target(e, mPartialSumStepFactorGraph);
        const auto output = in_edge(streamSet, mBufferGraph);
        const BufferPort & outputPort = mBufferGraph[output];

        const BufferNode & bn = mBufferGraph[streamSet];
        StreamSetBuffer * const buffer = bn.Buffer;
        VectorType * const vecTy = b.fwVectorType(fw);

        const auto spanLength = bn.PartialSumSpanLength;

        // If we produced no items but invoked the popcount kernel, it will have left the sum
        // in the stream[produced] position. This is the only safe position to read as we may
        // have executed a final block with 0 input items.

        // TODO: is this only necessary if its a partition root?
        Value * const initial = mInitiallyProducedItemCount[streamSet];
        Value * const produced = mProducedAtTermination[outputPort.Port];
        Value * const unchanged = b.CreateICmpEQ(produced, initial);
        Value * const index = b.CreateSelect(unchanged, produced, b.CreateSub(produced, sz_ONE));
        Value * const offset = b.CreateURem(index, sz_stepsPerBlock);
        Value * const start = b.CreateSub(index, offset);
        Value * const vecAddr = buffer->getRawItemPointer(b, sz_ZERO, start);

        Value * const baseValue = b.CreateBlockAlignedLoad(vecTy, vecAddr);
        Value * const total = b.CreateExtractElement(baseValue, offset);

        Value * const splat = b.simd_fill(fw, total);
        Value * const mask = b.mvmd_sll(fw, ConstantInt::getAllOnesValue(vecTy), offset);
        // The total replaces the lanes from offset on: they may hold stale data (e.g., of a
        // thread-local buffer reused from a prior segment), which must not be or'ed into it.
        Value * const maskedSplat = b.CreateAnd(splat, mask);
        Value * const mergedValue = b.CreateOr(b.CreateAnd(baseValue, b.CreateNot(mask)), maskedSplat);
        b.CreateBlockAlignedStore(mergedValue, vecAddr);
        for (unsigned k = 1; k <= spanLength; ++k) {
            Value * const ptr = b.CreateGEP(vecTy, vecAddr, b.getSize(k));
            b.CreateBlockAlignedStore(splat, ptr);
        }

        // The partial sums are now valid (the total) from start through the spanLength blocks
        // after its own: at least spanLength * stepsPerBlock items past the produced count, as a
        // consumer may read up to its maximum step factor past any item it has not processed.
        Value * const final = b.CreateAdd(start, b.getSize((spanLength + 1) * stepsPerBlock));

        #if defined(PRINT_DEBUG_MESSAGES) && defined(WRITE_POPCOUNT_VALUES_TO_STDERR)
        debugPrint(b, "  < splatting %" PRIu64 " across %" PRIu64 " -> %" PRIu64 "\n", total, produced, final);
        #endif

        mProducedAtTermination[outputPort.Port] = final;
    }

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief calculateStrideLength
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::calculateStrideLength(KernelBuilder & b, const BufferPort & port, Value * const previouslyTransferred, Value * const strideIndex, StringRef location) {
    const Binding & binding = port.Binding;
    const ProcessingRate & rate = binding.getRate();
    if (LLVM_LIKELY(rate.isFixed() || rate.isBounded())) {
        const auto baseStrideLength = rate.getUpperBound() * mKernel->getStride();
        assert (baseStrideLength.denominator() == 1);
        ConstantInt * baseStrideVal = b.getSize(baseStrideLength.numerator());
        if (strideIndex == nullptr) {
            return baseStrideVal;
        } else {
            return b.CreateMul(strideIndex, baseStrideVal);
        }
    } else if (rate.isGreedy()) {
        assert ("kernel cannot have a greedy output rate" && port.Port.Type != PortType::Output);
        return b.getSize(ceiling(rate.getLowerBound()));
    } else if (rate.isPartialSum()) {
        return getPartialSumItemCount(b, port, previouslyTransferred, strideIndex, location);
    } else if (rate.isRelative()) {
        const auto refPort = getReference(port.Port);
        const auto refInput = getInput(mKernelId, refPort);
        const BufferPort & ref = mBufferGraph[refInput];
        Value * itemCount = b.CreateUDivRational(previouslyTransferred, rate.getRate());
        Value * const baseRate = calculateStrideLength(b, ref, itemCount, strideIndex, location);
        return b.CreateMulRational(baseRate, rate.getRate());
    }
    llvm_unreachable("unexpected rate type");
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief calculateNumOfLinearItems
 ** ------------------------------------------------------------------------------------------------------------- */
Value * PipelineCompiler::calculateNumOfLinearItems(KernelBuilder & b, const BufferPort & port, Value * const linearStrides, StringRef location) {
    assert (linearStrides);
    const Binding & binding = port.Binding;
    const ProcessingRate & rate = binding.getRate();
    if (rate.isFixed() || rate.isBounded()) {
        return b.CreateMulRational(linearStrides, rate.getUpperBound() * mKernel->getStride());
    } else if (rate.isGreedy()) {
        return getAccessibleInputItems(b, port);
    } else if (rate.isPartialSum()) {
        Value * priorItemCount = nullptr;
        if (LLVM_LIKELY(port.Port.Type == PortType::Input)) {
            priorItemCount = mCurrentProcessedItemCountPhi[port.Port];
        } else {
            priorItemCount = mCurrentProducedItemCountPhi[port.Port];
        }
        return getPartialSumItemCount(b, port, priorItemCount, linearStrides, location);
    } else if (rate.isRelative()) {
        const auto refPort = getReference(port.Port);
        const auto refInput = getInput(mKernelId, refPort);
        const BufferPort & ref = mBufferGraph[refInput];
        return calculateNumOfLinearItems(b, ref, linearStrides, location);
    } else if (rate.isUnknown()) {
        // An unknown input reads whatever is accessible; an unknown output (a managed buffer)
        // is guaranteed only its lower bound.
        if (port.Port.Type == PortType::Input) {
            return getAccessibleInputItems(b, port);
        }
        return b.CreateMulRational(linearStrides, rate.getLowerBound() * mKernel->getStride());
    }
    // Not llvm_unreachable: in a release build that lets an unhandled rate fall into the relative
    // case above and look up a reference that does not exist.
    report_fatal_error(StringRef(mKernel->getName()) + "." + binding.getName() + ": unhandled processing rate in calculateNumOfLinearItems");
}

}
