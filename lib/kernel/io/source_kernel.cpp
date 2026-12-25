/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/io/source_kernel.h>

#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamset.h>
#include <llvm/IR/Module.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <boost/interprocess/mapped_region.hpp>
#include <llvm/Support/raw_ostream.h>
#include <unistd.h>
#include <sys/mman.h>

using namespace llvm;

extern "C" uint64_t file_size(const uint32_t fd) {
    struct stat st;
    if (LLVM_UNLIKELY(fstat(fd, &st) != 0)) {
        st.st_size = 0;
    }
    return st.st_size;
}

namespace kernel {

/// MMAP SOURCE KERNEL

void MMapSourceKernel::generatLinkExternalFunctions(KernelBuilder & b) {
    b.LinkFunction("file_size", file_size);
    b.LinkFunction("mmap", mmap);
    b.LinkFunction("madvise", madvise);
    b.LinkFunction("munmap", munmap);
}

void MMapSourceKernel::generateInitializeMethod(KernelBuilder & b, const unsigned codeUnitWidth) {

    BasicBlock * const emptyFile = b.CreateBasicBlock("emptyFile");
    BasicBlock * const nonEmptyFile = b.CreateBasicBlock("NonEmptyFile");
    BasicBlock * const exit = b.CreateBasicBlock("Exit");
    IntegerType * const sizeTy = b.getSizeTy();
    Value * const fd = b.getScalarField("fileDescriptor");
    Function * const fileSizeFn = b.getModule()->getFunction("file_size"); assert (fileSizeFn);
    FunctionType * fTy = fileSizeFn->getFunctionType();
    Value * fileSize = b.CreateZExtOrTrunc(b.CreateCall(fTy, fileSizeFn, fd), sizeTy);
    b.CreateLikelyCondBr(b.CreateIsNotNull(fileSize), nonEmptyFile, emptyFile);

    b.SetInsertPoint(nonEmptyFile);
    Value * const fileBuffer = b.CreateFileSourceMMap(fd, fileSize);
    // (kept for freeBuffer: fileItems doesn't count a partial code unit at the
    // end of the file, which may be on a page of its own)
    Value * const mappedBytes = b.CreateFileSourceMMapSize(fileSize);
    b.setScalarField("mappedBytes", mappedBytes);
    b.setScalarField("buffer", fileBuffer);
    b.setBaseAddress("sourceBuffer", fileBuffer);
    Value * fileItems = fileSize;
    if (LLVM_UNLIKELY(codeUnitWidth > 8)) {
        fileItems = b.CreateUDiv(fileSize, b.getSize(codeUnitWidth / 8));
    }
    b.setScalarField("fileItems", fileItems);
    Value * capacity = fileItems;
    if (LLVM_UNLIKELY(codegen::AssertionIsEnabled(codegen::StreamAsserts))) {
        // (as for MemorySourceKernel: the limit for the checks of memory accesses, with the zeroed page after
        // the file, which the lookahead of a kernel may read)
        capacity = b.CreateUDiv(mappedBytes, b.getSize(codeUnitWidth / 8));
    }
    b.setCapacity("sourceBuffer", capacity);
    b.CreateBr(exit);

    b.SetInsertPoint(emptyFile);
    const auto pageSize = CBuilder::PageSize;
    Value * const emptyMappedBytes = b.CreateFileSourceMMapSize(b.getSize(pageSize));
    Value * const emptyFilePtr = b.CreateAnonymousMMap(emptyMappedBytes);
    b.setScalarField("mappedBytes", emptyMappedBytes);
    b.setScalarField("buffer", emptyFilePtr);
    b.setBaseAddress("sourceBuffer", emptyFilePtr);
    b.setScalarField("fileItems", b.getSize(pageSize * 8 / codeUnitWidth));
    b.setTerminationSignal();
    b.CreateBr(exit);

    b.SetInsertPoint(exit);
}


void MMapSourceKernel::generateDoSegmentMethod(KernelBuilder & b, const unsigned codeUnitWidth) {

    BasicBlock * const dropPages = b.CreateBasicBlock("dropPages");
    BasicBlock * const checkRemaining = b.CreateBasicBlock("checkRemaining");
    BasicBlock * const setTermination = b.CreateBasicBlock("setTermination");
    BasicBlock * const exit = b.CreateBasicBlock("mmapSourceExit");

    Value * const segmentItems = b.getNumOfStrides();
    if (LLVM_UNLIKELY(codegen::AssertionIsEnabled(codegen::KernelAsserts))) {
        b.CreateAssert(b.CreateIsNotNull(segmentItems),
                        "Internal error: %s.numOfStrides cannot be 0", b.GetString("MMapSource"));
    }

    // TODO: could we improve overall performance by trying to "preload" the data by reading it? This would increase
    // the cost of this kernel but might allow the first kernel to read the file data be better balanced with it.

    const auto pageSize = CBuilder::PageSize;
    ConstantInt * const CODE_UNIT_BYTES = b.getSize(codeUnitWidth / 8);

    // The pages before that of the first unconsumed item (in bytes, from the
    // start of the mapping)
    Value * const consumedItems = b.getConsumedItemCount("sourceBuffer");
    Value * const consumedBytes = b.CreateMul(consumedItems, CODE_UNIT_BYTES);
    Value * const consumedPageOffset = b.CreateRoundDownRational(consumedBytes, pageSize);
    Value * const consumedBuffer = b.CreateGEP(b.getInt8Ty(), b.getBaseAddress("sourceBuffer"), consumedPageOffset);
    // "buffer": the first page not yet released
    Value * const readableBuffer = b.getScalarField("buffer");
    Value * const unnecessaryBytes = b.CreateSub(b.CreatePtrToInt(consumedBuffer, b.getSizeTy()),
                                                 b.CreatePtrToInt(readableBuffer, b.getSizeTy()));

    Module * const m = b.getModule();
    Function * MAdviseFunc = m->getFunction("madvise");
    assert (MAdviseFunc);
    FixedArray<Value *, 3> args;

    // avoid calling madvise unless pages were consumed since the last call
    b.CreateUnlikelyCondBr(b.CreateIsNotNull(unnecessaryBytes), dropPages, checkRemaining);
    b.SetInsertPoint(dropPages);
    // instruct the OS that it can safely drop the pages consumed since
    #ifndef __APPLE__
    args[0] = readableBuffer;
    args[1] = unnecessaryBytes;
    args[2] = b.getInt32(MADV_DONTNEED);
    b.CreateCall(MAdviseFunc, args);
    #endif
    b.setScalarField("buffer", consumedBuffer);
    b.CreateBr(checkRemaining);

    // determine whether or not we've exhausted the "safe" region of the file buffer
    b.SetInsertPoint(checkRemaining);
    Value * const producedItems = b.getProducedItemCount("sourceBuffer");
    Value * const nextProducedItems = b.CreateAdd(producedItems, segmentItems);
    Value * const fileItems = b.getScalarField("fileItems");
    Value * const lastPage = b.CreateICmpULE(fileItems, nextProducedItems);
    b.CreateUnlikelyCondBr(lastPage, setTermination, exit);

    // If this is the last page, create a temporary buffer of up to two pages size, copy the unconsumed data
    // and zero any bytes that are not used.
    b.SetInsertPoint(setTermination);
    b.setTerminationSignal();
    b.setProducedItemCount("sourceBuffer", fileItems);
    b.CreateBr(exit);

    b.SetInsertPoint(exit);
    PHINode * producedPhi = b.CreatePHI(b.getSizeTy(), 2);
    producedPhi->addIncoming(nextProducedItems, checkRemaining);
    producedPhi->addIncoming(fileItems, setTermination);
    Value * const producedBytes = b.CreateMul(producedPhi, CODE_UNIT_BYTES);
    Value * const length = b.CreateSub(producedBytes, consumedPageOffset);

    args[0] = consumedBuffer;
    args[1] = length;
    args[2] = b.getInt32(MADV_WILLNEED);
    b.CreateCall(MAdviseFunc, args);

}
void MMapSourceKernel::freeBuffer(KernelBuilder & b) {
    Module * const m = b.getModule();
    Function * MUnmapFunc = m->getFunction("munmap");
    assert (MUnmapFunc);
    FixedArray<Value *, 2> args;
    args[0] = b.getBaseAddress("sourceBuffer");
    args[1] = b.getScalarField("mappedBytes");
    b.CreateCall(MUnmapFunc, args);
}

Value * MMapSourceKernel::generateExpectedOutputSizeMethod(KernelBuilder & b, const unsigned codeUnitWidth) {
    return b.getScalarField("fileItems");
}

void MMapSourceKernel::linkExternalMethods(KernelBuilder & b) {
    MMapSourceKernel::generatLinkExternalFunctions(b);
    Kernel::linkExternalMethods(b);
}

/// READ SOURCE KERNEL

void ReadSourceKernel::generatLinkExternalFunctions(KernelBuilder & b) {
    b.LinkFunction("read", read);
    b.LinkFunction("file_size", file_size);
}

template <typename IntTy>
inline IntTy round_up_to(const IntTy x, const IntTy y) {
    assert(is_power_2(y));
    return (x + y - 1) & -y;
}

void ReadSourceKernel::generateDoSegmentMethod(KernelBuilder & b, const unsigned codeUnitWidth, StringRef readFunction) {

    Value * const segmentItems = b.getNumOfStrides();
    if (LLVM_UNLIKELY(codegen::AssertionIsEnabled(codegen::KernelAsserts))) {
        b.CreateAssert(b.CreateIsNotNull(segmentItems),
                        "Internal error: %s.numOfStrides cannot be 0", b.GetString("ReadSource"));
    }

    BasicBlock * const readData = b.CreateBasicBlock("ReadData");
    BasicBlock * const readIncomplete = b.CreateBasicBlock("readIncomplete");
    BasicBlock * const setTermination = b.CreateBasicBlock("SetTermination");
    BasicBlock * const readExit = b.CreateBasicBlock("ReadExit");

    ConstantInt * const codeUnitBytes = b.getSize(codeUnitWidth / 8);
    IntegerType * const sizeTy = b.getSizeTy();

    // Can we append to our existing buffer without impacting any subsequent kernel?
    b.reserveCapacity("sourceBuffer", segmentItems);
    Value * const segmentBytes = b.CreateMul(segmentItems, codeUnitBytes);
    Value * const fd = b.getScalarField("fileDescriptor");
    Value * const produced = b.getProducedItemCount("sourceBuffer");
    BasicBlock * const entryBlock = b.GetInsertBlock();
    b.CreateBr(readData);

    // Regardless of whether we're simply appending data or had to allocate a new buffer, read a new page
    // of data into the input source buffer. This may involve multiple read calls.
    b.SetInsertPoint(readData);
    PHINode * const bytesToRead = b.CreatePHI(sizeTy, 2);
    bytesToRead->addIncoming(segmentBytes, entryBlock);
    PHINode * const producedSoFar = b.CreatePHI(sizeTy, 2);
    producedSoFar->addIncoming(produced, entryBlock);
    Value * const sourceBuffer = b.getRawOutputPointer("sourceBuffer", producedSoFar);
    Function *  const preadFunc = b.getModule()->getFunction(readFunction);
    FixedArray<Value *, 3> args;
    args[0] = fd;
    args[1] = sourceBuffer;
    args[2] = bytesToRead;

    Value * const bytesRead = b.CreateCall(preadFunc, args);

    // There are 4 possibile results from read:
    // bytesRead == -1: an error occurred
    // bytesRead == 0: EOF, no bytes read
    // 0 < bytesRead < bytesToRead:  some data read (more may be available)
    // bytesRead == bytesToRead, the full amount requested was read.
    b.CreateUnlikelyCondBr(b.CreateICmpNE(bytesToRead, bytesRead), readIncomplete, readExit);

    b.SetInsertPoint(readIncomplete);
    // Keep reading until a the full stride is read, or there is no more data.
    Value * moreToRead = b.CreateSub(bytesToRead, bytesRead);
    Value * readSoFar = b.CreateSub(segmentBytes, moreToRead);
    Value * const itemsRead = b.CreateUDiv(readSoFar, codeUnitBytes);
    Value * const itemsBuffered = b.CreateAdd(produced, itemsRead);
    bytesToRead->addIncoming(moreToRead, readIncomplete);
    producedSoFar->addIncoming(itemsBuffered, readIncomplete);
    b.CreateCondBr(b.CreateICmpSGT(bytesRead, b.getSize(0)), readData, setTermination);

    // ... set the termination signal.
    b.SetInsertPoint(setTermination);
    Value * const itemsPending = b.CreateAdd(produced, segmentItems);
    Value * const bytesToZero = b.CreateMul(b.CreateSub(itemsPending, itemsBuffered), codeUnitBytes);
    b.CreateMemZero(b.getRawOutputPointer("sourceBuffer", itemsBuffered), bytesToZero);
    b.setScalarField("fileItems", itemsBuffered);
    b.setTerminationSignal();
    b.setProducedItemCount("sourceBuffer", itemsBuffered);
    b.CreateBr(readExit);

    b.SetInsertPoint(readExit);
}

Value * ReadSourceKernel::generateExpectedOutputSizeMethod(KernelBuilder & b, const unsigned codeUnitWidth) {
    Value * const fd = b.getScalarField("fileDescriptor");
    Function * const fileSizeFn = b.getModule()->getFunction("file_size"); assert (fileSizeFn);
    FunctionType * fTy = fileSizeFn->getFunctionType();
    return b.CreateZExtOrTrunc(b.CreateCall(fTy, fileSizeFn, fd), b.getSizeTy());
}

void ReadSourceKernel::linkExternalMethods(KernelBuilder & b) {
    ReadSourceKernel::generatLinkExternalFunctions(b);
    Kernel::linkExternalMethods(b);
}

/// Hybrid MMap/Read source kernel

void FDSourceKernel::generateInitializeMethod(KernelBuilder & b) {

    BasicBlock * checkFileSize = b.CreateBasicBlock("checkFileSize");
    BasicBlock * initializeMMap = b.CreateBasicBlock("initializeMMap");
    BasicBlock * initializeRead = b.CreateBasicBlock("initializeRead");
    BasicBlock * initializeDone = b.CreateBasicBlock("initializeDone");

    // The source will use MMapSource or readSoure kernel logic depending on the useMMap
    // parameter, possibly overridden.  The caller sets useMMap only for a file that can
    // be mapped (e.g., toolio::openInput: a regular file, read from its beginning), which
    // may be the standard input redirected from a file.

    Value * const useMMap = b.getScalarField("useMMap");
    Value * const fd = b.getScalarField("fileDescriptor");
    b.CreateCondBr(b.CreateIsNotNull(useMMap), checkFileSize, initializeRead);

    b.SetInsertPoint(checkFileSize);
    // If the fileSize is 0, we may have a virtual file such as /proc/cpuinfo
    Function * const fileSizeFn = b.getModule()->getFunction("file_size");
    assert (fileSizeFn);
    FunctionType * fTy = fileSizeFn->getFunctionType();
    Value * const fileSize = b.CreateCall(fTy, fileSizeFn, fd);
    Value * const emptyFile = b.CreateIsNull(fileSize);
    b.CreateUnlikelyCondBr(emptyFile, initializeRead, initializeMMap);

    b.SetInsertPoint(initializeMMap);
    MMapSourceKernel::generateInitializeMethod(b, mCodeUnitWidth);
    b.CreateBr(initializeDone);

    b.SetInsertPoint(initializeRead);
    // Ensure that readSource logic is used throughout.
    b.setScalarField("useMMap", ConstantInt::getNullValue(useMMap->getType()));
    b.CreateBr(initializeDone);

    b.SetInsertPoint(initializeDone);
}

void FDSourceKernel::generateDoSegmentMethod(KernelBuilder & b) {
    BasicBlock * DoSegmentRead = b.CreateBasicBlock("DoSegmentRead");
    BasicBlock * DoSegmentMMap = b.CreateBasicBlock("DoSegmentMMap");
    BasicBlock * DoSegmentDone = b.CreateBasicBlock("DoSegmentDone");
    Value * const useMMap = b.CreateIsNotNull(b.getScalarField("useMMap"));
    b.CreateCondBr(useMMap, DoSegmentMMap, DoSegmentRead);
    b.SetInsertPoint(DoSegmentMMap);
    MMapSourceKernel::generateDoSegmentMethod(b, mCodeUnitWidth);
    b.CreateBr(DoSegmentDone);
    b.SetInsertPoint(DoSegmentRead);
    ReadSourceKernel::generateDoSegmentMethod(b, mCodeUnitWidth, "toolio_read");
    b.CreateBr(DoSegmentDone);
    b.SetInsertPoint(DoSegmentDone);
}

Value * FDSourceKernel::generateExpectedOutputSizeMethod(KernelBuilder & b) {
    BasicBlock * finalizeRead = b.CreateBasicBlock("finalizeRead");
    BasicBlock * finalizeMMap = b.CreateBasicBlock("finalizeMMap");
    BasicBlock * finalizeDone = b.CreateBasicBlock("finalizeDone");
    Value * const useMMap = b.CreateIsNotNull(b.getScalarField("useMMap"));
    b.CreateCondBr(useMMap, finalizeMMap, finalizeRead);
    b.SetInsertPoint(finalizeMMap);
    Value * mmapVal = MMapSourceKernel::generateExpectedOutputSizeMethod(b, mCodeUnitWidth);
    b.CreateBr(finalizeDone);
    b.SetInsertPoint(finalizeRead);
    Value * readVal = ReadSourceKernel::generateExpectedOutputSizeMethod(b, mCodeUnitWidth);
    b.CreateBr(finalizeDone);
    b.SetInsertPoint(finalizeDone);
    PHINode * const resultPhi = b.CreatePHI(b.getSizeTy(), 2);
    resultPhi->addIncoming(mmapVal, finalizeMMap);
    resultPhi->addIncoming(readVal, finalizeRead);
    return resultPhi;
}

void FDSourceKernel::generateFinalizeMethod(KernelBuilder & b) {
    BasicBlock * finalizeMMap = b.CreateBasicBlock("finalizeMMap");
    BasicBlock * finalizeDone = b.CreateBasicBlock("finalizeDone");
    Value * const useMMap = b.CreateIsNotNull(b.getScalarField("useMMap"));
    b.CreateCondBr(useMMap, finalizeMMap, finalizeDone);
    b.SetInsertPoint(finalizeMMap);
    MMapSourceKernel::freeBuffer(b);
    b.CreateBr(finalizeDone);
    b.SetInsertPoint(finalizeDone);
}

void FDSourceKernel::linkExternalMethods(KernelBuilder & b) {
    MMapSourceKernel::generatLinkExternalFunctions(b);
    ReadSourceKernel::generatLinkExternalFunctions(b);
    b.LinkFunction("toolio_read", toolio_read);
    Kernel::linkExternalMethods(b);
}

/// MEMORY SOURCE KERNEL

void MemorySourceKernel::generateInitializeMethod(KernelBuilder & b) {
    Value * const fileSource = b.getScalarField("fileSource");

    if (LLVM_UNLIKELY(codegen::AssertionIsEnabled(codegen::KernelAsserts))) {
        b.CreateAssert(fileSource, getName() + " fileSource cannot be null");
    }
    Value * const fileItems = b.getScalarField("fileItems");

    // A single-element streamset is addressed as a flat array (see
    // StreamSetBuffer::getRawItemPointer's ElementCount == 1 case): fileItems
    // items of mCodeUnitWidth bits each, packed sequentially. Round up since
    // mCodeUnitWidth may be sub-byte (e.g. 1 for a bit stream), where truncating
    // mCodeUnitWidth/8 to 0 first (as MMapSourceKernel's byte-stream callers can
    // get away with) would silently make fileBytes 0 regardless of fileItems.
    //
    // A multi-element streamset is addressed block-major/stream-minor instead
    // (StreamSetBuffer::getStreamBlockPtr): every full block holds
    // getTypeSize(getType(b)) bytes covering all elements together, so the
    // caller's buffer must be sized (and read) in whole blocks, not flat items.
    Value * fileBytes;
    if (mNumElements == 1) {
        Value * const fileBits = b.CreateMul(fileItems, b.getSize(mCodeUnitWidth));
        fileBytes = b.CreateUDiv(b.CreateAdd(fileBits, b.getSize(7)), b.getSize(8));
    } else {
        const auto blockWidth = b.getBitBlockWidth();
        Value * const numBlocks = b.CreateUDiv(b.CreateAdd(fileItems, b.getSize(blockWidth - 1)), b.getSize(blockWidth));
        StreamSetBuffer * const sourceBuffer = b.getOutputStreamSetBuffer("sourceBuffer");
        Constant * const bytesPerBlock = b.getTypeSize(sourceBuffer->getType(b));
        fileBytes = b.CreateMul(numBlocks, bytesPerBlock);
    }

    // A prior call to this same compiled pipeline (e.g. a --bench-loop rerun, or
    // this kernel simply being invoked more than once) may have already left a
    // buffer allocated below; free it now rather than in generateFinalizeMethod,
    // since a "kept"/exposed output streamset may still be pointing callers at
    // that memory when finalize runs -- freeing it there broke exactly that case
    // (tests/test_emptyprogram's "Kept MemorySource"). Leaving the final call's
    // buffer unfreed is deliberate: we don't know when the caller is done with it.
    BasicBlock * const freePrior = b.CreateBasicBlock("freePriorMemorySourceBuffer");
    BasicBlock * const afterFree = b.CreateBasicBlock("afterFreePriorMemorySourceBuffer");
    Value * const priorBuffer = b.getScalarField("buffer");
    b.CreateUnlikelyCondBr(b.CreateIsNotNull(priorBuffer), freePrior, afterFree);
    b.SetInsertPoint(freePrior);
    b.CreateFree(priorBuffer);
    b.CreateBr(afterFree);
    b.SetInsertPoint(afterFree);

    Value * const capacity = mBlockCapacity ? b.CreateRoundUp(fileItems, b.getSize(b.getBitBlockWidth()))
                                            : fileItems;
    BasicBlock * copyDone = nullptr;
    if (mInPlace) {   // the caller's buffer is already aligned and padded: no copy
        BasicBlock * const inPlace = b.CreateBasicBlock("memorySourceInPlace");
        BasicBlock * const copy = b.CreateBasicBlock("memorySourceCopy");
        copyDone = b.CreateBasicBlock("memorySourceReady");
        b.CreateCondBr(b.CreateIsNotNull(b.getScalarField("inPlace")), inPlace, copy);
        b.SetInsertPoint(inPlace);
        b.setScalarField("buffer", ConstantPointerNull::get(cast<PointerType>(priorBuffer->getType())));
        b.setBaseAddress("sourceBuffer", fileSource);
        b.setCapacity("sourceBuffer", capacity);
        b.CreateBr(copyDone);
        b.SetInsertPoint(copy);
    }

    // fileSource may have arbitrary alignment and no overflow past fileBytes, but
    // like every block-based Parabix kernel this one may read a full block past
    // the logical end of the final (partial) stride. Copy into our own buffer,
    // sized with a full extra page of zeroed overflow, rather than relying on
    // the caller to have provided any. The extra page (beyond rounding fileBytes
    // up to a page) covers the case where fileBytes is itself an exact multiple
    // of the page size.
    const auto pageSize = CBuilder::PageSize;
    Value * const allocBytes = b.CreateAdd(b.CreateRoundUpRational(fileBytes, pageSize), b.getSize(pageSize));
    Value * const ownedBuffer = b.CreateAlignedMalloc(allocBytes, 64);
    b.CreateMemCpy(ownedBuffer, fileSource, fileBytes, 1);
    Value * const paddingStart = b.CreateGEP(b.getInt8Ty(), ownedBuffer, fileBytes);
    b.CreateMemZero(paddingStart, b.CreateSub(allocBytes, fileBytes), 1);
    b.setScalarField("buffer", ownedBuffer);
    b.setBaseAddress("sourceBuffer", ownedBuffer);
    Value * ownedCapacity = capacity;
    if (LLVM_UNLIKELY(codegen::AssertionIsEnabled(codegen::StreamAsserts))) {
        // The checks of memory accesses take the capacity as the limit of the buffer: include the zeroed
        // overflow, which kernels with LookAhead read in their final stride.
        Constant * const blockBytes = b.getTypeSize(b.getOutputStreamSetBuffer("sourceBuffer")->getType(b));
        ownedCapacity = b.CreateMul(b.CreateUDiv(allocBytes, blockBytes), b.getSize(b.getBitBlockWidth()));
    }
    b.setCapacity("sourceBuffer", ownedCapacity);
    if (copyDone) {
        b.CreateBr(copyDone);
        b.SetInsertPoint(copyDone);
    }
}

void MemorySourceKernel::generateDoSegmentMethod(KernelBuilder & b) {

    Value * const numOfStrides = b.getNumOfStrides();

    if (LLVM_UNLIKELY(codegen::AssertionIsEnabled(codegen::KernelAsserts))) {
        b.CreateAssert(b.CreateIsNotNull(numOfStrides),
                        "Internal error: %s.numOfStrides cannot be 0", b.GetString(getName()));
    }

    Value * const segmentItems = b.CreateMul(numOfStrides, b.getSize(getStride()));
    BasicBlock * const createTemporary = b.CreateBasicBlock("createTemporary");
    BasicBlock * const exit = b.CreateBasicBlock("exit");

    Value * const fileItems = b.getScalarField("fileItems");
    Value * const producedItems = b.getProducedItemCount("sourceBuffer");
    Value * const nextProducedItems = b.CreateAdd(producedItems, segmentItems);
    Value * const lastPage = b.CreateICmpULE(fileItems, nextProducedItems);
    b.CreateUnlikelyCondBr(lastPage, createTemporary, exit);

    b.SetInsertPoint(createTemporary);
    b.setTerminationSignal();
    b.setProducedItemCount("sourceBuffer", fileItems);
    b.CreateBr(exit);

    b.SetInsertPoint(exit);
}

Value * MemorySourceKernel::generateExpectedOutputSizeMethod(KernelBuilder & b) {
    return b.getScalarField("fileItems");
}

std::string makeSourceName(StringRef prefix, const unsigned fieldWidth, const unsigned numOfStreams = 1U) {
    std::string tmp;
    tmp.reserve(64);
    llvm::raw_string_ostream out(tmp);
    out << prefix << '@' << fieldWidth;
    if (numOfStreams != 1) {
        out << ':' << numOfStreams;
    }
    out.flush();
    return tmp;
}

MMapSourceKernel::MMapSourceKernel(LLVMTypeSystemInterface & ts, Scalar * const fd, StreamSet * const outputStream)
: SegmentOrientedKernel(ts, makeSourceName("mmap_source", outputStream->getFieldWidth())
// input streams
,{}
// output streams
,{Binding{"sourceBuffer", outputStream, FixedRate(), { ManagedBuffer() }}}
// input scalars
,{Binding{"fileDescriptor", fd}}
// output scalars
,{Binding{ts.getSizeTy(), "fileItems"}}
// internal scalars
,{})
, mCodeUnitWidth(outputStream->getFieldWidth()) {
    PointerType * const codeUnitPtrTy =  PointerType::getUnqual(ts.getContext());
    addInternalScalar(codeUnitPtrTy, "buffer");
    addInternalScalar(ts.getSizeTy(), "mappedBytes");
    addAttribute(MustExplicitlyTerminate());
    addAttribute(SideEffecting());
    setStride(1);
}

ReadSourceKernel::ReadSourceKernel(LLVMTypeSystemInterface & ts, Scalar * const fd, StreamSet * const outputStream)
: SegmentOrientedKernel(ts, makeSourceName("read_source", outputStream->getFieldWidth())
// input streams
,{}
// output streams
,{Binding{"sourceBuffer", outputStream, FixedRate(), { ManagedBuffer() }}}
// input scalars
,{Binding{"fileDescriptor", fd}}
// output scalars
,{Binding{ts.getSizeTy(), "fileItems"}}
// internal scalars
,{})
, mCodeUnitWidth(outputStream->getFieldWidth()) {
    addAttribute(MustExplicitlyTerminate());
    addAttribute(SideEffecting());
    setStride(1);
}



FDSourceKernel::FDSourceKernel(LLVMTypeSystemInterface & ts, Scalar * const useMMap, Scalar * const fd, StreamSet * const outputStream)
: SegmentOrientedKernel(ts, makeSourceName("FD_source", outputStream->getFieldWidth())
// input streams
,{}
// output stream
,{Binding{"sourceBuffer", outputStream, FixedRate(), { ManagedBuffer() }}}
// input scalar
,{Binding{"useMMap", useMMap}
, Binding{"fileDescriptor", fd}}
// output scalar
,{Binding{ts.getSizeTy(), "fileItems"}}
// internal scalars
,{})
, mCodeUnitWidth(outputStream->getFieldWidth()) {
    PointerType * const codeUnitPtrTy =  PointerType::getUnqual(ts.getContext());
    addInternalScalar(codeUnitPtrTy, "buffer");
    addInternalScalar(ts.getSizeTy(), "mappedBytes");
    addAttribute(MustExplicitlyTerminate());
    addAttribute(SideEffecting());
    setStride(1);
}

bool MemorySourceBlockCapacity = false;

MemorySourceKernel::MemorySourceKernel(LLVMTypeSystemInterface & ts, Scalar * fileSource, Scalar * fileItems, StreamSet * const outputStream)
: SegmentOrientedKernel(ts, makeSourceName("memory_source", outputStream->getFieldWidth(), outputStream->getNumElements())
                            + (MemorySourceBlockCapacity ? "+bc" : ""),
// input streams
{},
// output stream
{Binding{"sourceBuffer", outputStream, FixedRate(), { ManagedBuffer() }}},
// input scalar
{Binding{"fileSource", fileSource}, Binding{"fileItems", fileItems}},
{},
// internal scalars
{})
, mCodeUnitWidth(outputStream->getFieldWidth())
, mNumElements(outputStream->getNumElements())
, mBlockCapacity(MemorySourceBlockCapacity)
, mInPlace(false) {
    PointerType * const codeUnitPtrTy = PointerType::getUnqual(ts.getContext());
    addInternalScalar(codeUnitPtrTy, "buffer");
    addAttribute(MustExplicitlyTerminate());
    setStride(1);
}

MemorySourceKernel::MemorySourceKernel(LLVMTypeSystemInterface & ts, Scalar * fileSource, Scalar * fileItems, Scalar * inPlace, StreamSet * const outputStream)
: SegmentOrientedKernel(ts, makeSourceName("memory_source", outputStream->getFieldWidth(), outputStream->getNumElements())
                            + (MemorySourceBlockCapacity ? "+bc" : "") + "+ip",
// input streams
{},
// output stream
{Binding{"sourceBuffer", outputStream, FixedRate(), { ManagedBuffer() }}},
// input scalar
{Binding{"fileSource", fileSource}, Binding{"fileItems", fileItems}, Binding{"inPlace", inPlace}},
{},
// internal scalars
{})
, mCodeUnitWidth(outputStream->getFieldWidth())
, mNumElements(outputStream->getNumElements())
, mBlockCapacity(MemorySourceBlockCapacity)
, mInPlace(true) {
    PointerType * const codeUnitPtrTy = PointerType::getUnqual(ts.getContext());
    addInternalScalar(codeUnitPtrTy, "buffer");
    addAttribute(MustExplicitlyTerminate());
    setStride(1);
}

}
