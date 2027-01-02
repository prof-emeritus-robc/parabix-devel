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
//      bytemerge: as merge, of the bytes (at most 8 streams)
//      fill:    as spread, with 1s elsewhere
//      inplace: as spread, with the bits of the mask file elsewhere, replaced in place
//      shiftback: each byte at a 1 moved to the preceding 1 (IndexedShiftBack), 0 elsewhere
//      insert:  the bytes with as many 0s before each (or after it, with -after) as its byte in
//               the mask file says, a number of -insert bits
//      all:     several of these in one pipeline, so that a run has settings for each of them.
//               Each writes the file named by -o with its suffix:
//                 .filter    the operation -filter (filter, sets, pairs or fields)
//                 .spread    spread, of the output of that
//                 .then      the operation -then (merge, bytemerge, items, shiftback, or spread with -fw)
//                 .bytes     bytemerge
//                 .elements  bytes, of the file -elements
//                 .insert    insert, with the numbers in the file -counts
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
#include <map>
#include <string>
#include <unistd.h>

namespace cl = llvm::cl;
using namespace kernel;

enum class Operation { Filter, Fields, Bytes, Sets, Pairs, Spread, Merge, ByteMerge, Fill, InPlace, Items, ShiftBack, Insert, All };

static codegen::OptionCategory testOptions("filter_spread_merge Options", "filter_spread_merge options.");
static cl::opt<std::string> operationName(cl::Positional, cl::desc("<filter, fields, bytes, sets, pairs, spread, merge, bytemerge, fill, inplace, items, shiftback, insert or all>"), cl::Required, cl::cat(testOptions));
static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(testOptions));
static cl::opt<std::string> maskFile(cl::Positional, cl::desc("<mask file>"), cl::Required, cl::cat(testOptions));
static cl::opt<unsigned> streamCount("n", cl::desc("Number of streams (1 to 21)"), cl::init(8), cl::cat(testOptions));
static cl::opt<unsigned> fieldWidth("fw", cl::desc("Field width of spread"), cl::init(64), cl::cat(testOptions));

static cl::opt<unsigned> elementWidth("width", cl::desc("Element width of bytes: 8, 16, 32 or 64"), cl::init(8), cl::cat(testOptions));

static cl::opt<unsigned> insertBits("insert", cl::desc("Bits of the numbers of 0s to insert (1 to 8)"), cl::init(4), cl::cat(testOptions));
static cl::opt<bool> insertAfter("after", cl::desc("Insert after each item"), cl::init(false), cl::cat(testOptions));

static cl::opt<std::string> filterName("filter", cl::desc("Of all: the operation filter, sets, pairs or fields"), cl::init("filter"), cl::cat(testOptions));
static cl::opt<std::string> thenName("then", cl::desc("Of all: the operation merge, items, shiftback or spread"), cl::init("merge"), cl::cat(testOptions));
static cl::opt<std::string> elementsFile("elements", cl::desc("Of all: the file of elements"), cl::cat(testOptions));
static cl::opt<std::string> countsFile("counts", cl::desc("Of all: the file of the numbers of 0s to insert"), cl::cat(testOptions));
static cl::opt<std::string> outputPrefix("o", cl::desc("Of all: the output files, without their suffixes"), cl::cat(testOptions));

static Operation operationOf(const std::string & name) {
    static const std::map<std::string, Operation> operations = {
        {"filter", Operation::Filter}, {"fields", Operation::Fields}, {"bytes", Operation::Bytes},
        {"sets", Operation::Sets}, {"pairs", Operation::Pairs}, {"spread", Operation::Spread},
        {"merge", Operation::Merge}, {"bytemerge", Operation::ByteMerge}, {"fill", Operation::Fill}, {"inplace", Operation::InPlace}, {"items", Operation::Items}, {"shiftback", Operation::ShiftBack},
        {"insert", Operation::Insert}, {"all", Operation::All}};
    const auto found = operations.find(name);
    if (found == operations.end()) {
        llvm::errs() << "filter_spread_merge: unknown operation " << name << "\n";
        exit(1);
    }
    return found->second;
}

//  The input: n streams, and the mask.
struct Streams {
    unsigned n;
    StreamSet * dataBytes;
    StreamSet * maskBasis;
    StreamSet * mask;
    StreamSet * data;
};

static StreamSet * readElements(PipelineBuilder & P, const char * const fd, const unsigned width) {
    StreamSet * const elements = P.CreateStreamSet(1, width);
    P.CreateKernelCall<ReadSourceKernel>(P.getInputScalar(fd), elements);
    return elements;
}

static StreamSet * basisOf(PipelineBuilder & P, StreamSet * const bytes) {
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(bytes, basis);
    return basis;
}

static StreamSet * maskOf(PipelineBuilder & P, StreamSet * const maskBasis) {
    StreamSet * const mask = P.CreateStreamSet(1);
    P.CreateKernelCall<StreamSelect>(mask, Select(maskBasis, {0}));
    return mask;
}

static Streams readStreams(PipelineBuilder & P, const unsigned n) {
    StreamSet * const dataBytes = readElements(P, "fd", 8);
    StreamSet * const dataBasis = basisOf(P, dataBytes);
    StreamSet * const maskBasis = basisOf(P, readElements(P, "maskfd", 8));
    StreamSet * const mask = maskOf(P, maskBasis);
    StreamSet * const data = P.CreateStreamSet(n);
    SelectOperationList parts{Select(dataBasis, streamutils::Range(0, std::min(n, 8U)))};
    if (n > 8) parts.push_back(Select(maskBasis, streamutils::Range(0, std::min(n, 16U) - 8)));
    if (n > 16) parts.push_back(Select(dataBasis, streamutils::Range(0, n - 16)));
    P.CreateKernelCall<StreamSelect>(data, parts);
    return Streams{n, dataBytes, maskBasis, mask, data};
}

//  The data at the 1s of the mask, by the operation sets, fields or pairs, or by FilterByMask.
static StreamSet * filtered(PipelineBuilder & P, const Streams & in, const Operation operation) {
    const unsigned n = in.n;
    StreamSet * const mask = in.mask;
    StreamSet * const data = in.data;
    StreamSet * const result = P.CreateStreamSet(n);
    if (operation == Operation::Sets && n > 1) {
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
        FilterFieldCompressedByMask(P, mask, compressed, result);
    } else if (operation == Operation::Pairs) {
        // the first stream from the bit stream, the others of the first 8 from the bytes
        // (the output filteredData is not read unless there are more)
        StreamSet * const bit = P.CreateStreamSet(1);
        P.CreateKernelCall<StreamSelect>(bit, Select(data, {0}));
        StreamSet * const filteredBit = P.CreateStreamSet(1);
        StreamSet * const filteredBytes = P.CreateStreamSet(1, 8);
        StreamSet * const filteredData = P.CreateStreamSet(n);
        FilterByMask(P, mask, {bit, in.dataBytes, data}, {filteredBit, filteredBytes, filteredData});
        StreamSet * const filteredBasis = P.CreateStreamSet(8);
        P.CreateKernelCall<S2PKernel>(filteredBytes, filteredBasis);
        SelectOperationList parts{Select(filteredBit, {0})};
        if (n > 1) parts.push_back(Select(filteredBasis, streamutils::Range(1, std::min(n, 8U))));
        if (n > 8) parts.push_back(Select(filteredData, streamutils::Range(8, n)));
        P.CreateKernelCall<StreamSelect>(result, parts);
    } else {
        FilterByMask(P, mask, data, result);
    }
    return result;
}

//  The data at the 0s of the mask.
static StreamSet * unmarked(PipelineBuilder & P, const Streams & in) {
    StreamSet * const inverse = P.CreateStreamSet(1);
    Invert(P, in.mask, inverse);
    StreamSet * const others = P.CreateStreamSet(in.n);
    FilterByMask(P, inverse, in.data, others);
    return others;
}

//  Streams to be replaced in place: the bits of the mask bytes.
static StreamSet * baseStreams(PipelineBuilder & P, const Streams & in) {
    const unsigned n = in.n;
    StreamSet * const base = P.CreateStreamSet(n);
    // (with one stream, the base is a duplicate of the mask, which other kernels read)
    SelectOperationList parts{Select(in.maskBasis, streamutils::Range(0, std::min(n, 8U)))};
    if (n > 8) parts.push_back(Select(in.maskBasis, streamutils::Range(0, std::min(n, 16U) - 8)));
    if (n > 16) parts.push_back(Select(in.maskBasis, streamutils::Range(0, n - 16)));
    P.CreateKernelCall<StreamSelect>(base, parts);
    return base;
}

static StreamSet * mergedItems(PipelineBuilder & P, const Streams & in, StreamSet * result) {
    const unsigned n = in.n;
    StreamSet * const mask = in.mask;
    // Every kind of item in one MergeByMask, combined by XOR: the filtered data d with a
    // constant (0xA5), in place in the bits of the mask bytes, and merged with the others;
    // and its streams in reverse order.
    StreamSet * const others = unmarked(P, in);
    std::vector<uint32_t> back;
    for (unsigned i = 0; i < n; i++) back.push_back(n - 1 - i);
    StreamSet * const base = baseStreams(P, in);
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
    return result;
}

//  The bytes of the first 8 streams.
static StreamSet * bytesOf(PipelineBuilder & P, StreamSet * const streams) {
    const unsigned n = std::min<unsigned>(streams->getNumElements(), 8);
    StreamSet * const low8 = P.CreateStreamSet(n);
    P.CreateKernelCall<StreamSelect>(low8, SelectOperationList{Select(streams, streamutils::Range(0, n))});
    StreamSet * const outputBytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(low8, outputBytes);
    return outputBytes;
}

//  The operations spread, merge and items on the filtered data, and shiftback on the data.
static StreamSet * restored(PipelineBuilder & P, const Streams & in, StreamSet * const filteredData, const Operation operation, const unsigned fw) {
    if (operation == Operation::Items) return mergedItems(P, in, filteredData);
    StreamSet * const result = P.CreateStreamSet(in.n);
    if (operation == Operation::Spread) {
        SpreadByMask(P, in.mask, filteredData, result, 0, false, StreamExpandOptimization::None, fw);
    } else if (operation == Operation::Merge) {
        MergeByMask(P, in.mask, filteredData, unmarked(P, in), result);
    } else if (operation == Operation::ByteMerge) {
        StreamSet * const merged = P.CreateStreamSet(1, 8);
        MergeByMask(P, in.mask, bytesOf(P, filteredData), bytesOf(P, unmarked(P, in)), merged);
        return basisOf(P, merged);
    } else if (operation == Operation::Fill) {
        MergeByMask(P, in.mask, {MaskedItem{filteredData, result, Unmarked::Fill(0x1FFFFF)}});
    } else if (operation == Operation::InPlace) {
        MergeByMask(P, in.mask, {MaskedItem{filteredData, result, Unmarked::InPlace(baseStreams(P, in))}});
    } else if (operation == Operation::ShiftBack) {
        P.CreateKernelCall<IndexedShiftBack>(in.mask, in.data, result);
    } else {
        llvm::errs() << "filter_spread_merge: not an operation for -then\n";
        exit(1);
    }
    return result;
}

static StreamSet * filteredElements(PipelineBuilder & P, StreamSet * const mask, const char * const fd) {
    StreamSet * const result = P.CreateStreamSet(1, elementWidth);
    FilterByMask(P, mask, readElements(P, fd, elementWidth), result);
    return result;
}

//  The data with 0s inserted, as many as the bytes of a file say.
static StreamSet * inserted(PipelineBuilder & P, StreamSet * const data, const char * const fd) {
    StreamSet * const counts = P.CreateStreamSet(insertBits);
    P.CreateKernelCall<StreamSelect>(counts, Select(basisOf(P, readElements(P, fd, 8)), streamutils::Range(0, insertBits)));
    StreamSet * const mask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, counts, mask, insertAfter ? InsertPosition::After : InsertPosition::Before);
    StreamSet * const result = P.CreateStreamSet(data->getNumElements());
    SpreadByMask(P, mask, data, result);
    return result;
}

static int openInput(const std::string & name) {
    const int fd = open(name.c_str(), O_RDONLY);
    if (fd < 0) {
        llvm::errs() << "filter_spread_merge: cannot open " << name << "\n";
        exit(1);
    }
    return fd;
}

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&testOptions, codegen::codegen_flags()});
    const Operation operation = operationOf(operationName);
    if (streamCount < 1 || streamCount > 21) {
        llvm::errs() << "filter_spread_merge: -n must be 1 to 21\n";
        return 1;
    }
    if (elementWidth != 8 && elementWidth != 16 && elementWidth != 32 && elementWidth != 64) {
        llvm::errs() << "filter_spread_merge: -width must be 8, 16, 32 or 64\n";
        return 1;
    }
    if (insertBits < 1 || insertBits > 8) {
        llvm::errs() << "filter_spread_merge: -insert must be 1 to 8\n";
        return 1;
    }
    CPUDriver driver("filter_spread_merge");
    const int fd = openInput(inputFile);
    const int maskfd = openInput(maskFile);
    if (operation == Operation::All) {
        const int elementsfd = openInput(elementsFile);
        const int countsfd = openInput(countsFile);
        auto P = CreatePipeline(driver, Input<uint32_t>("fd"), Input<uint32_t>("maskfd"), Input<uint32_t>("elementsfd"), Input<uint32_t>("countsfd"),
                                Input<const char *>("filter"), Input<const char *>("spread"),
                                Input<const char *>("then"), Input<const char *>("bytes"), Input<const char *>("elements"), Input<const char *>("insert"));
        const Streams in = readStreams(P, streamCount);
        StreamSet * const data = filtered(P, in, operationOf(filterName));
        P.CreateKernelCall<FileSink>(P.getInputScalar("filter"), bytesOf(P, data));
        P.CreateKernelCall<FileSink>(P.getInputScalar("spread"), bytesOf(P, restored(P, in, data, Operation::Spread, 64)));
        P.CreateKernelCall<FileSink>(P.getInputScalar("then"), bytesOf(P, restored(P, in, data, operationOf(thenName), fieldWidth)));
        P.CreateKernelCall<FileSink>(P.getInputScalar("bytes"), bytesOf(P, restored(P, in, data, Operation::ByteMerge, 64)));
        P.CreateKernelCall<FileSink>(P.getInputScalar("elements"), filteredElements(P, in.mask, "elementsfd"));
        P.CreateKernelCall<FileSink>(P.getInputScalar("insert"), bytesOf(P, inserted(P, in.data, "countsfd")));
        const std::string o = outputPrefix;
        P.compile()(fd, maskfd, elementsfd, countsfd, (o + ".filter").c_str(), (o + ".spread").c_str(), (o + ".then").c_str(),
                    (o + ".bytes").c_str(), (o + ".elements").c_str(), (o + ".insert").c_str());
        close(elementsfd);
        close(countsfd);
    } else {
        auto P = CreatePipeline(driver, Input<uint32_t>("fd"), Input<uint32_t>("maskfd"));
        StreamSet * output = nullptr;
        if (operation == Operation::Bytes) {
            output = filteredElements(P, maskOf(P, basisOf(P, readElements(P, "maskfd", 8))), "fd");
        } else if (operation == Operation::Insert) {
            output = bytesOf(P, inserted(P, basisOf(P, readElements(P, "fd", 8)), "maskfd"));
        } else {
            const Streams in = readStreams(P, streamCount);
            StreamSet * const data = (operation == Operation::ShiftBack) ? nullptr : filtered(P, in, operation);
            const bool isFilter = (operation == Operation::Filter) || (operation == Operation::Sets)
                                || (operation == Operation::Pairs) || (operation == Operation::Fields);
            output = bytesOf(P, isFilter ? data : restored(P, in, data, operation, fieldWidth));
        }
        P.CreateKernelCall<StdOutKernel>(output);
        P.compile()(fd, maskfd);
    }
    close(fd);
    close(maskfd);
    return 0;
}
