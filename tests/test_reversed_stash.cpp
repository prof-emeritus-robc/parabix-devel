/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  test_reversed_stash: ReversedStashSource against a reference that reverses
//  one bit at a time.
//    - Each order, for several numbers of streams and lengths about the
//      boundaries of blocks and segments, from a stash of random bits at an
//      unaligned address, with random bits in its padding too.
//    - The passes of whole-text reversal: a stash written by one pipeline (a
//      ReturnedBuffer output) is reversed by a second and restored by a third.
//    - The same with stashes written by StashSink to a StashBuffer, which grows
//      unless its size was expected.

#include <kernel/core/kernel_builder.h>
#include <kernel/core/streamsetptr.h>
#include <kernel/io/source_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/reversed_stash.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/raw_ostream.h>
#include <cstring>
#include <random>
#include <vector>

using namespace kernel;
using namespace llvm;

typedef void (*ReversalFunction)(StreamSetPtr &, const uint8_t * stash, size_t positions);
typedef void (*StashFunction)(StreamSetPtr &, const uint8_t * text, size_t length);

static size_t BW;

static codegen::OptionCategory testOptions("test_reversed_stash Options", "test_reversed_stash options.");
static cl::opt<bool> Quick("quick", cl::desc("Short stashes of 1 and 8 streams only (QA/minimal)"), cl::init(false), cl::cat(testOptions));

static ReversalFunction reversalPipeline(CPUDriver & driver, unsigned streams, StashOrder order) {
    auto P = CreatePipeline(driver, Output<streamset_t>("result", streams, 1, ReturnedBuffer(1)),
                            Input<const uint8_t *>("stash"), Input<size_t>("positions"));
    P.CreateKernelCall<ReversedStashSource>(P.getInputScalar("stash"), P.getInputScalar("positions"),
                                            P.getOutputStreamSet("result"), order);
    return P.compile();
}

static StashFunction stashPipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Output<streamset_t>("basis", 8, 1, ReturnedBuffer(1)),
                            Input<const uint8_t *>("text"), Input<size_t>("length"));
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<MemorySourceKernel>(P.getInputScalar("text"), P.getInputScalar("length"), bytes);
    P.CreateKernelCall<S2PKernel>(bytes, P.getOutputStreamSet("basis"));
    return P.compile();
}

typedef void (*StashSinkFunction)(const uint8_t * text, size_t length, StashBuffer &);
typedef void (*ReversalSinkFunction)(const uint8_t * stash, size_t positions, StashBuffer &);

static StashSinkFunction stashSinkPipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<const uint8_t *>("text"), Input<size_t>("length"), Input<StashBuffer &>("buffer"));
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<MemorySourceKernel>(P.getInputScalar("text"), P.getInputScalar("length"), bytes);
    StreamSet * const basis = P.CreateStreamSet(8);
    P.CreateKernelCall<S2PKernel>(bytes, basis);
    P.CreateKernelCall<StashSink>(P.getInputScalar("buffer"), basis);
    return P.compile();
}

static ReversalSinkFunction reversalSinkPipeline(CPUDriver & driver) {
    auto P = CreatePipeline(driver, Input<const uint8_t *>("stash"), Input<size_t>("positions"), Input<StashBuffer &>("buffer"));
    StreamSet * const reversed = P.CreateStreamSet(8);
    P.CreateKernelCall<ReversedStashSource>(P.getInputScalar("stash"), P.getInputScalar("positions"), reversed, StashOrder::Text);
    P.CreateKernelCall<StashSink>(P.getInputScalar("buffer"), reversed);
    return P.compile();
}

// Bit p of stream j of a stash of k streams.
static bool bitAt(const uint8_t * stash, size_t k, size_t j, size_t p) {
    const size_t bit = ((p / BW) * k + j) * BW + p % BW;
    return (stash[bit / 8] >> (bit % 8)) & 1;
}

static bool failed(const char * what, unsigned k, size_t N, size_t j, size_t p) {
    errs() << "test_reversed_stash: " << what << ", " << k << " streams, " << N << " positions: stream " << j
           << " differs at position " << p << "\n";
    return false;
}

static bool checkReversal(ReversalFunction f, unsigned k, StashOrder order, size_t N, std::mt19937_64 & rng) {
    const char * const what = (order == StashOrder::Text) ? "text order" : "reversed order";
    const size_t M = (N + BW - 1) / BW * BW;
    std::vector<uint8_t> memory(M / 8 * k + 1);
    for (uint8_t & byte : memory) byte = rng();
    const uint8_t * const stash = memory.data() + 1;    // (unaligned)
    StreamSetPtr result;
    f(result, stash, N);
    const size_t produced = (order == StashOrder::Text) ? M : N;
    if (result.length() != produced) {
        errs() << "test_reversed_stash: " << what << ", " << k << " streams, " << N << " positions: "
               << result.length() << " positions produced, not " << produced << "\n";
        return false;
    }
    for (size_t j = 0; j < k; ++j) {
        for (size_t p = 0; p < M; ++p) {    // (to the end of the last block)
            const bool padding = (order == StashOrder::Text) ? (p < M - N) : (p >= N);
            const bool expected = !padding && bitAt(stash, k, j, M - 1 - p);
            if (bitAt(result.data<8>(), k, j, p) != expected) return failed(what, k, N, j, p);
        }
    }
    return true;
}

static bool checkPasses(StashFunction stash, ReversalFunction reverse, ReversalFunction restore, size_t N, std::mt19937_64 & rng) {
    std::vector<uint8_t> text(N + 1);
    for (uint8_t & byte : text) byte = rng();
    StreamSetPtr basis, reversed, restored;
    stash(basis, text.data(), N);
    reverse(reversed, basis.data<8>(), basis.length());
    restore(restored, reversed.data<8>(), basis.length());
    if (basis.length() != N || restored.length() != N) {
        errs() << "test_reversed_stash: passes, " << N << " positions: a stash of " << basis.length()
               << " positions, " << restored.length() << " restored\n";
        return false;
    }
    for (size_t p = 0; p < N; ++p) {
        for (size_t j = 0; j < 8; ++j) {
            if (bitAt(restored.data<8>(), 8, j, p) != ((text[p] >> j) & 1)) return failed("passes", 8, N, j, p);
        }
    }
    return true;
}

static bool checkSinks(StashSinkFunction stash, ReversalSinkFunction reverse, ReversalFunction restore, size_t N,
                       size_t expected, std::mt19937_64 & rng) {
    std::vector<uint8_t> text(N + 1);
    for (uint8_t & byte : text) byte = rng();
    StashBuffer basis(0, expected), reversed(0, expected);
    stash(text.data(), N, basis);
    reverse(basis.data(), basis.positions(), reversed);
    StreamSetPtr restored;
    restore(restored, reversed.data(), basis.positions());
    const size_t M = (N + BW - 1) / BW * BW;
    if (basis.positions() != N || reversed.positions() != M || restored.length() != N) {
        errs() << "test_reversed_stash: sinks, " << N << " positions: stashes of " << basis.positions() << " and "
               << reversed.positions() << " positions, " << restored.length() << " restored\n";
        return false;
    }
    for (size_t p = 0; p < N; ++p) {
        for (size_t j = 0; j < 8; ++j) {
            const bool bit = (text[p] >> j) & 1;
            if (bitAt(basis.data(), 8, j, p) != bit) return failed("StashSink", 8, N, j, p);
            if (bitAt(restored.data<8>(), 8, j, p) != bit) return failed("sinks", 8, N, j, p);
        }
    }
    return true;
}

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    CPUDriver driver("test_reversed_stash");
    BW = driver.getMainBuilder()->getBitBlockWidth();
    std::mt19937_64 rng(20261224);
    const std::vector<size_t> lengths = Quick ? std::vector<size_t>{0, 1, BW, BW + 1, 40 * BW + 17}
        : std::vector<size_t>{0, 1, BW - 1, BW, BW + 1, 2 * BW - 1, 3 * BW, 40 * BW + 17, 300000, 1 << 20, (1 << 20) + 1};
    const std::vector<unsigned> streams = Quick ? std::vector<unsigned>{1, 8} : std::vector<unsigned>{1, 3, 8, 21};
    bool ok = true;
    for (const StashOrder order : {StashOrder::Text, StashOrder::Reversed}) {
        for (const unsigned k : streams) {
            const auto f = reversalPipeline(driver, k, order);
            for (const size_t N : lengths) ok = checkReversal(f, k, order, N, rng) && ok;
        }
    }
    const auto stash = stashPipeline(driver);
    const auto reverse = reversalPipeline(driver, 8, StashOrder::Text);
    const auto restore = reversalPipeline(driver, 8, StashOrder::Reversed);
    for (const size_t N : lengths) ok = checkPasses(stash, reverse, restore, N, rng) && ok;
    const auto stashSink = stashSinkPipeline(driver);
    const auto reversalSink = reversalSinkPipeline(driver);
    for (const size_t N : lengths) {
        if (N == 0) continue;   // (a client skips the passes for an empty text)
        ok = checkSinks(stashSink, reversalSink, restore, N, 0, rng) && ok;
        ok = checkSinks(stashSink, reversalSink, restore, N, N, rng) && ok;
    }
    if (ok) outs() << "test_reversed_stash: all tests passed (blocks of " << BW << " positions)\n";
    return ok ? 0 : 1;
}
