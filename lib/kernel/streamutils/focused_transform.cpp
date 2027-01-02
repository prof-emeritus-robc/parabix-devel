/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <toolchain/option_category.h>
#include <kernel/streamutils/focused_transform.h>
#include <kernel/pipeline/pipeline_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/run_replace.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/core/kernel_builder.h>
#include <pablo/pablo.h>
#include <llvm/Support/CommandLine.h>

using namespace llvm;
using namespace pablo;

namespace kernel {

static codegen::OptionCategory FocusOptionCategory("Focused Transform Options",
    "Implementations of the filter and reintegration stages of focused transforms.", codegen::OptionCategory::Tier::Developer, codegen::OptionCategory::FocusedTransformRank);

static cl::opt<FocusFilterMode> FocusFilterOption("focus-filter", cl::init(FocusFilterMode::Run),
    cl::desc("Extraction of the work regions:"),
    cl::values(clEnumValN(FocusFilterMode::Bit, "bit", "FilterByMask of the basis bit streams"),
               clEnumValN(FocusFilterMode::Byte, "byte", "FilterByMask of the source bytes"),
               clEnumValN(FocusFilterMode::Run, "run", "RunFilter of the source bytes (default)")),
    cl::cat(FocusOptionCategory));

static cl::opt<ReintegrationMode> ReintegrationOption("reintegrate", cl::init(DefaultReintegrationMode),
    cl::desc("Merging of transformed and unmodified data:"),
    cl::values(clEnumValN(ReintegrationMode::Bit, "bit", "FilterByMask and MergeByMask of basis bit streams"),
               clEnumValN(ReintegrationMode::Byte, "byte", "FilterByMask and MergeByMask of bytes (default on x86-64)"),
               clEnumValN(ReintegrationMode::ByteSpread, "byte-spread", "spread and OR of bytes"),
               clEnumValN(ReintegrationMode::ByteReplace, "byte-replace", "spread and ByteReplaceByMask of bytes"),
               clEnumValN(ReintegrationMode::Run, "run", "as byte, but by default with RunFilter (default on ARM)")),
    cl::cat(FocusOptionCategory));

static cl::opt<UnmodifiedFilterMode> UnmodifiedFilterOption("unmodified-filter", cl::init(UnmodifiedFilterMode::Run),
    cl::desc("Extraction of unmodified bytes for --reintegrate=byte-spread, byte-replace and run:"),
    cl::values(clEnumValN(UnmodifiedFilterMode::Byte, "byte", "FilterByMask"),
               clEnumValN(UnmodifiedFilterMode::Run, "run", "RunFilter (default)")),
    cl::cat(FocusOptionCategory));

static cl::opt<unsigned> FillRunGapsOption("fill-run-gaps", cl::init(0),
    cl::desc("Include gaps of at most N unmodified bytes between work regions in the work"),
    cl::cat(FocusOptionCategory));

static cl::opt<bool> NoFocusOption("NoFocus", cl::init(false),
    cl::desc("Process the entire text without filtering to narrow the focus of work"),
    cl::cat(FocusOptionCategory));

static cl::list<FocusStage> FocusLayersOption("focus-layers", cl::CommaSeparated,
    cl::desc("Place a pipeline phase boundary after each of the given stages:"),
    cl::values(clEnumValN(FocusStage::Focus, "focus", "after the focus"),
               clEnumValN(FocusStage::Filter, "filter", "after the filter"),
               clEnumValN(FocusStage::Placement, "placement", "after the placement"),
               clEnumValN(FocusStage::Transform, "transform", "after the transform")),
    cl::cat(FocusOptionCategory));

static cl::opt<unsigned> FocusFlushMiBOption("focus-flush-MiB", cl::init(0),
    cl::desc("Flush the focused stream with ballast at most once per this many MiB of source after sparse work "
             "(0: off; default: 1 for nfc and xlit's Any-NFC, otherwise 0; doc/normalization.md, section 6)"),
    cl::value_desc("MiB"), cl::cat(FocusOptionCategory));

static cl::opt<unsigned> FocusFlushThresholdOption("focus-flush-threshold", cl::init(65536),
    cl::desc("Flush only after an interval with fewer work bytes than this"),
    cl::cat(FocusOptionCategory));

static cl::opt<unsigned> FocusFlushCharsOption("focus-flush-chars", cl::init(2560),
    cl::desc("The characters of ballast of each flush (at least the stride of the focused stages and their lookahead)"),
    cl::cat(FocusOptionCategory));

codegen::OptionCategory & FocusedTransformOptions() {
    return FocusOptionCategory;
}

FocusOptions FocusOptions::fromCommandLine(const unsigned defaultFlushMiB) {
    FocusOptions options;
    options.FocusFilter = FocusFilterOption;
    options.Reintegration = ReintegrationOption;
    options.UnmodifiedFilter = UnmodifiedFilterOption;
    options.FillRunGaps = FillRunGapsOption;
    options.Focus = !NoFocusOption;
    const unsigned flushMiB = FocusFlushMiBOption.getNumOccurrences() > 0 ? FocusFlushMiBOption : defaultFlushMiB;
    if (flushMiB > 4095) {
        llvm::report_fatal_error("-focus-flush-MiB must be at most 4095");
    }
    options.FlushInterval = flushMiB * (1u << 20);
    options.FlushChars = FocusFlushCharsOption;
    options.FlushThreshold = FocusFlushThresholdOption;
    for (const auto stage : FocusLayersOption) {
        options.addLayerAfter(stage);
    }
    return options;
}

/*  The flush windows of a work mask: from the start of an interval of `interval`
    positions, where work has come since the last window and the interval before held
    fewer than `threshold` work positions (denser work fills the strides of the
    focused stages by itself), whole blocks until they hold `chars` ends of characters
    outside the work.  One block per stride; the state is the work count of the
    current interval, whether work is pending, and the characters still to take.  */
class FlushWindowKernel final : public MultiBlockKernel {
public:
    FlushWindowKernel(LLVMTypeSystemInterface & ts, StreamSet * work, StreamSet * ends, StreamSet * window,
                      unsigned interval, unsigned chars, unsigned threshold)
    : MultiBlockKernel(ts, "FlushWindow" + std::to_string(interval) + "_" + std::to_string(chars) + "_" + std::to_string(threshold),
                       {Binding{"work", work}, Binding{"ends", ends}}, {Binding{"window", window}}, {}, {},
                       {InternalScalar{ts.getSizeTy(), "count"}, InternalScalar{ts.getSizeTy(), "pending"},
                        InternalScalar{ts.getSizeTy(), "remaining"}})
    , mInterval(interval), mChars(chars), mThreshold(threshold) {}
protected:
    void generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) override {
        IntegerType * const sizeTy = b.getSizeTy();
        Constant * const ZERO = b.getSize(0);
        Constant * const ONE = b.getSize(1);
        Constant * const BW = b.getSize(b.getBitBlockWidth());
        Constant * const INTERVAL = b.getSize(mInterval);
        Constant * const CHARS = b.getSize(mChars);
        Constant * const THRESHOLD = b.getSize(mThreshold);
        BasicBlock * const entry = b.GetInsertBlock();
        BasicBlock * const loop = b.CreateBasicBlock("flushWindowLoop");
        BasicBlock * const done = b.CreateBasicBlock("flushWindowDone");
        Value * const base = b.getProcessedItemCount("work");
        Value * const count0 = b.getScalarField("count");
        Value * const pending0 = b.getScalarField("pending");
        Value * const remaining0 = b.getScalarField("remaining");
        b.CreateBr(loop);
        b.SetInsertPoint(loop);
        PHINode * const i = b.CreatePHI(sizeTy, 2);
        i->addIncoming(ZERO, entry);
        PHINode * const count = b.CreatePHI(sizeTy, 2);
        count->addIncoming(count0, entry);
        PHINode * const pending = b.CreatePHI(sizeTy, 2);
        pending->addIncoming(pending0, entry);
        PHINode * const remaining = b.CreatePHI(sizeTy, 2);
        remaining->addIncoming(remaining0, entry);
        Value * const pos = b.CreateAdd(base, b.CreateMul(i, BW));
        Value * const atStart = b.CreateICmpEQ(b.CreateURem(pos, INTERVAL), ZERO);
        Value * const sparse = b.CreateICmpULT(count, THRESHOLD);
        Value * const startFlush = b.CreateAnd(atStart, b.CreateAnd(b.CreateICmpNE(pending, ZERO), sparse));
        Value * const remainingNow = b.CreateSelect(startFlush, CHARS, remaining);
        Value * const pendingNow = b.CreateSelect(startFlush, ZERO, pending);
        Value * const countNow = b.CreateSelect(atStart, ZERO, count);
        Value * const inWindow = b.CreateICmpNE(remainingNow, ZERO);
        b.storeOutputStreamBlock("window", ZERO, i, b.CreateSelect(inWindow, b.allOnes(), b.allZeroes()));
        Value * const w = b.loadInputStreamBlock("work", ZERO, i);
        Value * const e = b.loadInputStreamBlock("ends", ZERO, i);
        Value * const n = b.CreateZExtOrTrunc(b.bitblock_popcount(w), sizeTy);
        Value * const taken = b.CreateZExtOrTrunc(b.bitblock_popcount(e), sizeTy);
        Value * const remainingNext = b.CreateSelect(b.CreateICmpULT(taken, remainingNow), b.CreateSub(remainingNow, taken), ZERO);
        Value * const countNext = b.CreateAdd(countNow, n);
        Value * const pendingNext = b.CreateOr(pendingNow, n);
        Value * const next = b.CreateAdd(i, ONE);
        i->addIncoming(next, loop);
        count->addIncoming(countNext, loop);
        pending->addIncoming(pendingNext, loop);
        remaining->addIncoming(remainingNext, loop);
        b.CreateCondBr(b.CreateICmpULT(next, numOfStrides), loop, done);
        b.SetInsertPoint(done);
        b.setScalarField("count", countNext);
        b.setScalarField("pending", pendingNext);
        b.setScalarField("remaining", remainingNext);
    }
private:
    const unsigned mInterval;
    const unsigned mChars;
    const unsigned mThreshold;
};

/*  The last bytes of the UTF-8 characters outside the work.  */
class NonWorkEndsKernel final : public PabloKernel {
public:
    NonWorkEndsKernel(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * work, StreamSet * ends)
    : PabloKernel(ts, "FocusNonWorkEnds",
                  {Binding{"basis", basis, FixedRate(1), LookAhead(1)}, Binding{"work", work}},
                  {Binding{"ends", ends}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> basis = getInputStreamSet("basis");
        PabloAST * const work = getInputStreamSet("work")[0];
        PabloAST * const nextCont = pb.createAnd(pb.createLookahead(basis[7], 1), pb.createNot(pb.createLookahead(basis[6], 1)));
        PabloAST * const ends = pb.createAnd(pb.createNot(work), pb.createNot(nextCont));
        pb.createAssign(pb.createExtract(getOutputStreamVar("ends"), pb.getInteger(0)), ends);
    }
};

/*  The ballast: the bytes of the window outside the work, trimmed to whole UTF-8
    characters (the continuation bytes at its start, of a character begun before it,
    removed; those after its end, of a character it begins, added).  */
class BallastKernel final : public PabloKernel {
public:
    BallastKernel(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * work, StreamSet * window, StreamSet * ballast)
    : PabloKernel(ts, "FocusBallast",
                  {Binding{"basis", basis}, Binding{"work", work}, Binding{"window", window}},
                  {Binding{"ballast", ballast}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> basis = getInputStreamSet("basis");
        PabloAST * const work = getInputStreamSet("work")[0];
        PabloAST * const window = getInputStreamSet("window")[0];
        PabloAST * const cont = pb.createAnd(basis[7], pb.createNot(basis[6]), "cont");
        PabloAST * B = pb.createAnd(window, pb.createNot(work));
        for (unsigned k = 0; k < 3; ++k) {
            // a continuation byte whose byte before is not in the ballast
            PabloAST * const lead = pb.createAnd(B, pb.createAnd(cont, pb.createNot(pb.createAdvance(B, 1))));
            B = pb.createAnd(B, pb.createNot(lead));
        }
        for (unsigned k = 0; k < 3; ++k) {
            B = pb.createOr(B, pb.createAnd(pb.createAdvance(B, 1), cont));
        }
        pb.createAssign(pb.createExtract(getOutputStreamVar("ballast"), pb.getInteger(0)), B);
    }
};

StreamSet * FocusedTransform::ballast(PipelineBuilder & P, const FocusOptions & options, StreamSet * sourceBasis, StreamSet * workMask) {
    StreamSet * const ends = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<NonWorkEndsKernel>(sourceBasis, workMask, ends);
    StreamSet * const window = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<FlushWindowKernel>(workMask, ends, window, options.FlushInterval, options.FlushChars, options.FlushThreshold);
    StreamSet * const ballast = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<BallastKernel>(sourceBasis, workMask, window, ballast);
    return ballast;
}

StreamSet * FocusedTransform::build(PipelineBuilder & P, StreamSet * sourceBytes, StreamSet * sourceBasis) const {
    if (!mOptions.Focus) {
        StreamSet * const transformedBasis = P.CreateStreamSet(8, 1);
        transform(P, sourceBasis, transformedBasis, placesAfterTransform() ? P.CreateStreamSet(1, 1) : nullptr);
        P.SetStageLabel("output");
        StreamSet * const outputBytes = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<P2SKernel>(transformedBasis, outputBytes);
        return outputBytes;
    }
    auto layer = [&](FocusStage stage) {
        if (mOptions.layerAfter(stage)) {
            P.InsertPhaseBoundary();
        }
    };
    StreamSet * const workMask = focus(P, sourceBasis);
    layer(FocusStage::Focus);
    if (flushes()) {
        //  The work with its ballast filtered and transformed within the mask of the
        //  work; the ballast removed from the result by the output mask.
        if (sourceBasis == nullptr) llvm::report_fatal_error("-focus-flush-MiB needs the source basis");
        StreamSet * const ballastMask = ballast(P, mOptions, sourceBasis, workMask);
        StreamSet * const paddedWork = P.CreateStreamSet(1, 1);
        OrCombine(P, workMask, ballastMask, paddedWork);
        StreamSet * const focusedBasis = filter(P, sourceBytes, sourceBasis, paddedWork);
        StreamSet * const paddedTransformed = P.CreateStreamSet(8, 1);
        StreamSet * const outputMask = P.CreateStreamSet(1, 1);
        StreamSet * placementMask = nullptr;
        if (placesAfterTransform()) {
            StreamSet * const focusedMask = P.CreateStreamSet(1, 1);
            FilterByMask(P, paddedWork, workMask, focusedMask);
            layer(FocusStage::Filter);
            P.SetStageLabel("transform");
            StreamSet * const validMask = P.CreateStreamSet(1, 1);
            mMaskedValidatingTransform(P, focusedBasis, focusedMask, paddedTransformed, outputMask, validMask);
            P.SetStageLabel("transform");
            layer(FocusStage::Transform);
            placementMask = validatedPlacement(P, sourceBasis, workMask, validMask);
            layer(FocusStage::Placement);
            return reintegrateFlushed(P, workMask, placementMask, sourceBytes, sourceBasis, paddedTransformed, outputMask);
        }
        layer(FocusStage::Filter);
        P.SetStageLabel("placement");
        placementMask = P.CreateStreamSet(1, 1);
        mPaddedPlacement(P, sourceBasis, workMask, paddedWork, placementMask, outputMask);
        layer(FocusStage::Placement);
        transform(P, focusedBasis, paddedTransformed);
        layer(FocusStage::Transform);
        return reintegrateFlushed(P, workMask, placementMask, sourceBytes, sourceBasis, paddedTransformed, outputMask);
    }
    StreamSet * const focusedBasis = filter(P, sourceBytes, sourceBasis, workMask);
    layer(FocusStage::Filter);
    StreamSet * placementMask = nullptr;
    StreamSet * transformedBasis = nullptr;
    if (placesAfterTransform()) {
        StreamSet * const validMask = P.CreateStreamSet(1, 1);
        transformedBasis = P.CreateStreamSet(8, 1);
        transform(P, focusedBasis, transformedBasis, validMask);
        layer(FocusStage::Transform);
        placementMask = validatedPlacement(P, sourceBasis, workMask, validMask);
        layer(FocusStage::Placement);
    } else {
        placementMask = placement(P, sourceBasis, workMask);
        layer(FocusStage::Placement);
        transformedBasis = transform(P, focusedBasis);
        layer(FocusStage::Transform);
    }
    return reintegrate(P, workMask, placementMask, sourceBytes, sourceBasis, transformedBasis);
}

StreamSet * FocusedTransform::focus(PipelineBuilder & P, StreamSet * sourceBasis) const {
    StreamSet * const workMask = P.CreateStreamSet(1, 1);
    focus(P, sourceBasis, workMask);
    return workMask;
}

void FocusedTransform::focus(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask) const {
    P.SetStageLabel("focus");
    if (mOptions.FillRunGaps > 0) {
        StreamSet * const regions = P.CreateStreamSet(1, 1);
        mFocus(P, sourceBasis, regions);
        FillRunGaps(P, regions, mOptions.FillRunGaps, workMask);
    } else {
        mFocus(P, sourceBasis, workMask);
    }
}

StreamSet * FocusedTransform::filter(PipelineBuilder & P, StreamSet * sourceBytes, StreamSet * sourceBasis, StreamSet * workMask) const {
    StreamSet * const focusedBasis = P.CreateStreamSet(8, 1);
    filter(P, sourceBytes, sourceBasis, workMask, focusedBasis);
    return focusedBasis;
}

void FocusedTransform::filter(PipelineBuilder & P, StreamSet * sourceBytes, StreamSet * sourceBasis, StreamSet * workMask, StreamSet * focusedBasis) const {
    P.SetStageLabel("filter");
    if (mOptions.FocusFilter == FocusFilterMode::Bit) {
        FilterByMask(P, workMask, sourceBasis, focusedBasis);
    } else {
        StreamSet * const focusedBytes = P.CreateStreamSet(1, 8);
        if (mOptions.FocusFilter == FocusFilterMode::Run) {
            RunFilter(P, workMask, sourceBytes, focusedBytes);
        } else {
            FilterByMask(P, workMask, sourceBytes, focusedBytes);
        }
        Selected_S2P(P, focusedBytes, focusedBasis);
    }
}

StreamSet * FocusedTransform::placement(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask) const {
    StreamSet * const placementMask = P.CreateStreamSet(1, 1);
    placement(P, sourceBasis, workMask, placementMask);
    return placementMask;
}

void FocusedTransform::placement(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask, StreamSet * placementMask) const {
    assert (!placesAfterTransform());
    P.SetStageLabel("placement");
    mPlacement(P, sourceBasis, workMask, placementMask);
}

StreamSet * FocusedTransform::validatedPlacement(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask, StreamSet * validMask) const {
    StreamSet * const placementMask = P.CreateStreamSet(1, 1);
    validatedPlacement(P, sourceBasis, workMask, validMask, placementMask);
    return placementMask;
}

void FocusedTransform::validatedPlacement(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask, StreamSet * validMask, StreamSet * placementMask) const {
    assert (placesAfterTransform());
    P.SetStageLabel("placement");
    mValidatedPlacement(P, sourceBasis, workMask, validMask, placementMask);
}

StreamSet * FocusedTransform::transform(PipelineBuilder & P, StreamSet * focusedBasis) const {
    assert (!placesAfterTransform());
    StreamSet * const transformedBasis = P.CreateStreamSet(8, 1);
    transform(P, focusedBasis, transformedBasis);
    return transformedBasis;
}

void FocusedTransform::transform(PipelineBuilder & P, StreamSet * focusedBasis, StreamSet * transformedBasis, StreamSet * validMask) const {
    assert ((validMask != nullptr) == placesAfterTransform());
    P.SetStageLabel("transform");
    if (placesAfterTransform()) {
        mValidatingTransform(P, focusedBasis, transformedBasis, validMask);
    } else {
        mTransform(P, focusedBasis, transformedBasis);
    }
}

StreamSet * FocusedTransform::reintegrate(PipelineBuilder & P, StreamSet * workMask, StreamSet * placementMask,
                                          StreamSet * sourceBytes, StreamSet * sourceBasis, StreamSet * transformedBasis) const {
    StreamSet * const outputBytes = P.CreateStreamSet(1, 8);
    reintegrate(P, workMask, placementMask, sourceBytes, sourceBasis, transformedBasis, outputBytes);
    return outputBytes;
}

StreamSet * FocusedTransform::reintegrateFlushed(PipelineBuilder & P, StreamSet * workMask, StreamSet * placementMask,
                                                 StreamSet * sourceBytes, StreamSet * sourceBasis,
                                                 StreamSet * paddedTransformedBasis, StreamSet * outputMask) const {
    //  The ballast removed: from the basis bits for bit reintegration, otherwise from
    //  the bytes, with RunFilter (the transformed work is in long runs).
    P.SetStageLabel("reintegrate");
    StreamSet * const outputBytes = P.CreateStreamSet(1, 8);
    if (mOptions.Reintegration == ReintegrationMode::Bit) {
        StreamSet * const transformedBasis = P.CreateStreamSet(8, 1);
        FilterByMask(P, outputMask, paddedTransformedBasis, transformedBasis);
        reintegrate(P, workMask, placementMask, sourceBytes, sourceBasis, transformedBasis, outputBytes);
        return outputBytes;
    }
    StreamSet * const paddedBytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(paddedTransformedBasis, paddedBytes);
    StreamSet * const transformedBytes = P.CreateStreamSet(1, 8);
    RunFilter(P, outputMask, paddedBytes, transformedBytes);
    reintegrateBytes(P, workMask, placementMask, sourceBytes, transformedBytes, outputBytes);
    return outputBytes;
}

void FocusedTransform::reintegrate(PipelineBuilder & P, StreamSet * workMask, StreamSet * placementMask,
                                   StreamSet * sourceBytes, StreamSet * sourceBasis, StreamSet * transformedBasis,
                                   StreamSet * outputBytes) const {
    P.SetStageLabel("reintegrate");
    StreamSet * const unmodifiedMask = P.CreateStreamSet(1, 1);
    Invert(P, workMask, unmodifiedMask);

    if (mOptions.Reintegration == ReintegrationMode::Bit) {
        StreamSet * const unmodifiedBasis = P.CreateStreamSet(8);
        FilterByMask(P, unmodifiedMask, sourceBasis, unmodifiedBasis);
        StreamSet * const outputBasis = P.CreateStreamSet(8);
        MergeByMask(P, placementMask, transformedBasis, unmodifiedBasis, outputBasis);
        P.CreateKernelCall<P2SKernel>(outputBasis, outputBytes);
        return;
    }

    StreamSet * const transformedBytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(transformedBasis, transformedBytes);
    reintegrateBytes(P, workMask, placementMask, sourceBytes, transformedBytes, outputBytes, unmodifiedMask);
}

void FocusedTransform::reintegrateBytes(PipelineBuilder & P, StreamSet * workMask, StreamSet * placementMask,
                                        StreamSet * sourceBytes, StreamSet * transformedBytes,
                                        StreamSet * outputBytes, StreamSet * unmodifiedMask) const {
    if (unmodifiedMask == nullptr) {
        unmodifiedMask = P.CreateStreamSet(1, 1);
        Invert(P, workMask, unmodifiedMask);
    }
    StreamSet * const unmodified = P.CreateStreamSet(1, 8);
    if (mOptions.Reintegration == ReintegrationMode::Byte) {
        FilterByMask(P, unmodifiedMask, sourceBytes, unmodified);
        MergeByMask(P, placementMask, transformedBytes, unmodified, outputBytes);
        return;
    }
    if (mOptions.UnmodifiedFilter == UnmodifiedFilterMode::Run) {
        RunFilter(P, unmodifiedMask, sourceBytes, unmodified);
    } else {
        FilterByMask(P, unmodifiedMask, sourceBytes, unmodified);
    }

    if (mOptions.Reintegration == ReintegrationMode::Run) {
        MergeByMask(P, placementMask, transformedBytes, unmodified, outputBytes);
        return;
    }

    StreamSet * const unmodifiedPlacementMask = P.CreateStreamSet(1, 1);
    Invert(P, placementMask, unmodifiedPlacementMask);
    StreamSet * const unmodifiedPlaced = P.CreateStreamSet(1, 8);
    SpreadByMask(P, unmodifiedPlacementMask, unmodified, unmodifiedPlaced);
    if (mOptions.Reintegration == ReintegrationMode::ByteReplace) {
        P.CreateKernelCall<ByteReplaceByMask>(placementMask, unmodifiedPlaced, transformedBytes, outputBytes);
    } else {
        StreamSet * const transformedPlaced = P.CreateStreamSet(1, 8);
        SpreadByMask(P, placementMask, transformedBytes, transformedPlaced);
        OrCombine(P, unmodifiedPlaced, transformedPlaced, outputBytes);
    }
}

}
