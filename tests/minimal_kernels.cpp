/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Minimal cases of kernel and pipeline bugs, each named for the commit of its
//  fix (QA/minimal/README.md).

#include <testing/testing.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/io/source_kernel.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/stream_shift.h>
#include <pablo/pablo.h>
#include <cerrno>
#include <cstdlib>
#include <iostream>
#include <string>
#include <sys/mman.h>
#include <unistd.h>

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

RUN_TESTS(
    CASE(fix_b1ad3a783_full_pack),
    CASE(fix_143592928_inout_thread_local),
    CASE(fix_cc4d14e12_unread_family_call),
    CASE(fix_a2700650c_no_prior_index),
    CASE(fix_5a5a7b9ce_after_final_index),
    CASE(fix_2d0be577_mapping_released),
    CASE(fix_33551422_zero_minus),
    CASE(fix_4000eaf6_look_behind),
)
