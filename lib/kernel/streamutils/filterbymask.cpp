/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/run_replace.h>

#include <llvm/IR/Intrinsics.h>
#include <llvm/Support/raw_ostream.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/core/idisa_target.h>
#include <kernel/pipeline/pipeline_builder.h>
#include <kernel/pipeline/driver/driver.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <util/bit_math.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>

using util::floor_log2;

using namespace llvm;
using kernel::BitFilterModes;

enum class FusedFilterMode { None, Stride, Block };
static cl::opt<FusedFilterMode> FilterByMaskFusedOption("filter-by-mask-fused", cl::Hidden, cl::init(FusedFilterMode::Block),
    cl::desc("FilterByMask of bit streams by one kernel or by FieldCompressKernel and StreamCompressKernel (default: block)"),
    cl::values(clEnumValN(FusedFilterMode::None, "none", "FieldCompressKernel and StreamCompressKernel"),
               clEnumValN(FusedFilterMode::Stride, "stride", "one kernel; every block of a stride not copied is extracted"),
               clEnumValN(FusedFilterMode::Block, "block", "one kernel; a block is extracted only where its mask deletes")),
    cl::cat(codegen::StreamKernelOptions));

using ShiftCopyMode = BitFilterModes::ShiftCopy;
static cl::opt<ShiftCopyMode> FilterShiftCopyOption("filter-shift-copy", cl::Hidden, cl::init(ShiftCopyMode::None),
    cl::desc("FilterByMask of bit streams: copying of all-ones parts of the mask by a shift where the output is not aligned (default: none)"),
    cl::values(clEnumValN(ShiftCopyMode::None, "none", "filtered as other strides"),
               clEnumValN(ShiftCopyMode::Stride, "stride", "strides of all ones"),
               clEnumValN(ShiftCopyMode::Block, "block", "strides of all ones, and blocks of all ones in other strides")),
    cl::cat(codegen::StreamKernelOptions));

static cl::opt<int> FilterMaxRunsOption("filter-max-runs", cl::Hidden, cl::init(0),
    cl::desc("FilterByMask of bit streams: extract the bits of a block run by run where each 64-bit field of its mask has at most this many runs of 1s "
             "(default: 0, never; -1: as chosen for the CPU and the number of streams)"),
    cl::cat(codegen::StreamKernelOptions));

static cl::opt<unsigned> FilterRunCopyOption("filter-run-copy", cl::Hidden, cl::init(0),
    cl::desc("FilterByMask of bit streams: copy the runs of 1s one by one in strides with at most this many runs (default: 0, never)"),
    cl::cat(codegen::StreamKernelOptions));

using FilterStateMode = BitFilterModes::State;
static cl::opt<FilterStateMode> FilterStateOption("filter-state", cl::Hidden, cl::init(FilterStateMode::Kernel),
    cl::desc("FilterByMask of bit streams: where the items of the last, partly filled output block are kept between segments (default: kernel)"),
    cl::values(clEnumValN(FilterStateMode::Kernel, "kernel", "in the state of the kernel"),
               clEnumValN(FilterStateMode::Output, "output", "in the output streams, read again by the next segment"),
               clEnumValN(FilterStateMode::Parallel, "parallel", "in the output streams, segments being processed in parallel")),
    cl::cat(codegen::StreamKernelOptions));

static BitFilterModes bitFilterModes() {
    BitFilterModes modes;
    modes.fuseFieldCompress = (FilterByMaskFusedOption != FusedFilterMode::None);
    modes.checkEachBlock = (FilterByMaskFusedOption == FusedFilterMode::Block);
    modes.shiftCopy = FilterShiftCopyOption;
    modes.maxRuns = FilterMaxRunsOption;
    modes.runCopy = FilterRunCopyOption;
    modes.state = FilterStateOption;
    return modes;
}

static cl::opt<bool> ElemFilter("ElemFilter", cl::desc("Use ElemFilter in place of byte filter by mask"), cl::init(true), cl::cat(codegen::StreamKernelOptions));

static cl::opt<bool> RunFilterBytes("filter-bytes-by-runs", cl::Hidden, cl::init(false),
    cl::desc("FilterByMask of a byte stream by RunFilterKernel, which copies whole runs of bytes"), cl::cat(codegen::StreamKernelOptions));

namespace kernel {

class ElemFilterKernel final  : public MultiBlockKernel {
public:
    ElemFilterKernel(LLVMTypeSystemInterface & ts,
                       StreamSet * mask,
                       StreamSet * source,
                       StreamSet * filtered);
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfStrides) override;
private:
    const unsigned mElemWidth;
};


// FilterByMask of streams of bytes or wider elements: the streams of source from streamOffset on.
static void filterElementsByMask(PipelineBuilder & P, StreamSet * mask, StreamSet * source, StreamSet * output, unsigned streamOffset) {
    // ElemFilterKernel is for a single stream (the packs that it writes at any item position
    // would cross into another stream's block), and needs at least a byte of mask for each pack.
    const auto elemsPerPack = P.getTypeSystem().getBitBlockWidth() / source->getFieldWidth();
    if (RunFilterBytes && (source->getNumElements() == 1) && (source->getFieldWidth() == 8)) {
        RunFilter(P, mask, source, output);
    } else if (ElemFilter && (source->getNumElements() == 1) && (elemsPerPack >= 8)) {
        P.CreateKernelCall<ElemFilterKernel>(mask, source, output);
    } else {
        Scalar * offset = nullptr;
        if (streamOffset || source->getNumElements() != output->getNumElements()) {
            offset = P.CreateConstant(P.getSize(streamOffset));
        }
        P.CreateKernelCall<ByteFilterByMaskKernel>(source, mask, output, offset);
    }
}

void FilterByMask(PipelineBuilder & P,
                  StreamSet * mask, StreamSet * inputs, StreamSet * outputs,
                  unsigned streamOffset,
                  unsigned extractionFieldWidth) {
    FilterByMaskOptions options;
    options.fieldWidth = extractionFieldWidth;
    FilterSelectionsByMask(P, mask,
                           {Select(inputs, streamutils::Range(streamOffset, streamOffset + outputs->getNumElements()))},
                           {outputs}, options);
}

void FilterByMask(PipelineBuilder & P, StreamSet * mask,
                  const std::vector<StreamSet *> & inputs,
                  const std::vector<StreamSet *> & outputs,
                  const FilterByMaskOptions & options) {
    if (LLVM_UNLIKELY(inputs.size() != outputs.size())) {
        report_fatal_error("FilterByMask: the inputs and outputs must be given in pairs");
    }
    SelectOperationList selections;
    selections.reserve(inputs.size());
    for (StreamSet * const input : inputs) {
        selections.push_back(Select(input, streamutils::Range(0, input->getNumElements())));
    }
    FilterSelectionsByMask(P, mask, selections, outputs, options);
}

void FilterSelectionsByMask(PipelineBuilder & P, StreamSet * mask,
                            const SelectOperationList & inputs,
                            const std::vector<StreamSet *> & outputs,
                            const FilterByMaskOptions & options) {
    if (LLVM_UNLIKELY(mask->getNumElements() != 1 || mask->getFieldWidth() != 1)) {
        report_fatal_error("FilterByMask: the mask must be a single bit stream");
    }
    if (LLVM_UNLIKELY(inputs.size() != outputs.size())) {
        report_fatal_error("FilterByMask: the inputs and outputs must be given in pairs");
    }
    // The bit streams are filtered together, by one kernel; wider elements pair by pair.
    SelectOperationList bitInputs;
    std::vector<StreamSet *> bitOutputs;
    for (unsigned i = 0; i < inputs.size(); i++) {
        const SelectOperation & input = inputs[i];
        StreamSet * const output = outputs[i];
        const auto fieldWidth = streamutils::resultStreamFieldWidth(input);
        if (LLVM_UNLIKELY(streamutils::resultStreamCount(input) != output->getNumElements() || fieldWidth != output->getFieldWidth())) {
            report_fatal_error(StringRef("FilterByMask: the number of streams or the field width of input ") + std::to_string(i) + " is not that of its output");
        }
        if (fieldWidth == 1) {
            bitInputs.push_back(input);
            bitOutputs.push_back(output);
            continue;
        }
        if (LLVM_UNLIKELY(fieldWidth < 8)) {
            report_fatal_error("FilterByMask: streams of 2-bit or 4-bit elements are not supported");
        }
        // The kernels of wider elements take consecutive streams of one stream set.
        const auto & indices = input.bindings[0].second;
        bool consecutive = (input.bindings.size() == 1);
        for (unsigned k = 1; consecutive && k < indices.size(); k++) {
            consecutive = (indices[k] == indices[0] + k);
        }
        if (consecutive) {
            filterElementsByMask(P, mask, input.bindings[0].first, output, indices[0]);
        } else {
            StreamSet * const selected = P.CreateStreamSet(output->getNumElements(), fieldWidth);
            P.CreateKernelCall<IStreamSelect>(selected, input);
            filterElementsByMask(P, mask, selected, output, 0);
        }
    }
    if (bitInputs.empty()) return;
    BitFilterModes modes = bitFilterModes();
    if (options.inputsFieldCompressed) {
        modes.fuseFieldCompress = false;
        P.CreateKernelCall<StreamCompressKernel>(mask, bitInputs, bitOutputs, modes, options.fieldWidth);
    } else if (!modes.fuseFieldCompress) {
        std::vector<StreamSet *> compressed;
        for (unsigned i = 0; i < bitInputs.size(); i++) {
            compressed.push_back(P.CreateStreamSet(bitOutputs[i]->getNumElements()));
            P.CreateKernelCall<FieldCompressKernel>(Select(mask, {0}), SelectOperationList{bitInputs[i]}, compressed[i], options.fieldWidth);
        }
        SelectOperationList compressedInputs;
        for (StreamSet * const c : compressed) {
            compressedInputs.push_back(Select(c, streamutils::Range(0, c->getNumElements())));
        }
        P.CreateKernelCall<StreamCompressKernel>(mask, compressedInputs, bitOutputs, modes, options.fieldWidth);
    } else {
        P.CreateKernelCall<StreamCompressKernel>(mask, bitInputs, bitOutputs, modes, options.fieldWidth);
    }
}

ElemFilterKernel::ElemFilterKernel(LLVMTypeSystemInterface & ts,
                                       StreamSet * mask,
                                       StreamSet * source,
                                       StreamSet * filtered)
: MultiBlockKernel(ts, [&]() -> std::string {
                        std::string tmp;
                        raw_string_ostream nm(tmp);
                        nm << "elemFilter";
                        nm << '_' << source->getFieldWidth();
                        nm.flush();
                        return tmp;
                    }(),
{Binding("mask", mask, FixedRate(1), Principal()),
 Binding("source", source)},
{Binding{"filtered", filtered, PopcountOf("mask"), EmptyWriteOverflow()}},
{}, {}, {}), mElemWidth(source->getFieldWidth()) {

}
void ElemFilterKernel::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    const unsigned maskWidth = b.getBitBlockWidth()/mElemWidth;
    IntegerType * const sizeTy = b.getSizeTy();
    IntegerType * const maskTy = b.getIntNTy(maskWidth);
    IntegerType * const metaMaskTy = b.getIntNTy(mElemWidth);
    Type * const elemVecTy = b.fwVectorType(mElemWidth);

    Constant * const ZERO = b.getSize(0);

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const blockAtATimeLoop = b.CreateBasicBlock("blockAtATimeLoop");
    BasicBlock * const scanPackLoop = b.CreateBasicBlock("scanPackLoop");
    BasicBlock * const packsDone = b.CreateBasicBlock("packsDone");
    BasicBlock * const elemFilterDone = b.CreateBasicBlock("elemFilterDone");

    // Set up the filtered output pointer and initial offset data.
    Value * const initialOutputPos = b.getProducedItemCount("filtered");

    Value * numOfBlocks = numOfStrides;
    if (getStride() != b.getBitBlockWidth()) {
        assert ((getStride() % b.getBitBlockWidth()) == 0);
        ConstantInt * const mult = b.getSize(getStride() / b.getBitBlockWidth());
        numOfBlocks = b.CreateMul(numOfStrides, mult);
    }

    b.CreateBr(blockAtATimeLoop);

    b.SetInsertPoint(blockAtATimeLoop);
    PHINode * blockNoPhi = b.CreatePHI(b.getSizeTy(), 2);
    blockNoPhi->addIncoming(ZERO, entry);
    PHINode * const blockOutputPosPhi = b.CreatePHI(b.getSizeTy(), 2);
    blockOutputPosPhi->addIncoming(initialOutputPos, entry);

    Value * const nextBlock = b.CreateAdd(blockNoPhi, b.getSize(1));

    Value * const maskVector = b.loadInputStreamBlock("mask", ZERO, blockNoPhi);
    //b.CallPrintRegister("maskVector", maskVector);
    Value * const metaMask = b.CreateZExtOrTrunc(b.hsimd_signmask(maskWidth, b.simd_any(maskWidth, maskVector)), metaMaskTy);
    //b.CallPrintInt("metaMask", metaMask);

    // Input pointers for the current block
    Value * const maskBasePtr = b.getInputStreamBlockPtr("mask", ZERO, blockNoPhi);
    Value * const sourcePackPtr = b.getInputStreamBlockPtr("source", ZERO, blockNoPhi);

    b.CreateCondBr(b.CreateIsNull(metaMask), packsDone, scanPackLoop);

    b.SetInsertPoint(scanPackLoop);
    PHINode * const metaMaskPhi = b.CreatePHI(metaMaskTy, 2);
    metaMaskPhi->addIncoming(metaMask, blockAtATimeLoop);
    PHINode * const outputPosPhi = b.CreatePHI(b.getSizeTy(), 2);
    outputPosPhi->addIncoming(blockOutputPosPhi, blockAtATimeLoop);

    Value * const nextNonEmptyMaskNo = b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(metaMaskPhi), sizeTy);
    Value * const mask = b.CreateLoad(maskTy, b.CreateGEP(maskTy, maskBasePtr, nextNonEmptyMaskNo));
    Value * const maskPopCount = b.CreateZExtOrTrunc(b.CreatePopcount(mask), sizeTy);

    Value * const sourcePtr = b.CreateGEP(elemVecTy, sourcePackPtr, nextNonEmptyMaskNo);
    Value * const newPack = b.CreateLoad(elemVecTy, sourcePtr);
    Value * const compressed = b.mvmd_compress(mElemWidth, newPack, mask);
    Value * const toStorePtr = b.getRawOutputPointer("filtered", outputPosPhi);
    b.CreateAlignedStore(compressed, toStorePtr, 1);

    Value * newOutputPos = b.CreateAdd(outputPosPhi, maskPopCount);

    Value * const nextMetaMask = b.CreateResetLowestBit(metaMaskPhi, "nextMetaMask");
    metaMaskPhi->addIncoming(nextMetaMask, scanPackLoop);
    outputPosPhi->addIncoming(newOutputPos, scanPackLoop);
    b.CreateCondBr(b.CreateIsNull(nextMetaMask), packsDone, scanPackLoop);

    b.SetInsertPoint(packsDone);
    PHINode * const loopEndOutputPosPhi = b.CreatePHI(sizeTy, 2);
    loopEndOutputPosPhi->addIncoming(blockOutputPosPhi, blockAtATimeLoop);
    loopEndOutputPosPhi->addIncoming(newOutputPos, scanPackLoop);

    BasicBlock * const elemFilterFinal = b.GetInsertBlock();
    blockNoPhi->addIncoming(nextBlock, elemFilterFinal);
    blockOutputPosPhi->addIncoming(loopEndOutputPosPhi, elemFilterFinal);
    Value * const moreBlocksToDo = b.CreateICmpNE(nextBlock, numOfBlocks);
    b.CreateCondBr(moreBlocksToDo, blockAtATimeLoop, elemFilterDone);

    b.SetInsertPoint(elemFilterDone);
}

void FieldCompressKernel::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    BasicBlock * entry = b.GetInsertBlock();
    BasicBlock * processLoopBody = b.CreateBasicBlock("processLoopBody");
    BasicBlock * exit = b.CreateBasicBlock("exit");
    assert (getStride() == b.getBitBlockWidth());
    b.CreateBr(processLoopBody);

    b.SetInsertPoint(processLoopBody);
    PHINode * blockOffsetPhi = b.CreatePHI(b.getSizeTy(), 2);
    blockOffsetPhi->addIncoming(b.getSize(0), entry);

    std::vector<Value *> maskVec = streamutils::loadInputSelectionsBlock(b, {mMaskOp}, blockOffsetPhi);
    std::vector<Value *> input = streamutils::loadInputSelectionsBlock(b, mInputOps, blockOffsetPhi);

    // The fast path: with nothing to delete in the block (its mask all ones),
    // the fields are the input fields.
    BasicBlock * const fastBlock = b.CreateBasicBlock("fastBlock");
    BasicBlock * const generalBlock = b.CreateBasicBlock("generalBlock");
    BasicBlock * const blockDone = b.CreateBasicBlock("blockDone");
    b.CreateCondBr(b.bitblock_any(b.simd_not(maskVec[0])), generalBlock, fastBlock);
    b.SetInsertPoint(fastBlock);
    for (unsigned j = 0; j < input.size(); ++j) {
        b.storeOutputStreamBlock("outputStreamSet", b.getInt32(j), blockOffsetPhi, input[j]);
    }
    b.CreateBr(blockDone);
    b.SetInsertPoint(generalBlock);

    if (b.preferScalarPext(mFW, input.size())) {
        // Each field by itself, from memory to memory (a vector is not assembled from the results).
        Type * const fieldTy = b.getIntNTy(mFW);
        const unsigned fieldsPerBlock = b.getBitBlockWidth()/mFW;
        std::vector<Value *> mask(fieldsPerBlock);
        for (unsigned i = 0; i < fieldsPerBlock; i++) {
            mask[i] = b.mvmd_extract(mFW, maskVec[0], i);
        }
        for (unsigned j = 0; j < input.size(); ++j) {
            Value * const outputPtr = b.getOutputStreamBlockPtr("outputStreamSet", b.getInt32(j), blockOffsetPhi);
            for (unsigned i = 0; i < fieldsPerBlock; i++) {
                Value * const compressed = b.CreatePextract(b.mvmd_extract(mFW, input[j], i), mask[i]);
                b.CreateStore(compressed, b.CreateGEP(fieldTy, outputPtr, b.getInt32(i)));
            }
        }
    } else {
        const std::vector<Value *> output = b.simd_pext(mFW, input, maskVec[0]);
        for (unsigned j = 0; j < output.size(); ++j) {
            b.storeOutputStreamBlock("outputStreamSet", b.getInt32(j), blockOffsetPhi, output[j]);
        }
    }
    b.CreateBr(blockDone);
    b.SetInsertPoint(blockDone);
    Value * nextBlk = b.CreateAdd(blockOffsetPhi, b.getSize(1));
    blockOffsetPhi->addIncoming(nextBlk, blockDone);
    Value * moreToDo = b.CreateICmpNE(nextBlk, numOfStrides);
    b.CreateLikelyCondBr(moreToDo, processLoopBody, exit);

    b.SetInsertPoint(exit);
}

FieldCompressKernel::FieldCompressKernel(LLVMTypeSystemInterface & ts,
                                         SelectOperation const & maskOp,
                                         SelectOperationList const & inputOps,
                                         StreamSet * outputStreamSet,
                                         unsigned fieldWidth)
: MultiBlockKernel(ts, "fieldCompress" + std::to_string(fieldWidth) + "_" +
                   streamutils::genSignature(maskOp) +
                   ":" + streamutils::genSignature(inputOps),
{},
{Binding{"outputStreamSet", outputStreamSet}},
{}, {}, {})
, mFW(fieldWidth) {
    mMaskOp.operation = maskOp.operation;
    mMaskOp.bindings.push_back(std::make_pair("extractionMask", maskOp.bindings[0].second));
    // assert (streamutil::resultStreamCount(maskOp) == 1);
    mInputStreamSets.push_back({"extractionMask", maskOp.bindings[0].first, FixedRate(), Principal()});
    // assert (streamutil::resultStreamCount(inputOps) == outputStreamSet->getNumElements());
    streamutils::InputBindingNames inputBindings;
    std::tie(mInputOps, inputBindings) = streamutils::mapOperationsToStreamNames(inputOps);
    for (auto const & kv : inputBindings) {
        mInputStreamSets.push_back({kv.second, kv.first, FixedRate(), ZeroExtended()});
    }
    // setStride(4 * b.getBitBlockWidth());
}

constexpr unsigned StreamCompressStrideSize = 4;

// The names of the selections as mapped to the input bindings: unlike genSignature, they tell
// whether two selections are of the same stream set, on which the bindings depend.
static std::string selectionSignature(const SelectOperationList & inputs) {
    SelectedInputList mapped;
    streamutils::InputBindingNames names;
    std::tie(mapped, names) = streamutils::mapOperationsToStreamNames(inputs);
    std::string signature;
    for (unsigned i = 0; i < inputs.size(); i++) {
        signature += streamutils::genSignature(inputs[i]);
        if (inputs.size() > 1) {
            for (const auto & binding : mapped[i].bindings) signature += "." + binding.first.substr(3);
        }
    }
    return signature;
}

static unsigned totalStreamCount(const std::vector<StreamSet *> & streamSets) {
    unsigned n = 0;
    for (const StreamSet * const s : streamSets) n += s->getNumElements();
    return n;
}

static std::string modeSignature(const BitFilterModes & modes) {
    std::string signature;
    if (modes.fuseFieldCompress) signature += modes.checkEachBlock ? "_fusedb" : "_fused";
    if (modes.shiftCopy != ShiftCopyMode::None) signature += (modes.shiftCopy == ShiftCopyMode::Block) ? "_scb" : "_scs";
    if (modes.maxRuns != 0) signature += (modes.maxRuns < 0) ? "_ra" : "_r" + std::to_string(modes.maxRuns);
    if (modes.runCopy) signature += "_rc" + std::to_string(modes.runCopy);
    if (modes.state != FilterStateMode::Kernel) signature += (modes.state == FilterStateMode::Output) ? "_so" : "_sp";
    return signature;
}

static std::string streamCounts(const std::vector<StreamSet *> & streamSets) {
    std::string counts;
    for (const StreamSet * const s : streamSets) counts += "_" + std::to_string(s->getNumElements());
    return counts;
}

StreamCompressKernel::StreamCompressKernel(LLVMTypeSystemInterface & ts
                                           , StreamSet * extractionMask
                                           , const SelectOperationList & sources
                                           , const std::vector<StreamSet *> & compressedOutputs
                                           , const BitFilterModes & modes
                                           , const unsigned FieldWidth)
: MultiBlockKernel(ts, "streamCompress" + std::to_string(FieldWidth) + streamCounts(compressedOutputs)
                   + modeSignature(modes)
                   + selectionSignature(sources),
{Bind("extractionMask", extractionMask, Principal())},
{}, {}, {}, {})
, mFW(FieldWidth)
, mStreamCount(totalStreamCount(compressedOutputs))
, mModes(modes) {
    assert (streamutils::resultStreamCount(sources) == mStreamCount);
    streamutils::InputBindingNames inputBindings;
    std::tie(mSources, inputBindings) = streamutils::mapOperationsToStreamNames(sources);
    for (auto const & kv : inputBindings) {
        mInputStreamSets.push_back(Bind(kv.second, kv.first, ZeroExtended()));
    }
    // All outputs have as many items as the first.
    for (unsigned i = 0; i < compressedOutputs.size(); i++) {
        const std::string name = "compressedOutput" + std::to_string(i);
        if (i == 0) {
            mOutputStreamSets.push_back(Bind(name, compressedOutputs[i], PopcountOf("extractionMask"), EmptyWriteOverflow(), MaximumDistribution()));
        } else {
            mOutputStreamSets.push_back(Bind(name, compressedOutputs[i], PopcountOf("extractionMask"), EmptyWriteOverflow(), MaximumDistribution()));
        }
        for (unsigned j = 0; j < compressedOutputs[i]->getNumElements(); j++) {
            mOutputs.emplace_back(name, j);
        }
    }
    if (mModes.state == FilterStateMode::Kernel) {
        for (unsigned i = 0; i < mStreamCount; i++) {
            addInternalScalar(ts.getBitBlockType(), "pendingOutputBlock_" + std::to_string(i));
        }
    } else if (mModes.state == FilterStateMode::Parallel) {
        // Each segment writes only its own output bits (see writeOwnBits).
        addAttribute(Statefree());
    }
    setStride(StreamCompressStrideSize * ts.getBitBlockWidth());
}

Value * StreamCompressKernel::outputBlockPtr(KernelBuilder & b, const unsigned stream, Value * const blockOffset) {
    return b.getOutputStreamBlockPtr(mOutputs[stream].first, b.getInt32(mOutputs[stream].second), blockOffset);
}

// Store an output block.  If complete is given and false, the block is not filled yet: it may be
// stored or not, as it will be again.
//
// With parallel segments, another segment may be writing to the first block, and to the last one
// that is not filled: the first is kept for writeOwnBits, and blocks not filled are not stored.
void StreamCompressKernel::storeOutputBlock(KernelBuilder & b, const unsigned stream, Value * const blockOffset, Value * const value, Value * const complete) {
    if (mModes.state != FilterStateMode::Parallel) {
        b.storeOutputStreamBlock(mOutputs[stream].first, b.getInt32(mOutputs[stream].second), blockOffset, value);
        return;
    }
    Type * const blockTy = b.getBitBlockType();
    Value * const isFirst = b.CreateIsNull(blockOffset);
    Value * ptr = b.CreateSelect(isFirst, b.CreateGEP(blockTy, mFirstBlocks, b.getSize(stream)), outputBlockPtr(b, stream, blockOffset));
    if (complete) {
        ptr = b.CreateSelect(complete, ptr, b.CreateGEP(blockTy, mFirstBlocks, b.getSize(mStreamCount)));
    }
    b.CreateBlockAlignedStore(b.bitCast(value), ptr);
}

// Write the bits from position from to position to (at most the block width) of an output block
// of each stream, given in memory, and no others: other threads may be writing those.  A word of
// which only some bits are written is changed by atomic operations; as each bit is written by one
// segment, their order does not matter, and the old value of the bits (of a buffer used before)
// is cleared.
void StreamCompressKernel::writeOwnBits(KernelBuilder & b, Value * const blocks, Value * const blockOffset, Value * const from, Value * const to) {
    IntegerType * const sizeTy = b.getSizeTy();
    const unsigned W = sizeTy->getBitWidth();
    Type * const blockTy = b.getBitBlockType();
    Constant * const ONE = b.getSize(1);
    Constant * const LOG_W = b.getSize(floor_log2(W));
    Constant * const ALL = ConstantInt::getAllOnesValue(sizeTy);

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const wordLoop = b.CreateBasicBlock("ownWord");
    BasicBlock * const wholeWord = b.CreateBasicBlock("ownWholeWord");
    BasicBlock * const partOfWord = b.CreateBasicBlock("ownPartOfWord");
    BasicBlock * const wordDone = b.CreateBasicBlock("ownWordDone");
    BasicBlock * const done = b.CreateBasicBlock("ownBitsWritten");
    b.CreateCondBr(b.CreateICmpULT(from, to), wordLoop, done);

    b.SetInsertPoint(wordLoop);
    PHINode * const position = b.CreatePHI(sizeTy, 2);
    position->addIncoming(from, entry);
    Value * const word = b.CreateLShr(position, LOG_W);
    Value * const low = b.CreateAnd(position, b.getSize(W - 1));
    Value * const next = b.CreateShl(b.CreateAdd(word, ONE), LOG_W);
    Value * const toNext = b.CreateSub(b.CreateUMax(next, to), to);  // (less than W, as position < to)
    Value * const own = b.CreateAnd(b.CreateShl(ALL, low), b.CreateLShr(ALL, toNext));
    b.CreateCondBr(b.CreateICmpEQ(own, ALL), wholeWord, partOfWord);

    auto forEachStream = [&](std::function<void(Value *, Value *)> write) {
        for (unsigned i = 0; i < mStreamCount; i++) {
            Value * const value = b.CreateLoad(sizeTy, b.CreateGEP(sizeTy, b.CreateGEP(blockTy, blocks, b.getSize(i)), word));
            write(b.CreateGEP(sizeTy, outputBlockPtr(b, i, blockOffset), word), value);
        }
    };
    b.SetInsertPoint(wholeWord);
    forEachStream([&](Value * const ptr, Value * const value) { b.CreateStore(value, ptr); });
    b.CreateBr(wordDone);

    b.SetInsertPoint(partOfWord);
    const MaybeAlign align(W / 8);
    forEachStream([&](Value * const ptr, Value * const value) {
        // (The lock that the pipeline releases after the segment orders them for the readers.)
        b.CreateAtomicRMW(AtomicRMWInst::And, ptr, b.CreateNot(own), align, AtomicOrdering::Monotonic);
        b.CreateAtomicRMW(AtomicRMWInst::Or, ptr, b.CreateAnd(value, own), align, AtomicOrdering::Monotonic);
    });
    b.CreateBr(wordDone);

    b.SetInsertPoint(wordDone);
    position->addIncoming(next, wordDone);
    b.CreateCondBr(b.CreateICmpULT(next, to), wordLoop, done);

    b.SetInsertPoint(done);
}

// Whether the i1 vector or mask register value v has any bit set.
static Value * anyField(KernelBuilder & b, Value * const v) {
    IntegerType * const ty = b.getIntNTy(cast<FixedVectorType>(v->getType())->getNumElements());
    return b.CreateICmpNE(b.CreateBitCast(v, ty), ConstantInt::get(ty, 0));
}

// The selected bits of each field, moved to its low end.
//
// Where no field of the mask has more than maxRuns runs of 1s, they are moved run by run: each
// run by one shift, the same for all streams.  The number of runs in a field m is (t + 1)/2,
// where t = popcount(m ^ (m << 1)) is the number of its transitions: each run has a start, and
// an end unless it reaches the high end of the field.
std::vector<Value *> StreamCompressKernel::extractFields(KernelBuilder & b, const std::vector<Value *> & source, Value * const mask) {
    const unsigned n = source.size();
    const unsigned maxRuns = (mModes.maxRuns < 0) ? b.maxRunsForRunExtraction(mFW, n) : mModes.maxRuns;
    if (maxRuns == 0) return b.simd_pext(mFW, source, mask);
    const unsigned numFields = b.getBitBlockWidth() / mFW;
    IntegerType * const fwTy = b.getIntNTy(mFW);
    Type * const vecTy = b.fwVectorType(mFW);
    auto splat = [&](uint64_t v) { return b.getSplat(numFields, ConstantInt::get(fwTy, v)); };
    Constant * const zero = Constant::getNullValue(vecTy);

    Value * const m = b.fwCast(mFW, mask);
    Value * const transitions = b.fwCast(mFW, b.simd_popcount(mFW, b.CreateXor(m, b.CreateShl(m, splat(1)))));
    BasicBlock * const byRuns = b.CreateBasicBlock("extractByRuns");
    BasicBlock * const byPext = b.CreateBasicBlock("extractByPext");
    BasicBlock * const extracted = b.CreateBasicBlock("fieldsExtracted");
    b.CreateCondBr(anyField(b, b.CreateICmpUGT(transitions, splat(2 * maxRuns))), byPext, byRuns);

    std::vector<PHINode *> result(n);
    b.SetInsertPoint(extracted);
    for (unsigned i = 0; i < n; i++) {
        result[i] = b.CreatePHI(vecTy, maxRuns + 1);
    }

    b.SetInsertPoint(byPext);
    const std::vector<Value *> fields = b.simd_pext(mFW, source, mask);
    for (unsigned i = 0; i < n; i++) {
        result[i]->addIncoming(b.fwCast(mFW, fields[i]), b.GetInsertBlock());
    }
    b.CreateBr(extracted);

    b.SetInsertPoint(byRuns);
    std::vector<Value *> moved(n, zero);
    Value * remaining = m;
    Value * const deleted = b.CreateNot(m);
    for (unsigned r = 1; ; r++) {
        // The lowest run of each field: adding its lowest bit carries past its end.
        Value * const start = b.CreateAnd(remaining, b.CreateSub(zero, remaining));
        Value * const sum = b.CreateAdd(remaining, start);
        Value * const run = b.CreateAnd(remaining, b.CreateNot(sum));
        remaining = b.CreateAnd(remaining, sum);
        // It moves by the number of 0s below it.  (A field without a run moves nothing, but the
        // shift must be less than the field width.)
        Value * const below = b.CreateAnd(deleted, b.CreateSub(start, splat(1)));
        Value * const shift = b.CreateAnd(b.fwCast(mFW, b.simd_popcount(mFW, below)), splat(mFW - 1));
        for (unsigned i = 0; i < n; i++) {
            Value * const bits = b.CreateLShr(b.CreateAnd(b.fwCast(mFW, source[i]), run), shift);
            moved[i] = (r == 1) ? bits : b.CreateOr(moved[i], bits);
            result[i]->addIncoming(moved[i], b.GetInsertBlock());
        }
        if (r == maxRuns) {
            b.CreateBr(extracted);
            break;
        }
        BasicBlock * const nextRun = b.CreateBasicBlock("extractNextRun", byPext);
        b.CreateCondBr(anyField(b, b.CreateICmpNE(remaining, zero)), nextRun, extracted);
        b.SetInsertPoint(nextRun);
    }
    b.SetInsertPoint(extracted);
    return std::vector<Value *>(result.begin(), result.end());
}

// A block shifted left by offset bits: for a block rotated left by the offset, the bits from
// the offset on belong to the output block with the pending items, and those below it to the next.
struct BlockRotation {
    BlockRotation(KernelBuilder & b, const unsigned fw, Value * const offset)
    : BlockRotation(b, fw, offset, offset) {}

    // A rotation by offset, of a block of which the bits then from the position of the pending
    // items on belong to the current output block.
    BlockRotation(KernelBuilder & b, const unsigned fw, Value * const offset, Value * const items)
    : mFW(fw) {
        const unsigned numFields = b.getBitBlockWidth() / fw;
        IntegerType * const fwTy = b.getIntNTy(fw);
        Value * const bits = b.simd_fill(fw, b.CreateAnd(offset, ConstantInt::get(offset->getType(), fw - 1)));
        Value * const fields = b.simd_fill(fw, b.CreateLShr(offset, ConstantInt::get(offset->getType(), floor_log2(fw))));
        Constant * const indexMask = b.getSplat(numFields, ConstantInt::get(fwTy, numFields - 1));
        Constant * const sequence = b.getConstantVectorSequence(fw, 0, numFields - 1, 1);
        Constant * const one = b.getSplat(numFields, ConstantInt::get(fwTy, 1));
        mBits = bits;
        mHighBits = b.simd_sllv(fw, b.allOnes(), bits);
        Value * const index = b.CreateSub(sequence, b.fwCast(fw, fields));
        mIndex = b.CreateAnd(index, indexMask);
        mCarryIndex = b.CreateAnd(b.CreateSub(index, one), indexMask);
        mCurrent = b.bitblock_mask_from(items);
    }
    Value * rotate(KernelBuilder & b, Value * const block) const {
        Value * const rotated = b.simd_rotl(mFW, block, mBits);
        Value * const high = b.simd_and(rotated, mHighBits);
        Value * const low = b.simd_xor(rotated, high);
        return b.simd_or(b.mvmd_shuffle(mFW, b.fwCast(mFW, high), mIndex), b.mvmd_shuffle(mFW, b.fwCast(mFW, low), mCarryIndex));
    }
    // The bits of the current and the next output block.
    std::pair<Value *, Value *> split(KernelBuilder & b, Value * const block) const {
        Value * const rotated = rotate(b, block);
        Value * const current = b.simd_and(rotated, mCurrent);
        return std::make_pair(current, b.simd_xor(rotated, current));
    }
private:
    const unsigned mFW;
    Value * mBits;
    Value * mHighBits;
    Value * mIndex;
    Value * mCarryIndex;
    Value * mCurrent;
};

// Copy the runs of 1s of a stride one by one.  A run that crosses into another block is
// copied as two.  The boundaries (the first position of each run, and the first after it, within
// each block) are given in memory, as 64-bit words, and nonEmpty has a bit for each word that is
// not zero.  boundaries has a further word for a sentinel, a boundary at the end of the stride.
StreamCompressKernel::FilterState StreamCompressKernel::copyRuns(KernelBuilder & b, Value * const boundaries, Value * const nonEmpty, const FilterState & initial) {
    IntegerType * const sizeTy = b.getSizeTy();
    const unsigned W = 64;
    const unsigned wordsPerBlock = b.getBitBlockWidth() / W;
    const unsigned words = getStride() / W;
    assert (sizeTy->getBitWidth() == W && words < W);
    Constant * const ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    Constant * const LOG_W = b.getSize(floor_log2(W));
    Constant * const LOG_BLOCK_WORDS = b.getSize(floor_log2(wordsPerBlock));
    Constant * const BLOCK_WIDTH = b.getSize(b.getBitBlockWidth());
    Constant * const BLOCK_MASK = b.getSize(b.getBitBlockWidth() - 1);
    Constant * const LOG_BLOCK = b.getSize(floor_log2(b.getBitBlockWidth()));
    Constant * const WORDS = b.getSize(words);

    b.CreateStore(ONE, b.CreateGEP(sizeTy, boundaries, WORDS));
    Value * const withSentinel = b.CreateOr(b.CreateZExtOrTrunc(nonEmpty, sizeTy), b.getSize(1ULL << words));
    auto wordAt = [&](Value * const index) { return b.CreateLoad(sizeTy, b.CreateGEP(sizeTy, boundaries, index)); };
    auto lowest = [&](Value * const v) { return b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(v, "", true), sizeTy); };
    auto dropLowest = [&](Value * const v) { return b.CreateAnd(v, b.CreateSub(v, ONE)); };

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const runLoop = b.CreateBasicBlock("runLoop");
    BasicBlock * const runsDone = b.CreateBasicBlock("runsDone");
    // (There is at least one run.)
    Value * const firstIndex = lowest(withSentinel);
    Value * const firstWord = wordAt(firstIndex);
    Value * const initialItems = b.CreateZExtOrTrunc(initial.pendingItems, sizeTy);
    b.CreateBr(runLoop);

    b.SetInsertPoint(runLoop);
    // The words from that of the next boundary on, its index, and its boundaries not yet taken.
    PHINode * const remaining = b.CreatePHI(sizeTy, 2);
    remaining->addIncoming(withSentinel, entry);
    PHINode * const index = b.CreatePHI(sizeTy, 2);
    index->addIncoming(firstIndex, entry);
    PHINode * const word = b.CreatePHI(sizeTy, 2);
    word->addIncoming(firstWord, entry);
    PHINode * const items = b.CreatePHI(sizeTy, 2);
    items->addIncoming(initialItems, entry);
    PHINode * const outputOffset = b.CreatePHI(sizeTy, 2);
    outputOffset->addIncoming(initial.outputOffset, entry);
    SmallVector<PHINode *, 16> pending(mStreamCount);
    for (unsigned i = 0; i < mStreamCount; i++) {
        pending[i] = b.CreatePHI(b.getBitBlockType(), 2);
        pending[i]->addIncoming(b.bitCast(initial.pendingData[i]), entry);
    }
    Value * const block = b.CreateLShr(index, LOG_BLOCK_WORDS);
    Value * const start = b.CreateAdd(b.CreateShl(index, LOG_W), lowest(word));
    // The next boundary: the end of the run, if it is in the same block.
    Value * const word1 = dropLowest(word);
    Value * const sameWord = b.CreateICmpNE(word1, ZERO);
    Value * const remaining1 = dropLowest(remaining);
    Value * const nextIndex = lowest(remaining1);
    Value * const index2 = b.CreateSelect(sameWord, index, nextIndex);
    Value * const word2 = b.CreateSelect(sameWord, word1, wordAt(nextIndex));
    Value * const remaining2 = b.CreateSelect(sameWord, remaining, remaining1);
    Value * const sameBlock = b.CreateICmpEQ(b.CreateLShr(index2, LOG_BLOCK_WORDS), block);
    Value * const boundary = b.CreateAdd(b.CreateShl(index2, LOG_W), lowest(word2));
    Value * const blockEnd = b.CreateShl(b.CreateAdd(block, ONE), LOG_BLOCK);
    Value * const end = b.CreateSelect(sameBlock, boundary, blockEnd);
    // The start of the next run: the boundary after the end, or the boundary found if that is in
    // a later block.
    Value * const word3 = b.CreateSelect(sameBlock, dropLowest(word2), word2);
    Value * const wordUsed = b.CreateICmpEQ(word3, ZERO);
    Value * const remaining3 = b.CreateSelect(wordUsed, dropLowest(remaining2), remaining2);
    Value * const index3 = lowest(remaining3);
    Value * const nextWord = b.CreateSelect(wordUsed, wordAt(index3), word3);

    Value * const from = b.CreateAnd(start, BLOCK_MASK);
    Value * const length = b.CreateSub(end, start);
    // The run is moved to the position after the pending items, by a rotation of its block.
    const BlockRotation rotation(b, mFW, b.CreateAnd(b.CreateSub(items, from), BLOCK_MASK), items);
    Value * const last = b.CreateSub(b.CreateAdd(from, length), ONE);
    Value * const run = b.simd_and(b.bitblock_mask_from(from), b.bitblock_mask_to(last));
    const std::vector<Value *> source = streamutils::loadInputSelectionsBlock(b, mSources, b.CreateAdd(initial.inputOffset, block));
    Value * const total = b.CreateAdd(items, length);
    Value * const filled = b.CreateICmpUGE(total, BLOCK_WIDTH);
    for (unsigned i = 0; i < mStreamCount; i++) {
        const auto parts = rotation.split(b, b.simd_and(source[i], run));
        Value * const combined = b.bitCast(b.simd_or(pending[i], parts.first));
        storeOutputBlock(b, i, outputOffset, combined, filled);
        pending[i]->addIncoming(b.CreateSelect(filled, b.bitCast(parts.second), combined), b.GetInsertBlock());
    }
    BasicBlock * const loopEnd = b.GetInsertBlock();
    Value * const nextItems = b.CreateAnd(total, BLOCK_MASK);
    Value * const nextOutputOffset = b.CreateAdd(outputOffset, b.CreateZExt(filled, sizeTy));
    remaining->addIncoming(remaining3, loopEnd);
    index->addIncoming(index3, loopEnd);
    word->addIncoming(nextWord, loopEnd);
    items->addIncoming(nextItems, loopEnd);
    outputOffset->addIncoming(nextOutputOffset, loopEnd);
    b.CreateCondBr(b.CreateICmpNE(index3, WORDS), runLoop, runsDone);

    b.SetInsertPoint(runsDone);
    FilterState result;
    result.inputOffset = b.CreateAdd(initial.inputOffset, b.getSize(getStride() / b.getBitBlockWidth()));
    result.outputOffset = nextOutputOffset;
    result.pendingItems = b.CreateZExtOrTrunc(nextItems, b.getIntNTy(mFW));
    for (unsigned i = 0; i < mStreamCount; i++) {
        result.pendingData.push_back(pending[i]->getIncomingValueForBlock(loopEnd));
    }
    return result;
}

void StreamCompressKernel::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    IntegerType * const fwTy = b.getIntNTy(mFW);
    IntegerType * const sizeTy = b.getSizeTy();

    const unsigned numFields = b.getBitBlockWidth() / mFW;
    const unsigned strideBlocks = getStride()/b.getBitBlockWidth();

    Constant * zeroSplat = Constant::getNullValue(b.fwVectorType(mFW));
    Constant * oneSplat = b.getSplat(numFields, ConstantInt::get(fwTy, 1));
    Constant * CFW = ConstantInt::get(fwTy, mFW);
    Constant * numFieldConst = ConstantInt::get(fwTy, numFields);
    Constant * fwMaskSplat = b.getSplat(numFields, ConstantInt::get(fwTy, mFW - 1));
    Constant * intSequence = b.getConstantVectorSequence(mFW, 0, numFields - 1, 1);

    Constant * BLOCK_WIDTH = ConstantInt::get(fwTy, b.getBitBlockWidth());
    Constant * BLOCK_MASK = ConstantInt::get(fwTy, b.getBitBlockWidth() - 1);

    BasicBlock * const segmentLoop = b.CreateBasicBlock("segmentLoop");
    BasicBlock * const fastStride = b.CreateBasicBlock("fastStride");
    BasicBlock * const checkEmpty = b.CreateBasicBlock("checkEmpty");
    BasicBlock * const emptyStride = b.CreateBasicBlock("emptyStride");
    BasicBlock * const generalStride = b.CreateBasicBlock("generalStride");
    BasicBlock * const strideDone = b.CreateBasicBlock("strideDone");
    BasicBlock * const segmentDone = b.CreateBasicBlock("segmentDone");
    BasicBlock * const writePartialData = b.CreateBasicBlock("writePartialData");
    BasicBlock * const segmentExit = b.CreateBasicBlock("segmentExit");

    Constant * const ZERO = ConstantInt::get(sizeTy, 0);
    Constant * const ONE = ConstantInt::get(sizeTy, 1);
    Value * numOfBlocks = numOfStrides;
    if (getStride() != b.getBitBlockWidth()) {
        numOfBlocks = b.CreateShl(numOfStrides, b.getSize(floor_log2(getStride()/b.getBitBlockWidth())));
    }

    Value * const produced = b.getProducedItemCount("compressedOutput0");
    Value * const pendingItemCount = b.CreateAnd(b.CreateZExtOrTrunc(produced, fwTy), BLOCK_MASK);

    // The pending data: the items of the first output block from prior segments.
    SmallVector<Value *, 16> pendingData(mStreamCount);
    if (mModes.state == FilterStateMode::Kernel) {
        for (unsigned i = 0; i < mStreamCount; i++) {
            pendingData[i] = b.getScalarField("pendingOutputBlock_" + std::to_string(i));
        }
    } else if (mModes.state == FilterStateMode::Output) {
        // (The pipeline does not clear the output beyond the items produced when it reuses a buffer.)
        Value * const produced = b.CreateNot(b.bitblock_mask_from(pendingItemCount));
        for (unsigned i = 0; i < mStreamCount; i++) {
            Value * const block = b.CreateBlockAlignedLoad(b.getBitBlockType(), outputBlockPtr(b, i, ZERO));
            pendingData[i] = b.bitCast(b.simd_and(block, produced));
        }
    } else {
        // They are left to their own segments (writeOwnBits).
        for (unsigned i = 0; i < mStreamCount; i++) {
            pendingData[i] = Constant::getNullValue(b.getBitBlockType());
        }
        // (the first block of each stream, and a block for what is not stored)
        mFirstBlocks = b.CreateAlignedAllocaAtEntryPoint(b.getBitBlockType(), b.getBitBlockWidth() / 8, b.getSize(mStreamCount + 1));
    }

    // (the boundaries of runs for copyRuns, with a block more for its sentinel)
    Value * const boundaryWords = mModes.runCopy ? b.CreateAlignedAllocaAtEntryPoint(b.fwVectorType(mFW), b.getBitBlockWidth() / 8, b.getSize(strideBlocks + 1)) : nullptr;
    BasicBlock * const entry = b.GetInsertBlock();
    b.CreateBr(segmentLoop);
    // Main Loop
    b.SetInsertPoint(segmentLoop);
    PHINode * const inputOffsetPhi = b.CreatePHI(sizeTy, 2);
    PHINode * const outputOffsetPhi = b.CreatePHI(sizeTy, 2);
    PHINode * const pendingItemsPhi = b.CreatePHI(fwTy, 2);
    SmallVector<PHINode *, 16> pendingDataPhi(mStreamCount);

    inputOffsetPhi->addIncoming(ZERO, entry);
    outputOffsetPhi->addIncoming(ZERO, entry);
    pendingItemsPhi->addIncoming(pendingItemCount, entry);
    for (unsigned i = 0; i < mStreamCount; i++) {
        pendingDataPhi[i] = b.CreatePHI(pendingData[i]->getType(), 2);
        pendingDataPhi[i]->addIncoming(pendingData[i], entry);
    }
    SmallVector<Value *, 16> inputOffset(strideBlocks+1);
    SmallVector<Value *, 16> outputOffset(strideBlocks+1);
    SmallVector<Value *, 16> pendingItems(strideBlocks+1);
    inputOffset[0] = inputOffsetPhi;
    outputOffset[0] = outputOffsetPhi;
    pendingItems[0] = pendingItemsPhi;
    for (unsigned i = 0; i < mStreamCount; i++) {
        pendingData[i] = pendingDataPhi[i];
    }
    //
    // The fast path: with no pending items (the output aligned with the input,
    // as when nothing has been deleted) and nothing to delete in the stride
    // (its extraction mask all ones), the stride is copied as it is.
    SmallVector<Value *, 8> strideMask(strideBlocks);
    Value * maskOfAny = nullptr;
    Value * maskOfAll = nullptr;
    for (unsigned blk = 0; blk < strideBlocks; blk++) {
        Value * const mask = b.loadInputStreamBlock("extractionMask", ZERO, b.CreateAdd(inputOffsetPhi, b.getSize(blk)));
        strideMask[blk] = mask;
        maskOfAny = blk == 0 ? mask : b.simd_or(maskOfAny, mask);
        maskOfAll = blk == 0 ? mask : b.simd_and(maskOfAll, mask);
    }
    Value * const anyPending = b.CreateICmpNE(pendingItemsPhi, ConstantInt::get(fwTy, 0));
    b.CreateCondBr(b.CreateOr(anyPending, b.bitblock_any(b.simd_not(maskOfAll))), checkEmpty, fastStride);
    //
    // The empty path: with nothing selected in the stride (its extraction mask
    // all zeroes), there is no output, and the pending data stays as it is.
    b.SetInsertPoint(checkEmpty);
    // The shifted path: a stride with nothing to delete, with the output not aligned.  The
    // number of pending items does not change.
    BasicBlock * shiftStride = nullptr;
    SmallVector<Value *, 16> shiftPending(mStreamCount);
    Value * shiftInputOffset = nullptr;
    Value * shiftOutputOffset = nullptr;
    if (mModes.shiftCopy != ShiftCopyMode::None) {
        shiftStride = b.CreateBasicBlock("shiftStride", generalStride);
        BasicBlock * const notAll = b.CreateBasicBlock("notAll", generalStride);
        b.CreateCondBr(b.bitblock_any(b.simd_not(maskOfAll)), notAll, shiftStride);
        b.SetInsertPoint(shiftStride);
        const BlockRotation rotation(b, mFW, pendingItemsPhi);
        for (unsigned i = 0; i < mStreamCount; i++) shiftPending[i] = pendingDataPhi[i];
        for (unsigned blk = 0; blk < strideBlocks; blk++) {
            const std::vector<Value *> source = streamutils::loadInputSelectionsBlock(b, mSources, b.CreateAdd(inputOffsetPhi, b.getSize(blk)));
            Value * const out = b.CreateAdd(outputOffsetPhi, b.getSize(blk));
            for (unsigned i = 0; i < mStreamCount; i++) {
                const auto parts = rotation.split(b, source[i]);
                storeOutputBlock(b, i, out, b.simd_or(shiftPending[i], parts.first));
                shiftPending[i] = b.bitCast(parts.second);
            }
        }
        shiftInputOffset = b.CreateAdd(inputOffsetPhi, b.getSize(strideBlocks));
        shiftOutputOffset = b.CreateAdd(outputOffsetPhi, b.getSize(strideBlocks));
        shiftStride = b.GetInsertBlock();
        b.CreateBr(strideDone);
        b.SetInsertPoint(notAll);
    }
    BasicBlock * copyRunsEnd = nullptr;
    FilterState afterRuns;
    if (mModes.runCopy == 0) {
        b.CreateCondBr(b.bitblock_any(maskOfAny), generalStride, emptyStride);
    } else {
        // The run copying path: with few runs of 1s in the stride (within each block: not
        // counted again in each field as in extractFields, or a long run would count as many).
        BasicBlock * const countRuns = b.CreateBasicBlock("countRuns", generalStride);
        BasicBlock * const copyRunsBlock = b.CreateBasicBlock("copyRuns", generalStride);
        b.CreateCondBr(b.bitblock_any(maskOfAny), countRuns, emptyStride);
        b.SetInsertPoint(countRuns);
        SmallVector<Value *, 8> boundaries(strideBlocks);
        Value * starts = nullptr;
        for (unsigned blk = 0; blk < strideBlocks; blk++) {
            Value * const m = b.fwCast(mFW, strideMask[blk]);
            Value * const carry = b.simd_srli(mFW, b.mvmd_slli(mFW, m, 1), mFW - 1);
            Value * const advanced = b.fwCast(mFW, b.simd_or(b.simd_slli(mFW, m, 1), carry));
            boundaries[blk] = b.CreateXor(m, advanced);
            Value * const count = b.fwCast(mFW, b.simd_popcount(mFW, b.CreateAnd(boundaries[blk], m)));
            starts = (blk == 0) ? count : b.CreateAdd(starts, count);
        }
        Value * const runs = b.mvmd_extract(mFW, b.hsimd_partial_sum(mFW, starts), numFields - 1);
        b.CreateCondBr(b.CreateICmpULE(runs, ConstantInt::get(fwTy, mModes.runCopy)), copyRunsBlock, generalStride);
        b.SetInsertPoint(copyRunsBlock);
        Value * nonEmpty = b.getSize(0);
        for (unsigned blk = 0; blk < strideBlocks; blk++) {
            b.CreateAlignedStore(boundaries[blk], b.CreateGEP(boundaries[blk]->getType(), boundaryWords, b.getSize(blk)), b.getBitBlockWidth() / 8);
            Value * const fields = b.CreateBitCast(b.CreateICmpNE(boundaries[blk], zeroSplat), b.getIntNTy(numFields));
            nonEmpty = b.CreateOr(nonEmpty, b.CreateShl(b.CreateZExtOrTrunc(fields, sizeTy), b.getSize(blk * numFields)));
        }
        FilterState state;
        state.inputOffset = inputOffsetPhi;
        state.outputOffset = outputOffsetPhi;
        state.pendingItems = pendingItemsPhi;
        state.pendingData.assign(pendingDataPhi.begin(), pendingDataPhi.end());
        afterRuns = copyRuns(b, boundaryWords, nonEmpty, state);
        copyRunsEnd = b.GetInsertBlock();
        b.CreateBr(strideDone);
    }
    b.SetInsertPoint(emptyStride);
    Value * const emptyInputOffset = b.CreateAdd(inputOffsetPhi, b.getSize(strideBlocks));
    b.CreateBr(strideDone);
    b.SetInsertPoint(fastStride);
    for (unsigned blk = 0; blk < strideBlocks; blk++) {
        Value * const in = b.CreateAdd(inputOffsetPhi, b.getSize(blk));
        Value * const out = b.CreateAdd(outputOffsetPhi, b.getSize(blk));
        const std::vector<Value *> source = streamutils::loadInputSelectionsBlock(b, mSources, in);
        for (unsigned i = 0; i < mStreamCount; i++) {
            storeOutputBlock(b, i, out, source[i]);
        }
    }
    Value * const fastInputOffset = b.CreateAdd(inputOffsetPhi, b.getSize(strideBlocks));
    Value * const fastOutputOffset = b.CreateAdd(outputOffsetPhi, b.getSize(strideBlocks));
    b.CreateBr(strideDone);
    b.SetInsertPoint(generalStride);
    SmallVector<Value *, 8> offsets(strideBlocks);
    SmallVector<Value *, 8> currentFieldMask(strideBlocks);
    SmallVector<Value *, 8> pendingFieldIdx(strideBlocks);
    const unsigned fieldMovementSteps = floor_log2(numFields);
    SmallVector<SmallVector<Value *, 8>, 8> fieldsToMove(strideBlocks, SmallVector<Value *, 4>(fieldMovementSteps));
    SmallVector<SmallVector<Value *, 8>, 8> combine(strideBlocks, SmallVector<Value *, 4>(fieldMovementSteps));
    SmallVector<Value *, 8> maskBlock(strideBlocks);
    SmallVector<Value *, 8> doesFit(strideBlocks);
    SmallVector<Value *, 8> updatedFieldIdx(strideBlocks);
    SmallVector<Value *, 8> pendingSpaceFilled(strideBlocks);
    SmallVector<Value *, 8> shftBack(strideBlocks);
    for (unsigned blk = 0; blk < strideBlocks; blk++) {
        Value * const extractionMask = b.loadInputStreamBlock("extractionMask", ZERO, inputOffset[blk]);
        maskBlock[blk] = extractionMask;
        Value * const fieldPopCounts = b.simd_popcount(mFW, extractionMask);
        // For each field determine the (partial) sum popcount of all fields up to and
        // including the current field.
        Value * const partialSum = b.hsimd_partial_sum(mFW, fieldPopCounts);
        Value * const newPendingItems = b.mvmd_extract(mFW, partialSum, numFields - 1);
        //
        // Now determine for each source field the output offset of the first bit.
        // Note that this depends on the number of pending bits.
        //
        Value * pendingOffset = b.CreateURem(pendingItems[blk], CFW);
        Value * splatPending = b.simd_fill(mFW, b.CreateZExtOrTrunc(pendingOffset, fwTy));
        pendingFieldIdx[blk] = b.CreateUDiv(pendingItems[blk], CFW);
        offsets[blk] = b.simd_add(mFW, b.mvmd_slli(mFW, partialSum, 1), splatPending);
        offsets[blk] = b.simd_and(offsets[blk], fwMaskSplat); // parallel URem fw

        //
        // Determine the relative field number for each output field.   Note that the total
        // number of fields involved is numFields + 1.   However, the first field always
        // be immediately combined into the current pending data field, so we calculate
        // field numbers for all subsequent fields, (the fields that receive overflow bits).
        Value * pendingSum = b.simd_add(mFW, partialSum, splatPending);
        Value * initialFieldNo = b.simd_srli(mFW, pendingSum, floor_log2(mFW));
        //
        // Each input field contains bits from at most two output fields.  After
        // rotatioh, overflow bits are at the beginning of the rotated field, while
        // bits for the current output field will be shifted by the offset.
        // Create a mask for selecting current field bits.
        currentFieldMask[blk] = b.simd_sllv(mFW, b.allOnes(), offsets[blk]);

        // Now compress the data fields, eliminating duplicate field numbers.
        // However, field number operations will sometimes produce a zero, for
        // fields that are not selected.  So we add 1 to field numbers first.
        Value * fieldNo = b.simd_add(mFW, initialFieldNo, oneSplat);
        assert (fieldNo->getType() == oneSplat->getType());
        // Now move bits back and combine to produce consecutive field numbers.
        Value * firstFieldNoSplat = b.simd_fill(mFW, b.mvmd_extract(mFW, fieldNo, 0));
        assert (firstFieldNoSplat->getType() == fieldNo->getType());
        Value * finalFieldNo = b.CreateAdd(firstFieldNoSplat, intSequence);
        assert (finalFieldNo->getType() == fieldNo->getType());
        for (unsigned step = 0; step < fieldMovementSteps; step++) {
            unsigned mov = 1UL << step;
            assert (finalFieldNo->getType() == fieldNo->getType());
            Value * fieldMovement = b.CreateSub(finalFieldNo, fieldNo);
            Value * movSplat = b.simd_fill(mFW, b.getIntN(mFW, mov));
            fieldsToMove[blk][step] = b.simd_eq(mFW, movSplat, b.simd_and(movSplat, fieldMovement));
            Value * receivingFields = b.mvmd_srli(mFW, fieldsToMove[blk][step], mov);
            Value * newFieldNos = b.simd_if(1, receivingFields, b.mvmd_srli(mFW, fieldNo, mov), fieldNo);
            newFieldNos = b.CreateBitCast(newFieldNos, fieldNo->getType());
            combine[blk][step] = b.simd_and(b.simd_eq(mFW, fieldNo, newFieldNos), receivingFields);
            assert (newFieldNos->getType() == fieldNo->getType());
            fieldNo = newFieldNos;
        }
        //
        // Finally combine the pendingOutput and outputField data.
        // (a) shift forward outputField data to fill the pendingOutput values.
        // (b) shift back outputField data to clear data added to pendingOutput.
        //
        // However, we may need to increment pendingFieldIndex if we previously
        // filled the field with the extracted firstField value.  The first
        // value of the fieldNo vector will be 0 or 1.
        // It is possible that pendingFieldIndex will reach the total number
        // of fields held in register.  mvmd_sll may not handle this if it
        // translates to an LLVM shl.
        Value * increment = b.CreateZExtOrTrunc(b.mvmd_extract(mFW, initialFieldNo, 0), fwTy);
        updatedFieldIdx[blk] = b.CreateAdd(pendingFieldIdx[blk], increment);
        pendingSpaceFilled[blk] = b.CreateICmpEQ(updatedFieldIdx[blk], numFieldConst);
        assert (numFieldConst->getType() == updatedFieldIdx[blk]->getType());
        shftBack[blk] = b.CreateSub(numFieldConst, updatedFieldIdx[blk]);
        //
        // Now determine the total amount of pending items and whether
        // the pending data all fits within the pendingOutput.
        Value * nextPendingItems = b.CreateAdd(pendingItems[blk], newPendingItems);
        doesFit[blk] = b.CreateICmpULT(nextPendingItems, BLOCK_WIDTH);
        assert (nextPendingItems->getType() == BLOCK_WIDTH->getType());
        pendingItems[blk+1] = b.CreateSelect(doesFit[blk], nextPendingItems, b.CreateSub(nextPendingItems, BLOCK_WIDTH));
        inputOffset[blk+1] = b.CreateAdd(inputOffset[blk], ONE);
        Value * nextOutputOffset = b.CreateAdd(outputOffset[blk], ONE);
        outputOffset[blk+1] = b.CreateSelect(doesFit[blk], outputOffset[blk], nextOutputOffset);
        // Update pending data, based on whether all data fits within the current block.
    }
    for (unsigned blk = 0; blk < strideBlocks; blk++) {
        // Now process the input data block of each stream in the input stream set.
        //
        // First load all the stream set blocks and the pending data.
        std::vector<Value *> sourceBlock = streamutils::loadInputSelectionsBlock(b, mSources, inputOffset[blk]);
        // A block with nothing to delete, in a stride with bits to delete.
        BasicBlock * shiftBlock = nullptr;
        BasicBlock * blockDone = nullptr;
        SmallVector<Value *, 16> shiftedPending(mStreamCount);
        const bool shiftBlocks = (mModes.shiftCopy == ShiftCopyMode::Block);
        if (shiftBlocks) {
            shiftBlock = b.CreateBasicBlock("shiftBlock");
            blockDone = b.CreateBasicBlock("blockDone");
            BasicBlock * const filterBlock = b.CreateBasicBlock("filterBlock", blockDone);
            b.CreateCondBr(b.bitblock_any(b.simd_not(maskBlock[blk])), filterBlock, shiftBlock);
            b.SetInsertPoint(shiftBlock);
            const BlockRotation rotation(b, mFW, pendingItems[blk]);
            for (unsigned i = 0; i < mStreamCount; i++) {
                const auto parts = rotation.split(b, sourceBlock[i]);
                storeOutputBlock(b, i, outputOffset[blk], b.simd_or(pendingData[i], parts.first));
                shiftedPending[i] = b.bitCast(parts.second);
            }
            shiftBlock = b.GetInsertBlock();
            b.CreateBr(blockDone);
            b.SetInsertPoint(filterBlock);
        }
        if (mModes.fuseFieldCompress) {
            //  the selected bits of each field, moved to its low end (as FieldCompressKernel does)
            BasicBlock * extractBlock = nullptr;
            BasicBlock * extractDone = nullptr;
            BasicBlock * unchanged = nullptr;
            const bool checkEachBlock = mModes.checkEachBlock && !shiftBlocks;
            if (checkEachBlock) {
                // (a block with nothing to delete is taken as it is, as FieldCompressKernel's fast path)
                extractBlock = b.CreateBasicBlock("extractBlock");
                extractDone = b.CreateBasicBlock("extractDone");
                unchanged = b.GetInsertBlock();
                b.CreateCondBr(b.bitblock_any(b.simd_not(maskBlock[blk])), extractBlock, extractDone);
                b.SetInsertPoint(extractBlock);
            }
            // (together, so that the mask's own work is done once: idisa_builder.cpp)
            std::vector<Value *> extracted = extractFields(b, sourceBlock, maskBlock[blk]);
            if (checkEachBlock) {
                for (unsigned i = 0; i < mStreamCount; i++) {
                    extracted[i] = b.CreateBitCast(extracted[i], sourceBlock[i]->getType());
                }
                BasicBlock * const extractEnd = b.GetInsertBlock();
                b.CreateBr(extractDone);
                b.SetInsertPoint(extractDone);
                for (unsigned i = 0; i < mStreamCount; i++) {
                    PHINode * const phi = b.CreatePHI(sourceBlock[i]->getType(), 2);
                    phi->addIncoming(sourceBlock[i], unchanged);
                    phi->addIncoming(extracted[i], extractEnd);
                    sourceBlock[i] = phi;
                }
            } else {
                sourceBlock = extracted;
            }
        }
        // Now separate the bits of each field into ones that go into the current field
        // and ones that go into the overflow field.   Extract the first field separately,
        // and then shift and combine subsequent fields.
        SmallVector<Value *, 16> pendingOutput(mStreamCount);
        SmallVector<Value *, 16> outputFields(mStreamCount);
        for (unsigned i = 0; i < mStreamCount; i++) {
            Value * alignedBits = b.simd_rotl(mFW, sourceBlock[i], offsets[blk]);
            Value * currentFieldBits = b.simd_and(alignedBits, currentFieldMask[blk]);
            Value * nextFieldBits = b.simd_xor(currentFieldBits, alignedBits);
            Value * firstField = b.mvmd_extract(mFW, currentFieldBits, 0);
            Value * vec1 = b.CreateInsertElement(zeroSplat, firstField, pendingFieldIdx[blk]);
            pendingOutput[i] = b.simd_or(pendingData[i], vec1);
            // shift back currentFieldBits to combine with nextFieldBits.
            outputFields[i] = b.simd_or(b.mvmd_srli(mFW, currentFieldBits, 1), nextFieldBits);
        }
        // Now compress the data fields, eliminating duplicate field numbers.
        for (unsigned step = 0; step < fieldMovementSteps; step++) {
            unsigned mov = 1 << step;
            for (unsigned i = 0; i < mStreamCount; i++) {
                Value * unmoved = b.simd_and(outputFields[i], combine[blk][step]);
                Value * data_to_move = b.simd_and(outputFields[i], fieldsToMove[blk][step]);
                Value * fields_back = b.mvmd_srli(mFW, data_to_move, mov);
                Value * cleared = b.simd_xor(outputFields[i], data_to_move);
                outputFields[i] = b.simd_or(fields_back, b.simd_or(unmoved, cleared));
            }
        }
        //
        // Finally combine the pendingOutput and outputField data.
        // (a) shift forward outputField data to fill the pendingOutput values.
        // (b) shift back outputField data to clear data added to pendingOutput.
        //
        for (unsigned i = 0; i < mStreamCount; i++) {
            Value * shiftedField = b.mvmd_sll(mFW, outputFields[i], updatedFieldIdx[blk]);
            Value * outputFwd = b.fwCast(mFW, shiftedField);
            shiftedField = b.CreateSelect(pendingSpaceFilled[blk], zeroSplat, outputFwd);
            pendingOutput[i] = b.simd_or(pendingOutput[i], shiftedField);
            outputFields[i] = b.mvmd_srl(mFW, outputFields[i], shftBack[blk]);
        }
        //
        // Write the pendingOutput data to outputStream.
        // Note: this data may be overwritten later, but we avoid branching.
        for (unsigned i = 0; i < mStreamCount; i++) {
            storeOutputBlock(b, i, outputOffset[blk], pendingOutput[i], b.CreateNot(doesFit[blk]));
        }
        for (unsigned i = 0; i < mStreamCount; i++) {
            pendingData[i] = b.bitCast(b.CreateSelect(doesFit[blk], pendingOutput[i], outputFields[i]));
        }
        if (shiftBlocks) {
            BasicBlock * const filterEnd = b.GetInsertBlock();
            b.CreateBr(blockDone);
            b.SetInsertPoint(blockDone);
            for (unsigned i = 0; i < mStreamCount; i++) {
                PHINode * const phi = b.CreatePHI(pendingData[i]->getType(), 2);
                phi->addIncoming(shiftedPending[i], shiftBlock);
                phi->addIncoming(pendingData[i], filterEnd);
                pendingData[i] = phi;
            }
        }
    }
    BasicBlock * const generalStrideEnd = b.GetInsertBlock();
    b.CreateBr(strideDone);
    //
    // Prepare Phi nodes for the next stride: from the fast path (no pending
    // items, no pending data), the empty path (all as before the stride) or the
    // general one.
    //
    b.SetInsertPoint(strideDone);
    PHINode * const nextPendingItems = b.CreatePHI(fwTy, 3);
    nextPendingItems->addIncoming(ConstantInt::get(fwTy, 0), fastStride);
    nextPendingItems->addIncoming(pendingItemsPhi, emptyStride);
    nextPendingItems->addIncoming(pendingItems[strideBlocks], generalStrideEnd);
    PHINode * const nextInputOffset = b.CreatePHI(sizeTy, 3);
    nextInputOffset->addIncoming(fastInputOffset, fastStride);
    nextInputOffset->addIncoming(emptyInputOffset, emptyStride);
    nextInputOffset->addIncoming(inputOffset[strideBlocks], generalStrideEnd);
    PHINode * const nextOutputOffset = b.CreatePHI(sizeTy, 3);
    nextOutputOffset->addIncoming(fastOutputOffset, fastStride);
    nextOutputOffset->addIncoming(outputOffsetPhi, emptyStride);
    nextOutputOffset->addIncoming(outputOffset[strideBlocks], generalStrideEnd);
    for (unsigned i = 0; i < mStreamCount; i++) {
        PHINode * const next = b.CreatePHI(pendingDataPhi[i]->getType(), 3);
        next->addIncoming(Constant::getNullValue(pendingDataPhi[i]->getType()), fastStride);
        next->addIncoming(pendingDataPhi[i], emptyStride);
        next->addIncoming(pendingData[i], generalStrideEnd);
        pendingData[i] = next;
    }
    if (shiftStride) {
        nextPendingItems->addIncoming(pendingItemsPhi, shiftStride);
        nextInputOffset->addIncoming(shiftInputOffset, shiftStride);
        nextOutputOffset->addIncoming(shiftOutputOffset, shiftStride);
        for (unsigned i = 0; i < mStreamCount; i++) {
            cast<PHINode>(pendingData[i])->addIncoming(shiftPending[i], shiftStride);
        }
    }
    if (copyRunsEnd) {
        nextPendingItems->addIncoming(afterRuns.pendingItems, copyRunsEnd);
        nextInputOffset->addIncoming(afterRuns.inputOffset, copyRunsEnd);
        nextOutputOffset->addIncoming(afterRuns.outputOffset, copyRunsEnd);
        for (unsigned i = 0; i < mStreamCount; i++) {
            cast<PHINode>(pendingData[i])->addIncoming(b.bitCast(afterRuns.pendingData[i]), copyRunsEnd);
        }
    }
    pendingItems[strideBlocks] = nextPendingItems;
    outputOffset[strideBlocks] = nextOutputOffset;
    pendingItemsPhi->addIncoming(nextPendingItems, strideDone);
    inputOffsetPhi->addIncoming(nextInputOffset, strideDone);
    outputOffsetPhi->addIncoming(nextOutputOffset, strideDone);
    for (unsigned i = 0; i < mStreamCount; i++) {
        pendingDataPhi[i]->addIncoming(pendingData[i], strideDone);
    }
    //
    // Now continue the loop if there are more blocks to process.
    Value * moreToDo = b.CreateICmpNE(nextInputOffset, numOfBlocks);
    b.CreateCondBr(moreToDo, segmentLoop, segmentDone);

    b.SetInsertPoint(segmentDone);
    if (mModes.state == FilterStateMode::Parallel) {
        Value * const lastBlocks = b.CreateAlignedAllocaAtEntryPoint(b.getBitBlockType(), b.getBitBlockWidth() / 8, b.getSize(mStreamCount));
        for (unsigned i = 0; i < mStreamCount; i++) {
            b.CreateBlockAlignedStore(pendingData[i], b.CreateGEP(b.getBitBlockType(), lastBlocks, b.getSize(i)));
        }
        Value * const from = b.CreateZExtOrTrunc(pendingItemCount, sizeTy);
        Value * const to = b.CreateZExtOrTrunc(pendingItems[strideBlocks], sizeTy);
        // The first block: filled, or also the last.
        Value * const onlyOne = b.CreateIsNull(outputOffset[strideBlocks]);
        writeOwnBits(b, b.CreateSelect(onlyOne, lastBlocks, mFirstBlocks), ZERO, from,
                     b.CreateSelect(onlyOne, to, b.getSize(b.getBitBlockWidth())));
        b.CreateCondBr(onlyOne, segmentExit, writePartialData);
        b.SetInsertPoint(writePartialData);
        writeOwnBits(b, lastBlocks, outputOffset[strideBlocks], ZERO, to);
        b.CreateBr(segmentExit);
        b.SetInsertPoint(segmentExit);
        return;
    }
    if (mModes.state == FilterStateMode::Kernel) {
        for (unsigned i = 0; i < mStreamCount; i++) {
            b.setScalarField("pendingOutputBlock_" + std::to_string(i), pendingData[i]);
        }
    }
    // It's possible that we'll perfectly fill the last block of data on the
    // last iteration of the loop. If we arbritarily write the pending data,
    // this could end up incorrectly overwriting unprocessed data with 0s.
    Value * const hasMore = b.CreateICmpNE(pendingItems[strideBlocks], ZERO);
    b.CreateLikelyCondBr(hasMore, writePartialData, segmentExit);

    b.SetInsertPoint(writePartialData);
    for (unsigned i = 0; i < mStreamCount; i++) {
        storeOutputBlock(b, i, outputOffset[strideBlocks], pendingData[i]);
    }
    b.CreateBr(segmentExit);

    b.SetInsertPoint(segmentExit);
}

ByteFilterByMaskKernel::ByteFilterByMaskKernel(LLVMTypeSystemInterface & b, StreamSet * const byteStream, StreamSet * const filter, StreamSet * const output, Scalar * streamOffset)
: MultiBlockKernel(b, [&]() {
    std::string tmp;
    raw_string_ostream nm(tmp);
    nm << "ByteFilterByMask" << output->getNumElements() << 'x' << byteStream->getFieldWidth();
    if (streamOffset) {
        nm << 'S';
    }
    nm.flush();
    return tmp;
}(),
{Binding{"byteStream", byteStream}, Binding{"filter", filter}},
{Binding{"output", output, PopcountOf("filter"), EmptyWriteOverflow()}}, {}, {}, {}) {
    assert (byteStream->getFieldWidth() == output->getFieldWidth());
    if (streamOffset) {
        mInputScalars.emplace_back("offset", streamOffset);
    }
}

void ByteFilterByMaskKernel::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    BasicBlock * entry = b.GetInsertBlock();
    BasicBlock * packLoop = b.CreateBasicBlock("packLoop");
    BasicBlock * packFinalize = b.CreateBasicBlock("packFinalize");

    ConstantInt * const sz_ZERO = b.getSize(0);
    ConstantInt * const sz_ONE = b.getSize(1);

    const auto fieldWidth = getInputStreamSet(0)->getFieldWidth();

    StreamSet * const output = getOutputStreamSet(0);
    if (LLVM_UNLIKELY(output->getFieldWidth() != fieldWidth)) {
        report_fatal_error(Twine{getName(), ": input field width does not match output field width"});
    }

    const auto numOutputElements = output->getNumElements();
    const auto numInputElements = getInputStreamSet(0)->getNumElements();
    if (numOutputElements > numInputElements) {
        report_fatal_error(Twine{getName(), ": number of output streams exceeds the input streamset size"});
    }

    const auto fieldsPerBlock = (b.getBitBlockWidth() / fieldWidth);

    ConstantInt * const BLOCK_WIDTH_MASK = b.getSize(b.getBitBlockWidth() - 1);

    ConstantInt * const FIELD_WIDTH_MASK = b.getSize(fieldWidth - 1);

    ConstantInt * const LOG_2_FIELD_WIDTH = b.getSize(floor_log2(fieldWidth));

    ConstantInt * const FIELDS_PER_BLOCK = b.getSize(fieldsPerBlock);

    ConstantInt * const FIELDS_PER_BLOCK_MASK = b.getSize(fieldsPerBlock - 1);

    ConstantInt * const LOG_2_FIELDS_PER_BLOCK = b.getSize(floor_log2(fieldsPerBlock));

    FixedVectorType * dataVecTy = b.fwVectorType(fieldWidth);

    Value * initToWritePos = b.getProducedItemCount("output");

    if (numInputElements == 1) {

        assert (numOutputElements == 1);

        Value * const totalBlocks = b.CreateMul(numOfStrides, b.getSize(fieldWidth));
        Value * const baseDataPtr = b.getInputStreamPackPtr("byteStream", sz_ZERO, sz_ZERO);
        assert (fieldWidth <= b.getBitBlockWidth());
        const auto popCountSize = b.getBitBlockWidth() / fieldWidth;

        Value * const baseFilterPtr = b.getInputStreamPackPtr("filter", sz_ZERO, sz_ZERO);

        b.CreateBr(packLoop);

        b.SetInsertPoint(packLoop);
        PHINode * blockOffsetPhi = b.CreatePHI(b.getSizeTy(), 2);
        blockOffsetPhi->addIncoming(sz_ZERO, entry);
        PHINode * const toWritePosPhi = b.CreatePHI(b.getSizeTy(), 2);
        toWritePosPhi->addIncoming(initToWritePos, entry);

        Value * filter = nullptr;
        if (popCountSize < 8) {
            const auto packsPerByte = (8 / popCountSize);
            assert (packsPerByte > 1);
            Value * pos = b.CreateLShr(blockOffsetPhi, b.getSize(floor_log2(packsPerByte)));
            filter = b.CreateAlignedLoad(b.getInt8Ty(), b.CreateGEP(b.getInt8Ty(), baseFilterPtr, pos), 1);
            filter = b.CreateZExt(filter, b.getSizeTy());
            Value * off = b.CreateAnd(blockOffsetPhi, b.getSize(packsPerByte - 1));
            filter = b.CreateLShr(filter, b.CreateShl(off, b.getSize(floor_log2(popCountSize))));
            filter = b.CreateAnd(filter, b.getSize((1UL << popCountSize) - 1UL));
        } else {
            IntegerType * const popCountTy = b.getIntNTy(popCountSize);
            filter = b.CreateAlignedLoad(popCountTy, b.CreateGEP(popCountTy, baseFilterPtr, blockOffsetPhi), popCountSize / 8);
        }

        Value * const data = b.CreateAlignedLoad(dataVecTy, b.CreateGEP(dataVecTy, baseDataPtr, blockOffsetPhi), b.getBitBlockWidth() / 8);
        Value * const compressed = b.mvmd_compress(fieldWidth, data, filter);
        b.writeRawOutputPointer("output", toWritePosPhi, compressed);
        Value * const elementPopCount = b.CreatePopcount(filter);
        Value * toWritePos = b.CreateAdd(toWritePosPhi, b.CreateZExt(elementPopCount, b.getSizeTy()));

        Value * nextBlk = b.CreateAdd(blockOffsetPhi, sz_ONE);
        blockOffsetPhi->addIncoming(nextBlk, packLoop);

        toWritePosPhi->addIncoming(toWritePos, packLoop);
        Value * moreToDo = b.CreateICmpNE(nextBlk, totalBlocks);

        b.CreateCondBr(moreToDo, packLoop, packFinalize);

        b.SetInsertPoint(packFinalize);

    } else {

        Value * baseStreamIndex = nullptr;
        if (b.hasScalarField("offset")) {
            baseStreamIndex = b.getScalarField("offset");
            if (AssertionIsEnabled(codegen::KernelAsserts)) {
                Value * const maxElem = b.CreateAdd(baseStreamIndex, b.getSize(numOutputElements));
                Value * valid = b.CreateICmpULE(maxElem, b.getSize(numInputElements));
                b.CreateAssert(valid, "%s: stream index plus output streamset size exceeds input streamset size",
                               b.GetString(getName()), baseStreamIndex, b.getSize(numOutputElements), b.getSize(numInputElements));
            }
        }

        Value * initialPosition = b.CreateAnd(initToWritePos, BLOCK_WIDTH_MASK);
        Value * initialPackIndex = b.CreateLShr(initialPosition, LOG_2_FIELDS_PER_BLOCK);

        SmallVector<Value *, 32> pending(numOutputElements);
        SmallVector<PHINode *, 32> pendingPhi(numOutputElements);

        Constant * ZERO_VEC = ConstantVector::getNullValue(dataVecTy);

        for (unsigned i = 0; i < numOutputElements; ++i) {
            Value * streamIndex = b.getSize(i);
            Value * ptr = b.getOutputStreamPackPtr("output", streamIndex, initialPackIndex, sz_ZERO);
            pending[i] = b.CreateAlignedLoad(dataVecTy, ptr, b.getBitBlockWidth() / 8);
        }

        b.CreateBr(packLoop);

        b.SetInsertPoint(packLoop);
        PHINode * blockOffsetPhi = b.CreatePHI(b.getSizeTy(), 2);
        blockOffsetPhi->addIncoming(sz_ZERO, entry);

        PHINode * const shiftPhi = b.CreatePHI(b.getSizeTy(), 2);
        shiftPhi->addIncoming(initialPosition, entry);

        PHINode * const packIndexPhi = b.CreatePHI(b.getSizeTy(), 2);
        packIndexPhi->addIncoming(initialPackIndex, entry);

        for (unsigned i = 0; i < numOutputElements; ++i) {
            PHINode * pPhi = b.CreatePHI(dataVecTy, 2);
            pPhi->addIncoming(pending[i], entry);
            pendingPhi[i] = pPhi;
            pending[i] = pPhi;
        }

        Value * filterVec = b.loadInputStreamBlock("filter", sz_ZERO, blockOffsetPhi);

        VectorType * popVecTy = FixedVectorType::get(b.getIntNTy(b.getBitBlockWidth() / fieldWidth), fieldWidth);

        filterVec = b.CreateBitCast(filterVec, popVecTy);

        SmallVector<Value *, 65> shiftVal(fieldWidth + 1);
        SmallVector<Value *, 65> fieldPackIndex(fieldWidth + 1);

        SmallVector<Value *, 64> filterElem(fieldWidth);
        SmallVector<Value *, 64> leftShift(fieldWidth);
        SmallVector<Value *, 64> packIndex(fieldWidth);
        SmallVector<Value *, 64> blockIndex(fieldWidth);
        SmallVector<Value *, 64> rightShift(fieldWidth);
        SmallVector<Value *, 64> keepCurrentPending(fieldWidth);


        for (unsigned i = 0; i < numOutputElements; ++i) {

            ConstantInt * outputStreamIndex = b.getSize(i);
            Value * inputStreamIndex = outputStreamIndex;
            if (baseStreamIndex) {
                inputStreamIndex = b.CreateAdd(outputStreamIndex, baseStreamIndex);
            }

            shiftVal[0] = shiftPhi;
            fieldPackIndex[0] = packIndexPhi;

            for (unsigned j = 0; j < fieldWidth; ++j) {
                if (i == 0) {
                    filterElem[j] = b.CreateExtractElement(filterVec, b.getInt32(j));
                    Value * const elementPopCount = b.CreateZExt(b.CreatePopcount(filterElem[j]), b.getSizeTy());
                    leftShift[j] = b.CreateAnd(shiftVal[j], FIELDS_PER_BLOCK_MASK);
                    packIndex[j] = b.CreateAnd(fieldPackIndex[j], FIELD_WIDTH_MASK);
                    blockIndex[j] = b.CreateLShr(fieldPackIndex[j], LOG_2_FIELD_WIDTH);
                    rightShift[j] = b.CreateSub(FIELDS_PER_BLOCK, leftShift[j]);
                    Value * nextShiftVal = b.CreateAdd(shiftVal[j], elementPopCount);
                    Value * nextPackIndex = b.CreateLShr(nextShiftVal, LOG_2_FIELDS_PER_BLOCK);
                    keepCurrentPending[j] = b.CreateICmpEQ(fieldPackIndex[j], nextPackIndex);
                    fieldPackIndex[j + 1] = nextPackIndex;
                    shiftVal[j + 1] = nextShiftVal;
                }
                Value * const data = b.loadInputStreamPack("byteStream", inputStreamIndex, b.getSize(j), blockOffsetPhi);
                Value * const compressed = b.mvmd_compress(fieldWidth, data, filterElem[j]);
                Value * lshiftVal = b.mvmd_sll(fieldWidth, compressed, leftShift[j]);
                Value * toWriteVal = b.CreateOr(pending[i], lshiftVal);
                b.storeOutputStreamPack("output", outputStreamIndex, packIndex[j], blockIndex[j], toWriteVal);
                Value * rshiftVal = b.mvmd_srl(fieldWidth, compressed, rightShift[j]);
                rshiftVal = b.CreateSelect(b.CreateICmpNE(leftShift[j], sz_ZERO), rshiftVal, ZERO_VEC);
                pending[i] = b.CreateSelect(keepCurrentPending[j], toWriteVal, rshiftVal);
            }
        }

        for (unsigned i = 0; i < numOutputElements; ++i) {
            pendingPhi[i]->addIncoming(pending[i], packLoop);
        }

        packIndexPhi->addIncoming(fieldPackIndex[fieldWidth], packLoop);

        shiftPhi->addIncoming(shiftVal[fieldWidth], packLoop);

        Value * nextBlk = b.CreateAdd(blockOffsetPhi, sz_ONE);
        blockOffsetPhi->addIncoming(nextBlk, packLoop);

        Value * moreToDo = b.CreateICmpNE(nextBlk, numOfStrides);

        b.CreateCondBr(moreToDo, packLoop, packFinalize);

        b.SetInsertPoint(packFinalize);
        Value * packIdx = b.CreateAnd(fieldPackIndex[fieldWidth], FIELD_WIDTH_MASK);
        Value * blkIdx = b.CreateLShr(fieldPackIndex[fieldWidth], LOG_2_FIELD_WIDTH);
        for (unsigned i = 0; i < numOutputElements; ++i) {
            b.storeOutputStreamPack("output", b.getSize(i), packIdx, blkIdx, pending[i]);
        }



    }


}

}
