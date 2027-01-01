#include "../pipeline_compiler.hpp"

using namespace IDISA;

namespace kernel {

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief updateZeroExtendedInputVirtualBaseAddresses
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::updateZeroExtendedInputVirtualBaseAddresses(KernelBuilder & b) {
    #ifndef DISABLE_ZERO_EXTEND
    assert (mHasZeroExtendedInput);

    const auto prefix = makeKernelName(mKernelId);
    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const nextNode = entry->getNextNode();
    BasicBlock * const clearZeroExtension =
        b.CreateBasicBlock(prefix + "_selectZeroExtensionBuffer", nextNode);
    BasicBlock * const clearZeroExtensionExit =
        b.CreateBasicBlock(prefix + "_selectZeroExtensionBufferExit", nextNode);

    b.CreateUnlikelyCondBr(mHasZeroExtendedInput, clearZeroExtension, clearZeroExtensionExit);

    b.SetInsertPoint(clearZeroExtension);
    const auto k = LastStreamSet + mCurrentPartitionId + 1U;


    Value * const startOffset = mThreadLocalStartOffset[k]; assert (startOffset);
    Value * const endOffset = mThreadLocalEndOffset[k]; assert (endOffset);
    Value * const start = b.CreateGEP(b.getInt8Ty(), mThreadLocalStreamSetBaseAddress, startOffset);

    b.CreateMemZero(start, b.CreateSub(endOffset, startOffset), b.getBitBlockWidth() / 8);

    const auto numOfInputs = in_degree(mKernelId, mBufferGraph);

    Vec<Value *> zeroExtendedVirtualBaseAddress(numOfInputs, nullptr);
    Vec<Value *> zeroExtendedCapacity(numOfInputs, nullptr);

    for (const auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & rt = mBufferGraph[e];
        assert (rt.Port.Type == PortType::Input);
        Value * const zeroExtended = mIsInputZeroExtended[rt.Port];
        if (zeroExtended) {
            PHINode * processed = nullptr;
            if (mCurrentProcessedDeferredItemCountPhi[rt.Port]) {
                processed = mCurrentProcessedDeferredItemCountPhi[rt.Port];
            } else {
                processed = mCurrentProcessedItemCountPhi[rt.Port];
            }
            const BufferNode & bn = mBufferGraph[source(e, mBufferGraph)];
            const Binding & binding = rt.Binding;
            const StreamSetBuffer * buffer = bn.Buffer;

            Constant * const LOG_2_BLOCK_WIDTH = b.getSize(floor_log2(b.getBitBlockWidth()));
            Constant * const ZERO = b.getSize(0);
            Value * const blockIndex = b.CreateLShr(processed, LOG_2_BLOCK_WIDTH);

            // allocateLocalZeroExtensionSpace guarantees this will be large enough to satisfy the kernel
            ExternalBuffer tmp(0, b, binding.getType(), buffer->getAddressSpace());
            Value * zeroExtension = start;
            Value * addr = tmp.getStreamBlockPtr(b, zeroExtension, ZERO, b.CreateNeg(blockIndex));
            assert (addr->getType() == mInputVirtualBaseAddressPhi[rt.Port]->getType());

            addr = b.CreateSelect(zeroExtended, addr, mInputVirtualBaseAddressPhi[rt.Port], "zeroExtendAddr");
            zeroExtendedVirtualBaseAddress[rt.Port.Number] = addr;

            if (LLVM_UNLIKELY(mCheckStreamSets)) {
                // The limit for the checks of memory accesses is that of the buffer selected.
                const auto & DL = b.getModule()->getDataLayout();
                const auto ts = b.getTypeSize(DL, buffer->getType(b));
                const Rational itemsPerByte{b.getBitBlockWidth(), ts};
                Value * const items = b.CreateMulRational(b.CreateSub(endOffset, startOffset), itemsPerByte);
                Value * const capacity = b.CreateAdd(b.CreateShl(blockIndex, LOG_2_BLOCK_WIDTH), items);
                zeroExtendedCapacity[rt.Port.Number] =
                    b.CreateSelect(zeroExtended, capacity, mInputBufferCapacityPhi[rt.Port], "zeroExtendCapacity");
            }
        }
    }
    b.CreateBr(clearZeroExtensionExit);

    b.SetInsertPoint(clearZeroExtensionExit);
    for (const auto e : make_iterator_range(in_edges(mKernelId, mBufferGraph))) {
        const BufferPort & rt = mBufferGraph[e];
        assert (rt.Port.Type == PortType::Input);
        if (mIsInputZeroExtended[rt.Port]) {
            const auto i = rt.Port.Number;
            PHINode * const phi = b.CreatePHI(mInputVirtualBaseAddressPhi[rt.Port]->getType(), 2);
            phi->addIncoming(mInputVirtualBaseAddressPhi[rt.Port], entry);
            phi->addIncoming(zeroExtendedVirtualBaseAddress[i], clearZeroExtension);
            mInputVirtualBaseAddressPhi[rt.Port] = phi;
            if (LLVM_UNLIKELY(mCheckStreamSets)) {
                PHINode * const capacityPhi = b.CreatePHI(b.getSizeTy(), 2);
                capacityPhi->addIncoming(mInputBufferCapacityPhi[rt.Port], entry);
                capacityPhi->addIncoming(zeroExtendedCapacity[i], clearZeroExtension);
                mInputBufferCapacityPhi[rt.Port] = capacityPhi;
            }
        }
    }
    #endif
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief addZeroInputStructProperties
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::addZeroInputStructProperties(KernelBuilder & b) const {
    const auto m = num_vertices(mZeroInputGraph);
    if (m > LastKernel) {
        FixedArray<Type *, 2> fields;
        fields[0] = b.getInt8PtrTy();
        fields[1] = b.getSizeTy();
        StructType * const truncTy = StructType::get(b.getContext(), fields);
        const auto n = m - LastKernel;
        ArrayType * const arTy = ArrayType::get(truncTy, n);
        #ifndef NDEBUG

        #endif
        mTarget->addThreadLocalScalar(arTy, ZERO_INPUT_BUFFER_STRUCT, getCacheLineGroupId(PipelineOutput));
    }

}


/** ------------------------------------------------------------------------------------------------------------- *
 * @brief zeroInputAfterFinalItemCount
 *
 * Gives the kernel a copy of an input, with 0s after its last item.  Before the final stride, only a zero-extended
 * input that runs out within the strides of this invocation needs one: after the last item, a buffer that the
 * pipeline writes is cleared, but that of the caller, or of a truncated stream set, holds other data.
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::zeroInputAfterFinalItemCount(KernelBuilder & b,
                                                    const Vec<Value *> & accessibleItems,
                                                    Vec<Value *> & inputBufferCapacity,
                                                    Vec<Value *> & inputBaseAddresses,
                                                    const bool isFinalStride) {

    #ifndef DISABLE_INPUT_ZEROING
    const auto n = out_degree(mKernelId - FirstKernel, mZeroInputGraph);
    if (n == 0) {
        return;
    }
    assert (num_vertices(mZeroInputGraph) > LastKernel);

    IntegerType * const sizeTy = b.getSizeTy();

    Constant * const sz_ZERO = b.getSize(0);
    Constant * const sz_ONE = b.getSize(1);

    ZeroInputGraph::out_edge_iterator ei_begin, ei_end;
    std::tie(ei_begin, ei_end) = out_edges(mKernelId - FirstKernel, mZeroInputGraph);

    Value * base;
    Type * traceArTy;

    std::tie(base, traceArTy) = b.getScalarFieldPtr(ZERO_INPUT_BUFFER_STRUCT);

    FixedArray<Value *, 2> indices;

    ConstantInt * i32_ZERO = b.getInt32(0);
    ConstantInt * i32_ONE = b.getInt32(1);

    indices[0] = i32_ZERO;

    const auto blockWidth = b.getBitBlockWidth();

    for (auto p : make_iterator_range(out_edges(mKernelId - FirstKernel, mZeroInputGraph))) {
        const auto portNum = mZeroInputGraph[p];

        const auto e = getInput(mKernelId, StreamSetPort{PortType::Input, portNum});

        const BufferPort & port = mBufferGraph[e];

        const auto streamSet = source(e, mBufferGraph);

        const BufferNode & bn = mBufferGraph[streamSet];
        const StreamSetBuffer * const buffer = bn.Buffer;

        const auto inputPort = port.Port;
        assert (inputPort.Type == PortType::Input);
        const Binding & input = port.Binding;
        const auto unaligned = input.hasAttribute(AttrId::AllowsUnalignedAccess);

        const auto zeroExtended = mIsInputZeroExtended[inputPort];
        if (!isFinalStride && (zeroExtended == nullptr || !(bn.isUnowned() || bn.isTruncated()))) {
            continue;
        }

        const auto z = target(p, mZeroInputGraph);
        assert (z >= LastKernel);
        assert (z < LastKernel + traceArTy->getArrayNumElements());

        indices[1] = b.getInt32(z - LastKernel);

        StructType * const truncTy = cast<StructType>(traceArTy->getArrayElementType());

        const auto prefix = makeBufferName(mKernelId, inputPort);

        const auto itemWidth = buffer->getFieldWidth();
        Constant * const ITEM_WIDTH = b.getSize(itemWidth);

        PointerType * const bufferType = buffer->getPointerType(b);

        BasicBlock * const maskedInput = b.CreateBasicBlock(prefix + "_maskInput", mKernelCheckOutputSpace);
        BasicBlock * const selectedInput = b.CreateBasicBlock(prefix + "_selectInput", mKernelCheckOutputSpace);

        BasicBlock * const entryBlock = b.GetInsertBlock();

        Value * const availableItems = mLocallyAvailableItems[streamSet];
        const auto alwaysTruncate = bn.isUnowned() || bn.isTruncated() || bn.isConstant();

        if (LLVM_UNLIKELY(alwaysTruncate && !zeroExtended)) {
            b.CreateBr(maskedInput);
        } else {

            Value * cond = nullptr;

            if (!isFinalStride) {
                Value * const selectedItems = b.CreateAdd(mCurrentProcessedItemCountPhi[inputPort], accessibleItems[inputPort.Number]);
                cond = b.CreateICmpUGT(selectedItems, availableItems);
            } else if (LLVM_LIKELY(!alwaysTruncate)) {
                Value * const selectedItems = b.CreateAdd(mCurrentProcessedItemCountPhi[inputPort], accessibleItems[inputPort.Number]);
                const auto output = in_edge(streamSet, mBufferGraph);
                const BufferPort & out = mBufferGraph[output];
                if (port.RequiredOverflowSpace == 0 && out.RequiredOverflowSpace == 0) {
                    cond = b.CreateICmpNE(selectedItems, availableItems);
                } else {
                    Value * unprocessedItems = selectedItems;
                    if (port.RequiredOverflowSpace) {
                        unprocessedItems = b.CreateAdd(selectedItems, b.getSize(port.RequiredOverflowSpace));
                    }
                    Value * const tooMany = b.CreateICmpULT(unprocessedItems, availableItems);
                    Value * totalItems = availableItems;
                    if (out.RequiredOverflowSpace) {
                        totalItems = b.CreateAdd(totalItems, b.getSize(out.RequiredOverflowSpace));
                    }
                    Value * const tooFew = b.CreateICmpUGT(selectedItems, totalItems);
                    cond = b.CreateOr(tooMany, tooFew);
                }
            }

            if (zeroExtended) {
                Value * const nze = b.CreateNot(zeroExtended);
                if (cond) {
                    cond = b.CreateAnd(cond, nze);
                } else {
                    cond = nze;
                }
            }

            b.CreateUnlikelyCondBr(cond, maskedInput, selectedInput);
        }

        b.SetInsertPoint(maskedInput);

        // if this is a deferred fixed rate stream, we cannot be sure how many
        // blocks will have to be provided to the kernel in order to mask out
        // the truncated input stream.


        // Generate a name to describe this masking function.
        SmallVector<char, 32> tmp;
        raw_svector_ostream name(tmp);

        name << "__maskInput" << itemWidth;

        if (unaligned) {
            name << "U";
        }

        Module * const m = b.getModule();

        PointerType * const int8PtrTy = b.getInt8PtrTy();

        Function * maskInput = m->getFunction(name.str());

        if (maskInput == nullptr) {

            const auto log2BlockWidth = floor_log2(blockWidth);
            Constant * const BLOCK_MASK = b.getSize(blockWidth - 1);
            Constant * const LOG_2_BLOCK_WIDTH = b.getSize(log2BlockWidth);

            Type * retTy = nullptr;
            if (LLVM_UNLIKELY(mCheckStreamSets)) {
                FixedArray<Type *, 2> fields;
                fields[0] = int8PtrTy;
                fields[1] = sizeTy;
                retTy = StructType::get(b.getContext(), fields);
            } else {
                retTy = int8PtrTy;
            }

            const auto ip = b.saveIP();

            FixedArray<Type *, 7> params;
            params[0] = int8PtrTy; // input buffer
            params[1] = sizeTy; // items per stride
            params[2] = sizeTy; // start
            params[3] = sizeTy; // end
            params[4] = sizeTy; // overflow
            params[5] = sizeTy; // numOfStreams
            params[6] = PointerType::getUnqual(b.getContext()); // masked buffer storage ptr

            LLVMContext & C = m->getContext();

            FunctionType * const funcTy = FunctionType::get(retTy, params, false);
            maskInput = Function::Create(funcTy, Function::InternalLinkage, name.str(), m);
            if (LLVM_UNLIKELY(CheckAssertions())) {
                maskInput->setUWTableKind(UWTableKind::Default);
            }

            BasicBlock * const entry = BasicBlock::Create(C, "entry", maskInput);
            BasicBlock * const allocateNewBuffer = BasicBlock::Create(C, "allocateNewBuffer", maskInput);
            BasicBlock * const allocateNewBufferExit = BasicBlock::Create(C, "allocateNewBufferExit", maskInput);
            BasicBlock * const hasDataToCopy = BasicBlock::Create(C, "hasDataToCopy", maskInput);
            BasicBlock * const maskedInputLoop = BasicBlock::Create(C, "maskInputLoop", maskInput);
            BasicBlock * const maskedInputExit = BasicBlock::Create(C, "maskInputExit", maskInput);

            b.SetInsertPoint(entry);

            auto arg = maskInput->arg_begin();
            auto nextArg = [&]() {
                assert (arg != maskInput->arg_end());
                Value * const v = &*arg;
                std::advance(arg, 1);
                return v;
            };

            auto & DL = m->getDataLayout();
            Type * const intPtrTy = DL.getIntPtrType(int8PtrTy);

            Value * const inputBuffer = nextArg();
            inputBuffer->setName("inputBuffer");
            Value * const itemsPerSegment = nextArg();
            itemsPerSegment->setName("itemsPerSegment");
            Value * const start = nextArg();
            start->setName("start");
            Value * const end = nextArg();
            end->setName("end");
            Value * const overflow = nextArg();
            overflow->setName("overflow");
            Value * const numOfStreams = nextArg();
            numOfStreams->setName("numOfStreams");
            Value * const bufferStorage = nextArg();
            bufferStorage->setName("bufferStorage");
            assert (arg == maskInput->arg_end());

            Type * const singleElementStreamSetTy = ArrayType::get(FixedVectorType::get(IntegerType::get(C, itemWidth), 0U), 1U);
            ExternalBuffer tmp(0, b, singleElementStreamSetTy, 0);

            Value * const inputAddress = inputBuffer;

            Value * const initial = b.CreateMul(b.CreateLShr(start, LOG_2_BLOCK_WIDTH), numOfStreams);
            Value * const initialPtr = tmp.getStreamBlockPtr(b, inputAddress, sz_ZERO, initial);
            Value * const initialPtrInt = b.CreatePtrToInt(initialPtr, intPtrTy);
            Value * const adjEnd = b.CreateUMax(b.CreateRoundUp(b.CreateAdd(end, overflow), itemsPerSegment), itemsPerSegment);
            Value * const last = b.CreateMul(b.CreateCeilUDivRational(adjEnd, blockWidth), numOfStreams);

            Value * const lastPtr = tmp.getStreamBlockPtr(b, inputAddress, sz_ZERO, last);
            Value * const lastPtrInt = b.CreatePtrToInt(lastPtr, intPtrTy);
            Value * const mallocBytes = b.CreateSub(lastPtrInt, initialPtrInt);

            const auto blockSize = b.getBitBlockWidth() / 8U;
            const auto alignment = unaligned ? 1U : blockSize;

            FixedArray<Value *, 2> offset;
            offset[0] = i32_ZERO;
            offset[1] = i32_ZERO;
            Value * const mallocedPtr = b.CreateGEP(truncTy, bufferStorage, offset);
            Value * const existingBuffer = b.CreateAlignedLoad(int8PtrTy, mallocedPtr, PtrTyABIAlignment);
            offset[1] = i32_ONE;
            Value * const mallocedSizePtr = b.CreateGEP(truncTy, bufferStorage, offset);

            Value * const existingSize = b.CreateAlignedLoad(sizeTy, mallocedSizePtr, SizeTyABIAlignment);
            Value * const needsRealloc = b.CreateICmpUGT(mallocBytes, existingSize);
            b.CreateCondBr(needsRealloc, allocateNewBuffer, allocateNewBufferExit);

            b.SetInsertPoint(allocateNewBuffer);
            Value * const allocedBytes = b.CreateRoundUpRational(mallocBytes, CBuilder::PageSize);
            b.CreateFree(existingBuffer);
            Value * const newBuffer = b.CreateAlignedMalloc(allocedBytes, blockSize);
            b.CreateAlignedStore(newBuffer, mallocedPtr, PtrTyABIAlignment);
            b.CreateAlignedStore(allocedBytes, mallocedSizePtr, SizeTyABIAlignment);
            b.CreateBr(allocateNewBufferExit);

            b.SetInsertPoint(allocateNewBufferExit);
            PHINode * const maskedBuffer = b.CreatePHI(int8PtrTy, 2);
            maskedBuffer->addIncoming(existingBuffer, entry);
            maskedBuffer->addIncoming(newBuffer, allocateNewBuffer);
            PHINode * const maskedBufferSize = b.CreatePHI(sizeTy, 2);
            maskedBufferSize->addIncoming(existingSize, entry);
            maskedBufferSize->addIncoming(allocedBytes, allocateNewBuffer);

            Value * const maskedAddress = tmp.getStreamBlockPtr(b, maskedBuffer, sz_ZERO, b.CreateNeg(initial));
            b.CreateCondBr(b.CreateIsNull(mallocBytes), maskedInputExit, hasDataToCopy);

            b.SetInsertPoint(hasDataToCopy);

            Value * const total = b.CreateLShr(end, LOG_2_BLOCK_WIDTH);
            Value * const fullCopyEnd = b.CreateMul(total, numOfStreams);
            Value * const fullCopyEndPtr = tmp.getStreamBlockPtr(b, inputAddress, sz_ZERO, fullCopyEnd);
            Value * const fullCopyEndPtrInt = b.CreatePtrToInt(fullCopyEndPtr, intPtrTy);
            Value * const fullBytesToCopy = b.CreateSub(fullCopyEndPtrInt, initialPtrInt);
            b.CreateMemCpy(maskedBuffer, initialPtr, fullBytesToCopy, alignment);
            Value * const remainingBytes = b.CreateSub(mallocBytes, fullBytesToCopy);
            b.CreateMemZero(b.CreateGEP(b.getInt8Ty(), maskedBuffer, fullBytesToCopy), remainingBytes, blockSize);

            Value * packIndex = nullptr;
            Value * maskOffset = b.CreateAnd(end, BLOCK_MASK);
            Value * initialMaskOffset = maskOffset;
            if (itemWidth > 1) {
                Value * const position = b.CreateMul(maskOffset, ITEM_WIDTH);
                packIndex = b.CreateLShr(position, LOG_2_BLOCK_WIDTH);
                maskOffset = b.CreateAnd(position, BLOCK_MASK);
            }

            Value * const mask = b.CreateNot(b.bitblock_mask_from(maskOffset));
            BasicBlock * const loopEntryBlock = b.GetInsertBlock();
            b.CreateCondBr(b.CreateICmpNE(initialMaskOffset, sz_ZERO), maskedInputLoop, maskedInputExit);

            b.SetInsertPoint(maskedInputLoop);
            PHINode * const streamIndex = b.CreatePHI(sizeTy, 2);
            streamIndex->addIncoming(sz_ZERO, loopEntryBlock);

            Value * inputPtr = nullptr;
            Value * outputPtr = nullptr;

            if (itemWidth == 1) {
                inputPtr = tmp.getStreamBlockPtr(b, inputAddress, streamIndex, fullCopyEnd);
                outputPtr = tmp.getStreamBlockPtr(b, maskedAddress, streamIndex, fullCopyEnd);
            } else {

                BasicBlock * const packCopyLoop = BasicBlock::Create(C, "packCopyLoop", maskInput, maskedInputExit);
                BasicBlock * const packCopyExit = BasicBlock::Create(C, "packCopyExit", maskInput, maskedInputExit);

                b.CreateCondBr(b.CreateICmpEQ(packIndex, sz_ZERO), packCopyExit, packCopyLoop);

                b.SetInsertPoint(packCopyLoop);
                PHINode * const packIndexPhi = b.CreatePHI(sizeTy, 2);
                packIndexPhi->addIncoming(sz_ZERO, maskedInputLoop);

                Value * const packCopyInputPtr = tmp.getStreamPackPtr(b, inputAddress, streamIndex, fullCopyEnd, packIndexPhi);
                Value * const packCopyOutputPtr = tmp.getStreamPackPtr(b, maskedAddress, streamIndex, fullCopyEnd, packIndexPhi);
                Value * const val = b.CreateAlignedLoad(b.getBitBlockType(), packCopyInputPtr, alignment);
                b.CreateAlignedStore(val, packCopyOutputPtr, alignment);

                Value * const nextPackIndex = b.CreateAdd(packIndexPhi, sz_ONE);
                packIndexPhi->addIncoming(nextPackIndex, packCopyLoop);
                b.CreateCondBr(b.CreateICmpEQ(nextPackIndex, packIndex), packCopyExit, packCopyLoop);

                b.SetInsertPoint(packCopyExit);
                inputPtr = tmp.getStreamPackPtr(b, inputAddress, streamIndex, fullCopyEnd, packIndex);
                outputPtr = tmp.getStreamPackPtr(b, maskedAddress, streamIndex, fullCopyEnd, packIndex);
            }
            assert (inputPtr->getType() == outputPtr->getType());
            Value * const val = b.CreateAlignedLoad(b.getBitBlockType(), inputPtr, alignment);
            Value * const maskedVal = b.CreateAnd(val, mask);
            b.CreateAlignedStore(maskedVal, outputPtr, alignment);

            Value * const nextIndex = b.CreateAdd(streamIndex, sz_ONE);
            Value * const notDone = b.CreateICmpNE(nextIndex, numOfStreams);
            streamIndex->addIncoming(nextIndex, b.GetInsertBlock());

            b.CreateCondBr(notDone, maskedInputLoop, maskedInputExit);

            b.SetInsertPoint(maskedInputExit);
            Value * const retAddress = maskedAddress;

            if (LLVM_UNLIKELY(mCheckStreamSets)) {
                FixedArray<Value *, 2> fields;
                fields[0] = retAddress;
                fields[1] = mallocBytes;
                b.CreateAggregateRet(fields);
            } else {
                b.CreateRet(retAddress);
            }
            b.restoreIP(ip);
        }

        FixedArray<Value *, 7> args;

        args[0] = inputBaseAddresses[inputPort.Number];

        const auto ic = port.Maximum * StrideStepLength[mKernelId];
        assert (ic.denominator() == 1);
        // A Greedy input has no maximum (0): its kernel reads the items accessible to it, which
        // the copy covers (to end), so the least segment is a block. (A Greedy input of a managed
        // buffer is masked: a nested pipeline's UnknownRate, ManagedBuffer output read by another.)
        assert (ic.numerator() > 0 || port.getRate().isGreedy());
        const auto minimumSize = round_up_to<size_t>(std::max<size_t>(ic.numerator(), 1), blockWidth);
        ConstantInt * const itemsPerSegment = b.getSize(minimumSize);

        args[1] = itemsPerSegment;
        Value * processedItems = nullptr;
        if (port.isDeferred()) {
            processedItems = mCurrentProcessedDeferredItemCountPhi[inputPort];
        } else {
            processedItems = mCurrentProcessedItemCountPhi[inputPort];
        }
        // A LookBehind input reads items before the processed position: copy from the
        // block holding the first of them, so that they are in the masked buffer too.
        Value * copyStart = processedItems;
        if (LLVM_UNLIKELY(port.LookBehind > 0)) {
            copyStart = b.CreateUnsignedSaturatingSub(processedItems, b.getSize(port.LookBehind));
        }
        args[2] = copyStart;
        Value * maxItems = b.CreateAdd(mCurrentProcessedItemCountPhi[inputPort], accessibleItems[inputPort.Number]);
        if (!isFinalStride) {
            maxItems = b.CreateUMin(maxItems, availableItems);
        }
        args[3] = maxItems;
        assert (port.RequiredOverflowSpace >= 0);
        args[4] = b.getSize(std::max<size_t>(port.RequiredOverflowSpace, minimumSize));
        args[5] = buffer->getStreamSetCount(b);
        args[6] = b.CreateGEP(traceArTy, base, indices);

        #ifdef PRINT_DEBUG_MESSAGES
        debugPrint(b, prefix + " truncating input to [%" PRIu64 ",%" PRIu64 ")", processedItems, maxItems);
        #endif

        Value * const maskVal = b.CreateCall(maskInput->getFunctionType(), maskInput, args);



        Value * maskedAddress = maskVal;
        Value * maskedCapacity = nullptr;
        if (LLVM_UNLIKELY(mCheckStreamSets)) {
            maskedAddress = b.CreateExtractValue(maskVal, {0});
            Value * const maskedBytes = b.CreateExtractValue(maskVal, {1});
            const auto & DL = m->getDataLayout();
            const auto ts = b.getTypeSize(DL, buffer->getType(b));
            maskedCapacity = b.CreateMulRational(maskedBytes, Rational{b.getBitBlockWidth(), ts});
            maskedCapacity = b.CreateAdd(copyStart, maskedCapacity);
        }
        assert (maskedAddress->getType()->isPointerTy());

        BasicBlock * const maskedInputLoopExit = b.GetInsertBlock();
        b.CreateBr(selectedInput);

        b.SetInsertPoint(selectedInput);
        if (LLVM_UNLIKELY(mCheckStreamSets)) {
            PHINode * const inputBufferCapacityPhi = b.CreatePHI(sizeTy, 2, "truncatedBufferCapacityPhi");
            if (!alwaysTruncate || zeroExtended) {
                inputBufferCapacityPhi->addIncoming(inputBufferCapacity[inputPort.Number], entryBlock);
            }
            inputBufferCapacityPhi->addIncoming(maskedCapacity, maskedInputLoopExit);
            inputBufferCapacity[inputPort.Number] = inputBufferCapacityPhi;
        }

        PHINode * const baseAddrPhi = b.CreatePHI(bufferType, 2);
        if (!alwaysTruncate || zeroExtended) {
            baseAddrPhi->addIncoming(inputBaseAddresses[inputPort.Number], entryBlock);
        }
        baseAddrPhi->addIncoming(maskedAddress, maskedInputLoopExit);

        inputBaseAddresses[inputPort.Number] = baseAddrPhi;
    }
    #endif
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief freeZeroedInputBuffers
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::freeZeroedInputBuffers(KernelBuilder & b) {

    const auto n = num_vertices(mZeroInputGraph) - ((LastKernel - FirstKernel) + 1);
    if (n > 0) {
        Value * base;
        Type * traceArTy;
        std::tie(base, traceArTy) = b.getScalarFieldPtr(ZERO_INPUT_BUFFER_STRUCT);
        ConstantInt * const i32_ZERO = b.getInt32(0);
        FixedArray<Value *, 3> offset;
        offset[0] = i32_ZERO;
        offset[2] = i32_ZERO;
        // free any truncated input buffers
        for (size_t i = 0; i < n; ++i) {
            offset[1] = b.getInt32(i);
            Value * ptr = b.CreateAlignedLoad(b.getInt8PtrTy(), b.CreateGEP(traceArTy, base, offset), PtrTyABIAlignment);
            b.CreateFree(ptr);
        }
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief clearUnwrittenOutputData
 ** ------------------------------------------------------------------------------------------------------------- */
void PipelineCompiler::clearUnwrittenOutputData(KernelBuilder & b) {
    #ifndef DISABLE_OUTPUT_ZEROING
    const auto blockWidth = b.getBitBlockWidth();
    const auto log2BlockWidth = floor_log2(blockWidth);
    Constant * const LOG_2_BLOCK_WIDTH = b.getSize(log2BlockWidth);
    Constant * const sz_ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    Constant * const BLOCK_MASK = b.getSize(blockWidth - 1);

    for (const auto e : make_iterator_range(out_edges(mKernelId, mBufferGraph))) {
        const auto streamSet = target(e, mBufferGraph);
        const BufferNode & bn = mBufferGraph[streamSet];
        if (bn.mustClearUnwrittenData()) {
            const StreamSetBuffer * const buffer = bn.Buffer;

            Value * const numOfStreams = buffer->getStreamSetCount(b);

            const BufferPort & rt = mBufferGraph[e];
            assert (rt.Port.Type == PortType::Output);
            const auto port = rt.Port;

            const auto itemWidth = buffer->getFieldWidth();

            const auto prefix = makeBufferName(mKernelId, port);

            Value * produced = nullptr;
            if (LLVM_UNLIKELY(bn.OutputItemCountId != streamSet)) {
                produced = mLocallyAvailableItems[bn.OutputItemCountId];
            } else {
                produced = mProducedAtTermination[port];
            }

            if (bn.isNonThreadLocal()) {
                Constant * const align = b.getSize(bn.UnwrittenAlignment * blockWidth);
                Value * additional = b.CreateSub(align, b.CreateURem(produced, align));
                Constant * overflow = b.getSize(rt.RequiredOverflowSpace);
                if (rt.RequiredOverflowSpace > 0) {
                    additional = b.CreateAdd(additional, overflow);
                }
                Value * c = mKernelConsumedItemCount[port]; assert (c);
                if (bn.hasNonFixedRateConsumer() || !rt.isFixed()) {
                    c = b.CreateRoundDownRational(c, blockWidth);
                }
                Value * writable = buffer->getLinearlyWritableItems(b, produced, c, overflow);
                ensureSufficientOutputSpace(b, rt, streamSet, produced, additional, writable, false);
            }

            Value * const blockIndex = b.CreateLShr(produced, LOG_2_BLOCK_WIDTH);
            Constant * const ITEM_WIDTH = b.getSize(itemWidth);
            Value * packIndex = nullptr;
            Value * const blockOffset = b.CreateAnd(produced, BLOCK_MASK);
            Value * maskOffset = blockOffset;
            if (itemWidth > 1) {
                Value * const position = b.CreateMul(maskOffset, ITEM_WIDTH);
                packIndex = b.CreateLShr(position, LOG_2_BLOCK_WIDTH);
                maskOffset = b.CreateAnd(position, BLOCK_MASK);
            }
            Value * const mask = b.CreateNot(b.bitblock_mask_from(maskOffset));

            Value * const baseAddress = buffer->getBaseAddress(b);

            auto & DL = b.getModule()->getDataLayout();

            Type * const intPtrTy = DL.getIntPtrType(baseAddress->getType());


            BasicBlock * const maskLoop = b.CreateBasicBlock(prefix + "_zeroUnwrittenLoop", mKernelLoopExit);
            BasicBlock * const maskExit = b.CreateBasicBlock(prefix + "_zeroUnwrittenExit", mKernelLoopExit);

            // When the block is partially written, the pack at packIndex is masked (and cleared entirely
            // if the produced item count is pack-aligned) and the remaining packs of the block are cleared.
            Value * const isPartialBlock = b.CreateICmpNE(blockOffset, sz_ZERO);
            BasicBlock * const entry = b.GetInsertBlock();
            b.CreateCondBr(isPartialBlock, maskLoop, maskExit);

            b.SetInsertPoint(maskLoop);
            PHINode * const streamIndexPhi = b.CreatePHI(b.getSizeTy(), 2, "streamIndex");
            streamIndexPhi->addIncoming(sz_ZERO, entry);
            Value * inputPtr = nullptr;
            if (itemWidth > 1) {
                inputPtr = buffer->getStreamPackPtr(b, baseAddress, streamIndexPhi, blockIndex, packIndex);
            } else {
                inputPtr = buffer->getStreamBlockPtr(b, baseAddress, streamIndexPhi, blockIndex);
            }

            #if defined(PRINT_DEBUG_MESSAGES) && !defined(PRINT_DEBUG_MESSAGES_NO_ADDRESS_DISPLAY)
            Value * const ptrInt = b.CreatePtrToInt(inputPtr, intPtrTy);
            debugPrint(b, prefix + "_zeroUnwritten_partialPtr = 0x%" PRIx64, ptrInt);
            #endif
            Value * const value = b.CreateBlockAlignedLoad(mask->getType(), inputPtr);
            Value * const maskedValue = b.CreateAnd(value, mask);
            b.CreateBlockAlignedStore(maskedValue, inputPtr);

            if (itemWidth > 1) {
                // Since packs are laid out sequentially in memory, it will hopefully be cheaper to zero them out here
                // because they may be within the same cache line.
                Value * const nextPackIndex = b.CreateAdd(packIndex, ONE);
                Value * const start = buffer->getStreamPackPtr(b, baseAddress, streamIndexPhi, blockIndex, nextPackIndex);
                Value * const startInt = b.CreatePtrToInt(start, intPtrTy);
                Value * const end = buffer->getStreamPackPtr(b, baseAddress, streamIndexPhi, blockIndex, ITEM_WIDTH);
                Value * const endInt = b.CreatePtrToInt(end, intPtrTy);
                Value * const remainingPackBytes = b.CreateSub(endInt, startInt);
                #ifdef PRINT_DEBUG_MESSAGES
                #ifndef PRINT_DEBUG_MESSAGES_NO_ADDRESS_DISPLAY
                debugPrint(b, prefix + "_zeroUnwritten_clearRange = [0x%" PRIx64 ",0x%" PRIx64 ")", startInt, endInt);
                #endif
                debugPrint(b, prefix + "_zeroUnwritten_remainingBufferBytes = %" PRIu64, remainingPackBytes);
                #endif
                b.CreateMemZero(start, remainingPackBytes, blockWidth / 8);
            }

            const auto isUnary = isa<ConstantInt>(numOfStreams) && cast<ConstantInt>(numOfStreams)->isOne();

            if (isUnary) {
                b.CreateBr(maskExit);
            } else {

                Value * const nextStreamIndex = b.CreateAdd(streamIndexPhi, ONE);
                streamIndexPhi->addIncoming(nextStreamIndex, b.GetInsertBlock());
                Value * const notDone = b.CreateICmpNE(nextStreamIndex, numOfStreams);
                b.CreateCondBr(notDone, maskLoop, maskExit);

            }

            b.SetInsertPoint(maskExit);

            // Zero out any blocks we could potentially touch
            // const auto doUnaryPack = (isUnary && itemWidth > 1);

            if (rt.RequiredOverflowSpace > 0 || bn.UnwrittenAlignment > 1) { // doUnaryPack ||

    //            Value * startPtr = nullptr;
    //            Value * endPtr = nullptr;

                auto getEndOffset = [&](Value * current) {
                    if (bn.UnwrittenAlignment > 1) {
                        current = b.CreateRoundUpRational(current, bn.UnwrittenAlignment);
                    }
                    if (rt.RequiredOverflowSpace) {
                        const auto k = ceiling(Rational{rt.RequiredOverflowSpace, blockWidth});
                        current = b.CreateAdd(current, b.getSize(k));
                    }
                    return current;
                };

    //            if (doUnaryPack) {
    //                Value * const nextPackIndex = b.CreateAdd(packIndex, ONE);
    //                Value * const nextBlockIndex = b.CreateAdd(blockIndex, ONE);
    //                Value * const nextOffset = buffer->modByCapacity(b, nextBlockIndex);
    //                startPtr = buffer->StreamSetBuffer::getStreamPackPtr(b, baseAddress, sz_ZERO, nextOffset, nextPackIndex);
    //                endPtr = buffer->StreamSetBuffer::getStreamPackPtr(b, baseAddress, sz_ZERO, getEndOffset(nextOffset), ITEM_WIDTH);
    //            }  else {
                    // If the produced item count is block-aligned, the block at blockIndex is entirely
                    // unwritten and was not masked above, so it must be cleared as well.  Rounding its
                    // offset up to the alignment would give an empty range when the produced count is
                    // also a multiple of the alignment, yet a consumer's final stride may still read
                    // the whole aligned unit starting there; so round up from the block after it.
                    // The end is rounded up from the item position (the block index), as the space
                    // reserved above is: rounding the offset within the buffer instead would, where
                    // the capacity is not a multiple of the alignment, clear past the reserved space
                    // into the unconsumed items of a circular buffer (through its mirrored pages).
                    Value * const isAlignedBlock = b.CreateZExt(b.CreateNot(isPartialBlock), b.getSizeTy());
                    Value * const nextBlockIndex = b.CreateAdd(blockIndex, b.CreateZExt(isPartialBlock, b.getSizeTy()));
                    Value * const nextOffset = buffer->modByCapacity(b, nextBlockIndex);
                    Value * const startPtr = buffer->StreamSetBuffer::getStreamBlockPtr(b, baseAddress, sz_ZERO, nextOffset);
                    Value * const endBlockIndex = getEndOffset(b.CreateAdd(nextBlockIndex, isAlignedBlock));
                    Value * const endOffset = b.CreateAdd(nextOffset, b.CreateSub(endBlockIndex, nextBlockIndex));
                    Value * const endPtr = buffer->StreamSetBuffer::getStreamBlockPtr(b, baseAddress, sz_ZERO, endOffset);
    //            }

                Value * const startPtrInt = b.CreatePtrToInt(startPtr, intPtrTy);
                Value * const endPtrInt = b.CreatePtrToInt(endPtr, intPtrTy);
                Value * const remainingBytes = b.CreateSub(endPtrInt, startPtrInt);

                #ifdef PRINT_DEBUG_MESSAGES
                #ifndef PRINT_DEBUG_MESSAGES_NO_ADDRESS_DISPLAY
                constexpr auto doUnaryPack = 0;
                debugPrint(b, prefix + "_zeroUnwritten_clearRange%" PRIu8 ",%" PRIu64 " = [0x%" PRIx64 ",0x%" PRIx64 ")",
                           b.getInt8(doUnaryPack),  b.getInt64(rt.RequiredOverflowSpace), startPtrInt, endPtrInt);
                #endif
                debugPrint(b, prefix + "_zeroUnwritten_remainingBufferBytes = %" PRIu64, remainingBytes);
                #endif
                b.CreateMemZero(startPtr, remainingBytes, blockWidth / 8);
            }
        }
    }
    #endif
}

}
