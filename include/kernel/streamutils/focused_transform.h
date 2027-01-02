/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <cassert>
#include <functional>
#include <vector>

namespace codegen { class OptionCategory; }

namespace kernel {

class PipelineBuilder;
class StreamSet;

/*  Focused transforms: transforming only the regions of a text that may change.

    The stages are
      focus        finds the work regions (a work mask over the source bytes);
      filter       extracts the work regions into a short, focused stream;
      transform    transforms the focused stream;
      placement    marks where the transformed bytes go in the output (a placement
                   mask over the output);
      reintegrate  merges the transformed bytes with the unchanged source bytes.

    Placement is computed either from the source, independently of the transform
    (e.g., NFD, where the output length of each character is known from the source),
    or after the transform, from a valid mask the transform returns (e.g., NFC,
    where composition decides which positions of the transform's working space
    remain).  The valid mask is passed from the transform to the placement as is.

    The focus, placement and transform logic are given by the application; the
    filter and reintegration have several interchangeable implementations, selected
    by FocusOptions, so that they can be compared on different architectures and
    data mixes.  Each stage is labelled (PipelineBuilder::SetStageLabel).

    Work regions must consist of whole UTF-8 characters, and each must be replaced
    by at least one byte.  */

enum class FocusFilterMode {
    Bit,            // FilterByMask of the 8 basis bit streams
    Byte,           // FilterByMask of the source bytes, then transposition
    Run             // RunFilter of the source bytes, then transposition
};

enum class ReintegrationMode {
    Bit,            // FilterByMask and MergeByMask of basis bit streams, then P2S
    Byte,           // FilterByMask and MergeByMask of bytes
    ByteSpread,     // spread unmodified and transformed bytes, then OR them
    ByteReplace,    // spread unmodified bytes, then ByteReplaceByMask
    Run             // as Byte, the unmodified bytes filtered as UnmodifiedFilter says
};

// (Byte is the quickest on x86-64.  On ARM Byte and Run are not compared yet, and differ
// only in the filter: doc/spread-by-mask.md.)
#ifdef PARABIX_ARM_TARGET
constexpr ReintegrationMode DefaultReintegrationMode = ReintegrationMode::Run;
#else
constexpr ReintegrationMode DefaultReintegrationMode = ReintegrationMode::Byte;
#endif

// The stages after which a phase boundary (PipelineBuilder::InsertPhaseBoundary)
// may be placed, so that the stages that follow form a separate layer.
enum class FocusStage {
    Focus,
    Filter,
    Placement,
    Transform
};

enum class UnmodifiedFilterMode {
    Byte,           // FilterByMask of the source bytes
    Run             // RunFilter of the source bytes
};

struct FocusOptions {
    bool Focus = true;
    FocusFilterMode FocusFilter = FocusFilterMode::Run;
    ReintegrationMode Reintegration = DefaultReintegrationMode;
    UnmodifiedFilterMode UnmodifiedFilter = UnmodifiedFilterMode::Run;
    unsigned FillRunGaps = 0;
    std::vector<FocusStage> Layers;     // phase boundaries after these stages
    // Flushing the focused stream (0: off).  At the start of an interval of
    // FlushInterval source items, if work has come since the last flush and the
    // interval before held less than FlushThreshold work items, the next FlushChars
    // characters outside the work (whole blocks of them) join the work as ballast:
    // they go through the transform, which leaves them as they are, and are
    // removed after it.  The ballast completes the strides of the focused stages,
    // so that reintegration need not wait for later work or the end of the input.
    // Only for transforms with setPaddedPlacement or setMaskedValidatingTransform.
    unsigned FlushInterval = 0;          // in source items (-focus-flush-MiB: MiB * 2^20)
    unsigned FlushChars = 2560;
    unsigned FlushThreshold = 65536;    // no flush after an interval with this much work

    bool layerAfter(FocusStage stage) const {
        for (const auto s : Layers) {
            if (s == stage) return true;
        }
        return false;
    }
    void addLayerAfter(FocusStage stage) {
        if (!layerAfter(stage)) Layers.push_back(stage);
    }

    // Whether the filter or reintegration stages need the source bytes (rather
    // than, or as well as, the source basis bits).
    bool needsSourceBytes() const {
        return Focus && (FocusFilter != FocusFilterMode::Bit || Reintegration != ReintegrationMode::Bit);
    }
    bool needsSourceBasis() const {
        return !Focus || FocusFilter == FocusFilterMode::Bit || Reintegration == ReintegrationMode::Bit;
    }

    // The options given by -NoFocus, -focus-filter, -reintegrate, -unmodified-filter,
    // -fill-run-gaps, -focus-layers and -focus-flush-MiB; without the last, a flush
    // interval of defaultFlushMiB (0: off).
    static FocusOptions fromCommandLine(unsigned defaultFlushMiB = 0);
};

// The category of the focused-transform command line options, for
// codegen::ParseCommandLineOptions.
codegen::OptionCategory & FocusedTransformOptions();

class FocusedTransform {
public:
    // basis -> work mask (whole UTF-8 characters, over the source bytes)
    using FocusFunction = std::function<void (PipelineBuilder & P, StreamSet * basis, StreamSet * workMask)>;
    // basis, work mask -> placement mask (over the output bytes)
    using PlacementFunction = std::function<void (PipelineBuilder & P, StreamSet * basis, StreamSet * workMask, StreamSet * placementMask)>;
    // focused (or, without focus, whole) basis -> transformed basis
    using TransformFunction = std::function<void (PipelineBuilder & P, StreamSet * basis, StreamSet * transformedBasis)>;
    // For placement after the transform:
    // focused (or, without focus, whole) basis -> transformed basis, valid mask
    using ValidatingTransformFunction = std::function<void (PipelineBuilder & P, StreamSet * basis, StreamSet * transformedBasis, StreamSet * validMask)>;
    // basis, work mask, valid mask -> placement mask (over the output bytes)
    using ValidatedPlacementFunction = std::function<void (PipelineBuilder & P, StreamSet * basis, StreamSet * workMask, StreamSet * validMask, StreamSet * placementMask)>;
    // For flushing (FocusOptions::FlushInterval), with placement from the source: the
    // placement, given also the mask of the work and its ballast over the source.  The
    // output mask marks the transformed work in the transformed work and ballast.
    // basis, work mask, padded work mask -> placement mask, output mask
    using PaddedPlacementFunction = std::function<void (PipelineBuilder & P, StreamSet * basis, StreamSet * workMask, StreamSet * paddedWork, StreamSet * placementMask, StreamSet * outputMask)>;
    // For flushing, with placement after the transform: the transform of the focused basis,
    // work and ballast, given the mask of the work over it (1 on the bytes of the
    // work, 0 on the ballast), with an output mask marking the transformed work.
    // The ballast is of characters outside the work, which the transform leaves as
    // they are and which interact with no work (as the work regions do not with each
    // other), so the transform need not use the mask, only track it.
    // focused basis, mask -> transformed basis, output mask, and the valid mask of
    // the work alone (the positions of the ballast removed from it)
    using MaskedValidatingTransformFunction = std::function<void (PipelineBuilder & P, StreamSet * basis, StreamSet * mask, StreamSet * transformedBasis, StreamSet * outputMask, StreamSet * validMask)>;

    // Placement from the source.
    FocusedTransform(const FocusOptions & options, FocusFunction focus, PlacementFunction placement, TransformFunction transform)
    : mOptions(options), mFocus(std::move(focus)), mPlacement(std::move(placement)), mTransform(std::move(transform)) {}

    // Placement after the transform.
    FocusedTransform(const FocusOptions & options, FocusFunction focus, ValidatedPlacementFunction placement, ValidatingTransformFunction transform)
    : mOptions(options), mFocus(std::move(focus)), mValidatedPlacement(std::move(placement)), mValidatingTransform(std::move(transform)) {}

    const FocusOptions & getOptions() const { return mOptions; }

    void setPaddedPlacement(PaddedPlacementFunction f) { mPaddedPlacement = std::move(f); }
    void setMaskedValidatingTransform(MaskedValidatingTransformFunction f) { mMaskedValidatingTransform = std::move(f); }
    // Whether build flushes the focused stream (the options ask for it and the
    // transform supports it).
    bool flushes() const {
        return mOptions.Focus && mOptions.FlushInterval > 0 &&
            (placesAfterTransform() ? static_cast<bool>(mMaskedValidatingTransform) : static_cast<bool>(mPaddedPlacement));
    }
    // The ballast of a work mask (see FocusOptions::FlushInterval): whole UTF-8
    // characters outside the work, over the source.
    static StreamSet * ballast(PipelineBuilder & P, const FocusOptions & options, StreamSet * sourceBasis, StreamSet * workMask);

    bool placesAfterTransform() const { return static_cast<bool>(mValidatingTransform); }

    // The whole transform: source bytes and basis -> output bytes.  Either source
    // stream may be null if the options do not need it.  Phase boundaries are
    // placed after the stages given by the options' Layers.
    StreamSet * build(PipelineBuilder & P, StreamSet * sourceBytes, StreamSet * sourceBasis) const;

    // The individual stages, for applications that place them in separate pipelines.
    StreamSet * focus(PipelineBuilder & P, StreamSet * sourceBasis) const;
    StreamSet * filter(PipelineBuilder & P, StreamSet * sourceBytes, StreamSet * sourceBasis, StreamSet * workMask) const;
    StreamSet * placement(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask) const;
    StreamSet * transform(PipelineBuilder & P, StreamSet * focusedBasis) const;
    // placement after the transform; validMask as returned by transform
    StreamSet * validatedPlacement(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask, StreamSet * validMask) const;
    StreamSet * reintegrate(PipelineBuilder & P, StreamSet * workMask, StreamSet * placementMask,
                            StreamSet * sourceBytes, StreamSet * sourceBasis, StreamSet * transformedBasis) const;

    // As above, writing into the given stream sets (for pipeline inputs/outputs).
    void focus(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask) const;
    void filter(PipelineBuilder & P, StreamSet * sourceBytes, StreamSet * sourceBasis, StreamSet * workMask, StreamSet * focusedBasis) const;
    void placement(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask, StreamSet * placementMask) const;
    void validatedPlacement(PipelineBuilder & P, StreamSet * sourceBasis, StreamSet * workMask, StreamSet * validMask, StreamSet * placementMask) const;
    // With placement after the transform, validMask (a single bit stream) receives
    // the transform's valid mask; it must be given exactly then.
    void transform(PipelineBuilder & P, StreamSet * focusedBasis, StreamSet * transformedBasis, StreamSet * validMask = nullptr) const;
    void reintegrate(PipelineBuilder & P, StreamSet * workMask, StreamSet * placementMask,
                     StreamSet * sourceBytes, StreamSet * sourceBasis, StreamSet * transformedBasis,
                     StreamSet * outputBytes) const;

private:
    StreamSet * reintegrateFlushed(PipelineBuilder & P, StreamSet * workMask, StreamSet * placementMask,
                                   StreamSet * sourceBytes, StreamSet * sourceBasis,
                                   StreamSet * paddedTransformedBasis, StreamSet * outputMask) const;
    void reintegrateBytes(PipelineBuilder & P, StreamSet * workMask, StreamSet * placementMask,
                          StreamSet * sourceBytes, StreamSet * transformedBytes,
                          StreamSet * outputBytes, StreamSet * unmodifiedMask = nullptr) const;
    FocusOptions mOptions;
    FocusFunction mFocus;
    PlacementFunction mPlacement;
    TransformFunction mTransform;
    ValidatedPlacementFunction mValidatedPlacement;
    ValidatingTransformFunction mValidatingTransform;
    PaddedPlacementFunction mPaddedPlacement;
    MaskedValidatingTransformFunction mMaskedValidatingTransform;
};

}
