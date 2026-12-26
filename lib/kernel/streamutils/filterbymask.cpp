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

using ShiftCopyMode = BitFilterModes::ShiftCopy;
static cl::opt<ShiftCopyMode> FilterShiftCopyOption("filter-shift-copy", cl::Hidden, cl::init(ShiftCopyMode::None),
    cl::desc("FilterByMask of bit streams: copying of all-ones parts of the mask by a shift where the output is not aligned (default: window)"),
    cl::values(clEnumValN(ShiftCopyMode::None, "none", "filtered as other parts"),
               clEnumValN(ShiftCopyMode::Window, "window", "windows of all ones")),
    cl::cat(codegen::StreamKernelOptions));

static cl::opt<unsigned> FilterRunCopyOption("filter-run-copy", cl::Hidden, cl::init(0),
    cl::desc("FilterByMask of bit streams: copy the runs of 1s one by one in windows with at most this many runs in 512 positions (0: never; default: 0 with fewer than 8 streams, otherwise 4, or 8 on NEON)"),
    cl::cat(codegen::StreamKernelOptions));

static cl::opt<unsigned> FilterRunRecheckOption("filter-run-recheck", cl::Hidden, cl::init(0),
    cl::desc("FilterByMask of bit streams, with filter-run-copy: after a window with too many runs to copy them one by one, do not count the runs of this many windows (default: 3)"),
    cl::cat(codegen::StreamKernelOptions));

static cl::opt<unsigned> FilterShiftPartsOption("filter-shift-parts", cl::Hidden, cl::init(0),
    cl::desc("FilterByMask of bit streams, with filter-run-copy: in windows with few runs, copy stretches of blocks of all ones of at least this many positions by a shift (0: never; default: 512)"),
    cl::cat(codegen::StreamKernelOptions));

static cl::opt<unsigned> FilterWindowOption("filter-window", cl::Hidden, cl::init(2048),
    cl::desc("FilterByMask of bit streams: the number of mask positions for which a mode is chosen, 512, 1024, 2048 or 4096; at least a block (default: 4096 with 8 streams or more, otherwise 2048)"),
    cl::cat(codegen::StreamKernelOptions));

using FilterJoin = BitFilterModes::Join;
static cl::opt<FilterJoin> FilterJoinOption("filter-join", cl::Hidden, cl::init(FilterJoin::Vector),
    cl::desc("FilterByMask of bit streams: how the selected bits of the fields are joined (default: words with blocks of up to 256 bits, otherwise vector)"),
    cl::values(clEnumValN(FilterJoin::Vector, "vector", "a block at a time, by moves of fields"),
               clEnumValN(FilterJoin::Words, "words", "a 64-bit word at a time, appended to the output")),
    cl::cat(codegen::StreamKernelOptions));

using FilterStateMode = BitFilterModes::State;
static cl::opt<FilterStateMode> FilterStateOption("filter-state", cl::Hidden, cl::init(FilterStateMode::Kernel),
    cl::desc("FilterByMask of bit streams: where the items of the last, partly filled output block are kept between segments (default: kernel)"),
    cl::values(clEnumValN(FilterStateMode::Kernel, "kernel", "in the state of the kernel"),
               clEnumValN(FilterStateMode::Parallel, "parallel", "in the output streams, segments being processed in parallel")),
    cl::cat(codegen::StreamKernelOptions));

// The modes for a number of bit streams, unless options give others.  They are chosen by the time
// that they add on some masks and save on others (doc/working/filter-by-mask.md): with 8 streams
// and more, those for few runs of 1s add nearly nothing; with fewer, only the shift-copy of windows
// with nothing to delete is used.
static BitFilterModes bitFilterModes(const unsigned blockWidth, const unsigned streamCount, const unsigned fieldWidth, const bool inputsFieldCompressed) {
#ifdef PARABIX_ARM_TARGET
    constexpr unsigned RunsIn512Positions = 8;
#else
    constexpr unsigned RunsIn512Positions = 4;
#endif
    // (With 512-bit blocks the join by words adds more time on sparse masks than it saves on others.)
    const bool joinWords = (blockWidth <= 256);
    BitFilterModes modes;
    modes.fuseFieldCompress = !inputsFieldCompressed;
    // (The modes have been measured with 64-bit fields only.)
    if (fieldWidth == 64) {
        modes.shiftCopy = ShiftCopyMode::Window;
        modes.join = joinWords ? FilterJoin::Words : FilterJoin::Vector;
        if (streamCount >= 8) {
            modes.window = 4096;
            modes.runCopy = RunsIn512Positions;
            modes.runRecheck = 3;
            modes.shiftParts = 512;
        }
    }
    auto choose = [](auto & mode, auto & option) {
        if (option.getNumOccurrences() > 0) mode = option;
    };
    choose(modes.shiftCopy, FilterShiftCopyOption);
    choose(modes.runCopy, FilterRunCopyOption);
    choose(modes.runRecheck, FilterRunRecheckOption);
    choose(modes.shiftParts, FilterShiftPartsOption);
    choose(modes.window, FilterWindowOption);
    modes.state = FilterStateOption;
    // (With parallel segments, where a block is stored depends on the block.)
    choose(modes.join, FilterJoinOption);
    if (fieldWidth != 64 || modes.state == FilterStateMode::Parallel) modes.join = FilterJoin::Vector;
    // Bits already moved within their fields are not at the positions of the mask.
    if (inputsFieldCompressed) modes.runCopy = 0;
    if (modes.runCopy == 0) {
        modes.shiftParts = 0;
        modes.runRecheck = 0;
    }
    return modes;
}

static cl::opt<bool> ElemFilter("ElemFilter", cl::desc("Use ElemFilter in place of byte filter by mask"), cl::init(true), cl::cat(codegen::StreamKernelOptions));

static cl::opt<bool> ElemCopyOption("filter-elem-copy", cl::Hidden, cl::init(true),
    cl::desc("FilterByMask of a stream of bytes or wider elements: copy the elements of a block of the mask of all ones, without compression (default: true)"), cl::cat(codegen::StreamKernelOptions));
static cl::opt<bool> ElemSmallPacksOption("filter-elem-small-packs", cl::Hidden, cl::init(true),
    cl::desc("FilterByMask of a stream of elements of which a pack has fewer than 8 (64 bits on AVX2, 32 and 64 bits on NEON): by ElemFilterKernel, which skips the parts of the mask with no 1s (default: true)"), cl::cat(codegen::StreamKernelOptions));
static cl::opt<bool> ElemTableOption("filter-elem-table", cl::Hidden, cl::init(false),
    cl::desc("FilterByMask of a stream of 8 or 16-bit elements: compress 8 elements at a time, by a shuffle from a table indexed by a byte of the mask (default: on NEON, and with 256-bit blocks on x86)"), cl::cat(codegen::StreamKernelOptions));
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


// FilterByMask of one stream of 8 or 16-bit elements, 8 elements at a time: a table indexed by a
// byte of the mask gives the shuffle that moves the selected ones together.
class ElemTableFilterKernel final  : public MultiBlockKernel {
public:
    ElemTableFilterKernel(LLVMTypeSystemInterface & ts, StreamSet * mask, StreamSet * source, StreamSet * filtered);
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfStrides) override;
private:
    const unsigned mElemWidth;
};

// FilterByMask of streams of bytes or wider elements: the streams of source from streamOffset on.
static void filterElementsByMask(PipelineBuilder & P, StreamSet * mask, StreamSet * source, StreamSet * output, unsigned streamOffset) {
    // ElemFilterKernel is for a single stream (the packs that it writes at any item position
    // would cross into another stream's block).  It takes a byte of the mask at least at a time.
    const auto elemsPerPack = P.getTypeSystem().getBitBlockWidth() / source->getFieldWidth();
#ifdef PARABIX_ARM_TARGET
    const bool tableByDefault = true;
#else
    // (With 512-bit blocks one instruction compresses a pack.)
    const bool tableByDefault = (P.getTypeSystem().getBitBlockWidth() == 256);
#endif
    const bool useTable = (ElemTableOption.getNumOccurrences() > 0) ? ElemTableOption : tableByDefault;
    if (RunFilterBytes && (source->getNumElements() == 1) && (source->getFieldWidth() == 8)) {
        RunFilter(P, mask, source, output);
    } else if (ElemFilter && useTable && (source->getNumElements() == 1) && (source->getFieldWidth() <= 16)) {
        P.CreateKernelCall<ElemTableFilterKernel>(mask, source, output);
    } else if (ElemFilter && (source->getNumElements() == 1) && (elemsPerPack >= 8 || ElemSmallPacksOption)) {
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
    unsigned bitStreams = 0;
    for (StreamSet * const output : bitOutputs) bitStreams += output->getNumElements();
    const BitFilterModes modes = bitFilterModes(P.getTypeSystem().getBitBlockWidth(), bitStreams, options.fieldWidth, options.inputsFieldCompressed);
    P.CreateKernelCall<StreamCompressKernel>(mask, bitInputs, bitOutputs, modes, options.fieldWidth);
}

ElemTableFilterKernel::ElemTableFilterKernel(LLVMTypeSystemInterface & ts, StreamSet * mask, StreamSet * source, StreamSet * filtered)
: MultiBlockKernel(ts, "elemTableFilter_" + std::to_string(source->getFieldWidth()),
{Binding("mask", mask, FixedRate(1), Principal()),
 Binding("source", source)},
{Binding("filtered", filtered, PopcountOf("mask"), EmptyWriteOverflow())},
{}, {}, {}),
mElemWidth(source->getFieldWidth()) {}

// For each byte of a mask, the byte indexes of the selected ones of 8 elements, low ones first.
static GlobalVariable * elemCompressTable(KernelBuilder & b, const unsigned elemBytes) {
    Module * const m = b.getModule();
    const std::string name = "elem_compress_table_" + std::to_string(elemBytes);
    if (GlobalVariable * const table = m->getNamedGlobal(name)) return table;
    std::vector<uint8_t> bytes;
    for (unsigned mask = 0; mask < 256; mask++) {
        const size_t end = bytes.size() + 8 * elemBytes;
        for (unsigned i = 0; i < 8; i++) {
            if ((mask >> i) & 1) {
                for (unsigned j = 0; j < elemBytes; j++) bytes.push_back(i * elemBytes + j);
            }
        }
        bytes.resize(end, 0x80);   // (0 after them)
    }
    Constant * const init = ConstantDataArray::get(b.getContext(), bytes);
    GlobalVariable * const table = new GlobalVariable(*m, init->getType(), true, GlobalValue::PrivateLinkage, init, name);
    table->setAlignment(MaybeAlign(64));
    return table;
}

void ElemTableFilterKernel::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    IntegerType * const sizeTy = b.getSizeTy();
    IntegerType * const i64Ty = b.getInt64Ty();
    Type * const i8Ty = b.getInt8Ty();
    Constant * const ZERO = b.getSize(0);
    const unsigned elemBytes = mElemWidth / 8;
    const unsigned groupBytes = 8 * elemBytes;
    const unsigned wordsPerBlock = b.getBitBlockWidth() / 64;
    Type * const shuffleTy = FixedVectorType::get(i8Ty, 16);
    Type * const elemVecTy = b.fwVectorType(mElemWidth);
    GlobalVariable * const table = elemCompressTable(b, elemBytes);
    // (The indexes are less than 16, or 0x80 for a 0: the mode that needs nothing more than the shuffle.)
#ifdef PARABIX_ARM_TARGET
    const auto shuffleMode = IDISA::ShuffleMode::ZeroOnIndexOver;
#else
    const auto shuffleMode = IDISA::ShuffleMode::ZeroOnHighIndexBit;
#endif
    auto splat = [&](const uint64_t byte) { return b.getInt64(byte * 0x0101010101010101ULL); };
    // The bytes of 8 elements, or of their shuffle.
    auto loadGroup = [&](Value * const ptr) -> Value * {
        if (elemBytes == 2) return b.CreateAlignedLoad(shuffleTy, ptr, 1);
        Value * const low = b.CreateAlignedLoad(i64Ty, ptr, 1);
        return b.CreateBitCast(b.CreateInsertElement(Constant::getNullValue(FixedVectorType::get(i64Ty, 2)), low, b.getInt32(0)), shuffleTy);
    };
    auto storeGroup = [&](Value * v, Value * const ptr) {
        if (elemBytes == 1) v = b.CreateExtractElement(b.CreateBitCast(v, FixedVectorType::get(i64Ty, 2)), b.getInt32(0));
        b.CreateAlignedStore(v, ptr, 1);
    };

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const blockLoop = b.CreateBasicBlock("blockLoop");
    BasicBlock * const someSelected = b.CreateBasicBlock("someSelected");
    BasicBlock * const copyBlock = b.CreateBasicBlock("copyBlock");
    BasicBlock * const compressBlock = b.CreateBasicBlock("compressBlock");
    BasicBlock * const blockDone = b.CreateBasicBlock("blockDone");
    BasicBlock * const done = b.CreateBasicBlock("done");
    Value * const initialPos = b.getProducedItemCount("filtered");
    b.CreateBr(blockLoop);

    b.SetInsertPoint(blockLoop);
    PHINode * const blockNo = b.CreatePHI(sizeTy, 2);
    blockNo->addIncoming(ZERO, entry);
    PHINode * const outputPos = b.CreatePHI(sizeTy, 2);
    outputPos->addIncoming(initialPos, entry);
    Value * const mask = b.loadInputStreamBlock("mask", ZERO, blockNo);
    Value * const source = b.getInputStreamBlockPtr("source", ZERO, blockNo);
    b.CreateCondBr(b.bitblock_any(mask), someSelected, blockDone);

    b.SetInsertPoint(someSelected);
    b.CreateCondBr(b.bitblock_any(b.simd_not(mask)), compressBlock, copyBlock);

    // Nothing to delete: copy the packs of the block.
    b.SetInsertPoint(copyBlock);
    Value * const copyTo = b.getRawOutputPointer("filtered", outputPos);
    for (unsigned i = 0; i < mElemWidth; i++) {
        Value * const pack = b.CreateLoad(elemVecTy, b.CreateGEP(elemVecTy, source, b.getInt32(i)));
        b.CreateAlignedStore(pack, b.CreateGEP(elemVecTy, copyTo, b.getInt32(i)), 1);
    }
    Value * const copiedPos = b.CreateAdd(outputPos, b.getSize(b.getBitBlockWidth()));
    b.CreateBr(blockDone);

    b.SetInsertPoint(compressBlock);
    Value * pos = outputPos;
    for (unsigned k = 0; k < wordsPerBlock; k++) {
        Value * const word = b.mvmd_extract(64, mask, k);
        // The number of selected ones in each byte of the word, and then, by the multiplication,
        // in it and the bytes below it: the output positions of the 8 groups do not wait for
        // each other.  (At most 64, which fits in a byte.)
        Value * counts = b.CreateSub(word, b.CreateAnd(b.CreateLShr(word, 1), splat(0x55)));
        counts = b.CreateAdd(b.CreateAnd(counts, splat(0x33)), b.CreateAnd(b.CreateLShr(counts, 2), splat(0x33)));
        counts = b.CreateAnd(b.CreateAdd(counts, b.CreateLShr(counts, 4)), splat(0x0F));
        Value * const sums = b.CreateMul(counts, splat(0x01));
        Value * const wordTo = b.getRawOutputPointer("filtered", pos);
        for (unsigned g = 0; g < 8; g++) {
            Value * const byte = b.CreateAnd(b.CreateLShr(word, 8 * g), b.getInt64(0xFF));
            Value * const from = b.CreateGEP(i8Ty, source, b.getSize((k * 64 + g * 8) * elemBytes));
            Value * const shuffle = loadGroup(b.CreateGEP(i8Ty, table, b.CreateMul(byte, b.getInt64(groupBytes))));
            Value * to = wordTo;
            if (g > 0) {
                Value * const before = b.CreateAnd(b.CreateLShr(sums, 8 * (g - 1)), b.getInt64(0xFF));
                to = b.CreateGEP(i8Ty, wordTo, b.CreateMul(before, b.getInt64(elemBytes)));
            }
            storeGroup(b.mvmd_shuffle(8, loadGroup(from), shuffle, shuffleMode), to);
        }
        pos = b.CreateAdd(pos, b.CreateZExtOrTrunc(b.CreateLShr(sums, 56), sizeTy));
    }
    BasicBlock * const compressEnd = b.GetInsertBlock();
    b.CreateBr(blockDone);

    b.SetInsertPoint(blockDone);
    PHINode * const nextPos = b.CreatePHI(sizeTy, 3);
    nextPos->addIncoming(outputPos, blockLoop);
    nextPos->addIncoming(copiedPos, copyBlock);
    nextPos->addIncoming(pos, compressEnd);
    Value * const nextBlock = b.CreateAdd(blockNo, b.getSize(1));
    blockNo->addIncoming(nextBlock, blockDone);
    outputPos->addIncoming(nextPos, blockDone);
    b.CreateCondBr(b.CreateICmpNE(nextBlock, numOfStrides), blockLoop, done);
    b.SetInsertPoint(done);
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
                        if (ElemCopyOption) nm << "_copy";
                        nm.flush();
                        return tmp;
                    }(),
{Binding("mask", mask, FixedRate(1), Principal()),
 Binding("source", source)},
{Binding{"filtered", filtered, PopcountOf("mask"), EmptyWriteOverflow()}},
{}, {}, {}), mElemWidth(source->getFieldWidth()) {

}
void ElemFilterKernel::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    // The mask is taken in units: of a pack, or of a byte for packs of fewer than 8 elements.
    const unsigned packWidth = b.getBitBlockWidth()/mElemWidth;
    const unsigned maskWidth = std::max(packWidth, 8U);
    const unsigned packsPerUnit = maskWidth / packWidth;
    IntegerType * const sizeTy = b.getSizeTy();
    IntegerType * const maskTy = b.getIntNTy(maskWidth);
    IntegerType * const metaMaskTy = b.getIntNTy(b.getBitBlockWidth() / maskWidth);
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

    BasicBlock * someSelected = blockAtATimeLoop;
    BasicBlock * copyDone = nullptr;
    Value * copiedOutputPos = nullptr;
    if (ElemCopyOption) {
        // Nothing to delete: the packs of the block, to any item position.
        someSelected = b.CreateBasicBlock("someSelected", scanPackLoop);
        BasicBlock * const copyLoop = b.CreateBasicBlock("copyLoop", packsDone);
        b.CreateCondBr(b.CreateIsNull(metaMask), packsDone, someSelected);
        b.SetInsertPoint(someSelected);
        b.CreateCondBr(b.bitblock_any(b.simd_not(maskVector)), scanPackLoop, copyLoop);
        b.SetInsertPoint(copyLoop);
        constexpr unsigned PACKS = 8;
        PHINode * const packPhi = b.CreatePHI(sizeTy, 2);
        packPhi->addIncoming(ZERO, someSelected);
        Value * const copyPtr = b.getRawOutputPointer("filtered", blockOutputPosPhi);
        for (unsigned i = 0; i < PACKS; i++) {
            Value * const pack = b.CreateAdd(packPhi, b.getSize(i));
            Value * const elems = b.CreateLoad(elemVecTy, b.CreateGEP(elemVecTy, sourcePackPtr, pack));
            b.CreateAlignedStore(elems, b.CreateGEP(elemVecTy, copyPtr, pack), 1);
        }
        Value * const nextPack = b.CreateAdd(packPhi, b.getSize(PACKS));
        packPhi->addIncoming(nextPack, copyLoop);
        copiedOutputPos = b.CreateAdd(blockOutputPosPhi, b.getSize(b.getBitBlockWidth()));
        copyDone = copyLoop;
        b.CreateCondBr(b.CreateICmpNE(nextPack, b.getSize(mElemWidth)), copyLoop, packsDone);
    } else {
        b.CreateCondBr(b.CreateIsNull(metaMask), packsDone, scanPackLoop);
    }

    b.SetInsertPoint(scanPackLoop);
    PHINode * const metaMaskPhi = b.CreatePHI(metaMaskTy, 2);
    metaMaskPhi->addIncoming(metaMask, someSelected);
    PHINode * const outputPosPhi = b.CreatePHI(b.getSizeTy(), 2);
    outputPosPhi->addIncoming(blockOutputPosPhi, someSelected);

    Value * const nextNonEmptyMaskNo = b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(metaMaskPhi), sizeTy);
    Value * const mask = b.CreateLoad(maskTy, b.CreateGEP(maskTy, maskBasePtr, nextNonEmptyMaskNo));
    Value * newOutputPos = outputPosPhi;
    for (unsigned i = 0; i < packsPerUnit; i++) {
        Value * packMask = mask;
        Value * packNo = nextNonEmptyMaskNo;
        if (packsPerUnit > 1) {
            packMask = b.CreateTrunc(b.CreateLShr(mask, ConstantInt::get(maskTy, i * packWidth)), b.getIntNTy(packWidth));
            packNo = b.CreateAdd(b.CreateMul(nextNonEmptyMaskNo, b.getSize(packsPerUnit)), b.getSize(i));
        }
        Value * const newPack = b.CreateLoad(elemVecTy, b.CreateGEP(elemVecTy, sourcePackPtr, packNo));
        Value * const compressed = b.mvmd_compress(mElemWidth, newPack, packMask);
        b.CreateAlignedStore(compressed, b.getRawOutputPointer("filtered", newOutputPos), 1);
        newOutputPos = b.CreateAdd(newOutputPos, b.CreateZExtOrTrunc(b.CreatePopcount(packMask), sizeTy));
    }

    Value * const nextMetaMask = b.CreateResetLowestBit(metaMaskPhi, "nextMetaMask");
    metaMaskPhi->addIncoming(nextMetaMask, scanPackLoop);
    outputPosPhi->addIncoming(newOutputPos, scanPackLoop);
    b.CreateCondBr(b.CreateIsNull(nextMetaMask), packsDone, scanPackLoop);

    b.SetInsertPoint(packsDone);
    PHINode * const loopEndOutputPosPhi = b.CreatePHI(sizeTy, 2);
    loopEndOutputPosPhi->addIncoming(blockOutputPosPhi, blockAtATimeLoop);
    loopEndOutputPosPhi->addIncoming(newOutputPos, scanPackLoop);
    if (copyDone) loopEndOutputPosPhi->addIncoming(copiedOutputPos, copyDone);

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
    if (modes.fuseFieldCompress) signature += "_fused";
    if (modes.shiftCopy != ShiftCopyMode::None) signature += "_scw";
    if (modes.runCopy) signature += "_rc" + std::to_string(modes.runCopy);
    if (modes.runRecheck) signature += "_rr" + std::to_string(modes.runRecheck);
    if (modes.shiftParts) signature += "_sp" + std::to_string(modes.shiftParts);
    if (modes.join == FilterJoin::Words) signature += "_jw";
    if (modes.state != FilterStateMode::Kernel) signature += "_spar";
    return signature;
}

static unsigned windowBlocks(LLVMTypeSystemInterface & ts, const BitFilterModes & modes) {
    const unsigned window = std::min(modes.window, BitFilterModes::MaxWindow);
    return std::max(window / ts.getBitBlockWidth(), 1U);
}

// The state between windows, and between the blocks of a window.
enum FilterStateVar : unsigned {OutputOffset, PendingItems, PendingData};

static std::vector<LoopVar> filterStateVars(LLVMTypeSystemInterface & ts, const unsigned fieldWidth, const unsigned streamCount, const BitFilterModes & modes) {
    std::vector<LoopVar> vars{LoopVar("outputOffset", ts.getSizeTy()), LoopVar("pendingItems", ts.getIntNTy(fieldWidth))};
    for (unsigned i = 0; i < streamCount; i++) {
        vars.emplace_back("pendingData" + std::to_string(i), ts.getBitBlockType());
    }
    if (modes.runRecheck) {
        // (kept from the rest of the state by strideLogic)
        vars.emplace_back("uncountedWindows", ts.getSizeTy());
    }
    return vars;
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
: MultiStrideKernel(ts, "streamCompress" + std::to_string(FieldWidth) + streamCounts(compressedOutputs)
                    + modeSignature(modes)
                    + selectionSignature(sources) + "_w",
                    windowBlocks(ts, modes),
                    filterStateVars(ts, FieldWidth, totalStreamCount(compressedOutputs), modes))
, mFW(FieldWidth)
, mStreamCount(totalStreamCount(compressedOutputs))
, mModes(modes) {
    assert (streamutils::resultStreamCount(sources) == mStreamCount);
    mInputStreamSets.push_back(Bind("extractionMask", extractionMask, Principal()));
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
    } else {
        // Each segment writes only its own output bits (see writeOwnBits).
        addAttribute(Statefree());
    }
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

// For each of the n blocks of a window (at least one): state = body(block number, state).
std::vector<Value *> StreamCompressKernel::forEachBlock(KernelBuilder & b, Value * const n, const std::vector<Value *> & initial,
                                                        std::function<std::vector<Value *>(Value *, const std::vector<Value *> &)> body) {
    Constant * const ZERO = b.getSize(0);
    if (mMaxStrideBlocks == 1) return body(ZERO, initial);
    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const loop = b.CreateBasicBlock("blockLoop");
    BasicBlock * const done = b.CreateBasicBlock("blocksDone");
    b.CreateBr(loop);
    b.SetInsertPoint(loop);
    PHINode * const blk = b.CreatePHI(b.getSizeTy(), 2);
    blk->addIncoming(ZERO, entry);
    std::vector<PHINode *> phi(initial.size());
    for (unsigned i = 0; i < phi.size(); i++) {
        phi[i] = b.CreatePHI(initial[i]->getType(), 2);
        phi[i]->addIncoming(initial[i], entry);
    }
    std::vector<Value *> next = body(blk, std::vector<Value *>(phi.begin(), phi.end()));
    BasicBlock * const loopEnd = b.GetInsertBlock();
    for (unsigned i = 0; i < phi.size(); i++) {
        if (next[i]->getType() != phi[i]->getType()) next[i] = b.CreateBitCast(next[i], phi[i]->getType());
        phi[i]->addIncoming(next[i], loopEnd);
    }
    Value * const nextBlk = b.CreateAdd(blk, b.getSize(1));
    blk->addIncoming(nextBlk, loopEnd);
    b.CreateCondBr(b.CreateICmpNE(nextBlk, n), loop, done);
    b.SetInsertPoint(done);
    return next;
}

// The boundaries of the runs of 1s of a block of the mask: the first position of each run, and
// the first after it, within the block (a run that reaches the end of the block has no end).
static Value * runBoundaries(KernelBuilder & b, const unsigned fw, Value * const mask) {
    Value * const m = b.fwCast(fw, mask);
    Value * const carry = b.simd_srli(fw, b.mvmd_slli(fw, m, 1), fw - 1);
    return b.CreateXor(m, b.fwCast(fw, b.simd_or(b.simd_slli(fw, m, 1), carry)));
}

// Copy the runs of 1s of the n blocks of a window one by one, by a two-level scan of their
// boundaries: of an index of the 64-bit words that have any, and of those words.  A run that
// crosses into another block is copied as two.  There must be at least one.
std::vector<Value *> StreamCompressKernel::copyRuns(KernelBuilder & b, Value * const firstBlock, Value * const n, const std::vector<Value *> & initial) {
    IntegerType * const sizeTy = b.getSizeTy();
    const unsigned W = 64;
    const unsigned wordsPerBlock = b.getBitBlockWidth() / W;
    assert (sizeTy->getBitWidth() == W && mMaxStrideBlocks * wordsPerBlock <= W);
    Constant * const ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    Constant * const LOG_W = b.getSize(floor_log2(W));
    Constant * const LOG_BLOCK_WORDS = b.getSize(floor_log2(wordsPerBlock));
    Constant * const BLOCK_WIDTH = b.getSize(b.getBitBlockWidth());
    Constant * const BLOCK_MASK = b.getSize(b.getBitBlockWidth() - 1);
    Constant * const LOG_BLOCK = b.getSize(floor_log2(b.getBitBlockWidth()));

    // The index.  After the last boundary, the lowest bit of the index is "at" END, where there is
    // a sentinel: a boundary after every block.
    Constant * const END = b.getSize(W);
    Type * const vecTy = b.fwVectorType(W);
    Value * const boundaries = b.CreateAlignedAllocaAtEntryPoint(vecTy, b.getBitBlockWidth() / 8, b.getSize(W / wordsPerBlock + 1));
    Value * const nonEmpty = forEachBlock(b, n, {ZERO}, [&](Value * const blk, const std::vector<Value *> & index) -> std::vector<Value *> {
        Value * const mask = b.loadInputStreamBlock("extractionMask", ZERO, b.CreateAdd(firstBlock, blk));
        Value * const boundary = runBoundaries(b, W, mask);
        b.CreateAlignedStore(boundary, b.CreateGEP(vecTy, boundaries, blk), b.getBitBlockWidth() / 8);
        Value * const words = b.CreateBitCast(b.CreateICmpNE(boundary, Constant::getNullValue(vecTy)), b.getIntNTy(wordsPerBlock));
        return {b.CreateOr(index[0], b.CreateShl(b.CreateZExtOrTrunc(words, sizeTy), b.CreateShl(blk, LOG_BLOCK_WORDS)))};
    })[0];
    b.CreateStore(ONE, b.CreateGEP(sizeTy, boundaries, END));
    auto wordAt = [&](Value * const index) { return b.CreateLoad(sizeTy, b.CreateGEP(sizeTy, boundaries, index)); };
    auto lowest = [&](Value * const v) { return b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(v, "", true), sizeTy); };
    auto lowestOrEnd = [&](Value * const v) { return b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(v, "", false), sizeTy); };
    auto dropLowest = [&](Value * const v) { return b.CreateAnd(v, b.CreateSub(v, ONE)); };

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const runLoop = b.CreateBasicBlock("runLoop");
    BasicBlock * const runsDone = b.CreateBasicBlock("runsDone");
    Value * const firstIndex = lowest(nonEmpty);
    Value * const firstWord = wordAt(firstIndex);
    Value * const initialItems = b.CreateZExtOrTrunc(initial[PendingItems], sizeTy);
    b.CreateBr(runLoop);

    b.SetInsertPoint(runLoop);
    // The words from that of the next boundary on, its index, and its boundaries not yet taken.
    PHINode * const remaining = b.CreatePHI(sizeTy, 2);
    remaining->addIncoming(nonEmpty, entry);
    PHINode * const index = b.CreatePHI(sizeTy, 2);
    index->addIncoming(firstIndex, entry);
    PHINode * const word = b.CreatePHI(sizeTy, 2);
    word->addIncoming(firstWord, entry);
    PHINode * const items = b.CreatePHI(sizeTy, 2);
    items->addIncoming(initialItems, entry);
    PHINode * const outputOffset = b.CreatePHI(sizeTy, 2);
    outputOffset->addIncoming(initial[OutputOffset], entry);
    SmallVector<PHINode *, 16> pending(mStreamCount);
    for (unsigned i = 0; i < mStreamCount; i++) {
        pending[i] = b.CreatePHI(b.getBitBlockType(), 2);
        pending[i]->addIncoming(b.bitCast(initial[PendingData + i]), entry);
    }
    Value * const block = b.CreateLShr(index, LOG_BLOCK_WORDS);
    Value * const start = b.CreateAdd(b.CreateShl(index, LOG_W), lowest(word));
    // The next boundary: the end of the run, if it is in the same block.
    Value * const word1 = dropLowest(word);
    Value * const sameWord = b.CreateICmpNE(word1, ZERO);
    Value * const remaining1 = dropLowest(remaining);
    Value * const nextIndex = lowestOrEnd(remaining1);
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
    Value * const index3 = lowestOrEnd(remaining3);
    Value * const nextWord = b.CreateSelect(wordUsed, wordAt(index3), word3);

    Value * const from = b.CreateAnd(start, BLOCK_MASK);
    Value * const length = b.CreateSub(end, start);
    // The run is moved to the position after the pending items, by a rotation of its block.
    const BlockRotation rotation(b, mFW, b.CreateAnd(b.CreateSub(items, from), BLOCK_MASK), items);
    Value * const last = b.CreateSub(b.CreateAdd(from, length), ONE);
    Value * const run = b.simd_and(b.bitblock_mask_from(from), b.bitblock_mask_to(last));
    const std::vector<Value *> source = streamutils::loadInputSelectionsBlock(b, mSources, b.CreateAdd(firstBlock, block));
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
    b.CreateCondBr(b.CreateICmpNE(index3, END), runLoop, runsDone);

    b.SetInsertPoint(runsDone);
    std::vector<Value *> result{nextOutputOffset, b.CreateZExtOrTrunc(nextItems, b.getIntNTy(mFW))};
    for (unsigned i = 0; i < mStreamCount; i++) {
        result.push_back(pending[i]->getIncomingValueForBlock(loopEnd));
    }
    return result;
}

// Copy the n blocks of a stretch with nothing to delete by a shift.  The number of pending items
// does not change.
std::vector<Value *> StreamCompressKernel::shiftBlocks(KernelBuilder & b, Value * const firstBlock, Value * const n, const std::vector<Value *> & state) {
    const BlockRotation rotation(b, mFW, state[PendingItems]);
    const std::vector<Value *> pending = forEachBlock(b, n, std::vector<Value *>(state.begin() + PendingData, state.end()),
        [&](Value * const blk, const std::vector<Value *> & prior) {
        const std::vector<Value *> source = streamutils::loadInputSelectionsBlock(b, mSources, b.CreateAdd(firstBlock, blk));
        std::vector<Value *> next;
        for (unsigned i = 0; i < mStreamCount; i++) {
            const auto parts = rotation.split(b, source[i]);
            storeOutputBlock(b, i, b.CreateAdd(state[OutputOffset], blk), b.simd_or(prior[i], parts.first));
            next.push_back(b.bitCast(parts.second));
        }
        return next;
    });
    std::vector<Value *> shifted{b.CreateAdd(state[OutputOffset], n), state[PendingItems]};
    shifted.insert(shifted.end(), pending.begin(), pending.end());
    return shifted;
}

unsigned StreamCompressKernel::blocksOfShiftParts(KernelBuilder & b) const {
    return std::max<unsigned>(mModes.shiftParts / b.getBitBlockWidth(), 1);
}

// Copy the runs of 1s of the n blocks of a window one by one, but stretches of blocks of all 1s by
// a shift, if they are long enough.  Without mayHaveParts there are none.
std::vector<Value *> StreamCompressKernel::copyRunsAndShiftParts(KernelBuilder & b, Value * const firstBlock, Value * const n, Value * const mayHaveParts, const std::vector<Value *> & initial) {
    IntegerType * const sizeTy = b.getSizeTy();
    Constant * const ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    assert (mMaxStrideBlocks < 64);
    // Bits for the blocks: those of all 1s, and those with any.  (With no parts, the whole window
    // is one stretch, which is known to have some.)
    BasicBlock * const start = b.GetInsertBlock();
    BasicBlock * const findParts = b.CreateBasicBlock("findParts");
    BasicBlock * const partsFound = b.CreateBasicBlock("partsFound");
    b.CreateCondBr(mayHaveParts, findParts, partsFound);
    b.SetInsertPoint(findParts);
    const std::vector<Value *> blocks = forEachBlock(b, n, {ZERO, ZERO}, [&](Value * const blk, const std::vector<Value *> & prior) -> std::vector<Value *> {
        Value * const mask = b.loadInputStreamBlock("extractionMask", ZERO, b.CreateAdd(firstBlock, blk));
        Value * const full = b.CreateNot(b.bitblock_any(b.simd_not(mask)));
        return {b.CreateOr(prior[0], b.CreateShl(b.CreateZExt(full, sizeTy), blk)),
                b.CreateOr(prior[1], b.CreateShl(b.CreateZExt(b.bitblock_any(mask), sizeTy), blk))};
    });
    // Keep only the stretches of at least so many blocks: first their possible starts.
    Value * full = blocks[0];
    const unsigned wanted = blocksOfShiftParts(b);
    for (unsigned i = 1; i < wanted; i *= 2) full = b.CreateAnd(full, b.CreateLShr(full, b.getSize(i)));
    for (unsigned i = 1; i < wanted; i *= 2) full = b.CreateOr(full, b.CreateShl(full, b.getSize(i)));
    BasicBlock * const foundParts = b.GetInsertBlock();
    b.CreateBr(partsFound);
    b.SetInsertPoint(partsFound);
    const std::vector<Value *> parts = mergeStates(b, {{start, {ZERO, ConstantInt::getAllOnesValue(sizeTy)}}, {foundParts, {full, blocks[1]}}});
    full = parts[0];
    Value * const some = parts[1];

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const part = b.CreateBasicBlock("windowPart");
    BasicBlock * const shiftPart = b.CreateBasicBlock("shiftPart");
    BasicBlock * const otherPart = b.CreateBasicBlock("otherPart");
    BasicBlock * const runsPart = b.CreateBasicBlock("runsPart");
    BasicBlock * const partDone = b.CreateBasicBlock("partDone");
    BasicBlock * const partsDone = b.CreateBasicBlock("partsDone");
    b.CreateBr(part);
    b.SetInsertPoint(part);
    PHINode * const pos = b.CreatePHI(sizeTy, 2);
    pos->addIncoming(ZERO, entry);
    std::vector<PHINode *> phi;
    for (Value * const v : initial) {
        phi.push_back(b.CreatePHI(v->getType(), 2));
        phi.back()->addIncoming(v, entry);
    }
    const std::vector<Value *> state(phi.begin(), phi.end());
    Value * const rest = b.CreateLShr(full, pos);
    b.CreateCondBr(b.CreateIsNotNull(b.CreateAnd(rest, ONE)), shiftPart, otherPart);

    std::vector<std::pair<BasicBlock *, std::vector<Value *>>> results;
    auto finish = [&](std::vector<Value *> result, Value * const length) {
        for (unsigned i = PendingData; i < result.size(); i++) result[i] = b.bitCast(result[i]);
        result.push_back(length);
        results.emplace_back(b.GetInsertBlock(), result);
    };
    b.SetInsertPoint(shiftPart);
    Value * const fullLength = b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(b.CreateNot(rest)), sizeTy);
    finish(shiftBlocks(b, b.CreateAdd(firstBlock, pos), fullLength, state), fullLength);
    b.CreateBr(partDone);

    b.SetInsertPoint(otherPart);
    Value * const toFull = b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(rest, "", false), sizeTy);
    Value * const otherLength = b.CreateSelect(b.CreateIsNull(rest), b.CreateSub(n, pos), toFull);
    Value * const lengthMask = b.CreateSub(b.CreateShl(ONE, otherLength), ONE);
    finish(state, otherLength);
    b.CreateCondBr(b.CreateIsNotNull(b.CreateAnd(b.CreateLShr(some, pos), lengthMask)), runsPart, partDone);
    b.SetInsertPoint(runsPart);
    finish(copyRuns(b, b.CreateAdd(firstBlock, pos), otherLength, state), otherLength);
    b.CreateBr(partDone);

    b.SetInsertPoint(partDone);
    std::vector<Value *> next = mergeStates(b, results);
    Value * const nextPos = b.CreateAdd(pos, next.back());
    next.pop_back();
    pos->addIncoming(nextPos, partDone);
    for (unsigned i = 0; i < phi.size(); i++) phi[i]->addIncoming(next[i], partDone);
    b.CreateCondBr(b.CreateICmpULT(nextPos, n), part, partsDone);
    b.SetInsertPoint(partsDone);
    return next;
}

// Filter a block that has bits selected, and bits to delete (or not): extract the selected bits of
// each field, and join the fields.
std::vector<Value *> StreamCompressKernel::joinFields(KernelBuilder & b, Value * const mask, std::vector<Value *> sourceBlock, const std::vector<Value *> & state) {
    IntegerType * const fwTy = b.getIntNTy(mFW);
    const unsigned numFields = b.getBitBlockWidth() / mFW;
    Constant * zeroSplat = Constant::getNullValue(b.fwVectorType(mFW));
    Constant * oneSplat = b.getSplat(numFields, ConstantInt::get(fwTy, 1));
    Constant * CFW = ConstantInt::get(fwTy, mFW);
    Constant * numFieldConst = ConstantInt::get(fwTy, numFields);
    Constant * fwMaskSplat = b.getSplat(numFields, ConstantInt::get(fwTy, mFW - 1));
    Constant * intSequence = b.getConstantVectorSequence(mFW, 0, numFields - 1, 1);
    Constant * BLOCK_WIDTH = ConstantInt::get(fwTy, b.getBitBlockWidth());
    const unsigned fieldMovementSteps = floor_log2(numFields);
    SmallVector<Value *, 8> fieldsToMove(fieldMovementSteps);
    SmallVector<Value *, 8> combine(fieldMovementSteps);
    Value * const outputOffset = state[OutputOffset];
    Value * const pendingItems = state[PendingItems];
    std::vector<Value *> pendingData(state.begin() + PendingData, state.end());

    Value * const fieldPopCounts = b.simd_popcount(mFW, mask);
    // For each field determine the (partial) sum popcount of all fields up to and
    // including the current field.
    Value * const partialSum = b.hsimd_partial_sum(mFW, fieldPopCounts);
    Value * const newPendingItems = b.mvmd_extract(mFW, partialSum, numFields - 1);
    //
    // Now determine for each source field the output offset of the first bit.
    // Note that this depends on the number of pending bits.
    //
    Value * pendingOffset = b.CreateURem(pendingItems, CFW);
    Value * splatPending = b.simd_fill(mFW, b.CreateZExtOrTrunc(pendingOffset, fwTy));
    Value * pendingFieldIdx = b.CreateUDiv(pendingItems, CFW);
    Value * offsets = b.simd_add(mFW, b.mvmd_slli(mFW, partialSum, 1), splatPending);
    offsets = b.simd_and(offsets, fwMaskSplat); // parallel URem fw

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
    Value * currentFieldMask = b.simd_sllv(mFW, b.allOnes(), offsets);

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
        fieldsToMove[step] = b.simd_eq(mFW, movSplat, b.simd_and(movSplat, fieldMovement));
        Value * receivingFields = b.mvmd_srli(mFW, fieldsToMove[step], mov);
        Value * newFieldNos = b.simd_if(1, receivingFields, b.mvmd_srli(mFW, fieldNo, mov), fieldNo);
        newFieldNos = b.CreateBitCast(newFieldNos, fieldNo->getType());
        combine[step] = b.simd_and(b.simd_eq(mFW, fieldNo, newFieldNos), receivingFields);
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
    Value * updatedFieldIdx = b.CreateAdd(pendingFieldIdx, increment);
    Value * pendingSpaceFilled = b.CreateICmpEQ(updatedFieldIdx, numFieldConst);
    assert (numFieldConst->getType() == updatedFieldIdx->getType());
    Value * shftBack = b.CreateSub(numFieldConst, updatedFieldIdx);
    //
    // Now determine the total amount of pending items and whether
    // the pending data all fits within the pendingOutput.
    Value * const totalItems = b.CreateAdd(pendingItems, newPendingItems);
    Value * doesFit = b.CreateICmpULT(totalItems, BLOCK_WIDTH);
    assert (totalItems->getType() == BLOCK_WIDTH->getType());
    Value * const nextPendingItems = b.CreateSelect(doesFit, totalItems, b.CreateSub(totalItems, BLOCK_WIDTH));
    Value * const nextOutputOffset = b.CreateSelect(doesFit, outputOffset, b.CreateAdd(outputOffset, b.getSize(1)));

    if (mModes.fuseFieldCompress) {
        //  the selected bits of each field, moved to its low end (as FieldCompressKernel does)
        // (a block with nothing to delete is taken as it is, as FieldCompressKernel's fast path)
        BasicBlock * const extractBlock = b.CreateBasicBlock("extractBlock");
        BasicBlock * const extractDone = b.CreateBasicBlock("extractDone");
        BasicBlock * const unchanged = b.GetInsertBlock();
        b.CreateCondBr(b.bitblock_any(b.simd_not(mask)), extractBlock, extractDone);
        b.SetInsertPoint(extractBlock);
        // (together, so that the mask's own work is done once: idisa_builder.cpp)
        std::vector<Value *> extracted = b.simd_pext(mFW, sourceBlock, mask);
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
    }
    // Now separate the bits of each field into ones that go into the current field
    // and ones that go into the overflow field.   Extract the first field separately,
    // and then shift and combine subsequent fields.
    SmallVector<Value *, 16> pendingOutput(mStreamCount);
    SmallVector<Value *, 16> outputFields(mStreamCount);
    for (unsigned i = 0; i < mStreamCount; i++) {
        Value * alignedBits = b.simd_rotl(mFW, sourceBlock[i], offsets);
        Value * currentFieldBits = b.simd_and(alignedBits, currentFieldMask);
        Value * nextFieldBits = b.simd_xor(currentFieldBits, alignedBits);
        Value * firstField = b.mvmd_extract(mFW, currentFieldBits, 0);
        Value * vec1 = b.CreateInsertElement(zeroSplat, firstField, pendingFieldIdx);
        pendingOutput[i] = b.simd_or(pendingData[i], vec1);
        // shift back currentFieldBits to combine with nextFieldBits.
        outputFields[i] = b.simd_or(b.mvmd_srli(mFW, currentFieldBits, 1), nextFieldBits);
    }
    // Now compress the data fields, eliminating duplicate field numbers.
    for (unsigned step = 0; step < fieldMovementSteps; step++) {
        unsigned mov = 1 << step;
        for (unsigned i = 0; i < mStreamCount; i++) {
            Value * unmoved = b.simd_and(outputFields[i], combine[step]);
            Value * data_to_move = b.simd_and(outputFields[i], fieldsToMove[step]);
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
        Value * shiftedField = b.mvmd_sll(mFW, outputFields[i], updatedFieldIdx);
        Value * outputFwd = b.fwCast(mFW, shiftedField);
        shiftedField = b.CreateSelect(pendingSpaceFilled, zeroSplat, outputFwd);
        pendingOutput[i] = b.simd_or(pendingOutput[i], shiftedField);
        outputFields[i] = b.mvmd_srl(mFW, outputFields[i], shftBack);
    }
    //
    // Write the pendingOutput data to outputStream.
    // Note: this data may be overwritten later, but we avoid branching.
    for (unsigned i = 0; i < mStreamCount; i++) {
        storeOutputBlock(b, i, outputOffset, pendingOutput[i], b.CreateNot(doesFit));
    }
    for (unsigned i = 0; i < mStreamCount; i++) {
        pendingData[i] = b.bitCast(b.CreateSelect(doesFit, pendingOutput[i], outputFields[i]));
    }

    std::vector<Value *> next{nextOutputOffset, nextPendingItems};
    next.insert(next.end(), pendingData.begin(), pendingData.end());
    return next;
}

// Filter a block of a window for which no mode for whole windows was chosen.
std::vector<Value *> StreamCompressKernel::filterBlock(KernelBuilder & b, Value * const inputOffset, const std::vector<Value *> & state) {
    Value * const mask = b.loadInputStreamBlock("extractionMask", b.getSize(0), inputOffset);
    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const selected = b.CreateBasicBlock("blockSelected");
    BasicBlock * const blockDone = b.CreateBasicBlock("blockDone");
    std::vector<std::pair<BasicBlock *, std::vector<Value *>>> results;
    results.emplace_back(entry, state);
    b.CreateLikelyCondBr(b.bitblock_any(mask), selected, blockDone);
    b.SetInsertPoint(selected);
    const std::vector<Value *> source = streamutils::loadInputSelectionsBlock(b, mSources, inputOffset);
    const std::vector<Value *> joined = joinFields(b, mask, source, state);
    results.emplace_back(b.GetInsertBlock(), joined);
    b.CreateBr(blockDone);
    b.SetInsertPoint(blockDone);
    return mergeStates(b, results);
}

// Filter the blocks of a window for which no mode for whole windows was chosen, a word at a time:
// the selected bits of each word are appended to the output words.  The positions and shifts are
// computed once for all streams.  The window must have some bit selected.
std::vector<Value *> StreamCompressKernel::filterWords(KernelBuilder & b, Value * const firstBlock, Value * const n, const std::vector<Value *> & initial) {
    const unsigned W = 64;
    // With more streams, straight code would keep more values than there are registers: instead
    // there is a loop over the streams, with their pending words in memory.
    constexpr unsigned MaxStreamsWithoutLoop = 4;
    constexpr unsigned UNROLL = 4;
    assert (mFW == W && mModes.state != FilterStateMode::Parallel);
    IntegerType * const wordTy = b.getInt64Ty();
    IntegerType * const sizeTy = b.getSizeTy();
    Type * const blockTy = b.getBitBlockType();
    const unsigned wordsPerBlock = b.getBitBlockWidth() / W;
    Constant * const ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    Constant * const WORD_MASK = b.getSize(W - 1);
    Constant * const LOG_W = b.getSize(floor_log2(W));
    Constant * const LOG_BLOCK = b.getSize(floor_log2(b.getBitBlockWidth()));
    Constant * const LOG_BLOCK_WORDS = b.getSize(floor_log2(wordsPerBlock));
    auto outputWordPtr = [&](const unsigned stream, Value * const word) {
        Value * const block = b.CreateLShr(word, LOG_BLOCK_WORDS);
        return b.CreateGEP(wordTy, outputBlockPtr(b, stream, block), b.CreateAnd(word, b.getSize(wordsPerBlock - 1)));
    };
    const bool scalarPext = mModes.fuseFieldCompress && b.preferScalarPext(W, 1);
    // Where the words are used one by one, and the sources are streams as they are, each word is
    // loaded from the input just before its use.  Otherwise it is loaded from a copy of the block.
    std::vector<std::pair<std::string, unsigned>> inputs;
    if (scalarPext || !mModes.fuseFieldCompress) {
        for (const auto & op : mSources) {
            if (op.operation != __selops::__op::__select) {
                inputs.clear();
                break;
            }
            for (const auto & binding : op.bindings) {
                for (const auto index : binding.second) inputs.emplace_back(binding.first, index);
            }
        }
    }
    const bool fromInput = !inputs.empty();
    const bool loopOverStreams = mStreamCount > MaxStreamsWithoutLoop;
    Value * const copies = fromInput ? nullptr : b.CreateAlignedAllocaAtEntryPoint(blockTy, b.getBitBlockWidth() / 8, b.getSize(mStreamCount));
    Value * const pendingWords = loopOverStreams ? b.CreateAllocaAtEntryPoint(wordTy, b.getSize(mStreamCount)) : nullptr;

    // The stretches of streams that follow each other in both the input and the output: the first
    // stream of each, and the end.
    std::vector<unsigned> stretches{0};
    for (unsigned i = 1; i < mStreamCount; i++) {
        const bool follows = mOutputs[i].first == mOutputs[i - 1].first && mOutputs[i].second == mOutputs[i - 1].second + 1
            && (!fromInput || (inputs[i].first == inputs[i - 1].first && inputs[i].second == inputs[i - 1].second + 1));
        if (!follows) stretches.push_back(i);
    }
    stretches.push_back(mStreamCount);

    // The words that are pending go to the output, except for the last, which is kept.
    Value * const start = b.CreateAdd(b.CreateShl(initial[OutputOffset], LOG_BLOCK), b.CreateZExtOrTrunc(initial[PendingItems], sizeTy));
    std::vector<Value *> state{start};
    for (unsigned i = 0; i < mStreamCount; i++) {
        storeOutputBlock(b, i, initial[OutputOffset], initial[PendingData + i]);
        Value * const pending = b.CreateLoad(wordTy, outputWordPtr(i, b.CreateLShr(start, LOG_W)));
        if (loopOverStreams) {
            b.CreateStore(pending, b.CreateGEP(wordTy, pendingWords, b.getSize(i)));
        } else {
            state.push_back(pending);
        }
    }

    // Append the word k of a block of each stream.  It must have some bit selected: an output word
    // is only written if it gets a bit, as the block after the output may not be free.
    auto appendWord = [&](Value * const mask, Value * const inputOffset, const unsigned k, const std::vector<Value *> & prior) {
        Value * const position = prior[0];
        Value * const nextPosition = b.CreateAdd(position, b.CreateZExtOrTrunc(b.CreatePopcount(mask), sizeTy));
        Value * const shift = b.CreateAnd(position, WORD_MASK);
        Value * const back = b.CreateXor(shift, WORD_MASK);
        Value * const outputWord = b.CreateLShr(position, LOG_W);
        // All 1s if the output word is not filled.
        Value * const keep = b.CreateSExt(b.CreateICmpEQ(b.CreateLShr(nextPosition, LOG_W), outputWord), wordTy);
        std::vector<Value *> next{nextPosition};
        for (unsigned s = 0; s + 1 < stretches.size(); s++) {
            const unsigned first = stretches[s];
            const unsigned count = stretches[s + 1] - first;
            Value * const inputBlock = fromInput ? b.getInputStreamBlockPtr(inputs[first].first, b.getInt32(inputs[first].second), inputOffset)
                                                 : b.CreateGEP(blockTy, copies, b.getSize(first));
            Value * const input = b.CreateGEP(wordTy, inputBlock, b.getSize(k));
            Value * const output = outputWordPtr(first, outputWord);
            auto appendStream = [&](Value * const stream, Value * const pending) {
                Value * const word = b.CreateMul(stream, b.getSize(wordsPerBlock));
                Value * bits = b.CreateLoad(wordTy, b.CreateGEP(wordTy, input, word));
                if (scalarPext) bits = b.CreatePextract(bits, mask);
                Value * const joined = b.CreateOr(pending, b.CreateShl(bits, shift));
                b.CreateStore(joined, b.CreateGEP(wordTy, output, word));
                // The bits for the next output word: none if this one is not filled.
                Value * const over = b.CreateLShr(b.CreateLShr(bits, ONE), back);
                return b.CreateOr(b.CreateAnd(joined, keep), over);
            };
            if (!loopOverStreams) {
                for (unsigned i = 0; i < count; i++) {
                    next.push_back(appendStream(b.getSize(i), prior[1 + first + i]));
                }
                continue;
            }
            Value * const pending = b.CreateGEP(wordTy, pendingWords, b.getSize(first));
            auto appendStreams = [&](Value * const i, const unsigned m) {
                for (unsigned j = 0; j < m; j++) {
                    Value * const stream = b.CreateAdd(i, b.getSize(j));
                    Value * const ptr = b.CreateGEP(wordTy, pending, stream);
                    b.CreateStore(appendStream(stream, b.CreateLoad(wordTy, ptr)), ptr);
                }
            };
            const unsigned looped = (count >= 2 * UNROLL) ? (count - count % UNROLL) : 0;
            if (looped) {
                BasicBlock * const before = b.GetInsertBlock();
                BasicBlock * const loop = b.CreateBasicBlock("streamLoop");
                BasicBlock * const after = b.CreateBasicBlock("streamLoopDone");
                b.CreateBr(loop);
                b.SetInsertPoint(loop);
                PHINode * const i = b.CreatePHI(sizeTy, 2);
                i->addIncoming(ZERO, before);
                appendStreams(i, UNROLL);
                Value * const nextI = b.CreateAdd(i, b.getSize(UNROLL));
                i->addIncoming(nextI, loop);
                b.CreateCondBr(b.CreateICmpNE(nextI, b.getSize(looped)), loop, after);
                b.SetInsertPoint(after);
            }
            appendStreams(b.getSize(looped), count - looped);
        }
        return next;
    };

    // If a value is not 0: state = body(state).
    auto ifNonZero = [&](Value * const isNonZero, const std::vector<Value *> & prior, auto body) {
        BasicBlock * const entry = b.GetInsertBlock();
        BasicBlock * const some = b.CreateBasicBlock("wordsSelected");
        BasicBlock * const done = b.CreateBasicBlock("wordsDone");
        b.CreateLikelyCondBr(isNonZero, some, done);
        b.SetInsertPoint(some);
        const std::vector<Value *> next = body(prior);
        BasicBlock * const someEnd = b.GetInsertBlock();
        b.CreateBr(done);
        b.SetInsertPoint(done);
        return mergeStates(b, {{entry, prior}, {someEnd, next}});
    };
    state = forEachBlock(b, n, state, [&](Value * const blk, const std::vector<Value *> & prior) {
        Value * const inputOffset = b.CreateAdd(firstBlock, blk);
        Value * const mask = b.loadInputStreamBlock("extractionMask", ZERO, inputOffset);
        return ifNonZero(b.bitblock_any(mask), prior, [&](std::vector<Value *> words) {
            if (!fromInput) {
                std::vector<Value *> source = streamutils::loadInputSelectionsBlock(b, mSources, inputOffset);
                if (mModes.fuseFieldCompress && !scalarPext) source = b.simd_pext(mFW, source, mask);
                for (unsigned i = 0; i < mStreamCount; i++) {
                    b.CreateBlockAlignedStore(b.bitCast(source[i]), b.CreateGEP(blockTy, copies, b.getSize(i)));
                }
            }
            for (unsigned k = 0; k < wordsPerBlock; k++) {
                Value * const maskWord = b.mvmd_extract(W, mask, k);
                words = ifNonZero(b.CreateIsNotNull(maskWord), words, [&](const std::vector<Value *> & before) {
                    return appendWord(maskWord, inputOffset, k, before);
                });
            }
            return words;
        });
    });

    // The pending block again as a vector: of nothing if the last output block is full.
    Value * const outputOffset = b.CreateLShr(state[0], LOG_BLOCK);
    Value * const items = b.CreateAnd(state[0], b.getSize(b.getBitBlockWidth() - 1));
    Value * const noItems = b.CreateIsNull(items);
    Value * const field = b.CreateLShr(items, LOG_W);
    Value * const unfilled = b.bitblock_mask_from(items);
    Value * const scratch = b.CreateAlignedAllocaAtEntryPoint(blockTy, b.getBitBlockWidth() / 8);
    std::vector<Value *> result{outputOffset, b.CreateZExtOrTrunc(items, b.getIntNTy(mFW))};
    for (unsigned i = 0; i < mStreamCount; i++) {
        Value * const pending = loopOverStreams ? b.CreateLoad(wordTy, b.CreateGEP(wordTy, pendingWords, b.getSize(i))) : state[1 + i];
        Value * const block = b.CreateSelect(noItems, scratch, outputBlockPtr(b, i, outputOffset));
        b.CreateStore(pending, b.CreateGEP(wordTy, block, field));
        result.push_back(b.bitCast(b.simd_and(b.CreateBlockAlignedLoad(blockTy, block), b.simd_not(unfilled))));
    }
    return result;
}

// (at the start of a block, whose predecessors are those given)
std::vector<Value *> StreamCompressKernel::mergeStates(KernelBuilder & b, const std::vector<std::pair<BasicBlock *, std::vector<Value *>>> & results) {
    std::vector<Value *> merged;
    for (unsigned i = 0; i < results[0].second.size(); i++) {
        PHINode * const phi = b.CreatePHI(results[0].second[i]->getType(), results.size());
        for (const auto & r : results) {
            assert (r.second[i]->getType() == phi->getType());
            phi->addIncoming(r.second[i], r.first);
        }
        merged.push_back(phi);
    }
    return merged;
}

void StreamCompressKernel::initialize(KernelBuilder & b) {
    IntegerType * const sizeTy = b.getSizeTy();
    IntegerType * const fwTy = b.getIntNTy(mFW);
    Constant * const ZERO = b.getSize(0);
    Constant * const BLOCK_MASK = ConstantInt::get(fwTy, b.getBitBlockWidth() - 1);
    Value * const produced = b.getProducedItemCount("compressedOutput0");
    Value * const pendingItemCount = b.CreateAnd(b.CreateZExtOrTrunc(produced, fwTy), BLOCK_MASK);
    mFirstPosition = b.CreateZExtOrTrunc(pendingItemCount, sizeTy);

    // The pending data: the items of the first output block from prior segments.
    SmallVector<Value *, 16> pendingData(mStreamCount);
    if (mModes.state == FilterStateMode::Kernel) {
        for (unsigned i = 0; i < mStreamCount; i++) {
            pendingData[i] = b.getScalarField("pendingOutputBlock_" + std::to_string(i));
        }
    } else {
        // They are left to their own segments (writeOwnBits).
        for (unsigned i = 0; i < mStreamCount; i++) {
            pendingData[i] = Constant::getNullValue(b.getBitBlockType());
        }
        // (the first block of each stream, and a block for what is not stored)
        mFirstBlocks = b.CreateAlignedAllocaAtEntryPoint(b.getBitBlockType(), b.getBitBlockWidth() / 8, b.getSize(mStreamCount + 1));
    }
    mLoopVarInitialValues = {ZERO, pendingItemCount};
    mLoopVarInitialValues.insert(mLoopVarInitialValues.end(), pendingData.begin(), pendingData.end());
    if (mModes.runRecheck) mLoopVarInitialValues.push_back(ZERO);
}

// Filter a window of blocks: choose the mode by the whole mask of the window.
void StreamCompressKernel::strideLogic(KernelBuilder & b, Value * const priorBlocksDone, Value * const blocksToDo,
                                       std::vector<PHINode *> loopVarPhi, std::vector<Value *> & loopVarUpdates) {
    const std::vector<Value *> state(loopVarPhi.begin(), loopVarPhi.begin() + PendingData + mStreamCount);
    IntegerType * const sizeTy = b.getSizeTy();
    Constant * const ZERO = b.getSize(0);
    const unsigned numFields = b.getBitBlockWidth() / mFW;
    Type * const vecTy = b.fwVectorType(mFW);

    // The mask of the window: whether any position is selected, and whether all are.
    const std::vector<Value *> anyAll = forEachBlock(b, blocksToDo, {Constant::getNullValue(vecTy), Constant::getAllOnesValue(vecTy)},
        [&](Value * const blk, const std::vector<Value *> & prior) -> std::vector<Value *> {
        Value * const mask = b.fwCast(mFW, b.loadInputStreamBlock("extractionMask", ZERO, b.CreateAdd(priorBlocksDone, blk)));
        return {b.CreateOr(prior[0], mask), b.CreateAnd(prior[1], mask)};
    });

    BasicBlock * const someSelected = b.CreateBasicBlock("someSelected");
    BasicBlock * const allSelected = b.CreateBasicBlock("allSelected");
    BasicBlock * const copyWindow = b.CreateBasicBlock("copyWindow");
    BasicBlock * const notCopied = b.CreateBasicBlock("notCopied");
    BasicBlock * const windowDone = b.CreateBasicBlock("windowDone");
    std::vector<std::pair<BasicBlock *, std::vector<Value *>>> results;
    auto finish = [&](std::vector<Value *> result) {
        for (unsigned i = PendingData; i < result.size(); i++) result[i] = b.bitCast(result[i]);
        results.emplace_back(b.GetInsertBlock(), result);
        b.CreateBr(windowDone);
    };
    // Nothing selected: there is no output.
    results.emplace_back(b.GetInsertBlock(), state);
    b.CreateCondBr(b.bitblock_any(anyAll[0]), someSelected, windowDone);

    b.SetInsertPoint(someSelected);
    b.CreateCondBr(b.bitblock_any(b.simd_not(anyAll[1])), notCopied, allSelected);

    // Nothing to delete: copy the blocks as they are where the output is aligned with the input (as
    // when nothing has been deleted), or by a shift.  The number of pending items does not change.
    b.SetInsertPoint(allSelected);
    BasicBlock * const notAligned = (mModes.shiftCopy == ShiftCopyMode::None) ? notCopied : b.CreateBasicBlock("shiftWindow", notCopied);
    b.CreateCondBr(b.CreateIsNull(state[PendingItems]), copyWindow, notAligned);
    b.SetInsertPoint(copyWindow);
    forEachBlock(b, blocksToDo, {}, [&](Value * const blk, const std::vector<Value *> &) -> std::vector<Value *> {
        const std::vector<Value *> source = streamutils::loadInputSelectionsBlock(b, mSources, b.CreateAdd(priorBlocksDone, blk));
        for (unsigned i = 0; i < mStreamCount; i++) {
            storeOutputBlock(b, i, b.CreateAdd(state[OutputOffset], blk), source[i]);
        }
        return {};
    });
    std::vector<Value *> afterWindow(state);
    afterWindow[OutputOffset] = b.CreateAdd(state[OutputOffset], blocksToDo);
    finish(afterWindow);
    if (mModes.shiftCopy != ShiftCopyMode::None) {
        b.SetInsertPoint(notAligned);
        finish(shiftBlocks(b, priorBlocksDone, blocksToDo, state));
    }

    b.SetInsertPoint(notCopied);
    Value * nextUncounted = nullptr;
    if (mModes.runCopy) {
        BasicBlock * const fewRuns = b.CreateBasicBlock("fewRuns", windowDone);
        BasicBlock * const manyRuns = b.CreateBasicBlock("manyRuns", windowDone);
        // (Masks with many runs tend to have them everywhere.)
        BasicBlock * const uncountedWindow = mModes.runRecheck ? b.CreateBasicBlock("uncountedWindow", manyRuns) : nullptr;
        if (mModes.runRecheck) {
            BasicBlock * const countWindow = b.CreateBasicBlock("countWindow", uncountedWindow);
            b.CreateCondBr(b.CreateIsNull(loopVarPhi.back()), countWindow, uncountedWindow);
            b.SetInsertPoint(countWindow);
        }
        // The number of runs of 1s within the blocks.  (Not within the fields: a long
        // run would count once in each.)
        // For shift-copied parts, also whether there may be a long enough stretch of blocks of all
        // 1s: whether some field is all 1s in two blocks in a row, or a block is, if one is enough.
        Constant * const zeroes = Constant::getNullValue(vecTy);
        std::vector<Value *> counts{zeroes};
        if (mModes.shiftParts) counts.insert(counts.end(), 2, zeroes);
        counts = forEachBlock(b, blocksToDo, counts, [&](Value * const blk, const std::vector<Value *> & prior) {
            Value * const mask = b.fwCast(mFW, b.loadInputStreamBlock("extractionMask", ZERO, b.CreateAdd(priorBlocksDone, blk)));
            Value * const starts = b.CreateAnd(runBoundaries(b, mFW, mask), mask);
            std::vector<Value *> next{b.CreateAdd(prior[0], b.fwCast(mFW, b.simd_popcount(mFW, starts)))};
            if (mModes.shiftParts) {
                Value * full = nullptr;
                Value * stretch = nullptr;
                if (blocksOfShiftParts(b) == 1) {
                    full = b.simd_fill(mFW, b.CreateSExt(b.CreateNot(b.bitblock_any(b.simd_not(mask))), b.getIntNTy(mFW)));
                    stretch = full;
                } else {
                    full = b.fwCast(mFW, b.simd_eq(mFW, mask, b.allOnes()));
                    stretch = b.CreateAnd(full, prior[1]);
                }
                next.push_back(full);
                next.push_back(b.CreateOr(prior[2], stretch));
            }
            return next;
        });
        Value * const runStarts = counts[0];
        // Few runs, for the size of this window (the last of a segment may be small).
        Value * const runs = b.CreateZExtOrTrunc(b.mvmd_extract(mFW, b.hsimd_partial_sum(mFW, runStarts), numFields - 1), sizeTy);
        Value * const limit = b.CreateMul(blocksToDo, b.getSize(mModes.runCopy * b.getBitBlockWidth()));
        b.CreateCondBr(b.CreateICmpULE(b.CreateMul(runs, b.getSize(512)), limit), fewRuns, manyRuns);
        BasicBlock * const counted = b.GetInsertBlock();
        b.SetInsertPoint(fewRuns);
        finish(mModes.shiftParts ? copyRunsAndShiftParts(b, priorBlocksDone, blocksToDo, b.bitblock_any(counts[2]), state)
                                 : copyRuns(b, priorBlocksDone, blocksToDo, state));
        if (mModes.runRecheck) {
            b.SetInsertPoint(uncountedWindow);
            Value * const fewer = b.CreateSub(loopVarPhi.back(), b.getSize(1));
            b.CreateBr(manyRuns);
            b.SetInsertPoint(manyRuns);
            PHINode * const phi = b.CreatePHI(sizeTy, 2);
            phi->addIncoming(b.getSize(mModes.runRecheck), counted);
            phi->addIncoming(fewer, uncountedWindow);
            nextUncounted = phi;
        }
        b.SetInsertPoint(manyRuns);
    }
    if (mModes.join == FilterJoin::Words) {
        finish(filterWords(b, priorBlocksDone, blocksToDo, state));
    } else finish(forEachBlock(b, blocksToDo, state, [&](Value * const blk, const std::vector<Value *> & prior) {
        return filterBlock(b, b.CreateAdd(priorBlocksDone, blk), prior);
    }));

    b.SetInsertPoint(windowDone);
    if (mModes.runRecheck) {
        for (auto & r : results) r.second.push_back(ZERO);
        results.back().second.back() = nextUncounted;
    }
    loopVarUpdates = mergeStates(b, results);
}

void StreamCompressKernel::finalize(KernelBuilder & b, std::vector<Value *> & finalState) {
    IntegerType * const sizeTy = b.getSizeTy();
    Constant * const ZERO = b.getSize(0);
    Value * const outputOffset = finalState[OutputOffset];
    Value * const pendingItems = finalState[PendingItems];
    const std::vector<Value *> pendingData(finalState.begin() + PendingData, finalState.begin() + PendingData + mStreamCount);
    BasicBlock * const writePartialData = b.CreateBasicBlock("writePartialData");
    BasicBlock * const segmentExit = b.CreateBasicBlock("segmentExit");
    if (mModes.state == FilterStateMode::Parallel) {
        Value * const lastBlocks = b.CreateAlignedAllocaAtEntryPoint(b.getBitBlockType(), b.getBitBlockWidth() / 8, b.getSize(mStreamCount));
        for (unsigned i = 0; i < mStreamCount; i++) {
            b.CreateBlockAlignedStore(pendingData[i], b.CreateGEP(b.getBitBlockType(), lastBlocks, b.getSize(i)));
        }
        Value * const from = mFirstPosition;
        Value * const to = b.CreateZExtOrTrunc(pendingItems, sizeTy);
        // The first block: filled, or also the last.
        Value * const onlyOne = b.CreateIsNull(outputOffset);
        writeOwnBits(b, b.CreateSelect(onlyOne, lastBlocks, mFirstBlocks), ZERO, from,
                     b.CreateSelect(onlyOne, to, b.getSize(b.getBitBlockWidth())));
        b.CreateCondBr(onlyOne, segmentExit, writePartialData);
        b.SetInsertPoint(writePartialData);
        writeOwnBits(b, lastBlocks, outputOffset, ZERO, to);
        b.CreateBr(segmentExit);
        b.SetInsertPoint(segmentExit);
        return;
    }
    for (unsigned i = 0; i < mStreamCount; i++) {
        b.setScalarField("pendingOutputBlock_" + std::to_string(i), pendingData[i]);
    }
    // It's possible that we'll perfectly fill the last block of data on the
    // last iteration of the loop. If we arbritarily write the pending data,
    // this could end up incorrectly overwriting unprocessed data with 0s.
    Value * const hasMore = b.CreateIsNotNull(pendingItems);
    b.CreateLikelyCondBr(hasMore, writePartialData, segmentExit);

    b.SetInsertPoint(writePartialData);
    for (unsigned i = 0; i < mStreamCount; i++) {
        storeOutputBlock(b, i, outputOffset, pendingData[i]);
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
