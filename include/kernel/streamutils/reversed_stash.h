/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <kernel/core/kernel.h>
#include <cstdint>
#include <cstdlib>
#include <memory>

namespace kernel {

//
// ReversedStashSource: the bit streams of a stash in memory, read in reverse
// order.  A stash is a stream set written by an earlier pipeline over the
// whole text (a ReturnedBuffer output, say): blocks of BlockWidth positions of
// each stream in turn, from block 0 at the address stash (of any alignment),
// readable to the end of the last block.
//
// For a text of N = positions positions, let M be N rounded up to a whole
// block.  Position p of the output is position M - 1 - p of the stash, so that
// each output block is one stash block with its bits reversed.  The M - N
// positions of padding are at the end of the text and at the start of the
// reversed text:
//
//   StashOrder::Text      the stash is in text order; M positions are produced,
//                         the first M - N of them 0 in every stream, whatever
//                         the stash has after position N.
//   StashOrder::Reversed  the stash is in the reversed order of the above, with
//                         M positions; its N positions of text are produced, in
//                         text order.
//
// Reading a stash as Text, and a stash of the result as Reversed, gives the
// original streams.
//
enum class StashOrder {Text, Reversed};

class ReversedStashSource final : public SegmentOrientedKernel {
public:
    ReversedStashSource(LLVMTypeSystemInterface & ts, Scalar * stash, Scalar * positions, StreamSet * Output, StashOrder order);
protected:
    void generateDoSegmentMethod(KernelBuilder & b) override;
    llvm::Value * generateExpectedOutputSizeMethod(KernelBuilder & b) override;
private:
    llvm::Value * outputPositions(KernelBuilder & b) const;
    const unsigned mStreams;
    const StashOrder mOrder;
};

//
// StashBuffer: the memory of a stash of any length, written by StashSink and
// read by ReversedStashSource.  A stash of more than limit bytes (0: no limit)
// is a runtime error, which names the option --whole-text-reversal-limit.
//
class StashBuffer {
public:
    // expected: a bound of the number of positions, if known (the memory is
    // allocated once; the part not written is not used).
    explicit StashBuffer(uint64_t limit = 0, size_t expected = 0) : mLimit(limit), mExpected(expected) {}
    const uint8_t * data() const {return mData.get();}
    size_t positions() const {return mPositions;}
    void release() {mData.reset(); mCapacity = 0; mPositions = 0;}
    // Blocks of streams streams, from that of the position first.
    void append(const uint8_t * blocks, size_t streams, size_t blockWidth, size_t first, size_t items);
private:
    struct Free {void operator()(uint8_t * p) const {std::free(p);}};
    std::unique_ptr<uint8_t, Free> mData;
    size_t mCapacity = 0;
    size_t mPositions = 0;
    const uint64_t mLimit;
    const size_t mExpected;
};

// The results of whole-text reversal for the main pipeline of a client (see
// ReversalStages in kernel/re/regexp_engine.h): the starts of the lookaheads,
// with the number of positions to read of them, and the mask by which they are
// spread, if the stash was filtered.
struct ReversalResults {
    StashBuffer lookaheads;
    size_t positions = 0;
    StashBuffer windows;
    // (The source of the mask is not to be null, for an empty text.)
    const uint8_t * mask() const {
        static const uint8_t none = 0;
        return windows.data() ? windows.data() : &none;
    }
};

//
// StashSink: writes bit streams to a StashBuffer (the scalar buffer, its
// address), as the stash that ReversedStashSource reads.
//
class StashSink final : public SegmentOrientedKernel {
public:
    StashSink(LLVMTypeSystemInterface & ts, Scalar * buffer, StreamSet * Source);
    void linkExternalMethods(KernelBuilder & b) override;
protected:
    void generateDoSegmentMethod(KernelBuilder & b) override;
private:
    const unsigned mStreams;
};

}
