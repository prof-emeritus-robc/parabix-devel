/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <kernel/core/kernel.h>

namespace kernel {

//
// RegionReversal: each region of the streams of Source reversed in place.  The
// regions are the maximal runs of positions that are not marked in Barriers
// (and the end of the text ends the last one): for a region [s, f),
// Reversed[i] = Source[s + f - 1 - i] for s <= i < f.  The positions of the
// barriers keep their bits.  Reversal is its own inverse, and the regions of
// the reversed streams are those of the source.
//
// A region may have at most limit positions: the kernel looks ahead by limit
// positions, and keeps the part of the region open at the end of each stride
// (at most limit positions of each stream) in its state.  A longer region is
// a fatal error at run time, naming the option --reverse-region-limit (see
// re::ReverseRegionLimit), which gives the limit of the regular expression
// engine's reversals; or (RegionOverflow::Truncate) only its final limit
// positions are reversed, as a region of their own, and the positions before
// them are 0: for a client that can use the end of a region in place of the
// whole (an approximation).
//
// Or, given a callback object (a SignallingObject), a longer region is reported
// to it, once, by RegionOverflowSignal, and Reversed is 0 from the items of that
// invocation on: for a client that then discards the results of the pipeline.
//
enum class RegionOverflow {Fatal, Truncate};

constexpr unsigned RegionOverflowSignal = 1;

class RegionReversal final : public MultiBlockKernel {
public:
    RegionReversal(LLVMTypeSystemInterface & ts, StreamSet * Barriers, StreamSet * Source, StreamSet * Reversed,
                   unsigned limit, RegionOverflow overflow = RegionOverflow::Fatal);
    RegionReversal(LLVMTypeSystemInterface & ts, StreamSet * Barriers, StreamSet * Source, StreamSet * Reversed,
                   unsigned limit, Scalar * callbackObject);
protected:
    void linkExternalMethods(KernelBuilder & b) override;
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
private:
    RegionReversal(LLVMTypeSystemInterface & ts, StreamSet * Barriers, StreamSet * Source, StreamSet * Reversed,
                   unsigned limit, RegionOverflow overflow, Scalar * callbackObject);
    const unsigned mStreams;
    const unsigned mLimit;
    const RegionOverflow mOverflow;
    const bool mSignals;
};

}
