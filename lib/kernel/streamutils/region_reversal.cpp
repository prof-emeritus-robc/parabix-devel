/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/streamutils/region_reversal.h>

#include <kernel/core/callback.h>
#include <kernel/core/kernel_builder.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/MathExtras.h>
#include <llvm/Support/SwapByteOrder.h>
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

using namespace llvm;

namespace kernel {

namespace {

// The words of the part of a region kept in the state, for each stream.
unsigned pendingWords(unsigned limit) {
    return (limit + 63) / 64;
}

// The value of the scalar overflowing after a region was signalled.
constexpr uint64_t Abandoned = 2;

// The final count bits of a word set (0 < count <= 64: its low bits).
inline uint64_t lowBits(uint64_t count) {
    return ~uint64_t(0) >> (64 - count);
}

// The bits of a word in reverse order.  (llvm::reverseBits does this a byte at a
// time, by a table, with compilers without the builtin.)
inline uint64_t reverseWord(uint64_t v) {
#if __has_builtin(__builtin_bitreverse64)
    return __builtin_bitreverse64(v);
#else
    v = ((v >> 1) & 0x5555555555555555) | ((v & 0x5555555555555555) << 1);
    v = ((v >> 2) & 0x3333333333333333) | ((v & 0x3333333333333333) << 2);
    v = ((v >> 4) & 0x0F0F0F0F0F0F0F0F) | ((v & 0x0F0F0F0F0F0F0F0F) << 4);
    return llvm::sys::getSwappedBytes(v);
#endif
}

// The regions of a window of at most 64 positions that begins with a barrier or
// the first position of a region, for reversal all at once: those of at most
// maxLength positions, up to the first that is longer or may not end within the
// window.  A region is reversed by the exchange of the pairs of its positions
// that mirror each other.  For each distance between the two of a pair, those of
// all of the regions are exchanged together, in a few operations on a word.
struct ShortRegions {
    static constexpr unsigned MaxLength = 12;
    // The number of positions before the first region left out, and of the
    // regions within them.
    unsigned length;
    unsigned regions;
    // The first position of the pairs at each distance d (0 < d <= maxDistance).
    uint64_t pairs[MaxLength];
    unsigned maxDistance = 0;

    // The positions [0, count) of the window; closed: the last of them ends a
    // region, if it is in one.
    ShortRegions(uint64_t barriers, unsigned count, bool closed, unsigned maxLength) {
        const uint64_t inRegion = ~barriers & lowBits(count);
        uint64_t starts = inRegion & ~(inRegion << 1);
        uint64_t ends = inRegion & ~(inRegion >> 1);
        if (!closed) ends &= ~(uint64_t(1) << (count - 1));
        // The starts of the regions of more than d positions so far.
        uint64_t open = starts & ~ends;
        pairs[0] = 0;
        for (unsigned d = 1; (d < maxLength) && (open != 0); ++d) {
            pairs[d] = open & (ends >> d);
            open ^= pairs[d];
            maxDistance = d;
        }
        length = open ? static_cast<unsigned>(llvm::countr_zero(open)) : count;
        if (length == 0) {
            regions = 0;
            return;
        }
        const uint64_t within = lowBits(length);
        regions = static_cast<unsigned>(llvm::popcount(starts & within));
        // The pairs of the ends of the regions, and then those within them.
        for (unsigned d = maxDistance; d > 0; --d) {
            pairs[d] &= within;
            if (d + 2 <= maxDistance) pairs[d] |= pairs[d + 2] << 1;
        }
    }
    uint64_t reverse(uint64_t v) const {
        for (unsigned d = 1; d <= maxDistance; ++d) {
            const uint64_t differ = (v ^ (v >> d)) & pairs[d];
            v ^= differ ^ (differ << d);
        }
        return v;
    }
};

// Whether each of the first two regions of a window (as above, but beginning with a
// region) has at most maxLength positions: a quick test of whether ShortRegions is
// worth trying, for texts whose regions are mostly longer.
inline bool beginsWithShortRegions(uint64_t barriers, unsigned maxLength) {
    if ((barriers & lowBits(maxLength + 1)) == 0) return false;
    // (Neither shift is by 64: maxLength is far less, and the barriers after the
    // first region end before the last position if there is a second.)
    barriers >>= llvm::countr_zero(barriers);
    if (~barriers == 0) return false;
    barriers >>= llvm::countr_zero(~barriers);
    return (barriers & lowBits(maxLength + 1)) != 0;
}

// The bits of a stream set of `streams` streams, from the block of position 0
// (the stream sets of a kernel's inputs and outputs are blocks of BlockWidth
// positions of each stream in turn).
struct StreamWords {
    uint64_t * words;
    uint64_t streams;
    uint64_t wordsPerBlock;     // of one stream
    // The word of stream j that holds position r.
    uint64_t & word(uint64_t j, uint64_t r) const {
        const uint64_t w = r / 64;
        return words[((w / wordsPerBlock) * streams + j) * wordsPerBlock + (w % wordsPerBlock)];
    }
    // The count positions from r (0 < count <= 64), in the low bits.  (No word
    // without any of these positions is read.)
    uint64_t bits(uint64_t j, uint64_t r, uint64_t count) const {
        const uint64_t shift = r % 64;
        uint64_t v = word(j, r) >> shift;
        if (shift + count > 64) v |= word(j, r + 64 - shift) << (64 - shift);
        return v & lowBits(count);
    }
};

}

// The fewest short regions in a window reversed at once, rather than one by one.
constexpr unsigned MinShortRegions = 2;

// Reversal by words: the barriers are found by scanning words of the barrier
// stream, and each word of the result (or the part of it within a region) is
// the reversal of as many consecutive bits of the source.  Short regions, with
// too few bits each for this to be fast, are reversed together, a window of up
// to 64 positions at a time (ShortRegions).
//
// The regions of the items [0, items) of an invocation (relative to its
// processed position base), reversed into reversed: the region open at its
// start began m = *pendingLength positions before it, and its bits are in
// pending; positions [items, items + limit) are available beyond (none on the
// final invocation, whose items end the text).  The region open at the end
// of the items, if any, is kept in pending for the next invocation.
//
// A region of more than limit positions is a fatal error, or (truncate) only
// its final limit positions are reversed, as a region of their own; the
// positions before them are 0.  Those final positions are within the
// lookahead of each of them, and *overflowing says that such a region is open
// at the end of the items, with its last (at most limit) positions pending.
// With a handler, it is signalled instead, and *overflowing (then Abandoned)
// says that the results are to be 0 from there on.
extern "C" void parabix_reverse_regions(uint64_t * source, uint64_t * barriers, uint64_t * reversed, uint64_t * pending,
                                        uint64_t * pendingLength, uint64_t * overflowing, uint64_t streams,
                                        uint64_t blockWidth, uint64_t items, uint64_t isFinal, uint64_t limit,
                                        uint64_t base, uint64_t truncate, SignallingObject * handler) {
    const uint64_t wordsPerBlock = blockWidth / 64;
    const StreamWords src{source, streams, wordsPerBlock};
    const StreamWords bar{barriers, 1, wordsPerBlock};
    const StreamWords out{reversed, streams, wordsPerBlock};
    const uint64_t W = pendingWords(static_cast<unsigned>(limit));
    const int64_t m = static_cast<int64_t>(*pendingLength);
    const int64_t n = static_cast<int64_t>(items);
    const int64_t L = static_cast<int64_t>(limit);
    // The end of the positions available (relative to base).
    const int64_t end = isFinal ? n : n + L;
    // The count positions of stream j from r (r >= -m, 0 < count <= 64), those
    // before the items from pending.
    auto pendingBits = [&](uint64_t j, uint64_t i, uint64_t count) -> uint64_t {
        const uint64_t * const p = pending + j * W;
        const uint64_t shift = i % 64;
        uint64_t v = p[i / 64] >> shift;
        if (shift + count > 64) v |= p[i / 64 + 1] << (64 - shift);
        return v & lowBits(count);
    };
    auto bits = [&](uint64_t j, int64_t r, uint64_t count) -> uint64_t {
        if (LLVM_LIKELY(r >= 0)) return src.bits(j, static_cast<uint64_t>(r), count);
        const uint64_t before = std::min<uint64_t>(count, static_cast<uint64_t>(-r));
        uint64_t v = pendingBits(j, static_cast<uint64_t>(r + m), before);
        if (before < count) v |= src.bits(j, 0, count - before) << before;
        return v;
    };
    // The first position from r (r >= 0) that is a barrier (or, inverted, not
    // a barrier), or end.
    auto nextBarrier = [&](int64_t r, bool inverted) -> int64_t {
        const uint64_t invert = inverted ? ~uint64_t(0) : 0;
        while (r < end) {
            const uint64_t v = (bar.word(0, static_cast<uint64_t>(r)) ^ invert) >> (r % 64);
            if (v) return std::min(end, r + static_cast<int64_t>(llvm::countr_zero(v)));
            r += 64 - (r % 64);
        }
        return end;
    };
    const size_t bytes = ((items + blockWidth - 1) / blockWidth) * streams * (blockWidth / 8);
    std::memset(reversed, 0, bytes);
    if (*overflowing == Abandoned) return;
    // The barriers keep their bits.
    for (uint64_t r = 0; r < items; r += 64) {
        const uint64_t marks = bar.word(0, r) & lowBits(std::min<uint64_t>(64, items - r));
        if (marks == 0) continue;
        for (uint64_t j = 0; j < streams; j++) out.word(j, r) = src.word(j, r) & marks;
    }
    const unsigned maxShort = static_cast<unsigned>(std::min<uint64_t>(ShortRegions::MaxLength, limit));
    // An overlong region open at the start of the items (its pending
    // positions are its last ones).
    bool continuing = (*overflowing != 0);
    int64_t keepFrom = n;               // the pending positions for the next invocation: [keepFrom, n)
    bool keepOverflowing = false;
    for (int64_t cur = -m; cur < n; ) {
        if (!continuing && (cur >= 0)) {
            cur = nextBarrier(cur, true);
            if (cur >= n) break;
            const unsigned count = static_cast<unsigned>(std::min<int64_t>(64, n - cur));
            const uint64_t at = static_cast<uint64_t>(cur);
            const uint64_t marks = bar.bits(0, at, count);
            if (beginsWithShortRegions(marks, maxShort)) {
                const ShortRegions shorter(marks, count, isFinal && (cur + count == n), maxShort);
                if (shorter.regions >= MinShortRegions) {
                    const uint64_t shift = at % 64;
                    for (uint64_t j = 0; j < streams; j++) {
                        const uint64_t v = shorter.reverse(src.bits(j, at, shorter.length));
                        out.word(j, at) |= v << shift;
                        if (shift + shorter.length > 64) out.word(j, at + 64 - shift) |= v >> (64 - shift);
                    }
                    cur += shorter.length;
                    continue;
                }
            }
        }
        int64_t s = cur;
        // (The positions before the items are not barriers.)
        const int64_t f = nextBarrier(std::max<int64_t>(s, 0), false);
        // (A region of at most limit positions ends within the lookahead: a
        // region open at the start of the items was found to, s >= -m >= -L.)
        if (continuing || (f - s > L)) {
            if (handler) {
                handler->handle_signal(RegionOverflowSignal);
                std::memset(reversed, 0, bytes);
                *pendingLength = 0;
                *overflowing = Abandoned;
                return;
            }
            if (!truncate) {
                report_fatal_error(StringRef("RegionReversal: a region (between barriers) of more than ") +
                                   std::to_string(limit) + " positions, from position " +
                                   std::to_string(static_cast<int64_t>(base) + s) + " of the text reversed" +
                                   " (see --reverse-region-limit; icgrep and grepcsv have no limit with --reversal=whole)");
            }
            if ((f == end) && !isFinal) {
                // Its final positions are all beyond the items (f - L >= n).
                keepFrom = std::max(s, n - L);
                keepOverflowing = true;
                break;
            }
            // Its final limit positions (those pending reach back far enough).
            s = std::max(s, f - L);
        }
        continuing = false;
        // The positions of each word of the result [i, i + count) are those of
        // the source [s + f - i - count, s + f - i), reversed.
        const int64_t last = std::min(f, n);
        for (int64_t i = std::max<int64_t>(s, 0); i < last; ) {
            const uint64_t shift = static_cast<uint64_t>(i) % 64;
            const uint64_t count = std::min<uint64_t>(64 - shift, static_cast<uint64_t>(last - i));
            const int64_t from = s + f - i - static_cast<int64_t>(count);
            for (uint64_t j = 0; j < streams; j++) {
                const uint64_t v = reverseWord(bits(j, from, count)) >> (64 - count);
                out.word(j, static_cast<uint64_t>(i)) |= v << shift;
            }
            i += static_cast<int64_t>(count);
        }
        if (f > n) keepFrom = s;
        cur = f;
    }
    // The region open at the end of the items: [keepFrom, n), for the next invocation.
    uint64_t kept = 0;
    if (!isFinal && (keepFrom < n)) {
        kept = static_cast<uint64_t>(n - keepFrom);
        std::vector<uint64_t> next(streams * W, 0);
        for (uint64_t j = 0; j < streams; j++) {
            for (uint64_t i = 0; i < kept; i += 64) {
                next[j * W + i / 64] = bits(j, keepFrom + static_cast<int64_t>(i), std::min<uint64_t>(64, kept - i));
            }
        }
        std::memcpy(pending, next.data(), next.size() * sizeof(uint64_t));
    }
    *pendingLength = kept;
    *overflowing = (!isFinal && keepOverflowing) ? 1 : 0;
}

RegionReversal::RegionReversal(LLVMTypeSystemInterface & ts, StreamSet * Barriers, StreamSet * Source,
                               StreamSet * Reversed, unsigned limit, RegionOverflow overflow)
: RegionReversal(ts, Barriers, Source, Reversed, limit, overflow, nullptr) {}

RegionReversal::RegionReversal(LLVMTypeSystemInterface & ts, StreamSet * Barriers, StreamSet * Source,
                               StreamSet * Reversed, unsigned limit, Scalar * callbackObject)
: RegionReversal(ts, Barriers, Source, Reversed, limit, RegionOverflow::Fatal, callbackObject) {}

RegionReversal::RegionReversal(LLVMTypeSystemInterface & ts, StreamSet * Barriers, StreamSet * Source,
                               StreamSet * Reversed, unsigned limit, RegionOverflow overflow, Scalar * callbackObject)
: MultiBlockKernel(ts, "RegionReversal" + std::to_string(Source->getNumElements()) + "_" + std::to_string(limit) +
                       (overflow == RegionOverflow::Truncate ? "_t" : "") + (callbackObject ? "_s" : ""),
                   {Binding{"Barriers", Barriers, FixedRate(1), LookAhead(limit)},
                    Binding{"Source", Source, FixedRate(1), LookAhead(limit)}},
                   {Binding{"Reversed", Reversed}},
                   callbackObject ? Bindings{Binding{"handler", callbackObject}} : Bindings{}, {},
                   {InternalScalar{ArrayType::get(ts.getInt64Ty(), Source->getNumElements() * pendingWords(limit)), "pending"},
                    InternalScalar{ts.getInt64Ty(), "pendingLength"},
                    InternalScalar{ts.getInt64Ty(), "overflowing"}}),
  mStreams(Source->getNumElements()), mLimit(limit), mOverflow(overflow), mSignals(callbackObject != nullptr) {
    if (limit == 0) report_fatal_error("RegionReversal: the region limit must be positive");
    if (Reversed->getNumElements() != mStreams) report_fatal_error("RegionReversal: the result must have the streams of the source");
    setStride(ts.getBitBlockWidth());
}

void RegionReversal::linkExternalMethods(KernelBuilder & b) {
    b.LinkFunction("parabix_reverse_regions", parabix_reverse_regions);
    Kernel::linkExternalMethods(b);
}

void RegionReversal::generateMultiBlockLogic(KernelBuilder & b, Value * const numOfStrides) {
    Type * const i64Ty = b.getInt64Ty();
    auto toI64 = [&](Value * v) {return b.CreateZExtOrTrunc(v, i64Ty);};
    Value * const strideItems = toI64(b.CreateMul(numOfStrides, b.getSize(getStride())));
    Value * const accessible = toI64(b.getAccessibleItemCount("Source"));
    Value * const isFinal = b.isFinal();
    Value * const items = b.CreateSelect(isFinal, b.CreateUMin(accessible, strideItems), strideItems);
    Function * const reverse = b.getModule()->getFunction("parabix_reverse_regions");
    b.CreateCall(reverse->getFunctionType(), reverse,
                 {b.getInputStreamBlockPtr("Source", b.getInt32(0)),
                  b.getInputStreamBlockPtr("Barriers", b.getInt32(0)),
                  b.getOutputStreamBlockPtr("Reversed", b.getInt32(0)),
                  b.getScalarFieldPtr("pending").first,
                  b.getScalarFieldPtr("pendingLength").first,
                  b.getScalarFieldPtr("overflowing").first,
                  b.getInt64(mStreams), b.getInt64(b.getBitBlockWidth()), items,
                  toI64(isFinal), b.getInt64(mLimit), toI64(b.getProcessedItemCount("Source")),
                  b.getInt64(mOverflow == RegionOverflow::Truncate ? 1 : 0),
                  mSignals ? b.CreatePointerCast(b.getScalarField("handler"), b.getVoidPtrTy())
                           : ConstantPointerNull::get(b.getVoidPtrTy())});
}

}
