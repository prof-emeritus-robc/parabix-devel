/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Minimal cases of kernel and pipeline bugs, each named for the commit of its
//  fix (QA/minimal/README.md).

#include <testing/testing.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/core/streamsetptr.h>
#include <kernel/io/source_kernel.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/stream_shift.h>
#include <pablo/pablo.h>
#include <pablo/parse/error.h>
#include <pablo/parse/pablo_source_kernel.h>
#include <pablo/parse/rd_parser.h>
#include <pablo/parse/simple_lexer.h>
#include <pablo/parse/source_file.h>
#include <pablo/parse/token.h>
#include <cerrno>
#include <cstdlib>
#include <fstream>
#include <iostream>
#include <string>
#include <sys/mman.h>
#include <toolchain/toolchain.h>
#include <unistd.h>
#include <vector>

using namespace kernel;
using namespace testing;
using namespace pablo;

//  b1ad3a783: 32 insertions fill the first 64-bit output pack exactly; the
//  overflow into the next pack was undefined instead of empty.
auto full_pack_i = BinaryStream("1{32}01");
auto full_pack_e = BinaryStream("(10){32}110");

TEST_CASE(fix_b1ad3a783_full_pack, full_pack_i, full_pack_e) {
    auto Result = P.CreateStreamSet(1);
    UnitInsertionSpreadMask(T, Input<0>(T), Result, InsertPosition::After);
    AssertEQ(P, Result, Input<1>(T));
}

//  143592928: X is thread-local, not first in its partition's memory, and
//  modified in place; its offset did not dominate its uses (run with
//  -VerifyIR).
auto bits_i = BinaryStream("1");

TEST_CASE(fix_143592928_inout_thread_local, bits_i) {
    StreamSet * const D = Input<0>(T);
    StreamSet * const W = P.CreateStreamSet(1);
    AndCombine(P, D, D, W);
    StreamSet * const X = P.CreateStreamSet(1);
    AndCombine(P, W, D, X);
    StreamSet * const Y = P.CreateStreamSet(1);
    OrCombine(P, X, W, Y, CombiningKind::InOut);
    StreamSet * const Z = P.CreateStreamSet(1);
    AndCombine(P, Y, Y, Z);
    StreamSet * const F = P.CreateStreamSet(1);
    FilterByMask(P, D, Z, F);
    AssertEQ(P, F, D);
}

//  cc4d14e12: a family call whose output is unread: "Scalar map ... does not
//  contain <n>".
TEST_CASE(fix_cc4d14e12_unread_family_call, bits_i) {
    P.CreateKernelFamilyCall<ShiftForward>(Input<0>(T), P.CreateStreamSet(1), 1);
    AssertEQ(P, Input<0>(T), Input<0>(T));
}

//  a2700650c: a marker at the first index position, some blocks into the
//  stream, has none to move to; it was written at position 0.
auto late_index = BinaryStream(".{600}1");

TEST_CASE(fix_a2700650c_no_prior_index, late_index) {
    auto Result = P.CreateStreamSet(1);
    P.CreateKernelCall<IndexedShiftBack>(Input<0>(T), Input<0>(T), Result);
    auto None = P.CreateStreamSet(1);
    P.CreateKernelCall<ShiftForward>(Input<0>(T), None, 1);
    AssertEQ(P, Result, None);
}

//  5a5a7b9ce: past the final index position, the output was what its buffer
//  held before.
auto early_index = BinaryStream("1{35000}.{5000}");
auto early_moved = BinaryStream("1{34999}.{5001}");

TEST_CASE(fix_5a5a7b9ce_after_final_index, early_index, early_moved) {
    auto Result = P.CreateStreamSet(1);
    P.CreateKernelCall<IndexedShiftBack>(Input<0>(T), Input<0>(T), Result);
    AssertEQ(P, Result, Input<1>(T));
}

//  2d0be577: the last page mapped of a file that ends within a code unit was
//  not released.
class LocateUnits final : public SegmentOrientedKernel {
public:
    LocateUnits(LLVMTypeSystemInterface & ts, StreamSet * const units, Scalar * const address)
    : SegmentOrientedKernel(ts, "MinimalLocateUnits", {Binding{"units", units}}, {}, {}, {Binding{"address", address}}, {}) { }
protected:
    void generateDoSegmentMethod(KernelBuilder & b) override {
        // (Of the first segment: the last may be given a copy of its input.)
        llvm::Value * const first = b.getScalarField("address");
        llvm::Value * const base = b.CreatePtrToInt(b.getBaseAddress("units"), b.getInt64Ty());
        b.setScalarField("address", b.CreateSelect(b.CreateIsNull(first), base, first));
    }
};

int32_t invoke_fix_2d0be577_mapping_released() {
    char path[] = "/tmp/parabix_minimal_XXXXXX";
    const int fd = mkstemp(path);
    if (fd == -1) {
        std::cerr << "cannot create " << path << "\n";
        return 1;
    }
    unlink(path);
    const size_t page = sysconf(_SC_PAGESIZE);
    const std::string text(page + 1, 'a');
    if (write(fd, text.data(), text.size()) != static_cast<ssize_t>(text.size())) {
        std::cerr << "cannot write " << path << "\n";
        return 1;
    }
    CPUDriver driver("minimal_kernels");
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"), Output<uint64_t>("address"));
    StreamSet * const units = P.CreateStreamSet(1, 32);
    P.CreateKernelCall<MMapSourceKernel>(P.getInputScalar("fd"), units);
    P.CreateKernelCall<LocateUnits>(units, P.getOutputScalar("address"));
    const uint64_t address = P.compile()(fd);
    // The two pages of the file are followed by one of zeros.  msync fails where nothing is mapped.
    const bool released = msync(reinterpret_cast<void *>(address + 2 * page), page, MS_ASYNC) == -1 && errno == ENOMEM;
    close(fd);
    return (address != 0 && released) ? 0 : 1;
}

//  33551422: 0 - n was n.  (n = 16, the ones of the block: -16 is 0 in its low
//  four bits and 1 in the others.)
class ZeroMinusCount final : public PabloKernel {
public:
    ZeroMinusCount(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output)
    : PabloKernel(ts, "MinimalZeroMinusCount", {Binding{"input", input}}, {Binding{"output", output}}) { }
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const bits = getInputStreamSet("input")[0];
        PabloAST * const minus = pb.createSubtract(pb.getInteger(0), pb.createCount(bits));
        pb.createAssign(pb.createExtract(getOutputStreamVar("output"), pb.getInteger(0)),
                        pb.createAnd(bits, pb.createRepeat(1, minus)));
    }
};

auto sixteen_i = BinaryStream("1{16}");
auto minus_sixteen_e = BinaryStream(".{4}1{12}");

TEST_CASE(fix_33551422_zero_minus, sixteen_i, minus_sixteen_e) {
    auto Result = P.CreateStreamSet(1);
    P.CreateKernelCall<ZeroMinusCount>(Input<0>(T), Result);
    AssertEQ(P, Result, Input<1>(T));
}

//  4000eaf6: S has two consumers in its partition.  The last has no LookBehind,
//  and released the items that the first reads again at the start of a segment.
class AdvanceBits final : public PabloKernel {
public:
    AdvanceBits(LLVMTypeSystemInterface & ts, StreamSet * const input, StreamSet * const output, const bool local)
    : PabloKernel(ts, local ? "MinimalLocalAdvance" : "MinimalAdvance", {Binding{"input", input}}, {Binding{"output", output}}) {
        if (local) addAttribute(LocalCarries(64));
    }
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const moved = pb.createAdvance(getInputStreamSet("input")[0], 64);
        pb.createAssign(pb.createExtract(getOutputStreamVar("output"), pb.getInteger(0)), pb.createInFile(moved));
    }
};

auto long_i = BinaryStream("(1{3}.{4}1.1){40000}");

TEST_CASE(fix_4000eaf6_look_behind, long_i) {
    StreamSet * const S = P.CreateStreamSet(1);
    AndCombine(P, Input<0>(T), Input<0>(T), S);
    StreamSet * const Moved = P.CreateStreamSet(1);
    P.CreateKernelCall<AdvanceBits>(S, Moved, true);
    StreamSet * const Result = P.CreateStreamSet(1);
    XorCombine(P, S, Moved, Result);
    StreamSet * const Expected = P.CreateStreamSet(1);
    P.CreateKernelCall<AdvanceBits>(Input<0>(T), Expected, false);
    StreamSet * const ExpectedXor = P.CreateStreamSet(1);
    XorCombine(P, Input<0>(T), Expected, ExpectedXor);
    AssertEQ(P, Result, ExpectedXor);
}

//  call_constant: a constant that no kernel uses, given to a call of a pipeline,
//  was not in the relationship graph: another value was passed, or the pipeline
//  compiler crashed.
static std::vector<uint64_t> called;
extern "C" void minimal_record_call(const uint64_t a, const uint64_t b, const uint64_t c) {
    called.insert(called.end(), {a, b, c});
}

int32_t invoke_fix_call_constant() {
    CPUDriver driver("minimal_kernels");
    auto P = CreatePipeline(driver, Input<uint64_t>("x"));
    Scalar * const x = P.getInputScalar("x");
    Scalar * const seven = P.CreateConstant(P.getSize(7));
    Scalar * const nine = P.CreateConstant(P.getSize(9));
    P.CreateCall("minimal_record_call", minimal_record_call, {seven, x, nine});
    P.CreateCall("minimal_record_call", minimal_record_call, {x, seven, x});
    called.clear();
    P.compile()(5);
    return (called == std::vector<uint64_t>{7, 5, 9, 5, 7, 5}) ? 0 : 1;
}

//  parser_threads: the kernels of one Pablo parser are parsed by several compile
//  threads, which shared its lexer and table of sources without a lock.  (A
//  source that takes some milliseconds to lex, so that the threads meet.)
int32_t invoke_fix_parser_threads() {
    const size_t kernels = 8;
    char path[] = "/tmp/parabix_minimal_XXXXXX";
    const int fd = mkstemp(path);
    if (fd == -1) {
        std::cerr << "cannot create " << path << "\n";
        return 1;
    }
    close(fd);
    {
        std::ofstream source(path);
        for (size_t k = 0; k < kernels; k++) {
            source << "kernel MinimalParsed" << k << " :: [<i1>[1] source] -> [<i1>[1] result] {\n";
            for (size_t i = 0; i < 500; i++) source << "    t" << i << " = source[0] & ~<0>\n";
            source << "    result[0] = ~source[0]\n}\n";
        }
    }
    const auto threads = codegen::CompileThreads;
    const auto cache = codegen::EnableObjectCache;
    codegen::CompileThreads = kernels;
    codegen::EnableObjectCache = false;     // (a cached kernel is not parsed)
    int32_t result = 0;
    {
        CPUDriver driver("minimal_kernels");
        auto errors = std::make_shared<parse::ErrorManager>();
        auto parser = parse::RecursiveParser::Create(parse::SimpleLexer::Create(errors), errors);
        auto source = parse::SourceFile::Absolute(path);
        auto P = CreatePipeline(driver, Input<streamset_t>("in", 1, 1), Input<uint32_t &>("differ"));
        StreamSet * const in = P.getInputStreamSet("in");
        StreamSet * moved = in;
        for (size_t k = 0; k < kernels; k++) {
            StreamSet * const next = P.CreateStreamSet(1);
            P.CreateKernelCall<PabloSourceKernel>(parser, source, "MinimalParsed" + std::to_string(k),
                Bindings{Binding{"source", moved}}, Bindings{Binding{"result", next}});
            moved = next;
        }
        P.CreateKernelCall<StreamEquivalenceKernel>(StreamEquivalenceKernel::Mode::EQ, moved, in, P.getInputScalar("differ"));
        auto fn = P.compile();
        alignas(64) uint64_t bits[8] = {0xD1B54A32D192ED03, 1};
        uint32_t differ = 0;
        fn(StreamSetPtr{bits, 65}, differ);
        result = differ ? 1 : 0;
    }
    codegen::CompileThreads = threads;
    codegen::EnableObjectCache = cache;
    unlink(path);
    return result;
}

//  lexer_end: a name at the end of a Pablo source with no line feed after it
//  went on with the byte past the end.  (A source of whole pages is mapped;
//  the x's are mapped after the space that it is likely to be given.)
int32_t invoke_fix_lexer_end() {
    char path[] = "/tmp/parabix_minimal_XXXXXX";
    const int fd = mkstemp(path);
    if (fd == -1) {
        std::cerr << "cannot create " << path << "\n";
        return 1;
    }
    const size_t page = sysconf(_SC_PAGESIZE);
    const size_t size = 16 * page;
    const std::string text = std::string(size - 4, '\n') + "name";
    const bool written = write(fd, text.data(), size) == static_cast<ssize_t>(size);
    close(fd);
    char * const space = static_cast<char *>(mmap(nullptr, size + page, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
    if (!written || space == MAP_FAILED) {
        std::cerr << "cannot write " << path << " or map memory\n";
        unlink(path);
        return 1;
    }
    space[size] = 'x';
    munmap(space, size);
    auto errors = std::make_shared<parse::ErrorManager>();
    auto source = parse::SourceFile::Absolute(path);
    unlink(path);
    const auto tokens = parse::SimpleLexer(errors).tokenize(source);
    munmap(space + size, page);
    return (tokens && tokens->size() == 2 && tokens->front()->getText() == "name") ? 0 : 1;
}

//  inout_duplicates: a stream set replaced in place whose kernel is a duplicate.  Each is made by
//  two identical kernels; combining them gives the kernel that replaces it another reader.
auto inout_d = BinaryStream("(0011){100}");
auto inout_e = BinaryStream("(0101){100}");
auto inout_d_and_e = BinaryStream("(0001){100}");
auto inout_d_xor_e = BinaryStream("(0110){100}");

static StreamSet * andOf(PipelineBuilder & P, StreamSet * const x, StreamSet * const y) {
    StreamSet * const result = P.CreateStreamSet(1);
    AndCombine(P, x, y, result);
    return result;
}

static StreamSet * xorOf(PipelineBuilder & P, StreamSet * const x, StreamSet * const y, const CombiningKind k = CombiningKind::Functional) {
    StreamSet * const result = P.CreateStreamSet(1);
    XorCombine(P, x, y, result, k);
    return result;
}

//  A reader of the duplicate is to run before the replacement.
TEST_CASE(fix_inout_duplicates_read, inout_d, inout_e, inout_d_xor_e) {
    StreamSet * const D = Input<0>(T);
    StreamSet * const E = Input<1>(T);
    StreamSet * const replaced = xorOf(P, andOf(P, D, E), E, CombiningKind::InOut);     // E and not D
    StreamSet * const read = xorOf(P, andOf(P, D, E), D);                               // D and not E
    AssertEQ(P, xorOf(P, replaced, read), Input<2>(T));
}

//  The reader of the duplicate needs the replacement: they can't be combined.
TEST_CASE(fix_inout_duplicates_cycle, inout_d, inout_e) {
    StreamSet * const D = Input<0>(T);
    StreamSet * const E = Input<1>(T);
    StreamSet * const replaced = xorOf(P, andOf(P, D, E), E, CombiningKind::InOut);
    AssertEQ(P, xorOf(P, replaced, andOf(P, D, E)), E);
}

//  Both are replaced, by two different kernels (not combined), and by two identical ones (combined).
TEST_CASE(fix_inout_duplicates_both, inout_d, inout_e, inout_d_xor_e, inout_d_and_e) {
    StreamSet * const D = Input<0>(T);
    StreamSet * const E = Input<1>(T);
    StreamSet * const x = xorOf(P, andOf(P, D, E), E, CombiningKind::InOut);
    StreamSet * const y = xorOf(P, andOf(P, D, E), D, CombiningKind::InOut);
    AssertEQ(P, xorOf(P, x, y), Input<2>(T));
    StreamSet * const v = xorOf(P, andOf(P, E, D), E, CombiningKind::InOut);
    StreamSet * const w = xorOf(P, andOf(P, E, D), E, CombiningKind::InOut);
    AssertEQ(P, andOf(P, xorOf(P, v, E), xorOf(P, w, E)), Input<3>(T));
}

//  The kernel that replaces it, or one in a later phase, reads the duplicate (not combined).
TEST_CASE(fix_inout_duplicates_late, inout_d, inout_e, inout_d_xor_e) {
    StreamSet * const D = Input<0>(T);
    StreamSet * const E = Input<1>(T);
    StreamSet * const none = xorOf(P, andOf(P, E, D), andOf(P, E, D), CombiningKind::InOut);
    StreamSet * const replaced = xorOf(P, andOf(P, D, E), E, CombiningKind::InOut);
    P.InsertPhaseBoundary();
    StreamSet * const read = xorOf(P, andOf(P, D, E), D);
    AssertEQ(P, xorOf(P, xorOf(P, replaced, none), read), Input<2>(T));
}

RUN_TESTS(
    CASE(fix_b1ad3a783_full_pack),
    CASE(fix_143592928_inout_thread_local),
    CASE(fix_cc4d14e12_unread_family_call),
    CASE(fix_a2700650c_no_prior_index),
    CASE(fix_5a5a7b9ce_after_final_index),
    CASE(fix_2d0be577_mapping_released),
    CASE(fix_33551422_zero_minus),
    CASE(fix_4000eaf6_look_behind),
    CASE(fix_call_constant),
    CASE(fix_parser_threads),
    CASE(fix_lexer_end),
    CASE(fix_inout_duplicates_read),
    CASE(fix_inout_duplicates_cycle),
    CASE(fix_inout_duplicates_both),
    CASE(fix_inout_duplicates_late),
)
