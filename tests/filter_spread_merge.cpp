/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  filter_spread_merge: FilterByMask, SpreadByMask, MergeByMask and
//  IndexedShiftBack of the basis
//  bit streams of a file, for comparison with a reference
//  (filter_spread_merge_test.py) and for timing (-EnableCycleCounter, -n).
//  The mask is the low bit of each byte of a second file of the same length.
//      filter:  the bytes at the mask's 1s
//      sets:    as filter, by one FilterSelectionsByMask with two outputs, one of them of the
//               other streams in reverse order
//      pairs:   as filter, by one FilterByMask of a bit stream, the bit streams and the bytes
//      fields:  as filter, of streams already compressed within the 64-bit fields of the mask
//      bytes:   as filter, of the bytes, or of elements of -width bits, one for each mask byte
//      spread:  the filtered bytes returned to their places, 0 elsewhere
//      merge:   the bytes at the 1s and at the 0s, filtered and merged again
//      shiftback: each byte at a 1 moved to the preceding 1 (IndexedShiftBack), 0 elsewhere
//
//      insert:  the bytes with as many 0s before each (or after it, with -after) as its byte in
//               the mask file says, a number of -n bits
//
//  With -n more than 8, further streams (of the mask file) are processed also,
//  but only the first 8 are written.

#include <kernel/basis/p2s_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/stream_select.h>
#include <kernel/streamutils/stream_shift.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/raw_ostream.h>
#include <fcntl.h>
#include <unistd.h>

namespace cl = llvm::cl;
using namespace kernel;

enum class Operation { Filter, Fields, Bytes, Sets, Pairs, Spread, Merge, Items, ShiftBack, Insert };

static codegen::OptionCategory testOptions("filter_spread_merge Options", "filter_spread_merge options.");
static cl::opt<std::string> operationName(cl::Positional, cl::desc("<filter, fields, bytes, sets, pairs, spread, merge, items, shiftback or insert>"), cl::Required, cl::cat(testOptions));
static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(testOptions));
static cl::opt<std::string> maskFile(cl::Positional, cl::desc("<mask file>"), cl::Required, cl::cat(testOptions));
static cl::opt<unsigned> streamCount("n", cl::desc("Number of streams (1 to 21)"), cl::init(8), cl::cat(testOptions));
static cl::opt<unsigned> fieldWidth("fw", cl::desc("Field width of spread"), cl::init(64), cl::cat(testOptions));

static cl::opt<bool> insertAfter("after", cl::desc("Insert after each item"), cl::init(false), cl::cat(testOptions));
static cl::opt<unsigned> elementWidth("width", cl::desc("Element width of bytes: 8, 16, 32 or 64"), cl::init(8), cl::cat(testOptions));

typedef void (*TestFunctionType)(uint32_t fd, uint32_t maskfd);

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    Operation operation = Operation::Filter;
    if (operationName == "spread") {
        operation = Operation::Spread;
    } else if (operationName == "bytes") {
        operation = Operation::Bytes;
    } else if (operationName == "sets") {
        operation = Operation::Sets;
    } else if (operationName == "fields") {
        operation = Operation::Fields;
    } else if (operationName == "pairs") {
        operation = Operation::Pairs;
    } else if (operationName == "items") {
        operation = Operation::Items;
    } else if (operationName == "merge") {
        operation = Operation::Merge;
    } else if (operationName == "insert") {
        operation = Operation::Insert;
    } else if (operationName == "shiftback") {
        operation = Operation::ShiftBack;
    } else if (operationName != "filter") {
        llvm::errs() << "filter_spread_merge: unknown operation " << operationName << "\n";
        return 1;
    }
    if (streamCount < 1 || streamCount > 21) {
        llvm::errs() << "filter_spread_merge: -n must be 1 to 21\n";
        return 1;
    }
    if (elementWidth != 8 && elementWidth != 16 && elementWidth != 32 && elementWidth != 64) {
        llvm::errs() << "filter_spread_merge: -width must be 8, 16, 32 or 64\n";
        return 1;
    }
    CPUDriver driver("filter_spread_merge");
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"), Input<uint32_t>("maskfd"));
    StreamSet * dataBytes = nullptr;
    auto basisOf = [&](const char * fd) {
        StreamSet * const bytes = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<ReadSourceKernel>(P.getInputScalar(fd), bytes);
        StreamSet * const basis = P.CreateStreamSet(8, 1);
        P.CreateKernelCall<S2PKernel>(bytes, basis);
        if (dataBytes == nullptr) dataBytes = bytes;
        return basis;
    };
    StreamSet * dataBasis = nullptr;
    if (operation == Operation::Bytes) {
        dataBytes = P.CreateStreamSet(1, elementWidth);
        P.CreateKernelCall<ReadSourceKernel>(P.getInputScalar("fd"), dataBytes);
    } else {
        dataBasis = basisOf("fd");
    }
    StreamSet * const maskBasis = basisOf("maskfd");
    StreamSet * const mask = P.CreateStreamSet(1);
    if (operation == Operation::Insert) {
        StreamSet * const counts = P.CreateStreamSet(std::min<unsigned>(streamCount, 8));
        P.CreateKernelCall<StreamSelect>(counts, Select(maskBasis, streamutils::Range(0, counts->getNumElements())));
        InsertionSpreadMask(P, counts, mask, insertAfter ? InsertPosition::After : InsertPosition::Before);
    } else {
        P.CreateKernelCall<StreamSelect>(mask, Select(maskBasis, {0}));
    }
    const int fd = open(inputFile.c_str(), O_RDONLY);
    const int maskfd = open(maskFile.c_str(), O_RDONLY);
    if (fd < 0 || maskfd < 0) {
        llvm::errs() << "filter_spread_merge: cannot open the input files\n";
        return 1;
    }
    if (operation == Operation::Bytes) {
        StreamSet * const filteredBytes = P.CreateStreamSet(1, elementWidth);
        FilterByMask(P, mask, dataBytes, filteredBytes);
        P.CreateKernelCall<StdOutKernel>(filteredBytes);
        reinterpret_cast<TestFunctionType>(P.compile())(fd, maskfd);
        close(fd);
        close(maskfd);
        return 0;
    }
    if (operation == Operation::Insert) {
        StreamSet * const spread = P.CreateStreamSet(8);
        SpreadByMask(P, mask, dataBasis, spread);
        StreamSet * const outputBytes = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<P2SKernel>(spread, outputBytes);
        P.CreateKernelCall<StdOutKernel>(outputBytes);
        reinterpret_cast<TestFunctionType>(P.compile())(fd, maskfd);
        close(fd);
        close(maskfd);
        return 0;
    }
    const unsigned n = streamCount;
    StreamSet * const data = P.CreateStreamSet(n);
    SelectOperationList parts{Select(dataBasis, streamutils::Range(0, std::min(n, 8U)))};
    if (n > 8) parts.push_back(Select(maskBasis, streamutils::Range(0, std::min(n, 16U) - 8)));
    if (n > 16) parts.push_back(Select(dataBasis, streamutils::Range(0, n - 16)));
    P.CreateKernelCall<StreamSelect>(data, parts);

    StreamSet * result = P.CreateStreamSet(n);
    if (operation == Operation::ShiftBack) {
        P.CreateKernelCall<IndexedShiftBack>(mask, data, result);
    } else if (operation == Operation::Sets && n > 1) {
        std::vector<uint32_t> others;
        for (unsigned i = n - 1; i > 0; i--) others.push_back(i);
        StreamSet * const first = P.CreateStreamSet(1);
        StreamSet * const reversed = P.CreateStreamSet(n - 1);
        FilterSelectionsByMask(P, mask, {Select(data, {0}), Select(data, others)}, {first, reversed});
        std::vector<uint32_t> back;
        for (unsigned i = 1; i < n; i++) back.push_back(n - 1 - i);
        P.CreateKernelCall<StreamSelect>(result, SelectOperationList{Select(first, {0}), Select(reversed, back)});
    } else if (operation == Operation::Fields) {
        StreamSet * const compressed = P.CreateStreamSet(n);
        P.CreateKernelCall<FieldCompressKernel>(Select(mask, {0}), SelectOperationList{Select(data, streamutils::Range(0, n))}, compressed, 64);
        StreamSet * const filteredData = P.CreateStreamSet(n);
        FilterFieldCompressedByMask(P, mask, compressed, filteredData);
        result = filteredData;
    } else if (operation == Operation::Pairs) {
        // the first stream from the bit stream, the others of the first 8 from the bytes
        // (the output filteredData is not read unless there are more)
        StreamSet * const bit = P.CreateStreamSet(1);
        P.CreateKernelCall<StreamSelect>(bit, Select(data, {0}));
        StreamSet * const filteredBit = P.CreateStreamSet(1);
        StreamSet * const filteredBytes = P.CreateStreamSet(1, 8);
        StreamSet * const filteredData = P.CreateStreamSet(n);
        FilterByMask(P, mask, {bit, dataBytes, data}, {filteredBit, filteredBytes, filteredData});
        StreamSet * const filteredBasis = P.CreateStreamSet(8);
        P.CreateKernelCall<S2PKernel>(filteredBytes, filteredBasis);
        SelectOperationList parts{Select(filteredBit, {0})};
        if (n > 1) parts.push_back(Select(filteredBasis, streamutils::Range(1, std::min(n, 8U))));
        if (n > 8) parts.push_back(Select(filteredData, streamutils::Range(8, n)));
        P.CreateKernelCall<StreamSelect>(result, parts);
    } else {
        FilterByMask(P, mask, data, result);
    }
    if (operation == Operation::Items) {
        // Every kind of item in one MergeByMask, combined by XOR: the filtered data d with a
        // constant (0xA5), in place in the bits of the mask bytes (rotated), and merged with the others;
        // and its streams in reverse order.
        StreamSet * const inverse = P.CreateStreamSet(1);
        Invert(P, mask, inverse);
        StreamSet * const others = P.CreateStreamSet(n);
        FilterByMask(P, inverse, data, others);
        std::vector<uint32_t> back;
        for (unsigned i = 0; i < n; i++) back.push_back(n - 1 - i);
        StreamSet * const base = P.CreateStreamSet(n);
        // (rotated by one bit: with one stream, the base would otherwise be the mask)
        std::vector<uint32_t> rotated;
        for (unsigned i = 0; i < std::min(n, 8U); i++) rotated.push_back((i + 1) % 8);
        SelectOperationList baseParts{Select(maskBasis, rotated)};
        if (n > 8) baseParts.push_back(Select(maskBasis, streamutils::Range(0, std::min(n, 16U) - 8)));
        if (n > 16) baseParts.push_back(Select(maskBasis, streamutils::Range(0, n - 16)));
        P.CreateKernelCall<StreamSelect>(base, baseParts);
        std::vector<StreamSet *> merged;
        for (unsigned i = 0; i < 4; i++) merged.push_back(P.CreateStreamSet(n));
        MergeByMask(P, mask, {MaskedItem{result, merged[0], Unmarked::Fill(0xA5)},
                              MaskedItem{result, merged[1], Unmarked::InPlace(base)},
                              MaskedItem{result, merged[2], Unmarked::Compacted(others)},
                              MaskedItem{Select(result, back), merged[3]}});
        result = merged[0];
        for (unsigned i = 1; i < 4; i++) {
            StreamSet * const combined = P.CreateStreamSet(n);
            XorCombine(P, result, merged[i], combined);
            result = combined;
        }
    } else if (operation == Operation::Spread) {
        StreamSet * const spread = P.CreateStreamSet(n);
        SpreadByMask(P, mask, result, spread, 0, false, StreamExpandOptimization::None, fieldWidth);
        result = spread;
    } else if (operation == Operation::Merge) {
        StreamSet * const inverse = P.CreateStreamSet(1);
        Invert(P, mask, inverse);
        StreamSet * const others = P.CreateStreamSet(n);
        FilterByMask(P, inverse, data, others);
        StreamSet * const merged = P.CreateStreamSet(n);
        MergeByMask(P, mask, result, others, merged);
        result = merged;
    }
    StreamSet * const low8 = P.CreateStreamSet(std::min(n, 8U));
    P.CreateKernelCall<StreamSelect>(low8, SelectOperationList{Select(result, streamutils::Range(0, std::min(n, 8U)))});
    StreamSet * const outputBytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(low8, outputBytes);
    P.CreateKernelCall<StdOutKernel>(outputBytes);
    auto run = reinterpret_cast<TestFunctionType>(P.compile());
    run(fd, maskfd);
    close(fd);
    close(maskfd);
    return 0;
}
