/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/filterbymask.h>

#include <llvm/IR/Intrinsics.h>
#include <llvm/IR/Module.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamset.h>
#include <kernel/core/idisa_target.h>
#include <kernel/pipeline/pipeline_builder.h>
#include <llvm/Support/raw_ostream.h>
#include <kernel/pipeline/driver/driver.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/bitwise/bixlogic.h>
#include <pablo/pablo.h>
#include <pablo/bixnum/bixnum.h>
#include <util/bit_math.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>

using util::floor_log2;
using namespace llvm;
using namespace pablo;
using namespace kernel;

static cl::opt<bool> ElemSpread("ElemSpread", cl::desc("Use ElemSpreadKernel in place of byte spread by mask"), cl::init(true), cl::cat(codegen::StreamKernelOptions));
static cl::opt<bool> ShortStrides("short-strides", cl::desc("Use short stride kernels"), cl::init(false), cl::cat(codegen::StreamKernelOptions));
static cl::opt<bool> SeparatedMergeByMask("separated-merge-by-mask", cl::desc("Implement merge-by-mask by combining two spread-by-mask steps"), cl::init(false), cl::cat(codegen::StreamKernelOptions));
static cl::opt<bool> UnalignedLoads("UnalignedLoads", cl::desc("Use unaligned loads in ElemSpread"), cl::init(false), cl::cat(codegen::StreamKernelOptions));
static cl::opt<bool> RecursiveSpreadMaskCalculation("RecursiveSpreadMaskCalculation", cl::desc("Use recursive multi-kernel approach to insertion spread mask calculation (legacy)"), cl::init(false), cl::cat(codegen::StreamKernelOptions));

enum class SpreadMode {Auto, Separate, Vector, Words};
static cl::opt<SpreadMode> SpreadModeOption("spread-mode", cl::Hidden, cl::init(SpreadMode::Auto),
    cl::desc("SpreadByMask and MergeByMask of bit streams, the latter by vectors with separate (default: auto)"),
    cl::values(clEnumValN(SpreadMode::Auto, "auto", "one kernel, by words or by vectors as chosen for the CPU and the number of streams"),
               clEnumValN(SpreadMode::Separate, "separate", "two kernels: expansion to the fields, and deposit"),
               clEnumValN(SpreadMode::Vector, "vector", "one kernel: expansion of a block, and deposit"),
               clEnumValN(SpreadMode::Words, "words", "one kernel: the bits of each 64-bit word of the mask by themselves")),
    cl::cat(codegen::StreamKernelOptions));

static cl::opt<bool> SpreadBlockModes("spread-block-modes", cl::Hidden, cl::init(true),
    cl::desc("SpreadByMask of bit streams: test for blocks with nothing or everything marked, unless with spread-mode=separate (default: true)"),
    cl::cat(codegen::StreamKernelOptions));

static cl::opt<int> SpreadMaxRunsOption("spread-max-runs", cl::Hidden, cl::init(-1),
    cl::desc("SpreadByMask of bit streams by vectors: deposit by shifts, not pdep, in the blocks where no 64-bit field of the mask has more than 2 runs of 1s "
             "(0: never, 2: always; default: -1, as chosen for the CPU and the number of streams)"),
    cl::cat(codegen::StreamKernelOptions));

namespace kernel {

class ElemSpreadKernel final  : public MultiBlockKernel {
public:
    ElemSpreadKernel(LLVMTypeSystemInterface & ts,
                       StreamSet * mask,
                       StreamSet * source,
                       StreamSet * spread);
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfStrides) override;
private:
    const unsigned mElemWidth;
};

class ElemSpreadShortStrides final  : public MultiBlockKernel {
public:
    ElemSpreadShortStrides(LLVMTypeSystemInterface & ts,
                       StreamSet * mask,
                       StreamSet * source,
                       StreamSet * spread);
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfStrides) override;
private:
    const unsigned mElemWidth;
};

//  Where the source bits for each 64-bit word of a block of the mask are: from at most two
//  words of the source.  The word after the items of one is the first of the next, so that
//  each is loaded once.
constexpr unsigned WordWidth = 64;

struct SourceWords {
    //  words[k][i]: in the given stream of source i, the word with the first item of mask word k
    std::vector<std::vector<Value *>> words;
    std::vector<Value *> low, high;     // the shifts for mask word k
    Value * nextPosition;
};

static LoadInst * loadWord(KernelBuilder & b, Value * ptr) {
    return b.CreateAlignedLoad(b.getIntNTy(WordWidth), ptr, WordWidth / 8);
}

static std::vector<Value *> loadMaskWords(KernelBuilder & b, StringRef mask, Value * blockNo) {
    std::vector<Value *> words(b.getBitBlockWidth() / WordWidth);
    Value * const maskPtr = b.getInputStreamBlockPtr(mask, b.getInt32(0), blockNo);
    for (unsigned k = 0; k < words.size(); k++) {
        words[k] = loadWord(b, b.CreateGEP(b.getIntNTy(WordWidth), maskPtr, b.getInt32(k)));
    }
    return words;
}

static SourceWords locateWords(KernelBuilder & b, const std::vector<std::string> & sources, Value * stream,
                               const std::vector<Value *> & maskWords, Value * position) {
    IntegerType * const wordTy = b.getIntNTy(WordWidth);
    Constant * const LAST_BIT = ConstantInt::get(wordTy, WordWidth - 1);
    const unsigned wordsPerBlock = b.getBitBlockWidth() / WordWidth;
    SourceWords result;
    for (unsigned k = 0; k <= wordsPerBlock; k++) {
        Value * const block = b.CreateUDiv(position, b.getSize(b.getBitBlockWidth()));
        Value * const wordInBlock = b.CreateURem(b.CreateUDiv(position, b.getSize(WordWidth)), b.getSize(wordsPerBlock));
        result.words.emplace_back();
        for (const std::string & source : sources) {
            result.words[k].push_back(b.CreateGEP(wordTy, b.getInputStreamBlockPtr(source, stream, block), wordInBlock));
        }
        if (k == wordsPerBlock) break;
        Value * const shift = b.CreateZExtOrTrunc(position, wordTy);
        result.low.push_back(b.CreateAnd(shift, LAST_BIT));
        result.high.push_back(b.CreateAnd(b.CreateNot(shift), LAST_BIT));
        position = b.CreateAdd(position, b.CreateZExtOrTrunc(b.CreatePopcount(maskWords[k]), position->getType()));
    }
    result.nextPosition = position;
    return result;
}

//  The source bits for each word of the mask, deposited in it, of the stream streamIndex after
//  that located.
static std::vector<Value *> depositWords(KernelBuilder & b, const SourceWords & source, unsigned i, unsigned streamIndex,
                                         const std::vector<Value *> & maskWords) {
    auto sourceWord = [&](unsigned k) {
        return loadWord(b, b.CreateGEP(b.getIntNTy(WordWidth), source.words[k][i], b.getInt32(streamIndex * maskWords.size())));
    };
    std::vector<Value *> result;
    Value * first = sourceWord(0);
    for (unsigned k = 0; k < maskWords.size(); k++) {
        Value * const second = sourceWord(k + 1);
        //  (In two steps, as 64 - low[k] can be 64.  The shift by 1 is the last, so that LLVM
        //  does not make a double shift of the two: SHRD takes half as long again in all.)
        Value * const bits = b.CreateOr(b.CreateLShr(first, source.low[k]), b.CreateShl(b.CreateShl(second, source.high[k]), 1));
        result.push_back(b.CreatePdeposit(bits, maskWords[k]));
        first = second;
    }
    return result;
}

//  The full block of bits from position on, of a stream of a source (as far as nextPosition).
class AlignedBlocks {
public:
    AlignedBlocks(KernelBuilder & b, Value * position, Value * nextPosition);
    Value * load(KernelBuilder & b, StringRef source, Value * stream) const;
private:
    Value * mBlock;
    Value * mNextBlock;
    Value * mLowFields;
    Value * mHighFields;
    Value * mLowShift;
    Value * mHighShift;
};

AlignedBlocks::AlignedBlocks(KernelBuilder & b, Value * position, Value * nextPosition) {
    const unsigned numFields = b.getBitBlockWidth() / WordWidth;
    Constant * const BLOCK_WIDTH = b.getSize(b.getBitBlockWidth());
    Constant * const FIELD_WIDTH = b.getSize(WordWidth);
    Constant * const widthSplat = b.getSplat(numFields, b.getIntN(WordWidth, WordWidth));
    mBlock = b.CreateUDiv(position, BLOCK_WIDTH);
    mNextBlock = b.CreateUDiv(nextPosition, BLOCK_WIDTH);
    Value * const offset = b.CreateURem(position, BLOCK_WIDTH);
    Value * const itemsInBlock = b.CreateSub(BLOCK_WIDTH, offset);
    //  The field with the first item and the next one are the same where the offset is a multiple
    //  of the field width (and shifts by the full width, which give poison, are avoided).
    mLowFields = b.CreateCeilUDiv(itemsInBlock, FIELD_WIDTH);
    mHighFields = b.CreateUDiv(itemsInBlock, FIELD_WIDTH);
    mLowShift = b.simd_fill(WordWidth, b.CreateZExtOrTrunc(b.CreateURem(offset, FIELD_WIDTH), b.getIntNTy(WordWidth)));
    mHighShift = b.CreateURem(b.CreateSub(widthSplat, mLowShift), widthSplat);
}

Value * AlignedBlocks::load(KernelBuilder & b, StringRef source, Value * stream) const {
    Value * const pending = b.loadInputStreamBlock(source, stream, mBlock);
    Value * const following = b.loadInputStreamBlock(source, stream, mNextBlock);
    Value * const low = b.simd_srlv(WordWidth, b.mvmd_dsll(WordWidth, following, pending, mLowFields), mLowShift);
    Value * const high = b.simd_sllv(WordWidth, b.mvmd_dsll(WordWidth, following, pending, mHighFields), mHighShift);
    return b.CreateOr(low, high);
}

//  Spreads consecutive streams of one or more stream sets by the same mask, in one kernel.
//  For each block of the mask, one of
//    - nothing marked: 0s;
//    - everything marked: the source bits, moved by a shift where they are not aligned;
//    - otherwise the general path: by words, or by vectors (generateWords, generateVectors).
class BitSpreadKernel final : public MultiBlockKernel {
public:
    struct Item {
        StreamSet * source;
        unsigned offset;    // of the first stream in source
        StreamSet * output;
    };
    //  With zeroExtend there can be only one item: a source that has ended has another
    //  processed item count than the rest.
    BitSpreadKernel(LLVMTypeSystemInterface & ts, StreamSet * mask, const std::vector<Item> & items,
                    bool zeroExtend, ProcessingRateProbabilityDistribution itemsPerOutputUnit);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) override;
private:
    static constexpr unsigned W = WordWidth;
    struct Stream {
        unsigned input;     // the number of the binding
        unsigned inputIndex;
        unsigned output;
        unsigned outputIndex;
    };
    static std::string signature(const std::vector<Item> & items, bool zeroExtend);
    static std::string sourceName(unsigned i) { return "source" + std::to_string(i); }
    static std::string outputName(unsigned i) { return "output" + std::to_string(i); }
    //  The source block with the item at the given position (from the block of the first item on).
    Value * loadSource(KernelBuilder & b, const Stream & s, Value * block) {
        return b.loadInputStreamBlock(sourceName(s.input), b.getInt32(s.inputIndex), block);
    }
    void storeOutput(KernelBuilder & b, const Stream & s, Value * block, Value * value) {
        b.storeOutputStreamBlock(outputName(s.output), b.getInt32(s.outputIndex), block, b.bitCast(value));
    }
    //  Each returns the position of the next item.
    Value * generateWords(KernelBuilder & b, Value * blockNo, Value * position);
    Value * generateVectors(KernelBuilder & b, Value * mask, Value * blockNo, Value * position);
    Value * generateRealign(KernelBuilder & b, Value * blockNo, Value * position);
    //  The full block of source bits from position on, of each stream (as far as nextPosition).
    std::vector<Value *> alignedSource(KernelBuilder & b, Value * position, Value * nextPosition);

    std::vector<Stream> mStreams;
    unsigned mInputCount = 0;
    const SpreadMode mMode;
    const bool mBlockModes;
    const int mMaxRuns;
};

static bool useBitSpreadKernel(const SpreadByMaskOptions & options) {
    return (SpreadModeOption != SpreadMode::Separate) && (options.fieldWidth == 64);
}

//  Spreads the streams of toSpread from streamOffset on, with 0s at the 0 bits of the mask.
static void spreadStreams(PipelineBuilder & P,
                          StreamSet * mask, StreamSet * toSpread, StreamSet * outputs,
                          unsigned streamOffset, bool zeroExtend, StreamExpandOptimization opt,
                          const SpreadByMaskOptions & options) {
    if (toSpread->getFieldWidth() < 8) {
        if (useBitSpreadKernel(options)) {
            P.CreateKernelCall<BitSpreadKernel>(mask, std::vector<BitSpreadKernel::Item>{{toSpread, streamOffset, outputs}},
                                                zeroExtend, options.itemsPerOutputUnit);
            return;
        }
        unsigned streamCount = outputs->getNumElements();
        StreamSet * const expanded = P.CreateStreamSet(streamCount);
        Scalar * base = P.CreateConstant(P.getSize(streamOffset));
        P.CreateKernelCall<StreamExpandKernel>(mask, toSpread, expanded, base, zeroExtend, opt, options.fieldWidth, options.itemsPerOutputUnit);
        P.CreateKernelCall<FieldDepositKernel>(mask, expanded, outputs, options.fieldWidth);
    } else {
        Scalar * offset = nullptr;
        if (streamOffset || toSpread->getNumElements() != outputs->getNumElements()) {
            offset = P.CreateConstant(P.getSize(streamOffset));
        }
        //  The ElemSpread kernels spread a single stream.
        const bool useElemSpread = ElemSpread && offset == nullptr && outputs->getNumElements() == 1;
        if (useElemSpread) {
            if (ShortStrides) {
                P.CreateKernelCall<ElemSpreadShortStrides>(mask, toSpread, outputs);
            } else {
                P.CreateKernelCall<ElemSpreadKernel>(mask, toSpread, outputs);
            }
        } else {
            P.CreateKernelCall<ByteSpreadByMaskKernel>(toSpread, mask, outputs, offset);
        }
    }
}

//  Sets the positions of a spread stream set where the mask is 0, which are 0 in it, to a
//  constant, or to the items of base at the same positions (replacing base).
class FillUnmarkedPositions final : public BlockOrientedKernel {
public:
    FillUnmarkedPositions(LLVMTypeSystemInterface & ts, StreamSet * mask, StreamSet * spread,
                          uint64_t fill, StreamSet * base, StreamSet * output)
    : BlockOrientedKernel(ts, [&]() -> std::string {
                              std::string name = "FillUnmarked" + spread->shapeString();
                              return name + (base ? std::string("_inPlace") : ("_" + std::to_string(fill)));
                          }(),
        {Binding{"mask", mask, FixedRate(1), Principal()}, Binding{"spread", spread}},
        {}, {}, {},
        {InternalScalar{ScalarType::NonPersistent, ts.getBitBlockType(), "EOFmask"}})
    , mFill(fill), mInPlace(base != nullptr) {
        if (mInPlace) {
            mInputStreamSets.push_back(Binding{"base", base});
            mOutputStreamSets.push_back(Binding{"output", output, FixedRate(1), InOut("base")});
        } else {
            mOutputStreamSets.push_back(Binding{"output", output});
        }
    }
protected:
    void generateDoBlockMethod(KernelBuilder & b) override;
    void generateFinalBlockMethod(KernelBuilder & b, Value * const remainingItems) override {
        b.setScalarField("EOFmask", b.bitblock_mask_from(remainingItems));
        RepeatDoBlockLogic(b);
    }
private:
    const uint64_t mFill;
    const bool mInPlace;
};

void FillUnmarkedPositions::generateDoBlockMethod(KernelBuilder & b) {
    const StreamSet * const outputs = getOutputStreamSet(0);
    const unsigned n = outputs->getNumElements();
    const unsigned fw = outputs->getFieldWidth();
    Value * const mask = b.loadInputStreamBlock("mask", b.getInt32(0));
    Value * const unmarked = b.simd_not(b.simd_or(mask, b.getScalarField("EOFmask")));
    if (fw == 1) {
        for (unsigned i = 0; i < n; i++) {
            Value * result = b.loadInputStreamBlock("spread", b.getInt32(i));
            if (mInPlace) {
                result = b.simd_or(result, b.simd_and(b.loadInputStreamBlock("base", b.getInt32(i)), unmarked));
            } else if ((i < 64) && ((mFill >> i) & 1)) {
                result = b.simd_or(result, unmarked);
            }
            b.storeOutputStreamBlock("output", b.getInt32(i), b.bitCast(result));
        }
        return;
    }
    //  Each pack has the elements of blockWidth/fw positions.
    const unsigned elemsPerPack = b.getBitBlockWidth() / fw;
    Value * const packMasks = b.CreateBitCast(unmarked, FixedVectorType::get(b.getIntNTy(elemsPerPack), fw));
    Type * const packTy = b.fwVectorType(fw);
    Value * const fill = b.getSplat(elemsPerPack, b.getIntN(fw, mFill));
    for (unsigned k = 0; k < fw; k++) {
        Value * const packMask = b.CreateBitCast(b.CreateExtractElement(packMasks, b.getInt32(k)),
                                                 FixedVectorType::get(b.getInt1Ty(), elemsPerPack));
        for (unsigned i = 0; i < n; i++) {
            Value * const spread = b.CreateBitCast(b.loadInputStreamPack("spread", b.getInt32(i), b.getInt32(k)), packTy);
            Value * const other = mInPlace ? b.CreateBitCast(b.loadInputStreamPack("base", b.getInt32(i), b.getInt32(k)), packTy) : fill;
            b.storeOutputStreamPack("output", b.getInt32(i), b.getInt32(k), b.bitCast(b.CreateSelect(packMask, other, spread)));
        }
    }
}

static void mergeStreams(PipelineBuilder & P, StreamSet * mask, StreamSet * a, StreamSet * b, StreamSet * merged,
                         const SpreadByMaskOptions & options);

static void mergeItemsByMask(PipelineBuilder & P, StreamSet * const mask, const std::vector<MaskedItem> & items,
                             const SpreadByMaskOptions & options, StreamExpandOptimization opt) {
    if (LLVM_UNLIKELY(mask->getNumElements() != 1 || mask->getFieldWidth() != 1)) {
        report_fatal_error("MergeByMask: the mask must be a single bit stream");
    }
    const bool repeating = isa<RepeatingStreamSet>(mask);
    StreamSet * spreadMask = repeating ? nullptr : mask;
    //  The bit streams to be spread by one kernel, and the filling that follows it.
    std::vector<BitSpreadKernel::Item> together;
    struct Filling {StreamSet * spread; uint64_t fill; StreamSet * base; StreamSet * output;};
    std::vector<Filling> fillings;
    for (unsigned i = 0; i < items.size(); i++) {
        const MaskedItem & item = items[i];
        const auto fail = [&](const char * const problem) {
            report_fatal_error(StringRef("SpreadByMask or MergeByMask: item " + std::to_string(i) + ": " + problem));
        };
        StreamSet * const output = item.output;
        const unsigned n = output->getNumElements();
        const auto fieldWidth = streamutils::resultStreamFieldWidth(item.marked);
        if (LLVM_UNLIKELY(streamutils::resultStreamCount(item.marked) != n || fieldWidth != output->getFieldWidth())) {
            fail("the number of streams or the field width of the input is not that of its output");
        }
        if (LLVM_UNLIKELY(fieldWidth > 1 && fieldWidth < 8)) {
            fail("streams of 2-bit or 4-bit elements are not supported");
        }
        StreamSet * const other = item.unmarked.streamSet();
        const auto kind = item.unmarked.kind();
        if (LLVM_UNLIKELY(kind != Unmarked::Kind::Fill && (other->getNumElements() != n || other->getFieldWidth() != fieldWidth))) {
            fail("the number of streams or the field width of the unmarked items is not that of the output");
        }
        if (LLVM_UNLIKELY(item.zeroExtend)) {
            if (repeating) fail("a repeating mask cannot be used with zeroExtend");
            if (fieldWidth != 1 || kind == Unmarked::Kind::Compacted) fail("zeroExtend is only for bit streams, and not for merging compacted items");
        }

        //  The kernels take consecutive streams of one stream set.
        StreamSet * marked = item.marked.bindings[0].first;
        const auto & indices = item.marked.bindings[0].second;
        unsigned offset = indices[0];
        bool consecutive = (item.marked.operation == __selops::__op::__select) && (item.marked.bindings.size() == 1);
        for (unsigned k = 0; k < indices.size(); k++) {
            if (LLVM_UNLIKELY(indices[k] >= marked->getNumElements())) {
                fail("the input does not have all of the streams selected");
            }
            consecutive &= (indices[k] == offset + k);
        }
        if (kind == Unmarked::Kind::Compacted) {
            consecutive &= (marked->getNumElements() == n);
        }
        if (!consecutive) {
            StreamSet * const selected = P.CreateStreamSet(n, fieldWidth);
            if (fieldWidth == 1) {
                P.CreateKernelCall<StreamSelect>(selected, item.marked);
            } else {
                P.CreateKernelCall<IStreamSelect>(selected, item.marked);
            }
            marked = selected;
            offset = 0;
        }

        if (kind == Unmarked::Kind::Compacted) {
            if (LLVM_UNLIKELY(repeating)) fail("a repeating mask cannot be used with compacted unmarked items");
            mergeStreams(P, mask, marked, other, output, options);
            continue;
        }
        if (spreadMask == nullptr) {
            spreadMask = P.CreateStreamSet(1);
            P.CreateKernelCall<TruncateRepeatingMask>(mask, marked, spreadMask);
        }
        uint64_t fill = item.unmarked.value();
        const unsigned fillBits = (fieldWidth == 1) ? n : fieldWidth;
        if (fillBits < 64) fill &= (uint64_t(1) << fillBits) - 1;
        const bool filled = (kind != Unmarked::Kind::Fill) || (fill != 0);
        StreamSet * const spread = filled ? P.CreateStreamSet(n, fieldWidth) : output;
        if (fieldWidth == 1 && !item.zeroExtend && useBitSpreadKernel(options)) {
            together.push_back({marked, offset, spread});
        } else {
            spreadStreams(P, spreadMask, marked, spread, offset, item.zeroExtend, opt, options);
        }
        if (filled) fillings.push_back({spread, fill, other, output});
    }
    if (!together.empty()) {
        P.CreateKernelCall<BitSpreadKernel>(spreadMask, together, false, options.itemsPerOutputUnit);
    }
    for (const Filling & f : fillings) {
        P.CreateKernelCall<FillUnmarkedPositions>(spreadMask, f.spread, f.fill, f.base, f.output);
    }
}

MaskedItem::MaskedItem(StreamSet * marked, StreamSet * output, Unmarked unmarked, bool zeroExtend)
: MaskedItem(Select(marked, streamutils::Range(0, marked->getNumElements())), output, unmarked, zeroExtend) {}

MaskedItem::MaskedItem(SelectOperation marked, StreamSet * output, Unmarked unmarked, bool zeroExtend)
: marked(std::move(marked)), output(output), unmarked(unmarked), zeroExtend(zeroExtend) {}

void MergeByMask(PipelineBuilder & P, StreamSet * mask, const std::vector<MaskedItem> & items,
                 const SpreadByMaskOptions & options) {
    mergeItemsByMask(P, mask, items, options, StreamExpandOptimization::None);
}

void SpreadByMask(PipelineBuilder & P, StreamSet * mask,
                  const std::vector<StreamSet *> & inputs,
                  const std::vector<StreamSet *> & outputs,
                  const SpreadByMaskOptions & options) {
    if (LLVM_UNLIKELY(inputs.size() != outputs.size())) {
        report_fatal_error("SpreadByMask: the inputs and outputs must be given in pairs");
    }
    std::vector<MaskedItem> items;
    items.reserve(inputs.size());
    for (unsigned i = 0; i < inputs.size(); i++) {
        items.emplace_back(inputs[i], outputs[i]);
    }
    MergeByMask(P, mask, items, options);
}

void SpreadByMask(PipelineBuilder & P,
                  StreamSet * mask, StreamSet * toSpread, StreamSet * outputs,
                  unsigned streamOffset,
                  bool zeroExtend,
                  StreamExpandOptimization opt,
                  unsigned expansionFieldWidth,
                  ProcessingRateProbabilityDistribution itemsPerOutputUnit) {
    SpreadByMaskOptions options;
    options.fieldWidth = expansionFieldWidth;
    options.itemsPerOutputUnit = itemsPerOutputUnit;
    mergeItemsByMask(P, mask,
                     {MaskedItem{Select(toSpread, streamutils::Range(streamOffset, streamOffset + outputs->getNumElements())),
                                 outputs, Unmarked::Fill(0), zeroExtend}},
                     options, opt);
}

TruncateRepeatingMask::TruncateRepeatingMask(LLVMTypeSystemInterface & ts,
                                             StreamSet * mask, StreamSet * source, StreamSet * truncated)
: MultiBlockKernel(ts, "TruncateRepeatingMask",
{Bind("mask", mask, Principal()), Bind("source", source, PopcountOf("mask"))},
{Bind("truncated", truncated, BoundedRate(0, 1))},
{}, {}, {}) {
    setStride(ts.getBitBlockWidth());
}

void TruncateRepeatingMask::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    const unsigned bw = b.getBitBlockWidth();
    Type * const sizeTy = b.getSizeTy();
    Type * const i64Ty = b.getInt64Ty();
    Constant * const ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    Constant * const BLOCK_WIDTH = b.getSize(bw);
    Constant * const WORDS_PER_BLOCK = b.getSize(bw / 64);
    Value * const produced = b.getProducedItemCount("truncated");
    BasicBlock * const entry = b.GetInsertBlock();

    //  Copy the mask.
    BasicBlock * const copyLoop = b.CreateBasicBlock("copyLoop");
    BasicBlock * const copyDone = b.CreateBasicBlock("copyDone");
    b.CreateCondBr(b.CreateICmpEQ(numOfStrides, ZERO), copyDone, copyLoop);
    b.SetInsertPoint(copyLoop);
    PHINode * const blockNo = b.CreatePHI(sizeTy, 2);
    blockNo->addIncoming(ZERO, entry);
    b.storeOutputStreamBlock("truncated", b.getInt32(0), blockNo, b.loadInputStreamBlock("mask", b.getInt32(0), blockNo));
    Value * const nextBlock = b.CreateAdd(blockNo, ONE);
    blockNo->addIncoming(nextBlock, copyLoop);
    b.CreateCondBr(b.CreateICmpULT(nextBlock, numOfStrides), copyLoop, copyDone);

    b.SetInsertPoint(copyDone);
    Value * const copied = b.CreateMul(numOfStrides, BLOCK_WIDTH);
    BasicBlock * const notFinal = b.CreateBasicBlock("notFinal");
    BasicBlock * const finalCall = b.CreateBasicBlock("final");
    BasicBlock * const segmentDone = b.CreateBasicBlock("done");
    b.CreateCondBr(b.isFinal(), finalCall, notFinal);

    b.SetInsertPoint(notFinal);
    b.setProducedItemCount("truncated", b.CreateAdd(produced, copied));
    b.CreateBr(segmentDone);

    //  Final: find the 1 bit of the mask that selects the last source item,
    //  scanning the copied mask 64 bits at a time.
    b.SetInsertPoint(finalCall);
    Value * const remaining = b.CreateSub(b.getAvailableItemCount("source"), b.getProcessedItemCount("source"));
    Value * const totalWords = b.CreateMul(numOfStrides, WORDS_PER_BLOCK);
    Value * const words = b.CreatePointerCast(b.getOutputStreamBlockPtr("truncated", b.getInt32(0), ZERO), PointerType::getUnqual(b.getContext()));
    BasicBlock * const scanLoop = b.CreateBasicBlock("scanLoop");
    BasicBlock * const scanNext = b.CreateBasicBlock("scanNext");
    BasicBlock * const found = b.CreateBasicBlock("found");
    BasicBlock * const clearLoop = b.CreateBasicBlock("clearLoop");
    BasicBlock * const clearDone = b.CreateBasicBlock("clearDone");
    BasicBlock * const setCut = b.CreateBasicBlock("setCut");
    BasicBlock * const zeroLoop = b.CreateBasicBlock("zeroLoop");
    BasicBlock * const zeroDone = b.CreateBasicBlock("zeroDone");
    b.CreateCondBr(b.CreateOr(b.CreateICmpEQ(remaining, ZERO), b.CreateICmpEQ(totalWords, ZERO)), setCut, scanLoop);

    b.SetInsertPoint(scanLoop);
    PHINode * const wordIdx = b.CreatePHI(sizeTy, 2);
    PHINode * const toFind = b.CreatePHI(sizeTy, 2);
    wordIdx->addIncoming(ZERO, finalCall);
    toFind->addIncoming(remaining, finalCall);
    Value * const word = b.CreateLoad(i64Ty, b.CreateGEP(i64Ty, words, wordIdx));
    Value * const count = b.CreateZExtOrTrunc(b.CreatePopcount(word), sizeTy);
    b.CreateCondBr(b.CreateICmpUGE(count, toFind), found, scanNext);

    b.SetInsertPoint(scanNext);
    Value * const nextWord = b.CreateAdd(wordIdx, ONE);
    wordIdx->addIncoming(nextWord, scanNext);
    toFind->addIncoming(b.CreateSub(toFind, count), scanNext);
    //  If the mask has too few 1 bits, keep all of it.
    b.CreateCondBr(b.CreateICmpULT(nextWord, totalWords), scanLoop, setCut);

    //  Clear the lowest toFind - 1 bits of the word; the cut follows the lowest remaining one.
    b.SetInsertPoint(found);
    Value * const initialToClear = b.CreateSub(toFind, ONE);
    b.CreateBr(clearLoop);
    b.SetInsertPoint(clearLoop);
    PHINode * const bits = b.CreatePHI(i64Ty, 2);
    PHINode * const toClear = b.CreatePHI(sizeTy, 2);
    bits->addIncoming(word, found);
    toClear->addIncoming(initialToClear, found);
    BasicBlock * const clearOne = b.CreateBasicBlock("clearOne");
    b.CreateCondBr(b.CreateICmpEQ(toClear, ZERO), clearDone, clearOne);
    b.SetInsertPoint(clearOne);
    bits->addIncoming(b.CreateAnd(bits, b.CreateSub(bits, b.getInt64(1))), clearOne);
    toClear->addIncoming(b.CreateSub(toClear, ONE), clearOne);
    b.CreateBr(clearLoop);
    b.SetInsertPoint(clearDone);
    Value * const bitPos = b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(bits, "", true), sizeTy);
    Value * const foundCut = b.CreateAdd(b.CreateMul(wordIdx, b.getSize(64)), b.CreateAdd(bitPos, ONE));
    b.CreateBr(setCut);

    //  Zero the mask bits after the cut, so that kernels reading whole blocks see no more 1 bits.
    b.SetInsertPoint(setCut);
    PHINode * const cut = b.CreatePHI(sizeTy, 4);
    cut->addIncoming(ZERO, finalCall);
    cut->addIncoming(copied, scanNext);
    cut->addIncoming(foundCut, clearDone);
    Value * const cutWord = b.CreateUDiv(cut, b.getSize(64));
    Value * const keepBits = b.CreateZExtOrTrunc(b.CreateURem(cut, b.getSize(64)), i64Ty);
    b.CreateCondBr(b.CreateICmpULT(cutWord, totalWords), zeroLoop, zeroDone);
    b.SetInsertPoint(zeroLoop);
    PHINode * const zeroIdx = b.CreatePHI(sizeTy, 2);
    zeroIdx->addIncoming(cutWord, setCut);
    Value * const zeroPtr = b.CreateGEP(i64Ty, words, zeroIdx);
    //  In the word of the cut, keep the bits below it; zero the later words entirely.
    Value * const lowMask = b.CreateSub(b.CreateShl(b.getInt64(1), keepBits), b.getInt64(1));
    Value * const keep = b.CreateSelect(b.CreateICmpEQ(zeroIdx, cutWord), lowMask, b.getInt64(0));
    b.CreateStore(b.CreateAnd(b.CreateLoad(i64Ty, zeroPtr), keep), zeroPtr);
    Value * const nextZero = b.CreateAdd(zeroIdx, ONE);
    zeroIdx->addIncoming(nextZero, zeroLoop);
    b.CreateCondBr(b.CreateICmpULT(nextZero, totalWords), zeroLoop, zeroDone);
    b.SetInsertPoint(zeroDone);
    b.setProducedItemCount("truncated", b.CreateAdd(produced, cut));
    b.CreateBr(segmentDone);

    b.SetInsertPoint(segmentDone);
}

void ExpandFilter(PipelineBuilder & P,
                  StreamSet * spreadMask, StreamSet * filter, StreamSet * expanded) {
    MergeByMask(P, spreadMask, {MaskedItem{filter, expanded, Unmarked::Fill(1)}});
}

class ElemMergeKernel final  : public MultiBlockKernel {
public:
    ElemMergeKernel(LLVMTypeSystemInterface & ts,
                       StreamSet * mask,
                       StreamSet * source1,
                       StreamSet * source2,
                       StreamSet * merged);
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfStrides) override;
private:
    const unsigned mElemWidth;
};

static void mergeStreams(PipelineBuilder & P, StreamSet * mask, StreamSet * a, StreamSet * b, StreamSet * merged,
                         const SpreadByMaskOptions & options) {
    unsigned elems = merged->getNumElements();
    unsigned fw = merged->getFieldWidth();
    //  StreamMergeKernel merges bit streams only: streams of wider fields (bytes) are merged
    //  by ElemMergeKernel (a single stream) or by spreading each source (several streams, or
    //  without ElemSpread).
    const bool wideFields = fw >= 8;
    if (SeparatedMergeByMask || (wideFields && !(ElemSpread && elems == 1))) {
        StreamSet * expandedA = P.CreateStreamSet(elems, fw);
        spreadStreams(P, mask, a, expandedA, 0, false, StreamExpandOptimization::None, options);
        StreamSet * inverted = P.CreateStreamSet(1);
        Invert(P, mask, inverted);
        StreamSet * expandedB = P.CreateStreamSet(elems, fw);
        spreadStreams(P, inverted, b, expandedB, 0, false, StreamExpandOptimization::None, options);

        OrCombine(P, expandedA, expandedB, merged);
    } else if (wideFields) {
        P.CreateKernelCall<ElemMergeKernel>(mask, a, b, merged);
    } else {
        unsigned streamOffset = 0;
        Scalar * base = P.CreateConstant(P.getSize(streamOffset));
        P.CreateKernelCall<StreamMergeKernel>(mask, a, b, merged, base, options.fieldWidth);
    }
}

void MergeByMask(PipelineBuilder & P, StreamSet * mask, StreamSet * a, StreamSet * b, StreamSet * merged) {
    MergeByMask(P, mask, {MaskedItem{a, merged, Unmarked::Compacted(b)}});
}

const unsigned StreamExpandStrideSize = 4;

StreamExpandKernel::StreamExpandKernel(LLVMTypeSystemInterface & ts,
                                       StreamSet * mask,
                                       StreamSet * source,
                                       StreamSet * expanded,
                                       Scalar * base,
                                       bool zeroExtend,
                                       const StreamExpandOptimization opt,
                                       const unsigned FieldWidth, ProcessingRateProbabilityDistribution itemsPerOutputUnitProbability)
: MultiBlockKernel(ts, [&]() -> std::string {
                        std::string tmp;
                        raw_string_ostream nm(tmp);
                        nm << "streamExpand"  << StreamExpandStrideSize << ':' << FieldWidth;
                        if (opt == StreamExpandOptimization::NullCheck)  {
                            nm << 'N';
                        }
                        nm << '_' << source->getNumElements() << ':' << expanded->getNumElements();
                        if (zeroExtend) nm << "z";
                        nm.flush();
                        return tmp;
                    }(),
{Bind("marker", mask, Principal())},
{Binding{"output", expanded}},
// input scalar
{Binding{"base", base}},
{}, {})
, mFieldWidth(FieldWidth)
, mSelectedStreamCount(expanded->getNumElements())
, mOptimization(opt) {
    setStride(StreamExpandStrideSize * ts.getBitBlockWidth());
    if (zeroExtend) {
        mInputStreamSets.emplace_back(Bind("source", source, PopcountOf("marker"), itemsPerOutputUnitProbability, ZeroExtended(), EmptyReadOverflow()));
    } else {
        mInputStreamSets.emplace_back(Bind("source", source, PopcountOf("marker"), itemsPerOutputUnitProbability, EmptyReadOverflow()));
    }
}

void StreamExpandKernel::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    Type * fieldWidthTy = b.getIntNTy(mFieldWidth);
    Type * sizeTy = b.getSizeTy();
    const unsigned numFields = b.getBitBlockWidth() / mFieldWidth;

    Constant * const ZERO = b.getSize(0);
    Constant * BLOCK_WIDTH = ConstantInt::get(sizeTy, b.getBitBlockWidth());
    Constant * FIELD_WIDTH = ConstantInt::get(sizeTy, mFieldWidth);
    Constant * fwSplat = b.getSplat(numFields, ConstantInt::get(fieldWidthTy, mFieldWidth));
    Constant * fw_sub1Splat = b.getSplat(numFields, ConstantInt::get(fieldWidthTy, mFieldWidth - 1));

    BasicBlock * entry = b.GetInsertBlock();
    BasicBlock * expandLoop = b.CreateBasicBlock("expandLoop");
    BasicBlock * expansionDone = b.CreateBasicBlock("expansionDone");
    Value * numOfBlocks = numOfStrides;
    if (getStride() != b.getBitBlockWidth()) {
        assert ((getStride() % b.getBitBlockWidth()) == 0);
        ConstantInt * const mult = b.getSize(getStride() / b.getBitBlockWidth());
        numOfBlocks = b.CreateMul(numOfStrides, mult);
    }

    Value * processedSourceItems = b.getProcessedItemCount("source");
    Value * initialSourceOffset = b.CreateURem(processedSourceItems, BLOCK_WIDTH);
    Value * const streamBase = b.getScalarField("base");

    SmallVector<Value *, 16> pendingData(mSelectedStreamCount);
    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        Constant * const streamIndex = ConstantInt::get(streamBase->getType(), i);
        Value * const streamOffset = b.CreateAdd(streamBase, streamIndex);
        pendingData[i] = b.loadInputStreamBlock("source", streamOffset, ZERO);
    }

    b.CreateBr(expandLoop);
    // Main Loop
    b.SetInsertPoint(expandLoop);
    const unsigned incomingCount = (mOptimization == StreamExpandOptimization::NullCheck) ? 3 : 2;
    PHINode * blockNoPhi = b.CreatePHI(b.getSizeTy(), incomingCount);
    PHINode * pendingOffsetPhi = b.CreatePHI(b.getSizeTy(), incomingCount);
    SmallVector<PHINode *, 16> pendingDataPhi(mSelectedStreamCount);
    blockNoPhi->addIncoming(ZERO, entry);
    pendingOffsetPhi->addIncoming(initialSourceOffset, entry);
    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        pendingDataPhi[i] = b.CreatePHI(b.getBitBlockType(), incomingCount);
        pendingDataPhi[i]->addIncoming(pendingData[i], entry);
    }

    Value * deposit_mask = b.loadInputStreamBlock("marker", ZERO, blockNoPhi);
    Value * nextBlk = b.CreateAdd(blockNoPhi, b.getSize(1));
    Value * moreToDo = b.CreateICmpNE(nextBlk, numOfBlocks);
    if (mOptimization == StreamExpandOptimization::NullCheck) {
        BasicBlock * expandLoopContinue = b.CreateBasicBlock("expandLoopContinue");
        BasicBlock * nullMarkers = b.CreateBasicBlock("nullMarkers");
        b.CreateCondBr(b.bitblock_any(deposit_mask), expandLoopContinue, nullMarkers);

        b.SetInsertPoint(nullMarkers);
        Constant * zeroes = b.allZeroes();
        for (unsigned i = 0; i < mSelectedStreamCount; i++) {
            b.storeOutputStreamBlock("output", b.getInt32(i), blockNoPhi, zeroes);
        }
        blockNoPhi->addIncoming(nextBlk, nullMarkers);
        pendingOffsetPhi->addIncoming(pendingOffsetPhi, nullMarkers);
        for (unsigned i = 0; i < mSelectedStreamCount; i++) {
            pendingDataPhi[i]->addIncoming(pendingDataPhi[i], nullMarkers);
        }
        b.CreateCondBr(moreToDo, expandLoop, expansionDone);

        b.SetInsertPoint(expandLoopContinue);
    }
    // The fast path: with nothing inserted in the block (its deposit mask all
    // ones) and the source at a block boundary (as when nothing has been
    // inserted), the output block is the pending source block, and the next
    // source block is pending.
    {
        BasicBlock * const fastExpand = b.CreateBasicBlock("fastExpand");
        BasicBlock * const generalExpand = b.CreateBasicBlock("generalExpand");
        Value * const unaligned = b.CreateICmpNE(b.CreateURem(pendingOffsetPhi, BLOCK_WIDTH), ZERO);
        b.CreateCondBr(b.CreateOr(unaligned, b.bitblock_any(b.simd_not(deposit_mask))), generalExpand, fastExpand);
        b.SetInsertPoint(fastExpand);
        Value * const fastPendingOffset = b.CreateAdd(pendingOffsetPhi, BLOCK_WIDTH);
        Value * const fastSrcBlockNo = b.CreateUDiv(fastPendingOffset, BLOCK_WIDTH);
        SmallVector<Value *, 16> fastSource(mSelectedStreamCount);
        for (unsigned i = 0; i < mSelectedStreamCount; i++) {
            Constant * const streamIndex = ConstantInt::get(streamBase->getType(), i);
            Value * const streamOffset = b.CreateAdd(streamBase, streamIndex);
            b.storeOutputStreamBlock("output", b.getInt32(i), blockNoPhi, pendingDataPhi[i]);
            fastSource[i] = b.loadInputStreamBlock("source", streamOffset, fastSrcBlockNo);
        }
        blockNoPhi->addIncoming(nextBlk, fastExpand);
        pendingOffsetPhi->addIncoming(fastPendingOffset, fastExpand);
        for (unsigned i = 0; i < mSelectedStreamCount; i++) {
            pendingDataPhi[i]->addIncoming(fastSource[i], fastExpand);
        }
        b.CreateCondBr(moreToDo, expandLoop, expansionDone);
        b.SetInsertPoint(generalExpand);
    }
    // Calculate the field values and offsets we need for assembling a
    // a full block of source bits.  Assembly will use the following operations.
    // A = b.simd_srlv(fw, b.mvmd_dsll(fw, source, pending, field_offset_lo), bit_offset);
    // B = b.simd_sllv(fw, b.mvmd_dsll(fw, source, pending, field_offset_hi), shift_fwd);
    // all_source_bits = simd_or(A, B);
    Value * pendingOffset = b.CreateURem(pendingOffsetPhi, BLOCK_WIDTH);

    // Value * pendingItems = b.CreateURem(b.CreateSub(bwConst, pendingOffset), bwConst);
    Value * pendingItems = b.CreateSub(BLOCK_WIDTH, pendingOffset);

    Value * field_offset_lo = b.CreateCeilUDiv(pendingItems, FIELD_WIDTH);
    Value * bit_offset = b.simd_fill(mFieldWidth, b.CreateURem(pendingOffset, FIELD_WIDTH));
    // Carefully avoid a shift by the full fieldwith (which gives a poison value).
    // field_offset_lo + 1 unless the bit_offset is 0, in which case it is just field_offset_lo.
    Value * field_offset_hi =  b.CreateUDiv(pendingItems, FIELD_WIDTH);
    // fw - bit_offset, unless bit_offset is 0, in which case, the shift_fwd is 0.
    Value * shift_fwd = b.CreateURem(b.CreateSub(fwSplat, bit_offset), fwSplat);

    // Once all source bits are assembled, they need to be distributed to the
    // output fields in accord with the popcounts of the deposit mask fields.
    // The bits for each output field will typically come from (at most) two
    // source fields, with offsets.  Calculate the field numbers and offsets.

    Value * fieldPopCounts = b.simd_popcount(mFieldWidth, deposit_mask);
    // For each field determine the (partial) sum popcount of all fields prior to
    // the current field.

    Value * partialSum = b.hsimd_partial_sum(mFieldWidth, fieldPopCounts);
    assert (partialSum->getType() == fwSplat->getType());
    Value * const blockPopCount = b.CreateZExtOrTrunc(b.CreateExtractElement(partialSum, numFields - 1), sizeTy);
    partialSum = b.mvmd_slli(mFieldWidth, partialSum, 1);
    assert (partialSum->getType() == fwSplat->getType());
    Value * const source_field_lo = b.CreateUDiv(partialSum, fwSplat);
    Value * const source_field_hi = b.CreateUDiv(b.CreateAdd(partialSum, fw_sub1Splat), fwSplat);
    Value * const source_shift_lo = b.CreateAnd(partialSum, fw_sub1Splat);  // parallel URem
    Value * const source_shift_hi = b.CreateAnd(b.CreateSub(fwSplat, source_shift_lo), fw_sub1Splat);
    // The source stream may not be positioned at a block boundary.  Partial data
    // has been saved in the kernel state, determine the next full block number
    // for loading source streams.
    Value * const newPendingOffset = b.CreateAdd(pendingOffsetPhi, blockPopCount);
    Value * const srcBlockNo = b.CreateUDiv(newPendingOffset, BLOCK_WIDTH);

    // Now load and process source streams.
    SmallVector<Value *, 16> sourceData(mSelectedStreamCount);
    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        Constant * const streamIndex = ConstantInt::get(streamBase->getType(), i);
        Value * const streamOffset = b.CreateAdd(streamBase, streamIndex);
        sourceData[i] = b.loadInputStreamBlock("source", streamOffset, srcBlockNo);
        Value * A = b.simd_srlv(mFieldWidth, b.mvmd_dsll(mFieldWidth, sourceData[i], pendingDataPhi[i], field_offset_lo), bit_offset);
        Value * B = b.simd_sllv(mFieldWidth, b.mvmd_dsll(mFieldWidth, sourceData[i], pendingDataPhi[i], field_offset_hi), shift_fwd);
        Value * full_source_block = b.CreateOr(A, B, "toExpand");
        Value * C = b.simd_srlv(mFieldWidth, b.mvmd_shuffle(mFieldWidth, full_source_block, source_field_lo), source_shift_lo);
        Value * D = b.simd_sllv(mFieldWidth, b.mvmd_shuffle(mFieldWidth, full_source_block, source_field_hi), source_shift_hi);
        Value * output = b.bitCast(b.CreateOr(C, D, "expanded"));
        b.storeOutputStreamBlock("output", b.getInt32(i), blockNoPhi, output);
    }
    //
    // Update loop control Phis for the next iteration.
    //
    blockNoPhi->addIncoming(nextBlk, b.GetInsertBlock());
    pendingOffsetPhi->addIncoming(newPendingOffset, b.GetInsertBlock());
    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        pendingDataPhi[i]->addIncoming(sourceData[i], b.GetInsertBlock());
    }
    //
    // Now continue the loop if there are more blocks to process.
    b.CreateCondBr(moreToDo, expandLoop, expansionDone);

    b.SetInsertPoint(expansionDone);
}

std::string BitSpreadKernel::signature(const std::vector<Item> & items, bool zeroExtend) {
    std::string name;
    raw_string_ostream out(name);
    out << "bitSpread" << StreamExpandStrideSize;
    if (SpreadModeOption != SpreadMode::Auto) out << (SpreadModeOption == SpreadMode::Words ? "w" : "v");
    if (!SpreadBlockModes) out << "g";
    if (SpreadMaxRunsOption >= 0) out << "r" << SpreadMaxRunsOption;
    if (zeroExtend) out << "z";
    //  (the number of the first item with the same source tells how the inputs are bound)
    for (unsigned i = 0; i < items.size(); i++) {
        unsigned first = 0;
        while (items[first].source != items[i].source) first++;
        out << '_' << items[i].source->getNumElements() << '.' << first << '+' << items[i].offset << ':' << items[i].output->getNumElements();
    }
    out.flush();
    return name;
}

BitSpreadKernel::BitSpreadKernel(LLVMTypeSystemInterface & ts, StreamSet * mask, const std::vector<Item> & items,
                                 bool zeroExtend, ProcessingRateProbabilityDistribution itemsPerOutputUnit)
: MultiBlockKernel(ts, signature(items, zeroExtend), {Bind("mask", mask, Principal())}, {}, {}, {}, {})
, mMode(SpreadModeOption)
, mBlockModes(SpreadBlockModes)
, mMaxRuns(SpreadMaxRunsOption) {
    assert (items.size() == 1 || !zeroExtend);
    setStride(StreamExpandStrideSize * ts.getBitBlockWidth());
    std::vector<StreamSet *> sources;
    for (unsigned i = 0; i < items.size(); i++) {
        const Item & item = items[i];
        const unsigned k = std::find(sources.begin(), sources.end(), item.source) - sources.begin();
        if (k == sources.size()) {
            sources.push_back(item.source);
            if (zeroExtend) {
                mInputStreamSets.emplace_back(Bind(sourceName(k), item.source, PopcountOf("mask"), itemsPerOutputUnit, ZeroExtended(), EmptyReadOverflow()));
            } else {
                mInputStreamSets.emplace_back(Bind(sourceName(k), item.source, PopcountOf("mask"), itemsPerOutputUnit, EmptyReadOverflow()));
            }
        }
        mOutputStreamSets.emplace_back(Bind(outputName(i), item.output));
        for (unsigned j = 0; j < item.output->getNumElements(); j++) {
            mStreams.push_back({k, item.offset + j, i, j});
        }
    }
    mInputCount = sources.size();
}

void BitSpreadKernel::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    Type * const sizeTy = b.getSizeTy();
    Constant * const ZERO = b.getSize(0);
    Constant * const BLOCK_WIDTH = b.getSize(b.getBitBlockWidth());
    Value * const numOfBlocks = b.CreateMul(numOfStrides, b.getSize(getStride() / b.getBitBlockWidth()));
    //  Positions are relative to the source block of the first item.  All sources have been
    //  processed as far, as they have the same rate.
    Value * const initialPosition = b.CreateURem(b.getProcessedItemCount(sourceName(0)), BLOCK_WIDTH);

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const spreadLoop = b.CreateBasicBlock("spreadLoop");
    BasicBlock * const general = b.CreateBasicBlock("generalBlock");
    BasicBlock * const next = b.CreateBasicBlock("nextBlock");
    BasicBlock * const done = b.CreateBasicBlock("spreadDone");
    b.CreateBr(spreadLoop);

    b.SetInsertPoint(spreadLoop);
    PHINode * const blockNo = b.CreatePHI(sizeTy, 2);
    blockNo->addIncoming(ZERO, entry);
    PHINode * const position = b.CreatePHI(sizeTy, 2);
    position->addIncoming(initialPosition, entry);
    Value * const mask = b.loadInputStreamBlock("mask", ZERO, blockNo);
    SmallVector<std::pair<Value *, BasicBlock *>, 4> nextPositions;
    auto finishBlock = [&](Value * nextPosition) {
        nextPositions.emplace_back(nextPosition, b.GetInsertBlock());
        b.CreateBr(next);
    };
    if (mBlockModes) {
        BasicBlock * const marked = b.CreateBasicBlock("someMarked", general);
        BasicBlock * const emptyBlock = b.CreateBasicBlock("emptyBlock", general);
        BasicBlock * const fullBlock = b.CreateBasicBlock("fullBlock", general);
        BasicBlock * const copyBlock = b.CreateBasicBlock("copyBlock", general);
        BasicBlock * const realignBlock = b.CreateBasicBlock("realignBlock", general);
        b.CreateCondBr(b.bitblock_any(mask), marked, emptyBlock);

        b.SetInsertPoint(emptyBlock);
        for (const Stream & s : mStreams) storeOutput(b, s, blockNo, b.allZeroes());
        finishBlock(position);

        b.SetInsertPoint(marked);
        b.CreateCondBr(b.bitblock_any(b.simd_not(mask)), general, fullBlock);

        b.SetInsertPoint(fullBlock);
        b.CreateCondBr(b.CreateICmpEQ(b.CreateURem(position, BLOCK_WIDTH), ZERO), copyBlock, realignBlock);

        b.SetInsertPoint(copyBlock);
        Value * const sourceBlock = b.CreateUDiv(position, BLOCK_WIDTH);
        for (const Stream & s : mStreams) storeOutput(b, s, blockNo, loadSource(b, s, sourceBlock));
        finishBlock(b.CreateAdd(position, BLOCK_WIDTH));

        b.SetInsertPoint(realignBlock);
        finishBlock(generateRealign(b, blockNo, position));
    } else {
        b.CreateBr(general);
    }

    b.SetInsertPoint(general);
    const bool byWords = (mMode == SpreadMode::Words) || (mMode == SpreadMode::Auto && b.preferSpreadByWords(mStreams.size()));
    finishBlock(byWords ? generateWords(b, blockNo, position) : generateVectors(b, mask, blockNo, position));

    b.SetInsertPoint(next);
    PHINode * const nextPosition = b.CreatePHI(sizeTy, nextPositions.size());
    for (const auto & p : nextPositions) nextPosition->addIncoming(p.first, p.second);
    Value * const nextBlockNo = b.CreateAdd(blockNo, b.getSize(1));
    blockNo->addIncoming(nextBlockNo, next);
    position->addIncoming(nextPosition, next);
    b.CreateCondBr(b.CreateICmpNE(nextBlockNo, numOfBlocks), spreadLoop, done);

    b.SetInsertPoint(done);
}

//  The streams are the outer loop: a source word is then kept in a register until it is used
//  again for the next word of the mask, whatever the number of streams.
Value * BitSpreadKernel::generateWords(KernelBuilder & b, Value * blockNo, Value * position) {
    std::vector<std::string> sources;
    for (unsigned i = 0; i < mInputCount; i++) sources.push_back(sourceName(i));
    const std::vector<Value *> maskWords = loadMaskWords(b, "mask", blockNo);
    const SourceWords source = locateWords(b, sources, b.getInt32(0), maskWords, position);
    for (const Stream & s : mStreams) {
        Value * const outputPtr = b.getOutputStreamBlockPtr(outputName(s.output), b.getInt32(s.outputIndex), blockNo);
        const std::vector<Value *> bits = depositWords(b, source, s.input, s.inputIndex, maskWords);
        for (unsigned k = 0; k < bits.size(); k++) {
            b.CreateAlignedStore(bits[k], b.CreateGEP(b.getIntNTy(W), outputPtr, b.getInt32(k)), W / 8);
        }
    }
    return source.nextPosition;
}

std::vector<Value *> BitSpreadKernel::alignedSource(KernelBuilder & b, Value * position, Value * nextPosition) {
    const AlignedBlocks blocks(b, position, nextPosition);
    std::vector<Value *> result;
    result.reserve(mStreams.size());
    for (const Stream & s : mStreams) {
        result.push_back(blocks.load(b, sourceName(s.input), b.getInt32(s.inputIndex)));
    }
    return result;
}

Value * BitSpreadKernel::generateRealign(KernelBuilder & b, Value * blockNo, Value * position) {
    Value * const nextPosition = b.CreateAdd(position, b.getSize(b.getBitBlockWidth()));
    const std::vector<Value *> source = alignedSource(b, position, nextPosition);
    for (unsigned i = 0; i < mStreams.size(); i++) storeOutput(b, mStreams[i], blockNo, source[i]);
    return nextPosition;
}

//  The source bits of the block are expanded, so that each field has those for the 1 bits of
//  the same field of the mask, and deposited in the fields.
Value * BitSpreadKernel::generateVectors(KernelBuilder & b, Value * mask, Value * blockNo, Value * position) {
    Type * const fieldTy = b.getIntNTy(W);
    const unsigned numFields = b.getBitBlockWidth() / W;
    const unsigned n = mStreams.size();
    Constant * const widthSplat = b.getSplat(numFields, b.getIntN(W, W));
    Constant * const widthLessOne = b.getSplat(numFields, b.getIntN(W, W - 1));
    Constant * const ones = b.getSplat(numFields, b.getIntN(W, 1));
    Value * partialSum = b.hsimd_partial_sum(W, b.simd_popcount(W, mask));
    Value * const blockPopCount = b.CreateZExtOrTrunc(b.mvmd_extract(W, partialSum, numFields - 1), b.getSizeTy());
    Value * const nextPosition = b.CreateAdd(position, blockPopCount);
    //  The first of the bits of each field, and the source fields and shifts for them.
    partialSum = b.fwCast(W, b.mvmd_slli(W, partialSum, 1));
    Value * const lowField = b.CreateUDiv(partialSum, widthSplat);
    Value * const highField = b.CreateUDiv(b.CreateAdd(partialSum, widthLessOne), widthSplat);
    Value * const lowShift = b.CreateAnd(partialSum, widthLessOne);
    Value * const highShift = b.CreateAnd(b.CreateSub(widthSplat, lowShift), widthLessOne);
    std::vector<Value *> expanded = alignedSource(b, position, nextPosition);
    for (Value * & bits : expanded) {
        Value * const low = b.simd_srlv(W, b.mvmd_shuffle(W, bits, lowField), lowShift);
        Value * const high = b.simd_sllv(W, b.mvmd_shuffle(W, bits, highField), highShift);
        bits = b.bitCast(b.CreateOr(low, high));
    }
    auto deposit = [&]() {
        if (b.preferScalarPdep(W, n)) {
            // Each field by itself, to memory (a vector is not assembled from the results).
            std::vector<Value *> maskField(numFields);
            for (unsigned k = 0; k < numFields; k++) maskField[k] = b.mvmd_extract(W, mask, k);
            for (unsigned i = 0; i < n; i++) {
                Value * const outputPtr = b.getOutputStreamBlockPtr(outputName(mStreams[i].output), b.getInt32(mStreams[i].outputIndex), blockNo);
                for (unsigned k = 0; k < numFields; k++) {
                    b.CreateStore(b.CreatePdeposit(b.mvmd_extract(W, expanded[i], k), maskField[k]), b.CreateGEP(fieldTy, outputPtr, b.getInt32(k)));
                }
            }
        } else {
            // (together, so that the mask's own work is done once: idisa_builder.cpp)
            const std::vector<Value *> output = b.simd_pdep(W, expanded, mask);
            for (unsigned i = 0; i < n; i++) storeOutput(b, mStreams[i], blockNo, output[i]);
        }
    };
    if (mMaxRuns < 0 ? !b.preferSpreadByRuns(n) : (mMaxRuns == 0)) {
        deposit();
        return nextPosition;
    }
    //  A field with at most 2 runs of 1s needs only a shift and an AND for each.
    Value * const m = b.fwCast(W, mask);
    //  (every run begins with a transition; it ends with another, unless at the end of the field)
    Value * const transitions = b.simd_popcount(W, b.simd_xor(m, b.simd_slli(W, m, 1)));
    Value * const many = b.bitblock_any(b.simd_ugt(W, transitions, b.getSplat(numFields, b.getIntN(W, 4))));
    BasicBlock * const byRuns = b.CreateBasicBlock("depositRuns");
    BasicBlock * const byPdep = b.CreateBasicBlock("depositFields");
    BasicBlock * const deposited = b.CreateBasicBlock("deposited");
    b.CreateCondBr(many, byPdep, byRuns);

    b.SetInsertPoint(byRuns);
    auto trailingZeros = [&](Value * x) {
        return b.simd_popcount(W, b.simd_and(b.simd_not(x), b.simd_sub(W, x, ones)));
    };
    Value * const lowest = b.simd_and(m, b.simd_sub(W, Constant::getNullValue(m->getType()), m));
    Value * const run2 = b.fwCast(W, b.simd_and(m, b.simd_add(W, m, lowest)));
    Value * const run1 = b.fwCast(W, b.simd_xor(m, run2));
    //  (a field without a first or second run has some shift within the field, and the AND gives 0)
    Value * const shift1 = b.simd_and(trailingZeros(m), widthLessOne);
    Value * const shift2 = b.simd_and(b.simd_sub(W, trailingZeros(run2), b.simd_popcount(W, run1)), widthLessOne);
    for (unsigned i = 0; i < n; i++) {
        Value * const bits1 = b.simd_and(b.simd_sllv(W, expanded[i], shift1), run1);
        Value * const bits2 = b.simd_and(b.simd_sllv(W, expanded[i], shift2), run2);
        storeOutput(b, mStreams[i], blockNo, b.simd_or(bits1, bits2));
    }
    b.CreateBr(deposited);

    b.SetInsertPoint(byPdep);
    deposit();
    b.CreateBr(deposited);
    b.SetInsertPoint(deposited);
    return nextPosition;
}

ElemMergeKernel::ElemMergeKernel(LLVMTypeSystemInterface & ts,
                                       StreamSet * mask,
                                       StreamSet * source1,
                                       StreamSet * source2,
                                       StreamSet * merged)
: MultiBlockKernel(ts, [&]() -> std::string {
                        std::string tmp;
                        raw_string_ostream nm(tmp);
                        nm << "elemMerge";
                        nm << '_' << source1->getFieldWidth();
                        nm.flush();
                        return tmp;
                    }(),
{Binding("mask", mask, FixedRate(1), Principal()),
 Binding("source1", source1, PopcountOf("mask"), EmptyReadOverflow()),
 Binding("source2", source2, PopcountOfNot("mask"), EmptyReadOverflow())},
{Binding{"merged", merged}},
{}, {}, {}), mElemWidth(source1->getFieldWidth()) {
    //setStride(ts.getBitBlockWidth()/mElemWidth);
}

void ElemMergeKernel::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    const unsigned maskWidth = b.getBitBlockWidth()/mElemWidth;
    IntegerType * const sizeTy = b.getSizeTy();
    IntegerType * const maskTy = b.getIntNTy(maskWidth);
    Type * const elemVecTy = b.fwVectorType(mElemWidth);

    auto & DL = b.getModule()->getDataLayout();

    Constant * const sz_ZERO = b.getSize(0);
    Constant * const ELEMS_PER_PACK = ConstantInt::get(sizeTy, maskWidth);
    Constant * const UREM_MASK = ConstantInt::get(sizeTy, maskWidth - 1);

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const elemMergeLoop = b.CreateBasicBlock("elemMergeLoop");
    BasicBlock * const elemMergeDone = b.CreateBasicBlock("elemMergeDone");

    Value * numOfIterations = numOfStrides;
    if (getStride() != maskWidth) {
        assert ((getStride() % b.getBitBlockWidth()) == 0);
        numOfIterations = b.CreateMul(numOfStrides, b.getSize(getStride() / maskWidth));
    }
    Value * const maskBasePtr = b.getInputStreamBlockPtr("mask", sz_ZERO);

    const auto elemVecTyAlign = b.getAlignOf(DL, elemVecTy);

    std::vector<std::string> source = {"source1", "source2"};
    Value * initialSourceOffset[2];
    Value * sourcePackPtr[2];
    Value * initialPendingData[2];
    for (unsigned i = 0; i < 2; i++) {
        Value * const processedSourceItems = b.getProcessedItemCount(source[i]);
        initialSourceOffset[i] = b.CreateAnd(processedSourceItems, UREM_MASK);
        Value * const sourceItemBase = b.CreateSub(processedSourceItems, initialSourceOffset[i]);
        sourcePackPtr[i] = b.getRawInputPointer(source[i], sourceItemBase);
        initialPendingData[i] = b.CreateAlignedLoad(elemVecTy, sourcePackPtr[i], elemVecTyAlign);
    }

    Value * const outputPackPtr = b.getOutputStreamBlockPtr("merged", sz_ZERO);
    const auto maskTyAlign = b.getAlignOf(DL, maskTy);

    b.CreateBr(elemMergeLoop);

    b.SetInsertPoint(elemMergeLoop);
    PHINode * const maskNoPhi = b.CreatePHI(sizeTy, 2);
    maskNoPhi->addIncoming(sz_ZERO, entry);
    PHINode * const outputOffsetPhi = b.CreatePHI(sizeTy, 2);
    outputOffsetPhi->addIncoming(sz_ZERO, entry);
    PHINode * sourceOffsetPhi[2];
    PHINode * pendingDataPhi[2];
    for (unsigned i = 0; i < 2; i++) {
        sourceOffsetPhi[i] = b.CreatePHI(sizeTy, 2);
        pendingDataPhi[i] = b.CreatePHI(elemVecTy, 2);
        sourceOffsetPhi[i]->addIncoming(initialSourceOffset[i], entry);
        pendingDataPhi[i]->addIncoming(initialPendingData[i], entry);
    }

    Value * mask = nullptr;
    Value * maskPopCount = nullptr;

    Value * spread[2];
    for (unsigned i = 0; i < 2; i++) {

//        Value * const pendingPackNo = b.CreateUDiv(sourceOffsetPhi[i], ELEMS_PER_PACK);
        // Elements in the pending pack may already have been processed.
        Value * const pendingElemsDone = b.CreateAnd(sourceOffsetPhi[i], UREM_MASK);
        // If the offset within the pack is nonzero, we have pending data elements to keep.
        Value * pendingElemsToKeep = b.CreateAnd(b.CreateSub(ELEMS_PER_PACK, pendingElemsDone), UREM_MASK);

        if (i == 0) {
            mask = b.CreateAlignedLoad(maskTy, b.CreateGEP(maskTy, maskBasePtr, maskNoPhi), maskTyAlign);
            maskPopCount = b.CreateZExtOrTrunc(b.CreatePopcount(mask), sizeTy);
        } else {
            maskPopCount = b.CreateSub(ELEMS_PER_PACK, maskPopCount);
        }

        Value * const updatedSourceOffset = b.CreateAdd(sourceOffsetPhi[i], maskPopCount);

//        Value * const nextPackNo = b.CreateUDiv(updatedSourceOffset, ELEMS_PER_PACK);
        Value * const nextPackElems = b.CreateAnd(updatedSourceOffset, UREM_MASK);
        // We can only safely load a pack if our mask tells us that there are new elements to load.

        Value * const offsetToLoad = b.CreateSelect(b.CreateIsNull(nextPackElems), sourceOffsetPhi[i], updatedSourceOffset);
        Value * const packToLoad = b.CreateUDiv(offsetToLoad, ELEMS_PER_PACK);

        // Value * const packToLoad = b.CreateSelect(b.CreateIsNull(nextPackElems), pendingPackNo, nextPackNo);

        Value * const packPtr = b.CreateGEP(elemVecTy, sourcePackPtr[i], packToLoad);
        Value * const newPack = b.CreateAlignedLoad(elemVecTy, packPtr, elemVecTyAlign);
        Value * const shiftedData = b.mvmd_dsll(mElemWidth, newPack, pendingDataPhi[i], pendingElemsToKeep);
        if (i == 1) {
            mask = b.CreateNot(mask);
        }
        spread[i] = b.mvmd_expand(mElemWidth, shiftedData, mask);
        sourceOffsetPhi[i]->addIncoming(updatedSourceOffset, elemMergeLoop);
        pendingDataPhi[i]->addIncoming(newPack, elemMergeLoop);
    }

    Value * const merged = b.CreateOr(spread[0], spread[1]);
    Value * const outputPtr = b.CreateGEP(elemVecTy, outputPackPtr, maskNoPhi);
    b.CreateStore(merged, outputPtr);

    Value * const nextStride = b.CreateAdd(maskNoPhi, b.getSize(1));
    Value * const moreToDo = b.CreateICmpNE(nextStride, numOfIterations);

    maskNoPhi->addIncoming(nextStride, elemMergeLoop);
    outputOffsetPhi->addIncoming(b.CreateAdd(outputOffsetPhi, ELEMS_PER_PACK), elemMergeLoop);
    b.CreateCondBr(moreToDo, elemMergeLoop, elemMergeDone);

    b.SetInsertPoint(elemMergeDone);
}

ElemSpreadShortStrides::ElemSpreadShortStrides(LLVMTypeSystemInterface & ts,
                                       StreamSet * mask,
                                       StreamSet * source,
                                       StreamSet * spread)
: MultiBlockKernel(ts, [&]() -> std::string {
                        std::string tmp;
                        raw_string_ostream nm(tmp);
                        nm << "ElemSpread_ShortStrides";
                        nm << '_' << source->getFieldWidth();
                        if (UnalignedLoads) nm << "u";
                        nm.flush();
                        return tmp;
                    }(),
{Binding("mask", mask, FixedRate(1), Principal()),
 // The following would be preferred, but is currently buggy.
 Binding("source", source, PopcountOf("mask"), EmptyReadOverflow())},
{Binding{"spread", spread}},
{}, {}, {}), mElemWidth(source->getFieldWidth()) {
    setStride(ts.getBitBlockWidth()/mElemWidth);
}

void ElemSpreadShortStrides::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    const unsigned maskWidth = b.getBitBlockWidth()/mElemWidth;
    IntegerType * const sizeTy = b.getSizeTy();
    IntegerType * const maskTy = b.getIntNTy(maskWidth);
    IntegerType * const elemTy = b.getIntNTy(mElemWidth);
    Type * const elemVecTy = b.fwVectorType(mElemWidth);
    Constant * zeroElemVec = Constant::getNullValue(elemVecTy);

    Constant * const ZERO = b.getSize(0);
    Constant * const ELEMS_PER_STRIDE = ConstantInt::get(sizeTy, maskWidth);
    Constant * const UREM_MASK = ConstantInt::get(sizeTy, maskWidth - 1);

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const strideAtATimeLoop = b.CreateBasicBlock("strideAtATimeLoop");
    BasicBlock * const strideLoopContinue = b.CreateBasicBlock("strideLoopContinue");
    BasicBlock * const spreadAndWrite = b.CreateBasicBlock("spreadAndWrite");
    BasicBlock * const multiStrideExit = b.CreateBasicBlock("multiStrideExit");

    // Set up the pointers for mask input and spread output,
    // indexed by stride number.
    Value * const processedMaskItems = b.getProcessedItemCount("mask");
    Value * const maskBasePtr = b.getRawInputPointer("mask", processedMaskItems);
    Value * const producedItems = b.getProducedItemCount("spread");
    Value * const outputBasePtr = b.getRawOutputPointer("spread", producedItems);

    Value * processedSourceBase = b.getProcessedItemCount("source");
    Value * initialSourceOffset = nullptr;
    Value * sourcePtr = nullptr;
    Value * initialPendingData = nullptr;
    if (UnalignedLoads) {
        initialSourceOffset = ZERO;
        sourcePtr = b.getRawInputPointer("source", processedSourceBase);
    } else {
        initialSourceOffset = b.CreateURem(processedSourceBase, ELEMS_PER_STRIDE);
        processedSourceBase = b.CreateSub(processedSourceBase, initialSourceOffset);
        sourcePtr = b.getRawInputPointer("source", processedSourceBase);
        initialPendingData = b.CreateLoad(elemVecTy, sourcePtr);
    }

    b.CreateBr(strideAtATimeLoop);

    b.SetInsertPoint(strideAtATimeLoop);
    PHINode * strideNoPhi = b.CreatePHI(b.getSizeTy(), 3);
    strideNoPhi->addIncoming(ZERO, entry);
    PHINode * const sourceOffsetPhi = b.CreatePHI(sizeTy, 3);
    PHINode * pendingDataPhi = nullptr;
    if (UnalignedLoads) {
        sourceOffsetPhi->addIncoming(ZERO, entry);
    } else {
        sourceOffsetPhi->addIncoming(initialSourceOffset, entry);
        pendingDataPhi = b.CreatePHI(elemVecTy, 3);
        pendingDataPhi->addIncoming(initialPendingData, entry);
    }

    Value * const nextStride = b.CreateAdd(strideNoPhi, b.getSize(1));
    Value * const moreStridesToDo = b.CreateICmpNE(nextStride, numOfStrides);


    Value * maskPtr = b.CreateGEP(maskTy, maskBasePtr, strideNoPhi);
    Value * outputPtr = b.CreateGEP(elemVecTy, outputBasePtr, strideNoPhi);
    Value * mask = b.CreateLoad(maskTy, maskPtr);
    // Store an initial zero to output, in case no mask bits are set.
    Value * maskIsEmpty = b.CreateIsNull(mask);
    b.CreateStore(zeroElemVec, outputPtr);

    b.CreateUnlikelyCondBr(b.CreateAnd(maskIsEmpty, b.CreateNot(moreStridesToDo)), multiStrideExit, strideLoopContinue);

    b.SetInsertPoint(strideLoopContinue);

    BasicBlock * thisBB = b.GetInsertBlock();
    strideNoPhi->addIncoming(nextStride, thisBB);
    sourceOffsetPhi->addIncoming(sourceOffsetPhi, thisBB);
    if (!UnalignedLoads) {
        pendingDataPhi->addIncoming(pendingDataPhi, thisBB);
    }
    b.CreateCondBr(maskIsEmpty, strideAtATimeLoop, spreadAndWrite);

    b.SetInsertPoint(spreadAndWrite);

    Value * const maskPopCount = b.CreateZExtOrTrunc(b.CreatePopcount(mask), sizeTy);
    Value * const updatedSourceOffset = b.CreateAdd(sourceOffsetPhi, maskPopCount);

    Value * newPack = nullptr;
    Value * spreadableData = nullptr;
    if (UnalignedLoads) {
        Value * const packPtr = b.CreateGEP(elemTy, sourcePtr, sourceOffsetPhi);
        spreadableData = b.CreateAlignedLoad(elemVecTy, packPtr, 1);
    } else {
        Value * const pendingPackNo = b.CreateUDiv(sourceOffsetPhi, ELEMS_PER_STRIDE);
        // Elements in the pending pack may already have been processed.
        Value * const pendingElemsDone = b.CreateAnd(sourceOffsetPhi, UREM_MASK);
        // If the offset within the pack is nonzero, we have pending data elements to keep.
        Value * pendingElemsToKeep = b.CreateAnd(b.CreateSub(ELEMS_PER_STRIDE, pendingElemsDone), UREM_MASK);
        Value * const nextPackNo = b.CreateUDiv(updatedSourceOffset, ELEMS_PER_STRIDE);
        Value * const nextPackElems = b.CreateAnd(updatedSourceOffset, UREM_MASK);
        // We can only safely load a pack if our mask tells us that there are new elements to load.
        Value * const packToLoad = b.CreateSelect(b.CreateIsNull(nextPackElems), pendingPackNo, nextPackNo);
        Value * const packPtr = b.CreateGEP(elemVecTy, sourcePtr, packToLoad);
        newPack = b.CreateLoad(elemVecTy, packPtr);
        spreadableData = b.mvmd_dsll(mElemWidth, newPack, pendingDataPhi, pendingElemsToKeep);
    }

    Value * const spread = b.mvmd_expand(mElemWidth, spreadableData, mask);
    b.CreateStore(spread, outputPtr);

    strideNoPhi->addIncoming(nextStride, spreadAndWrite);
    sourceOffsetPhi->addIncoming(updatedSourceOffset, spreadAndWrite);
    if (!UnalignedLoads) {
        pendingDataPhi->addIncoming(newPack, spreadAndWrite);
    }
    b.CreateCondBr(moreStridesToDo, strideAtATimeLoop, multiStrideExit);

    b.SetInsertPoint(multiStrideExit);
}

ElemSpreadKernel::ElemSpreadKernel(LLVMTypeSystemInterface & ts,
                                       StreamSet * mask,
                                       StreamSet * source,
                                       StreamSet * spread)
: MultiBlockKernel(ts, [&]() -> std::string {
                        std::string tmp;
                        raw_string_ostream nm(tmp);
                        nm << "elemSpread";
                        nm << '_' << source->getFieldWidth();
                        if (UnalignedLoads) nm << "u";
                        nm.flush();
                        return tmp;
                    }(),
{Binding("mask", mask, FixedRate(1), Principal()),
 Binding("source", source, PopcountOf("mask"))},
{Binding{"spread", spread}},
{}, {}, {}), mElemWidth(source->getFieldWidth()) {
}

void ElemSpreadKernel::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    const unsigned maskWidth = b.getBitBlockWidth()/mElemWidth;
    IntegerType * const sizeTy = b.getSizeTy();
    IntegerType * const maskTy = b.getIntNTy(maskWidth);
    IntegerType * const elemTy = b.getIntNTy(mElemWidth);
    IntegerType * const metaMaskTy = elemTy;
    Type * const elemVecTy = b.fwVectorType(mElemWidth);

    Constant * const ZERO = b.getSize(0);
    Constant * const ELEMS_PER_PACK = ConstantInt::get(sizeTy, maskWidth);
    Constant * const UREM_MASK = ConstantInt::get(sizeTy, maskWidth - 1);

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const blockAtATimeLoop = b.CreateBasicBlock("blockAtATimeLoop");
    BasicBlock * const scanPackLoop = b.CreateBasicBlock("scanPackLoop");
    BasicBlock * const packsDone = b.CreateBasicBlock("packsDone");
    BasicBlock * const elemSpreadDone = b.CreateBasicBlock("elemSpreadDone");

    // Set up the source input pointer and initial offset data.
    Value * const processedSourceItems = b.getProcessedItemCount("source");
    Value * initialSourceOffset = nullptr;
    Value * sourcePtr = nullptr;
    Value * initialPendingData = nullptr;
    if (UnalignedLoads) {
        initialSourceOffset = processedSourceItems;
        sourcePtr = b.getRawInputPointer("source", initialSourceOffset);
    } else {
        initialSourceOffset = b.CreateURem(processedSourceItems, ELEMS_PER_PACK);
        Value * const sourceItemBase = b.CreateSub(processedSourceItems, initialSourceOffset);
        sourcePtr = b.getRawInputPointer("source", sourceItemBase);
        initialPendingData = b.CreateLoad(elemVecTy, sourcePtr);
    }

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
    PHINode * const blockSourceOffsetPhi = b.CreatePHI(sizeTy, 2);
    PHINode * blockPendingDataPhi = nullptr;
    if (UnalignedLoads) {
        blockSourceOffsetPhi->addIncoming(ZERO, entry);
    } else {
        blockSourceOffsetPhi->addIncoming(initialSourceOffset, entry);
        blockPendingDataPhi = b.CreatePHI(elemVecTy, 2);
        blockPendingDataPhi->addIncoming(initialPendingData, entry);
    }

    Value * const nextBlock = b.CreateAdd(blockNoPhi, b.getSize(1));
    Value * const moreBlocksToDo = b.CreateICmpNE(nextBlock, numOfBlocks);

    Value * const maskVector = b.loadInputStreamBlock("mask", ZERO, blockNoPhi);
    Value * const metaMask = b.CreateZExtOrTrunc(b.hsimd_signmask(maskWidth, b.simd_any(maskWidth, maskVector)), metaMaskTy);

    // I/O pointers for the current block
    Value * const maskBasePtr = b.getInputStreamBlockPtr("mask", ZERO, blockNoPhi);
    Value * const outputPackPtr = b.getOutputStreamBlockPtr("spread", ZERO, blockNoPhi);

    // Store zeroes for the entire block, in case we skip packs with
    // an empty mask.
    Value * const zeroElemVec = b.fwCast(mElemWidth, b.allZeroes());
    for (unsigned i = 0; i < mElemWidth; i++) {
        Value * const outputPtr = b.CreateGEP(elemVecTy, outputPackPtr, b.getSize(i));
        b.CreateStore(zeroElemVec, outputPtr);
    }
    b.CreateCondBr(b.CreateIsNull(metaMask), packsDone, scanPackLoop);

    b.SetInsertPoint(scanPackLoop);
    PHINode * const metaMaskPhi = b.CreatePHI(metaMaskTy, 2);
    metaMaskPhi->addIncoming(metaMask, blockAtATimeLoop);
    PHINode * const sourceOffsetPhi = b.CreatePHI(sizeTy, 2);
    sourceOffsetPhi->addIncoming(blockSourceOffsetPhi, blockAtATimeLoop);
    PHINode * pendingDataPhi = nullptr;
    if (!UnalignedLoads) {
        pendingDataPhi = b.CreatePHI(elemVecTy, 2);
        pendingDataPhi->addIncoming(blockPendingDataPhi, blockAtATimeLoop);
    }

    Value * const nextNonEmptyMaskNo = b.CreateZExtOrTrunc(b.CreateCountForwardZeroes(metaMaskPhi), sizeTy);
    Value * const mask = b.CreateLoad(maskTy, b.CreateGEP(maskTy, maskBasePtr, nextNonEmptyMaskNo));
    Value * const outputPtr = b.CreateGEP(elemVecTy, outputPackPtr, nextNonEmptyMaskNo);

    Value * const maskPopCount = b.CreateZExtOrTrunc(b.CreatePopcount(mask), sizeTy);
    Value * const updatedSourceOffset = b.CreateAdd(sourceOffsetPhi, maskPopCount);

    Value * newPack = nullptr;
    Value * spreadableData = nullptr;
    if (UnalignedLoads) {
        Value * const packPtr = b.CreateGEP(elemTy, sourcePtr, sourceOffsetPhi);
        spreadableData = b.CreateAlignedLoad(elemVecTy, packPtr, 1);
    } else {
        Value * const pendingPackNo = b.CreateUDiv(sourceOffsetPhi, ELEMS_PER_PACK);
        // Elements in the pending pack may already have been processed.
        Value * const pendingElemsDone = b.CreateAnd(sourceOffsetPhi, UREM_MASK);
        // If the offset within the pack is nonzero, we have pending data elements to keep.
        Value * pendingElemsToKeep = b.CreateAnd(b.CreateSub(ELEMS_PER_PACK, pendingElemsDone), UREM_MASK);
        Value * const nextPackNo = b.CreateUDiv(updatedSourceOffset, ELEMS_PER_PACK);
        Value * const nextPackElems = b.CreateAnd(updatedSourceOffset, UREM_MASK);
        // We can only safely load a pack if our mask tells us that there are new elements to load.
        Value * const packToLoad = b.CreateSelect(b.CreateIsNull(nextPackElems), pendingPackNo, nextPackNo);
        Value * const packPtr = b.CreateGEP(elemVecTy, sourcePtr, packToLoad);
        newPack = b.CreateLoad(elemVecTy, packPtr);
        spreadableData = b.mvmd_dsll(mElemWidth, newPack, pendingDataPhi, pendingElemsToKeep);
    }
    
    Value * const spread = b.mvmd_expand(mElemWidth, spreadableData, mask);
    //Value * maskNo =  b.CreateAdd(b.CreateMul(blockNoPhi, b.getSize(8)), nextNonEmptyMaskNo);

    b.CreateStore(spread, outputPtr);

    Value * const nextMetaMask = b.CreateResetLowestBit(metaMaskPhi, "nextMetaMask");
    metaMaskPhi->addIncoming(nextMetaMask, scanPackLoop);
    sourceOffsetPhi->addIncoming(updatedSourceOffset, scanPackLoop);
    if (!UnalignedLoads) {
        pendingDataPhi->addIncoming(newPack, scanPackLoop);
    }
    b.CreateCondBr(b.CreateIsNull(nextMetaMask), packsDone, scanPackLoop);

    b.SetInsertPoint(packsDone);
    PHINode * const loopEndSourceOffsetPhi = b.CreatePHI(sizeTy, 2);
    loopEndSourceOffsetPhi->addIncoming(blockSourceOffsetPhi, blockAtATimeLoop);
    loopEndSourceOffsetPhi->addIncoming(updatedSourceOffset, scanPackLoop);
    PHINode * loopEndPendingDataPhi = nullptr;
    if (!UnalignedLoads) {
        loopEndPendingDataPhi = b.CreatePHI(elemVecTy, 2);
        loopEndPendingDataPhi->addIncoming(blockPendingDataPhi, blockAtATimeLoop);
        loopEndPendingDataPhi->addIncoming(newPack, scanPackLoop);
    }

    BasicBlock * const elemSpreadFinal = b.GetInsertBlock();
    blockNoPhi->addIncoming(nextBlock, elemSpreadFinal);
    blockSourceOffsetPhi->addIncoming(loopEndSourceOffsetPhi, elemSpreadFinal);
    if (!UnalignedLoads) {
        blockPendingDataPhi->addIncoming(loopEndPendingDataPhi, elemSpreadFinal);
    }
    b.CreateCondBr(moreBlocksToDo, blockAtATimeLoop, elemSpreadDone);

    b.SetInsertPoint(elemSpreadDone);
}

/*************************StreamMergeKernel*********************************/
constexpr unsigned StreamMergeStrideSize = 1;

StreamMergeKernel::StreamMergeKernel(LLVMTypeSystemInterface & ts,
                                       StreamSet * mask,
                                       StreamSet * source1,
                                       StreamSet * source2,
                                       StreamSet * merged,
                                       Scalar * base,
                                       const unsigned FieldWidth)
: MultiBlockKernel(ts, [&]() -> std::string {
                        std::string tmp;
                        raw_string_ostream nm(tmp);
                        nm << "streamMerge"  << StreamMergeStrideSize << ':' << FieldWidth;
                        nm << '_' << source1->getFieldWidth() << ':' << merged->getNumElements();
                        if (SpreadModeOption == SpreadMode::Words) nm << 'w';
                        if (SpreadModeOption == SpreadMode::Vector || SpreadModeOption == SpreadMode::Separate) nm << 'v';
                        if (!SpreadBlockModes) nm << 'g';
                        nm.flush();
                        return tmp;
                    }(),
{Binding("marker", mask, FixedRate(1), Principal()),
 Binding("source1", source1, PopcountOf("marker"), EmptyReadOverflow()),
 Binding("source2", source2, PopcountOfNot("marker"), EmptyReadOverflow())},
{Binding{"mergedStreamSet", merged}},
// input scalar
{Binding{"base", base}},
{}, {})
, mFieldWidth(FieldWidth)
, mSelectedStreamCount(merged->getNumElements()){
    setStride(StreamMergeStrideSize * ts.getBitBlockWidth());
}

//  By words, as in BitSpreadKernel: each word of the mask takes the bits for its 1s from one
//  source, and those for its 0s from the other.  A block all from one source is copied.
void StreamMergeKernel::generateWordMerge(KernelBuilder & b, Value * const numOfStrides) {
    Type * const sizeTy = b.getSizeTy();
    Constant * const ZERO = b.getSize(0);
    Constant * const BLOCK_WIDTH = b.getSize(b.getBitBlockWidth());
    const std::string sources[2] = {"source1", "source2"};
    Value * const numOfBlocks = b.CreateMul(numOfStrides, b.getSize(getStride() / b.getBitBlockWidth()));
    Value * const streamBase = b.getScalarField("base");
    auto output = [&](unsigned i, Value * blockNo) {
        return b.getOutputStreamBlockPtr("mergedStreamSet", b.getInt32(i), blockNo);
    };
    Value * initialPosition[2];
    for (unsigned s = 0; s < 2; s++) {
        initialPosition[s] = b.CreateURem(b.getProcessedItemCount(sources[s]), BLOCK_WIDTH);
    }

    BasicBlock * const entry = b.GetInsertBlock();
    BasicBlock * const mergeLoop = b.CreateBasicBlock("mergeLoop");
    BasicBlock * const general = b.CreateBasicBlock("generalBlock");
    BasicBlock * const next = b.CreateBasicBlock("nextBlock");
    BasicBlock * const done = b.CreateBasicBlock("mergeDone");
    b.CreateBr(mergeLoop);

    b.SetInsertPoint(mergeLoop);
    PHINode * const blockNo = b.CreatePHI(sizeTy, 2);
    blockNo->addIncoming(ZERO, entry);
    PHINode * position[2];
    for (unsigned s = 0; s < 2; s++) {
        position[s] = b.CreatePHI(sizeTy, 2);
        position[s]->addIncoming(initialPosition[s], entry);
    }
    b.SetInsertPoint(next);
    PHINode * nextPosition[2];
    for (unsigned s = 0; s < 2; s++) nextPosition[s] = b.CreatePHI(sizeTy, 3);
    b.SetInsertPoint(mergeLoop);

    if (SpreadBlockModes) {
        Value * const mask = b.loadInputStreamBlock("marker", b.getInt32(0), blockNo);
        BasicBlock * const copyBlock[2] = {b.CreateBasicBlock("copyBlock1", general), b.CreateBasicBlock("copyBlock2", general)};
        BasicBlock * const someMarked = b.CreateBasicBlock("someMarked", general);
        b.CreateCondBr(b.bitblock_any(mask), someMarked, copyBlock[1]);
        b.SetInsertPoint(someMarked);
        b.CreateCondBr(b.bitblock_any(b.simd_not(mask)), general, copyBlock[0]);
        for (unsigned s = 0; s < 2; s++) {
            b.SetInsertPoint(copyBlock[s]);
            Value * const end = b.CreateAdd(position[s], BLOCK_WIDTH);
            const AlignedBlocks blocks(b, position[s], end);
            for (unsigned i = 0; i < mSelectedStreamCount; i++) {
                Value * const stream = b.CreateAdd(streamBase, ConstantInt::get(streamBase->getType(), i));
                b.CreateBlockAlignedStore(b.bitCast(blocks.load(b, sources[s], stream)), output(i, blockNo));
            }
            nextPosition[s]->addIncoming(end, b.GetInsertBlock());
            nextPosition[1 - s]->addIncoming(position[1 - s], b.GetInsertBlock());
            b.CreateBr(next);
        }
    } else {
        b.CreateBr(general);
    }

    b.SetInsertPoint(general);
    std::vector<Value *> maskWords[2] = {loadMaskWords(b, "marker", blockNo), {}};
    for (Value * const word : maskWords[0]) maskWords[1].push_back(b.CreateNot(word));
    SourceWords words[2];
    for (unsigned s = 0; s < 2; s++) {
        words[s] = locateWords(b, {sources[s]}, streamBase, maskWords[s], position[s]);
        nextPosition[s]->addIncoming(words[s].nextPosition, b.GetInsertBlock());
    }
    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        const std::vector<Value *> bits1 = depositWords(b, words[0], 0, i, maskWords[0]);
        const std::vector<Value *> bits2 = depositWords(b, words[1], 0, i, maskWords[1]);
        Value * const outputPtr = output(i, blockNo);
        for (unsigned k = 0; k < bits1.size(); k++) {
            b.CreateAlignedStore(b.CreateOr(bits1[k], bits2[k]), b.CreateGEP(b.getIntNTy(WordWidth), outputPtr, b.getInt32(k)), WordWidth / 8);
        }
    }
    b.CreateBr(next);

    b.SetInsertPoint(next);
    Value * const nextBlockNo = b.CreateAdd(blockNo, b.getSize(1));
    blockNo->addIncoming(nextBlockNo, next);
    for (unsigned s = 0; s < 2; s++) position[s]->addIncoming(nextPosition[s], next);
    b.CreateCondBr(b.CreateICmpNE(nextBlockNo, numOfBlocks), mergeLoop, done);

    b.SetInsertPoint(done);
}

void StreamMergeKernel::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    if (mFieldWidth == WordWidth && (SpreadModeOption == SpreadMode::Words
                                     || (SpreadModeOption == SpreadMode::Auto && b.preferSpreadByWords(mSelectedStreamCount)))) {
        generateWordMerge(b, numOfStrides);
        return;
    }
    Type * fieldWidthTy = b.getIntNTy(mFieldWidth);
    Type * sizeTy = b.getSizeTy();
    const unsigned numFields = b.getBitBlockWidth() / mFieldWidth;

    Constant * const ZERO = b.getSize(0);
    Constant * BLOCK_WIDTH = ConstantInt::get(sizeTy, b.getBitBlockWidth());
    Constant * FIELD_WIDTH = ConstantInt::get(sizeTy, mFieldWidth);
    Constant * fwSplat = b.getSplat(numFields, ConstantInt::get(fieldWidthTy, mFieldWidth));
    Constant * fw_sub1Splat = b.getSplat(numFields, ConstantInt::get(fieldWidthTy, mFieldWidth - 1));

    BasicBlock * entry = b.GetInsertBlock();
    BasicBlock * mergeLoop = b.CreateBasicBlock("mergeLoop");
    BasicBlock * mergenceDone = b.CreateBasicBlock("mergenceDone");
    Value * numOfBlocks = numOfStrides;
    if (getStride() != b.getBitBlockWidth()) {
        assert ((getStride() % b.getBitBlockWidth()) == 0);
        ConstantInt * const mult = b.getSize(getStride() / b.getBitBlockWidth());
        numOfBlocks = b.CreateMul(numOfStrides, mult);
    }
    Value * processedSourceItems1 = b.getProcessedItemCount("source1");
    Value * processedSourceItems2 = b.getProcessedItemCount("source2");
    Value * initialSourceOffset1 = b.CreateURem(processedSourceItems1, BLOCK_WIDTH);
    Value * initialSourceOffset2 = b.CreateURem(processedSourceItems2, BLOCK_WIDTH);
    Value * const streamBase = b.getScalarField("base");

    SmallVector<Value *, 16> pendingData1(mSelectedStreamCount);
    SmallVector<Value *, 16> pendingData2(mSelectedStreamCount);
    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        Constant * const streamIndex = ConstantInt::get(streamBase->getType(), i);
        Value * const streamOffset = b.CreateAdd(streamBase, streamIndex);
        pendingData1[i] = b.loadInputStreamBlock("source1", streamOffset, ZERO);
        pendingData2[i] = b.loadInputStreamBlock("source2", streamOffset, ZERO);
    }

    b.CreateBr(mergeLoop);
    // Main Loop
    b.SetInsertPoint(mergeLoop);
    const unsigned incomingCount = 2;
    PHINode * blockNoPhi = b.CreatePHI(b.getSizeTy(), incomingCount);
    PHINode * pendingOffsetPhi1 = b.CreatePHI(b.getSizeTy(), incomingCount);
    PHINode * pendingOffsetPhi2 = b.CreatePHI(b.getSizeTy(), incomingCount);
    SmallVector<PHINode *, 16> pendingDataPhi1(mSelectedStreamCount);
    SmallVector<PHINode *, 16> pendingDataPhi2(mSelectedStreamCount);
    blockNoPhi->addIncoming(ZERO, entry);
    pendingOffsetPhi1->addIncoming(initialSourceOffset1, entry);
    pendingOffsetPhi2->addIncoming(initialSourceOffset2, entry);

    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        pendingDataPhi1[i] = b.CreatePHI(b.getBitBlockType(), incomingCount);
        pendingDataPhi1[i]->addIncoming(pendingData1[i], entry);
        pendingDataPhi2[i] = b.CreatePHI(b.getBitBlockType(), incomingCount);
        pendingDataPhi2[i]->addIncoming(pendingData2[i], entry);
    }
    Value * mask1 = b.loadInputStreamBlock("marker", ZERO, blockNoPhi);
    Value * mask2 = b.CreateNot(mask1);
    Value * nextBlk = b.CreateAdd(blockNoPhi, b.getSize(1));
    Value * moreToDo = b.CreateICmpNE(nextBlk, numOfBlocks);

    Value * pendingOffset1 = b.CreateURem(pendingOffsetPhi1, BLOCK_WIDTH);
    Value * pendingOffset2 = b.CreateURem(pendingOffsetPhi2, BLOCK_WIDTH);

    Value * pendingItems1 = b.CreateSub(BLOCK_WIDTH, pendingOffset1);
    Value * pendingItems2 = b.CreateSub(BLOCK_WIDTH, pendingOffset2);

    Value * field_offset_lo1 = b.CreateCeilUDiv(pendingItems1, FIELD_WIDTH);
    Value * bit_offset1 = b.simd_fill(mFieldWidth, b.CreateURem(pendingOffset1, FIELD_WIDTH));

    Value * field_offset_lo2 = b.CreateCeilUDiv(pendingItems2, FIELD_WIDTH);
    Value * bit_offset2 = b.simd_fill(mFieldWidth, b.CreateURem(pendingOffset2, FIELD_WIDTH));

    Value * field_offset_hi1 =  b.CreateUDiv(pendingItems1, FIELD_WIDTH);
    Value * field_offset_hi2 =  b.CreateUDiv(pendingItems2, FIELD_WIDTH);

    Value * shift_fwd1 = b.CreateURem(b.CreateSub(fwSplat, bit_offset1), fwSplat);
    Value * shift_fwd2 = b.CreateURem(b.CreateSub(fwSplat, bit_offset2), fwSplat);

    Value * fieldPopCounts1 = b.simd_popcount(mFieldWidth, mask1);
    Value * fieldPopCounts2 = b.simd_popcount(mFieldWidth, mask2);


    Value * partialSum1 = b.hsimd_partial_sum(mFieldWidth, fieldPopCounts1);
    Value * partialSum2 = b.hsimd_partial_sum(mFieldWidth, fieldPopCounts2);
    Value * const blockPopCount1 = b.CreateZExtOrTrunc(b.CreateExtractElement(partialSum1, numFields - 1), sizeTy);
    Value * const blockPopCount2 = b.CreateZExtOrTrunc(b.CreateExtractElement(partialSum2, numFields - 1), sizeTy);
    partialSum1 = b.mvmd_slli(mFieldWidth, partialSum1, 1);
    partialSum2 = b.mvmd_slli(mFieldWidth, partialSum2, 1);

    Value * const source_field_lo1 = b.CreateUDiv(partialSum1, fwSplat);
    Value * const source_field_hi1 = b.CreateUDiv(b.CreateAdd(partialSum1, fw_sub1Splat), fwSplat);
    Value * const source_shift_lo1 = b.CreateAnd(partialSum1, fw_sub1Splat);  // parallel URem
    Value * const source_shift_hi1 = b.CreateAnd(b.CreateSub(fwSplat, source_shift_lo1), fw_sub1Splat);

    Value * const source_field_lo2 = b.CreateUDiv(partialSum2, fwSplat);
    Value * const source_field_hi2 = b.CreateUDiv(b.CreateAdd(partialSum2, fw_sub1Splat), fwSplat);
    Value * const source_shift_lo2 = b.CreateAnd(partialSum2, fw_sub1Splat);
    Value * const source_shift_hi2 = b.CreateAnd(b.CreateSub(fwSplat, source_shift_lo2), fw_sub1Splat);

    Value * const newPendingOffset1 = b.CreateAdd(pendingOffsetPhi1, blockPopCount1);
    Value * const srcBlockNo1 = b.CreateUDiv(newPendingOffset1, BLOCK_WIDTH);

    Value * const newPendingOffset2 = b.CreateAdd(pendingOffsetPhi2, blockPopCount2);
    Value * const srcBlockNo2 = b.CreateUDiv(newPendingOffset2, BLOCK_WIDTH);

    // Now load and process source streams.
    SmallVector<Value *, 16> sourceData1(mSelectedStreamCount);
    SmallVector<Value *, 16> sourceData2(mSelectedStreamCount);
    std::vector<Value *> expanded1(mSelectedStreamCount);
    std::vector<Value *> expanded2(mSelectedStreamCount);
    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        Constant * const streamIndex = ConstantInt::get(streamBase->getType(), i);
        Value * const streamOffset = b.CreateAdd(streamBase, streamIndex);
        sourceData1[i] = b.loadInputStreamBlock("source1", streamOffset, srcBlockNo1);
        sourceData2[i] = b.loadInputStreamBlock("source2", streamOffset, srcBlockNo2);
        Value * A1 = b.simd_srlv(mFieldWidth, b.mvmd_dsll(mFieldWidth, sourceData1[i], pendingDataPhi1[i], field_offset_lo1), bit_offset1);
        Value * B1 = b.simd_sllv(mFieldWidth, b.mvmd_dsll(mFieldWidth, sourceData1[i], pendingDataPhi1[i], field_offset_hi1), shift_fwd1);
        Value * full_source_block1 = b.CreateOr(A1, B1, "toExpand1");
        Value * C1 = b.simd_srlv(mFieldWidth, b.mvmd_shuffle(mFieldWidth, full_source_block1, source_field_lo1), source_shift_lo1);
        Value * D1 = b.simd_sllv(mFieldWidth, b.mvmd_shuffle(mFieldWidth, full_source_block1, source_field_hi1), source_shift_hi1);
        expanded1[i] = b.bitCast(b.CreateOr(C1, D1, "expanded1"));

        Value * A2 = b.simd_srlv(mFieldWidth, b.mvmd_dsll(mFieldWidth, sourceData2[i], pendingDataPhi2[i], field_offset_lo2), bit_offset2);
        Value * B2 = b.simd_sllv(mFieldWidth, b.mvmd_dsll(mFieldWidth, sourceData2[i], pendingDataPhi2[i], field_offset_hi2), shift_fwd2);
        Value * full_source_block2 = b.CreateOr(A2, B2, "toExpand1");
        Value * C2 = b.simd_srlv(mFieldWidth, b.mvmd_shuffle(mFieldWidth, full_source_block2, source_field_lo2), source_shift_lo2);
        Value * D2 = b.simd_sllv(mFieldWidth, b.mvmd_shuffle(mFieldWidth, full_source_block2, source_field_hi2), source_shift_hi2);
        expanded2[i] = b.bitCast(b.CreateOr(C2, D2, "expanded2"));
    }
    // (all streams together, so that each mask's own work is done once: idisa_builder.cpp)
    const std::vector<Value *> toMerge1 = b.simd_pdep(mFieldWidth, expanded1, mask1);
    const std::vector<Value *> toMerge2 = b.simd_pdep(mFieldWidth, expanded2, mask2);
    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        Value * const merged = b.CreateOr(toMerge1[i], toMerge2[i]);    // combine 2 inputs using bitwise OR
        b.storeOutputStreamBlock("mergedStreamSet", b.getInt32(i), blockNoPhi, merged);
    }
    //
    // Update loop control Phis for the next iteration.
    //
    blockNoPhi->addIncoming(nextBlk, b.GetInsertBlock());
    pendingOffsetPhi1->addIncoming(newPendingOffset1, b.GetInsertBlock());
    pendingOffsetPhi2->addIncoming(newPendingOffset2, b.GetInsertBlock());
    for (unsigned i = 0; i < mSelectedStreamCount; i++) {
        pendingDataPhi1[i]->addIncoming(sourceData1[i], b.GetInsertBlock());
        pendingDataPhi2[i]->addIncoming(sourceData2[i], b.GetInsertBlock());
    }
    // Now continue the loop if there are more blocks to process.
    b.CreateCondBr(moreToDo, mergeLoop, mergenceDone);

    b.SetInsertPoint(mergenceDone);
}
/*******************************************************************************************/

FieldDepositKernel::FieldDepositKernel(LLVMTypeSystemInterface & ts
                                       , StreamSet * mask, StreamSet * input, StreamSet * output
                                       , const unsigned fieldWidth)
: MultiBlockKernel(ts, "FieldDeposit" + std::to_string(fieldWidth) + "_" + std::to_string(input->getNumElements()),
{Bind("depositMask", mask)
, Bind("inputStreamSet", input)},
{Bind("outputStreamSet", output)},
{}, {}, {})
, mFieldWidth(fieldWidth)
, mStreamCount(input->getNumElements()) {

}

void FieldDepositKernel::generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) {
    BasicBlock * entry = b.GetInsertBlock();
    BasicBlock * processBlock = b.CreateBasicBlock("processBlock");
    BasicBlock * done = b.CreateBasicBlock("done");
    Constant * const ZERO = b.getSize(0);
    Value * numOfBlocks = numOfStrides;
    if (getStride() != b.getBitBlockWidth()) {
        numOfBlocks = b.CreateShl(numOfStrides, b.getSize(floor_log2(getStride()/b.getBitBlockWidth())));
    }
    b.CreateBr(processBlock);

    b.SetInsertPoint(processBlock);
    PHINode * blockOffsetPhi = b.CreatePHI(b.getSizeTy(), 2);
    blockOffsetPhi->addIncoming(ZERO, entry);
    Value * depositMask = b.loadInputStreamBlock("depositMask", ZERO, blockOffsetPhi);
    // The fast path: with nothing inserted in the block (its mask all ones),
    // the fields are the input fields.
    BasicBlock * const fastBlock = b.CreateBasicBlock("fastBlock");
    BasicBlock * const generalBlock = b.CreateBasicBlock("generalBlock");
    BasicBlock * const blockDone = b.CreateBasicBlock("blockDone");
    b.CreateCondBr(b.bitblock_any(b.simd_not(depositMask)), generalBlock, fastBlock);
    b.SetInsertPoint(fastBlock);
    for (unsigned j = 0; j < mStreamCount; ++j) {
        b.storeOutputStreamBlock("outputStreamSet", b.getInt32(j), blockOffsetPhi,
                                 b.loadInputStreamBlock("inputStreamSet", b.getInt32(j), blockOffsetPhi));
    }
    b.CreateBr(blockDone);
    b.SetInsertPoint(generalBlock);
    std::vector<Value *> input(mStreamCount);
    for (unsigned j = 0; j < mStreamCount; ++j) {
        input[j] = b.loadInputStreamBlock("inputStreamSet", b.getInt32(j), blockOffsetPhi);
    }
    if (b.preferScalarPdep(mFieldWidth, mStreamCount)) {
        // Each field by itself, from memory to memory (a vector is not assembled from the results).
        Type * const fieldTy = b.getIntNTy(mFieldWidth);
        const unsigned fieldsPerBlock = b.getBitBlockWidth()/mFieldWidth;
        std::vector<Value *> mask(fieldsPerBlock);
        for (unsigned i = 0; i < fieldsPerBlock; i++) {
            mask[i] = b.mvmd_extract(mFieldWidth, depositMask, i);
        }
        for (unsigned j = 0; j < mStreamCount; ++j) {
            Value * const outputPtr = b.getOutputStreamBlockPtr("outputStreamSet", b.getInt32(j), blockOffsetPhi);
            for (unsigned i = 0; i < fieldsPerBlock; i++) {
                Value * const deposited = b.CreatePdeposit(b.mvmd_extract(mFieldWidth, input[j], i), mask[i]);
                b.CreateStore(deposited, b.CreateGEP(fieldTy, outputPtr, b.getInt32(i)));
            }
        }
    } else {
        // (together, so that the mask's own work is done once: idisa_builder.cpp)
        const std::vector<Value *> output = b.simd_pdep(mFieldWidth, input, depositMask);
        for (unsigned j = 0; j < mStreamCount; ++j) {
            b.storeOutputStreamBlock("outputStreamSet", b.getInt32(j), blockOffsetPhi, output[j]);
        }
    }
    b.CreateBr(blockDone);
    b.SetInsertPoint(blockDone);
    Value * nextBlk = b.CreateAdd(blockOffsetPhi, b.getSize(1));
    blockOffsetPhi->addIncoming(nextBlk, blockDone);
    Value * moreToDo = b.CreateICmpNE(nextBlk, numOfBlocks);
    b.CreateCondBr(moreToDo, processBlock, done);

    b.SetInsertPoint(done);
}


std::string InsertString(StreamSet * mask, InsertPosition p) {
    std::string s = std::to_string(mask->getNumElements()) + "x1_";
    return s + (p == InsertPosition::Before ? "Before" : "After");
}

class UnitInsertionExtractionMasks final : public BlockOrientedKernel {
public:
    UnitInsertionExtractionMasks(LLVMTypeSystemInterface & ts,
                                 StreamSet * insertion_mask, StreamSet * stream01, StreamSet * valid01, InsertPosition p = InsertPosition::Before)
    : BlockOrientedKernel(ts, "unitInsertionExtractionMasks" + InsertString(insertion_mask, p),
        {Binding{"insertion_mask", insertion_mask}},
        {Binding{"stream01", stream01, FixedRate(2)}, Binding{"valid01", valid01, FixedRate(2)}},
        {}, {},
        {InternalScalar{ScalarType::NonPersistent, ts.getBitBlockType(), "EOFmask"}}),
    mInsertPos(p) {}
protected:
    void generateDoBlockMethod(KernelBuilder & b) override;
    void generateFinalBlockMethod(KernelBuilder & b, llvm::Value * const remainingBytes) override;
private:
    const InsertPosition mInsertPos;
};

void UnitInsertionExtractionMasks::generateDoBlockMethod(KernelBuilder & b) {
    Value * fileExtentMask = b.CreateNot(b.getScalarField("EOFmask"));
    Value * insertion_mask = b.loadInputStreamBlock("insertion_mask", b.getSize(0), b.getSize(0));
    const auto n = b.getInputStreamSet("insertion_mask")->getNumElements();
    for (unsigned i = 1; i < n; i++) {
        insertion_mask = b.CreateOr(insertion_mask, b.loadInputStreamBlock("insertion_mask", b.getSize(i), b.getSize(0)));
    }
    Constant * mask01 = nullptr;
    Value * extract_mask_lo = nullptr;
    Value * extract_mask_hi = nullptr;
    if (mInsertPos == InsertPosition::Before) {
        mask01 = b.simd_himask(2);
        extract_mask_lo = b.esimd_mergel(1, insertion_mask, fileExtentMask);
        extract_mask_hi = b.esimd_mergeh(1, insertion_mask, fileExtentMask);
    } else {
        mask01 = b.simd_lomask(2);
        extract_mask_lo = b.esimd_mergel(1, fileExtentMask, insertion_mask);
        extract_mask_hi = b.esimd_mergeh(1, fileExtentMask, insertion_mask);
    }
    b.storeOutputStreamBlock("stream01", b.getSize(0), b.getSize(0), mask01);
    b.storeOutputStreamBlock("stream01", b.getSize(0), b.getSize(1), mask01);
    b.storeOutputStreamBlock("valid01", b.getSize(0), b.getSize(0), extract_mask_lo);
    b.storeOutputStreamBlock("valid01", b.getSize(0), b.getSize(1), extract_mask_hi);
}

void UnitInsertionExtractionMasks::generateFinalBlockMethod(KernelBuilder & b, Value * const remainingBytes) {
    // Standard Pablo convention for final block processing: set a bit marking
    // the position just past EOF, as well as a mask marking all positions past EOF.
    b.setScalarField("EOFmask", b.bitblock_mask_from(remainingBytes));
    RepeatDoBlockLogic(b);
}

void UnitInsertionSpreadMask(PipelineBuilder & P,
                             StreamSet * insertion_mask,
                             StreamSet * spread_mask,
                             InsertPosition p) {
    if (RecursiveSpreadMaskCalculation) {
        auto stream01 = P.CreateStreamSet(1);
        auto valid01 = P.CreateStreamSet(1);
        P.CreateKernelCall<UnitInsertionExtractionMasks>(insertion_mask, stream01, valid01, p);
        FilterByMask(P, valid01, stream01, spread_mask);
    } else {
        P.CreateKernelCall<UnitInsertionSpreadMaskKernel>(insertion_mask, spread_mask, p);
    }
}

UnitInsertionSpreadMaskKernel::UnitInsertionSpreadMaskKernel(LLVMTypeSystemInterface & ts,
                                 StreamSet * insertion_mask, StreamSet * spread_mask, InsertPosition p)
    : BlockOrientedKernel(ts, "UnitInsertionSpreadMaskKernel" + InsertString(insertion_mask, p),
        {Binding{"insertion_mask", insertion_mask}},
        {Binding{"spread_mask", spread_mask, BoundedRate(1, 2), EmptyWriteOverflow()}},
        {}, {},
        {InternalScalar{ScalarType::NonPersistent, ts.getBitBlockType(), "EOFmask"}}),
    mInsertPos(p) {}

void UnitInsertionSpreadMaskKernel::generateDoBlockMethod(KernelBuilder & b) {
    const unsigned packs_per_block = b.getBitBlockWidth()/pack_width;
    Type * packTy = b.getIntNTy(pack_width);
    Type * sizeTy = b.getSizeTy();
    Constant * pONE = b.getIntN(pack_width, 1);
    Constant * PACK_BITS = b.getSize(pack_width);
    Value * fileExtentMask = b.CreateNot(b.getScalarField("EOFmask"));
    Value * insertion_mask = b.loadInputStreamBlock("insertion_mask", b.getSize(0), b.getSize(0));
    const auto n = b.getInputStreamSet("insertion_mask")->getNumElements();
    for (unsigned i = 1; i < n; i++) {
        insertion_mask = b.CreateOr(insertion_mask, b.loadInputStreamBlock("insertion_mask", b.getSize(i), b.getSize(0)));
    }
    Value * produced = b.getProducedItemCount("spread_mask");
    Value * offset = b.CreateURem(produced, PACK_BITS);
    Value * produced_base = b.CreateSub(produced, offset);
    Value * spread_mask_pack_ptr = b.getRawOutputPointer("spread_mask", produced_base);
    Value * initial_pending = b.CreateLoad(packTy, spread_mask_pack_ptr);
    Value * pending_bit_mask = b.CreateSub(b.CreateShl(pONE, b.CreateZExtOrTrunc(offset, packTy)), pONE);
    Value * pending = b.CreateAnd(initial_pending, pending_bit_mask);

    Constant * mask01 = nullptr;
    Value * extract_mask[2];
    if (mInsertPos == InsertPosition::Before) {
        mask01 = b.simd_himask(2);
        extract_mask[0] = b.esimd_mergel(1, insertion_mask, fileExtentMask);
        extract_mask[1] = b.esimd_mergeh(1, insertion_mask, fileExtentMask);
    } else {
        mask01 = b.simd_lomask(2);
        extract_mask[0] = b.esimd_mergel(1, fileExtentMask, insertion_mask);
        extract_mask[1] = b.esimd_mergeh(1, fileExtentMask, insertion_mask);
    }
    for (unsigned blk = 0; blk < 2; blk++) {
        extract_mask[blk] = b.fwCast(pack_width, extract_mask[blk]);
        // (the packs are used one by one: with BMI2, not assembled into a vector)
        const bool scalarPext = b.preferScalarPext(pack_width, 1);
        Value * extracted = scalarPext ? nullptr : b.simd_pext(pack_width, mask01, extract_mask[blk]);
        for (unsigned i = 0; i < packs_per_block; i++) {
            Value * pack_mask = b.CreateExtractElement(extract_mask[blk], i);
            Value * newbits = b.CreatePopcount(pack_mask);
            Value * spread_pack = scalarPext ? b.CreatePextract(b.mvmd_extract(pack_width, mask01, i), pack_mask)
                                             : b.CreateExtractElement(extracted, i);
            pending = b.CreateOr(pending, b.CreateShl(spread_pack, offset));
            // We may have filled the pack; write it out in case we move on.
            b.CreateStore(pending, spread_mask_pack_ptr);
            Value * Rshift = b.CreateURem(b.CreateSub(PACK_BITS, offset), PACK_BITS);
            // With offset 0, a filled pack has no overflow bits (Rshift is 0, not PACK_BITS).
            Value * pack_overflow = b.CreateSelect(b.CreateIsNull(offset),
                                                   Constant::getNullValue(packTy),
                                                   b.CreateLShr(spread_pack, Rshift));
            offset = b.CreateAdd(offset, newbits);
            produced = b.CreateAdd(produced, newbits);
            Value * pack_filled = b.CreateICmpUGE(offset, PACK_BITS);
            pending = b.CreateSelect(pack_filled, pack_overflow, pending);
            spread_mask_pack_ptr = b.CreateGEP(packTy, spread_mask_pack_ptr, b.CreateZExt(pack_filled, sizeTy));
            offset = b.CreateURem(produced, PACK_BITS);
        }
    }
    b.CreateStore(pending, spread_mask_pack_ptr);
    b.setProducedItemCount("spread_mask", produced);
}

void UnitInsertionSpreadMaskKernel::generateFinalBlockMethod(KernelBuilder & b, Value * const remainingBytes) {
    // Standard Pablo convention for final block processing: set a bit marking
    // the position just past EOF, as well as a mask marking all positions past EOF.
    b.setScalarField("EOFmask", b.bitblock_mask_from(remainingBytes));
    RepeatDoBlockLogic(b);
}

class SpreadMaskStep final : public pablo::PabloKernel {
public:
    SpreadMaskStep(LLVMTypeSystemInterface & ts,
                   StreamSet * bixnum, StreamSet * result, InsertPosition p = InsertPosition::Before) :
    pablo::PabloKernel(ts, "spreadMaskStep_" + InsertString(bixnum, p),
                {Bind("bixnum", bixnum, LookAhead(1))},
                {Bind("result", result)}), mInsertPos(p) {}
protected:
    void generatePabloMethod() override;
private:
    const InsertPosition mInsertPos;
};

void SpreadMaskStep::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    pablo::BixNumCompiler bnc(pb);
    pablo::BixNum insert_counts = getInputStreamSet("bixnum");
    pablo::BixNum has_insert(1);
    has_insert[0] = bnc.UGT(insert_counts, 0);
    // Since we have inserted one position, subtract one from the insert count.
    pablo::BixNum remaining_to_insert = bnc.SubModular(insert_counts, has_insert);
    // Split the original insert counts into 2
    unsigned remaining_bits = insert_counts.size() - 1;
    pablo::BixNum divided_counts = bnc.HighBits(insert_counts, remaining_bits);
    pablo::BixNum divided_remaining = bnc.HighBits(remaining_to_insert, remaining_bits);
    for (unsigned i = 0; i < remaining_bits; i++) {
        std::string vname = "divided_counts[" + std::to_string(i) + "]";
        if (mInsertPos == InsertPosition::Before) {
            divided_counts[i] = pb.createOr(divided_remaining[i], pb.createLookahead(divided_counts[i], 1), vname);
        } else {
            divided_counts[i] = pb.createOr(divided_counts[i], pb.createAdvance(divided_remaining[i], 1), vname);
        }
    }
    pablo::Var * result = getOutputStreamVar("result");
    for (unsigned i = 0; i < remaining_bits; i++) {
        pb.createAssign(pb.createExtract(result, i), divided_counts[i]);
    }
}

void InsertionSpreadMask(PipelineBuilder & P,
                         StreamSet * bixNumInsertCount,
                         StreamSet * spread_mask,
                         InsertPosition pos) {
    unsigned steps = bixNumInsertCount->getNumElements();
    if (steps == 1) {
        UnitInsertionSpreadMask(P, bixNumInsertCount, spread_mask, pos);
    } else {
        if (RecursiveSpreadMaskCalculation) {
            /* Create a spread mask that adds one spread position for any position
             at which there is at least one item to insert.  */
            StreamSet * spread1_mask = P.CreateStreamSet(1);
            UnitInsertionSpreadMask(P, bixNumInsertCount, spread1_mask, pos);
            /* Spread out the counts so that there are two positions for each nonzero entry. */
            StreamSet * spread_counts = P.CreateStreamSet(steps);
            SpreadByMask(P, spread1_mask, bixNumInsertCount, spread_counts, false, 0);
            /* Divide the count at each original position equally into the
             two positions that were created by the unit spread process. */
            StreamSet * reduced_counts = P.CreateStreamSet(steps - 1);
            P.CreateKernelCall<SpreadMaskStep>(spread_counts, reduced_counts, pos);
            StreamSet * submask = P.CreateStreamSet(1);
            InsertionSpreadMask(P, reduced_counts, submask, pos);
            SpreadByMask(P, submask, spread1_mask, spread_mask, false, 0);
        } else {
            P.CreateKernelCall<InsertionSpreadMaskKernel>(bixNumInsertCount, spread_mask, pos);
        }
    }
}

InsertionSpreadMaskKernel::InsertionSpreadMaskKernel(LLVMTypeSystemInterface & ts,
                                                     StreamSet * bixNumInsertCount,
                                                     StreamSet * spread_mask,
                                                     InsertPosition p)
    : TwoLevelScanKernel(ts, "InsertionSpreadMaskKernel" + InsertString(bixNumInsertCount, p),
                         ScanWordWidth,
                         "bixNumInsertCount",
                         {LoopVar("bn_processed", ts.getSizeTy()),
                          LoopVar("sm_produced", ts.getSizeTy()),
                          LoopVar("sm_pending", ts.getIntNTy(ScanWordWidth))}),
      mBixBits(bixNumInsertCount->getNumElements()),
      mExpansionWidth(1U << mBixBits), mInsertPos(p) {
        mMasks.resize(mBixBits);
        mInputStreamSets.push_back(Binding{"bixNumInsertCount", bixNumInsertCount});
        mOutputStreamSets.push_back(Binding{"spread_mask", spread_mask, BoundedRate(1, mExpansionWidth), EmptyWriteOverflow()});
    }

void InsertionSpreadMaskKernel::initialize(KernelBuilder & b) {
    IntegerType * const scanWordTy = b.getIntNTy(ScanWordWidth);
    Constant * const SCANWORD_WIDTH = b.getSize(ScanWordWidth);
    Value * initialProcessed = b.getProcessedItemCount("bixNumInsertCount");
    Value * initialProduced = b.getProducedItemCount("spread_mask");
    Value * sm_offset = b.CreateURem(initialProduced, SCANWORD_WIDTH);
    Value * sm_base = b.CreateSub(initialProduced, sm_offset);
    Value * sm_base_ptr = b.getRawOutputPointer("spread_mask", sm_base);
    Value * sm_initial = b.CreateLoad(scanWordTy, sm_base_ptr);
    Constant * sw_ONE = b.getIntN(ScanWordWidth, 1);
    Value * offset_mask = b.CreateSub(b.CreateShl(sw_ONE, b.CreateZExtOrTrunc(sm_offset, scanWordTy)), sw_ONE);
    Value * initialPending = b.CreateAnd(sm_initial, offset_mask);
    mLoopVarInitialValues.resize(3);
    mLoopVarInitialValues[bn_processed] = initialProcessed;
    mLoopVarInitialValues[sm_produced] = initialProduced;
    mLoopVarInitialValues[sm_pending] = initialPending;
}

void InsertionSpreadMaskKernel::wordPrologueLogic(KernelBuilder & b,
                                                  Value * absWordPos,
                                                  std::vector<Value *> indexWord,
                                                  std::vector<Value *> & loopVars) {
    IntegerType * sizeTy = b.getSizeTy();
    IntegerType * scanWordTy = b.getIntNTy(ScanWordWidth);
    Constant * ZERO = b.getSize(0);
    Constant * const ONE = b.getSize(1);
    Constant * const SCANWORD_BITS = b.getSize(ScanWordWidth);
    Constant * const sw_ONES = ConstantInt::getAllOnesValue(scanWordTy);
    BasicBlock * indexWordsReady = b.GetInsertBlock();
    BasicBlock * fillLoop = b.CreateBasicBlock("fillLoop");
    BasicBlock * fillComplete = b.CreateBasicBlock("fillComplete");

    for (unsigned i = 0; i < mMasks.size(); i++) {
        mMasks[i] = indexWord[i];
    }
    Value * inputAdvance = b.CreateSub(absWordPos, loopVars[bn_processed]);
    Value * sm_word = b.CreateUDiv(loopVars[sm_produced], SCANWORD_BITS);
    Value * sm_offset = b.CreateURem(loopVars[sm_produced], SCANWORD_BITS);
    Value * sm_base = b.CreateSub(loopVars[sm_produced], sm_offset);
    Value * sm_word_ptr = b.getRawOutputPointer("spread_mask", sm_base);

    Value * offset_mask = b.CreateSub(b.CreateShl(ONE, sm_offset), ONE);
    offset_mask = b.CreateZExtOrTrunc(offset_mask, scanWordTy);
    // We may fill the current pending scanword.
    Value * pending_filled = b.CreateOr(loopVars[sm_pending], b.CreateNot(offset_mask));
    // Calculate the final produced values upon updating of the
    // output mask with inputAdvance 1 bits.
    Value * updated_produced = b.CreateAdd(loopVars[sm_produced], inputAdvance);
    Value * final_word = b.CreateUDiv(updated_produced, SCANWORD_BITS);
    Value * final_offset = b.CreateURem(updated_produced, SCANWORD_BITS);
    Value * final_mask = b.CreateSub(b.CreateShl(ONE, final_offset), ONE);
    final_mask = b.CreateZExtOrTrunc(final_mask, scanWordTy);
    //
    Value * wordsToFill = b.CreateSub(final_word, sm_word);
    Value * doesNotFill = b.CreateICmpEQ(sm_word, final_word);
    pending_filled = b.CreateSelect(doesNotFill, b.CreateAnd(final_mask, pending_filled), pending_filled);
    b.CreateStore(pending_filled, sm_word_ptr);
    Value * final_pending = b.CreateSelect(doesNotFill, pending_filled, final_mask);
    
    b.CreateCondBr(doesNotFill, fillComplete, fillLoop);

    b.SetInsertPoint(fillLoop);
    PHINode * fillCounter = b.CreatePHI(sizeTy, 2);
    fillCounter->addIncoming(ZERO, indexWordsReady);
    Value * nextScanWord = b.CreateAdd(fillCounter, ONE);
    Value * atFinal = b.CreateICmpEQ(nextScanWord, wordsToFill);
    Value * toStore = b.CreateSelect(atFinal, final_pending, sw_ONES);
    b.CreateStore(toStore, b.CreateGEP(scanWordTy, sm_word_ptr, nextScanWord));
    fillCounter->addIncoming(nextScanWord, fillLoop);
    b.CreateCondBr(atFinal, fillComplete, fillLoop);

    b.SetInsertPoint(fillComplete);
    loopVars[bn_processed] = absWordPos;
    loopVars[sm_produced] = updated_produced;
    loopVars[sm_pending] = final_pending;
}

void InsertionSpreadMaskKernel::generateProcessingLogic(KernelBuilder & b,
                                                        Value * absItemPos,
                                                        std::vector<Value *> & loopVars) {
    IntegerType * sizeTy = b.getSizeTy();
    IntegerType * scanWordTy = b.getIntNTy(ScanWordWidth);
    Constant * ONE = b.getSize(1);
    Constant * const SCANWORD_BITS = b.getSize(ScanWordWidth);
    Constant * sw_ZERO = b.getIntN(ScanWordWidth, 0);
    Constant * sw_ONE = b.getIntN(ScanWordWidth, 1);
    Value * sm_offset = b.CreateURem(loopVars[sm_produced], SCANWORD_BITS);
    Value * sm_base = b.CreateSub(loopVars[sm_produced], sm_offset);
    Value * sm_word_ptr = b.getRawOutputPointer("spread_mask", sm_base);
    // Determine how far we have advanced the input, and generate this many
    // 1 bits to the output spread mask.
    Value * advanceAmt = b.CreateSub(absItemPos, loopVars[bn_processed]);
    Value * advanceAmt_mask = b.CreateSub(b.CreateShl(ONE, advanceAmt), ONE);
    Value * advanced_mask = b.CreateZExtOrTrunc(b.CreateShl(advanceAmt_mask, sm_offset), scanWordTy);
    Value * pending_updated = b.CreateOr(loopVars[sm_pending], advanced_mask);
    // We may have filled the word; write it out in case we move on.
    b.CreateStore(pending_updated, sm_word_ptr);

    Value * producedAfterAdvance = b.CreateAdd(loopVars[sm_produced], advanceAmt);
    Value * sm_word_advance = b.CreateICmpUGE(b.CreateSub(producedAfterAdvance, sm_base), SCANWORD_BITS);
    Value * new_offset = b.CreateURem(producedAfterAdvance, SCANWORD_BITS);
    Value * new_mask = b.CreateSub(b.CreateShl(ONE, new_offset), ONE);
    Value * pendingAfterAdvance = b.CreateSelect(sm_word_advance, new_mask, pending_updated);
    sm_word_ptr = b.CreateSelect(sm_word_advance, b.CreateGEP(scanWordTy, sm_word_ptr, ONE), sm_word_ptr);

    Value * posInScanWord = b.CreateURem(absItemPos, SCANWORD_BITS);
    posInScanWord = b.CreateZExtOrTrunc(posInScanWord, scanWordTy);
    Value * insertAmt = b.getSize(0);
    for (unsigned i = 0; i < mBixBits; i++) {
        Value * theBit = b.CreateAnd(b.CreateLShr(mMasks[i], posInScanWord), sw_ONE);
        theBit = b.CreateZExtOrTrunc(theBit, sizeTy);
        insertAmt = b.CreateAdd(insertAmt, b.CreateShl(theBit, b.getSize(i)));
    }
    //  Depending on InsertPosition (Before or After), generate insertAmt zeroes
    //  plus a single 1 bit to the output spreadmask.
    Value * totalInsert = b.CreateAdd(insertAmt, ONE);
    Value * producedAfterInsert = b.CreateAdd(producedAfterAdvance, totalInsert);
    Value * pendingAfterInsert = nullptr;

    if (mInsertPos == InsertPosition::After) {
        // Generate a 1 bit followed by insertAmt zeroes.
        Value * sw_offset = b.CreateZExtOrTrunc(new_offset, scanWordTy);
        Value * newPending = b.CreateOr(pendingAfterAdvance, b.CreateShl(sw_ONE, sw_offset));
        // We may have filled the word; write it out in case we move on.
        b.CreateStore(newPending, sm_word_ptr);
        Value * updatedOffset = b.CreateAdd(totalInsert, new_offset);
        Value * pack_filled = b.CreateICmpUGE(updatedOffset, SCANWORD_BITS);
        pendingAfterInsert = b.CreateSelect(pack_filled, sw_ZERO, newPending);
    } else {
        // Generate insertAmt zeroes followed by a 1 bit.
        Value * bitOffset = b.CreateAdd(new_offset, insertAmt);
        Value * overflow = b.CreateICmpUGE(bitOffset, SCANWORD_BITS);
        bitOffset = b.CreateURem(bitOffset, SCANWORD_BITS);
        Value * placedBit = b.CreateShl(sw_ONE, b.CreateZExtOrTrunc(bitOffset, scanWordTy));
        Value * currentPending = b.CreateSelect(overflow, pendingAfterAdvance, b.CreateOr(pendingAfterAdvance, placedBit));
        // We may have filled the word; write it out in case we move on.
        b.CreateStore(currentPending, sm_word_ptr);
        Value * updatedOffset = b.CreateAdd(totalInsert, new_offset);
        Value * pack_filled = b.CreateICmpUGE(updatedOffset, SCANWORD_BITS);
        pendingAfterInsert = b.CreateSelect(pack_filled, placedBit, currentPending);
        Value * zero_pending = b.CreateXor(pack_filled, overflow);
        pendingAfterInsert = b.CreateSelect(zero_pending, sw_ZERO, pendingAfterInsert);
    }
    loopVars[bn_processed] = b.CreateAdd(absItemPos, ONE);
    loopVars[sm_produced] = producedAfterInsert;
    loopVars[sm_pending] = pendingAfterInsert;
}

void InsertionSpreadMaskKernel::finalize(KernelBuilder & b, std::vector<Value *> & loopVarFinalValues) {
    BasicBlock * finalizeSpread = b.GetInsertBlock();
    BasicBlock * finalFillLoop = b.CreateBasicBlock("finalFillLoop");
    BasicBlock * finalFillComplete = b.CreateBasicBlock("finalFillComplete");
    IntegerType * sizeTy = b.getSizeTy();
    IntegerType * scanWordTy = b.getIntNTy(ScanWordWidth);
    Constant * ZERO = b.getSize(0);
    Constant * ONE = b.getSize(1);
    Constant * const SCANWORD_BITS = b.getSize(ScanWordWidth);
    Constant * const sw_ONES = ConstantInt::getAllOnesValue(scanWordTy);

    Value * avail = b.getAvailableItemCount("bixNumInsertCount");
    Value * stillToProcess = b.CreateSub(avail, loopVarFinalValues[bn_processed]);
    // Need to append stillToProcess 1s to the spreadmask output.
    Value * sm_word = b.CreateUDiv(loopVarFinalValues[sm_produced], SCANWORD_BITS);
    Value * sm_offset = b.CreateURem(loopVarFinalValues[sm_produced], SCANWORD_BITS);
    Value * sm_base = b.CreateSub(loopVarFinalValues[sm_produced], sm_offset);
    Value * sm_word_ptr = b.getRawOutputPointer("spread_mask", sm_base);

    Value * offset_mask = b.CreateSub(b.CreateShl(ONE, sm_offset), ONE);
    offset_mask = b.CreateZExtOrTrunc(offset_mask, scanWordTy);
    // We may fill the current pending scanword.
    Value * pending_filled = b.CreateOr(loopVarFinalValues[sm_pending], b.CreateNot(offset_mask));
    // Calculate the final produced values upon updating of the
    // output mask with inputAdvance 1 bits.
    Value * updated_produced = b.CreateAdd(loopVarFinalValues[sm_produced], stillToProcess);
    Value * final_word = b.CreateUDiv(updated_produced, SCANWORD_BITS);
    Value * final_offset = b.CreateURem(updated_produced, SCANWORD_BITS);
    Value * final_mask = b.CreateSub(b.CreateShl(ONE, final_offset), ONE);
    final_mask = b.CreateZExtOrTrunc(final_mask, scanWordTy);
    //
    Value * wordsToFill = b.CreateSub(final_word, sm_word);
    Value * doesNotFill = b.CreateICmpEQ(sm_word, final_word);
    pending_filled = b.CreateSelect(doesNotFill, b.CreateAnd(final_mask, pending_filled), pending_filled);
    b.CreateStore(pending_filled, sm_word_ptr);
    Value * final_pending = b.CreateSelect(doesNotFill, pending_filled, final_mask);
    
    b.CreateCondBr(doesNotFill, finalFillComplete, finalFillLoop);

    b.SetInsertPoint(finalFillLoop);
    PHINode * fillCounter = b.CreatePHI(sizeTy, 2);
    fillCounter->addIncoming(ZERO, finalizeSpread);
    Value * nextScanWord = b.CreateAdd(fillCounter, ONE);
    Value * atFinal = b.CreateICmpEQ(nextScanWord, wordsToFill);
    Value * toStore = b.CreateSelect(atFinal, final_pending, sw_ONES);
    b.CreateStore(toStore, b.CreateGEP(scanWordTy, sm_word_ptr, nextScanWord));
    fillCounter->addIncoming(nextScanWord, finalFillLoop);
    b.CreateCondBr(atFinal, finalFillComplete, finalFillLoop);

    b.SetInsertPoint(finalFillComplete);
    b.setProducedItemCount("spread_mask", updated_produced);
}

ByteReplaceByMask::ByteReplaceByMask(LLVMTypeSystemInterface & b, StreamSet * mask, StreamSet * ToFill, StreamSet * Filler, StreamSet * output)
: MultiBlockKernel(b, "ByteReplaceByMask" + ToFill->shapeString(),
{Binding{"mask", mask}, Binding{"ToFill", ToFill}, Binding{"Filler", Filler, PopcountOf("mask")}},
{Binding{"output", output, FixedRate(), InOut("ToFill")}}, {}, {}, {}) {
    assert(mask->getNumElements() == 1);
    assert(mask->getFieldWidth() == 1);
    assert(ToFill->getFieldWidth() == ToFill->getFieldWidth());
    assert(ToFill->getFieldWidth() == output->getFieldWidth());
    assert(ToFill->getNumElements() == 1);
    assert(Filler->getNumElements() == 1);
    assert(output->getNumElements() == 1);
}

void ByteReplaceByMask::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    BasicBlock * entry = b.GetInsertBlock();
    BasicBlock * packLoop = b.CreateBasicBlock("packLoop");
    BasicBlock * packLoopShortCut = b.CreateBasicBlock("packLoopShortCut");
    BasicBlock * packLoopMain = b.CreateBasicBlock("packLoopMain");
    BasicBlock * packFinalize = b.CreateBasicBlock("packFinalize");
    Constant * const sz_ZERO = b.getSize(0);
    Value * initPos = b.getProcessedItemCount("Filler");
    const auto fieldWidth = getInputStreamSet(1)->getFieldWidth();
    FixedVectorType * dataVecTy = b.fwVectorType(fieldWidth);
    FixedVectorType * popVecTy = FixedVectorType::get(b.getIntNTy(b.getBitBlockWidth() / fieldWidth), fieldWidth);

    b.CreateBr(packLoop);

    b.SetInsertPoint(packLoop);
    PHINode * toReadPosPhi = b.CreatePHI(b.getSizeTy(), 3);
    toReadPosPhi->addIncoming(initPos, entry);
    PHINode * blockOffsetPhi = b.CreatePHI(b.getSizeTy(), 3);
    blockOffsetPhi->addIncoming(sz_ZERO, entry);
    //
    Value * toReadPos = toReadPosPhi;
    // Preparing next iteration.
    Value * nextBlk = b.CreateAdd(blockOffsetPhi, b.getSize(1));
    Value * moreToDo = b.CreateICmpNE(nextBlk, numOfStrides);
    // Load spread vector
    Value * spreadVec = b.loadInputStreamBlock("mask", sz_ZERO, blockOffsetPhi);
    spreadVec = b.CreateBitCast(spreadVec, popVecTy);
    Value * nullSpread = b.CreateNot(b.bitblock_any(spreadVec));
    b.CreateCondBr(nullSpread, packLoopShortCut, packLoopMain);

    b.SetInsertPoint(packLoopShortCut);
    toReadPosPhi->addIncoming(toReadPos, packLoopShortCut);
    blockOffsetPhi->addIncoming(nextBlk, packLoopShortCut);
    b.CreateCondBr(moreToDo, packLoop, packFinalize);

    b.SetInsertPoint(packLoopMain);
    // Output tracking
    for (unsigned i = 0; i < fieldWidth; ++i) {
        Value * spreadElem = b.CreateExtractElement(spreadVec, b.getInt32(i));
        Value * elementPopCount = b.CreatePopcount(spreadElem);

        // Get a pointer to the next unprocessed item
        Value * toReadPtr = b.getRawInputPointer("Filler", toReadPos);
        Value * data = b.CreateAlignedLoad(dataVecTy, toReadPtr, 1);

        // Expand the loaded data
        Value * const expanded = b.CreateBitCast(b.mvmd_expand(fieldWidth, data, spreadElem), b.getBitBlockType());
        // Merge the expanded data in the i-th pack of the current stride
        Value * toFill = b.loadInputStreamPack("ToFill", sz_ZERO, b.getSize(i), blockOffsetPhi);
        b.storeOutputStreamPack("output", sz_ZERO, b.getSize(i), blockOffsetPhi, b.CreateOr(expanded, toFill));
        // Update the read position for the next pack
        toReadPos = b.CreateAdd(toReadPos, b.CreateZExt(elementPopCount, b.getSizeTy()));
    }
    // Finalize loop
    toReadPosPhi->addIncoming(toReadPos, packLoopMain);
    blockOffsetPhi->addIncoming(nextBlk, packLoopMain);
    b.CreateCondBr(moreToDo, packLoop, packFinalize);

    b.SetInsertPoint(packFinalize);
}

ByteSpreadByMaskKernel::ByteSpreadByMaskKernel(LLVMTypeSystemInterface & b, StreamSet * const byteStream, StreamSet * const spread, StreamSet * const output, Scalar * streamOffset)
: MultiBlockKernel(b, [&]() {
   std::string tmp;
   raw_string_ostream nm(tmp);
   //  The number of source streams determines the layout of the source.
   nm << "ByteSpreadByMask" << byteStream->getNumElements() << ':' << output->getNumElements() << 'x' << byteStream->getFieldWidth();
   if (streamOffset) {
       nm << 'S';
   }
   nm.flush();
   return tmp;
}(),
{Binding{"spread", spread}, Binding{"byteStream", byteStream, PopcountOf("spread"), EmptyReadOverflow()}},
{Binding{"output", output}}, {}, {}, {}) {
    if (streamOffset) {
        mInputScalars.emplace_back("offset", streamOffset);
    }
    const auto fieldWidth = byteStream->getFieldWidth();
    if (LLVM_UNLIKELY(fieldWidth < 8)) {
        report_fatal_error(Twine{getName(), ": does not support field widths under 8-bits"});
    }
    if (LLVM_UNLIKELY(output->getFieldWidth() != fieldWidth)) {
        report_fatal_error(Twine{getName(), ": input field width does not match output field width"});
    }
    if (output->getNumElements() > byteStream->getNumElements()) {
        report_fatal_error(Twine{getName(), ": number of output streams exceeds the input streamset size"});
    }
}

void ByteSpreadByMaskKernel::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    BasicBlock * entry = b.GetInsertBlock();
    BasicBlock * packLoop = b.CreateBasicBlock("packLoop");
    BasicBlock * packFinalize = b.CreateBasicBlock("packFinalize");
    Constant * const sz_ZERO = b.getSize(0);
    Constant * const sz_ONE = b.getSize(1);
    const auto fieldWidth = getInputStreamSet(1)->getFieldWidth();
    const auto numElements = getOutputStreamSet(0)->getNumElements();
    const auto numInputElements = getInputStreamSet(1)->getNumElements();

    Value * initPos = b.getProcessedItemCount("byteStream");

    SmallVector<Value *, 32> pending(numElements);

    ConstantInt * const LOG_2_BLOCK_WIDTH = b.getSize(floor_log2(b.getBitBlockWidth()));
    const auto fieldsPerBlock = (b.getBitBlockWidth() / fieldWidth);
    ConstantInt * const BLOCK_WIDTH_MASK = b.getSize(b.getBitBlockWidth() - 1);
    ConstantInt * const FIELD_WIDTH_MASK = b.getSize(fieldWidth - 1);
    ConstantInt * const FIELDS_PER_BLOCK = b.getSize(fieldsPerBlock);
    ConstantInt * const FIELDS_PER_BLOCK_MASK = b.getSize(fieldsPerBlock - 1);

    // TODO: can we safely trust this stream if we read past the data even if we do not actually produce
    // anything from it?

    ConstantInt * const LOG_2_FIELDS_PER_BLOCK = b.getSize(floor_log2(fieldsPerBlock));

    FixedVectorType * dataVecTy = b.fwVectorType(fieldWidth); // FixedVectorType::get(b.getIntNTy(fieldWidth), b.getBitBlockWidth() / fieldWidth);
    FixedVectorType * popVecTy = FixedVectorType::get(b.getIntNTy(b.getBitBlockWidth() / fieldWidth), fieldWidth);

    if (numElements == 1 && numInputElements == 1) {

        BasicBlock * packLoopShortCut = b.CreateBasicBlock("packLoopShortCut");
        BasicBlock * packLoopMain = b.CreateBasicBlock("packLoopMain");
        b.CreateBr(packLoop);

        b.SetInsertPoint(packLoop);
        PHINode * toReadPosPhi = b.CreatePHI(b.getSizeTy(), 3);
        toReadPosPhi->addIncoming(initPos, entry);
        PHINode * blockOffsetPhi = b.CreatePHI(b.getSizeTy(), 3);
        blockOffsetPhi->addIncoming(sz_ZERO, entry);
        //
        Value * toReadPos = toReadPosPhi;
        // Preparing next iteration.
        Value * nextBlk = b.CreateAdd(blockOffsetPhi, b.getSize(1));
        Value * moreToDo = b.CreateICmpNE(nextBlk, numOfStrides);
        // Load spread vector
        Value * spreadVec = b.loadInputStreamBlock("spread", sz_ZERO, blockOffsetPhi);
        spreadVec = b.CreateBitCast(spreadVec, popVecTy);
        Value * nullSpread = b.CreateNot(b.bitblock_any(spreadVec));
        b.CreateCondBr(nullSpread, packLoopShortCut, packLoopMain);

        b.SetInsertPoint(packLoopShortCut);
        for (unsigned i = 0; i < fieldWidth; ++i) {
            b.storeOutputStreamPack("output", sz_ZERO, b.getSize(i), blockOffsetPhi, b.allZeroes());
        }
        toReadPosPhi->addIncoming(toReadPos, packLoopShortCut);
        blockOffsetPhi->addIncoming(nextBlk, packLoopShortCut);
        b.CreateCondBr(moreToDo, packLoop, packFinalize);

        b.SetInsertPoint(packLoopMain);
        // Output tracking
        for (unsigned i = 0; i < fieldWidth; ++i) {
            Value * spreadElem = b.CreateExtractElement(spreadVec, b.getInt32(i));
            Value * elementPopCount = b.CreatePopcount(spreadElem);

            // Get a pointer to the next unprocessed item
            Value * toReadPtr = b.getRawInputPointer("byteStream", toReadPos);
            Value * data = b.CreateAlignedLoad(dataVecTy, toReadPtr, 1);

            // Expand the loaded data
            Value * const expanded = b.CreateBitCast(b.mvmd_expand(fieldWidth, data, spreadElem), b.getBitBlockType());
            // Store the expanded data in the i-th pack of the current stride
            b.storeOutputStreamPack("output", sz_ZERO, b.getSize(i), blockOffsetPhi, expanded);
            // Update the write position for the next pack
            toReadPos = b.CreateAdd(toReadPos, b.CreateZExt(elementPopCount, b.getSizeTy()));
        }
        // Finalize loop
        toReadPosPhi->addIncoming(toReadPos, packLoopMain);
        blockOffsetPhi->addIncoming(nextBlk, packLoopMain);
        b.CreateCondBr(moreToDo, packLoop, packFinalize);

        b.SetInsertPoint(packFinalize);
    } else { // need to access these in a block-by-block manner
        Value * baseStreamIndex = sz_ZERO;
        if (b.hasScalarField("offset")) {
            baseStreamIndex = b.getScalarField("offset");
            if (AssertionIsEnabled(codegen::KernelAsserts)) {
                Value * const maxElem = b.CreateAdd(baseStreamIndex, b.getSize(numElements));
                Value * valid = b.CreateICmpULE(maxElem, b.getSize(numInputElements));
                b.CreateAssert(valid, "%s: stream index plus output streamset size exceeds input streamset size",
                               b.GetString(getName()), baseStreamIndex, b.getSize(numElements), b.getSize(numInputElements));
            }
        }

        Value * initialPosition = b.CreateAnd(initPos, BLOCK_WIDTH_MASK);
        Value * initialPackIndex = b.CreateLShr(initialPosition, LOG_2_FIELDS_PER_BLOCK);
        Value * initialShift = b.CreateAnd(initPos, FIELDS_PER_BLOCK_MASK);

        for (unsigned i = 0; i < numElements; ++i) {
            Value * sourceIndex = b.CreateAdd(baseStreamIndex, b.getSize(i));
            pending[i] = b.CreateBitCast(b.loadInputStreamPack("byteStream", sourceIndex, initialPackIndex, sz_ZERO), dataVecTy);
            pending[i] = b.mvmd_srl(fieldWidth, pending[i], initialShift);
            assert (pending[i]->getType() == dataVecTy);
        }

        SmallVector<Value *, 32> spreadElem(fieldWidth);
        SmallVector<Value *, 32> popCount(fieldWidth + 2);
        SmallVector<Value *, 32> consumedCountAtField(fieldWidth + 1);
        SmallVector<Value *, 32> packIndex(fieldWidth);
        SmallVector<Value *, 32> blockIndex(fieldWidth);
        SmallVector<PHINode *, 32> pendingPhi(numElements);

        SmallVector<Value *, 32> numberOfUnconsumedDataUnits(fieldWidth);
        SmallVector<Value *, 32> someItemsAreUndeposited(fieldWidth);

        SmallVector<Value *, 32> unitsRemainingOfPriorLoadedBlock(fieldWidth);
        SmallVector<Value *, 32> preservePendingData(fieldWidth);

        Constant * ZERO_VEC = ConstantVector::getNullValue(dataVecTy);

        b.CreateBr(packLoop);

        b.SetInsertPoint(packLoop);
        PHINode * blockOffsetPhi = b.CreatePHI(b.getSizeTy(), 2);
        blockOffsetPhi->addIncoming(sz_ZERO, entry);
        PHINode * shiftPhi = b.CreatePHI(b.getSizeTy(), 2);
        shiftPhi->addIncoming(initialShift, entry);
        PHINode * consumedPhi = b.CreatePHI(b.getSizeTy(), 2);
        consumedPhi->addIncoming(initialPosition, entry);
        for (unsigned i = 0; i < numElements; ++i) {
            PHINode * pPhi = b.CreatePHI(dataVecTy, 2);
            pPhi->addIncoming(pending[i], entry);
            pendingPhi[i] = pPhi;
            pending[i] = pPhi;
        }

        // Load spread vector
        Value * spreadVec = b.loadInputStreamBlock("spread", sz_ZERO, blockOffsetPhi);
        FixedVectorType * popVecTy = FixedVectorType::get(b.getIntNTy(b.getBitBlockWidth() / fieldWidth), fieldWidth);
        spreadVec = b.CreateBitCast(spreadVec, popVecTy);

        // Output tracking
        popCount[0] = shiftPhi;
        consumedCountAtField[0] = consumedPhi;

        for (unsigned i = 0; i < numElements; ++i) {

            Value * streamIndex = b.getSize(i);
            Value * sourceIndex = b.CreateAdd(baseStreamIndex, streamIndex);

            pending[i] = pendingPhi[i];

            for (unsigned j = 0; j < fieldWidth; ++j) {

                if (i == 0) {
                    spreadElem[j] = b.CreateExtractElement(spreadVec, b.getInt32(j));
                    popCount[j + 1] = b.CreateZExt(b.CreatePopcount(spreadElem[j]), b.getSizeTy());
                    consumedCountAtField[j + 1] = b.CreateAdd(consumedCountAtField[j], popCount[j + 1]);
                    Value * const pos = b.CreateAdd(consumedCountAtField[j], FIELDS_PER_BLOCK_MASK);
                    packIndex[j] = b.CreateAnd(b.CreateLShr(pos, LOG_2_FIELDS_PER_BLOCK), FIELD_WIDTH_MASK);
                    blockIndex[j] = b.CreateLShr(pos, LOG_2_BLOCK_WIDTH);
                    numberOfUnconsumedDataUnits[j] = b.CreateAnd(b.CreateNeg(consumedCountAtField[j]), FIELDS_PER_BLOCK_MASK);
                    someItemsAreUndeposited[j] = b.CreateICmpNE(popCount[j + 1], FIELDS_PER_BLOCK);
                    unitsRemainingOfPriorLoadedBlock[j] = b.CreateSub(popCount[j + 1], numberOfUnconsumedDataUnits[j]);
                    Value * const consumedAllPriorData = b.CreateICmpUGT(popCount[j + 1], numberOfUnconsumedDataUnits[j]);
                    Value * const canReuseLoadedData = b.CreateICmpNE(numberOfUnconsumedDataUnits[j], sz_ZERO);
                    preservePendingData[j] = b.CreateAnd(consumedAllPriorData, canReuseLoadedData);
                }

                Value * const newData = b.CreateBitCast(b.loadInputStreamPack("byteStream", sourceIndex, packIndex[j], blockIndex[j]), dataVecTy);

                Value * result = b.mvmd_sll(fieldWidth, newData, numberOfUnconsumedDataUnits[j]);

                assert (result->getType() == dataVecTy);
                assert (pending[i]->getType() == dataVecTy);

                result = b.CreateOr(result, pending[i]);

                // Expand the loaded data
                Value * const expanded = b.CreateBitCast(b.mvmd_expand(fieldWidth, result, spreadElem[j]), b.getBitBlockType());
                // Store the expanded data in the i-th pack of the current stride
                b.storeOutputStreamPack("output", streamIndex, b.getSize(j), blockOffsetPhi, expanded);
                Value * priorPending = b.mvmd_srl(fieldWidth, result, popCount[j + 1]);
                assert (priorPending->getType() == dataVecTy);
                priorPending = b.CreateSelect(someItemsAreUndeposited[j], priorPending, ZERO_VEC);
                Value * newPending = b.mvmd_srl(fieldWidth, newData, unitsRemainingOfPriorLoadedBlock[j]);
                assert (newPending->getType() == dataVecTy);
                newPending = b.CreateSelect(preservePendingData[j], newPending, ZERO_VEC);
                pending[i] = b.CreateOr(newPending, priorPending);
            }

            assert (pending[i]->getType() == dataVecTy);
            pendingPhi[i]->addIncoming(pending[i], packLoop);
        }

        // Finalize loop
        consumedPhi->addIncoming(consumedCountAtField[fieldWidth], packLoop);
        shiftPhi->addIncoming(popCount[fieldWidth], packLoop);

        Value * nextBlk = b.CreateAdd(blockOffsetPhi, sz_ONE);
        blockOffsetPhi->addIncoming(nextBlk, packLoop);

        Value * moreToDo = b.CreateICmpNE(nextBlk, numOfStrides);
        b.CreateCondBr(moreToDo, packLoop, packFinalize);

        b.SetInsertPoint(packFinalize);
    }


}

}
