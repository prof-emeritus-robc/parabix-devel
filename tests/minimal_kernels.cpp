/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Minimal cases of kernel and pipeline bugs, each named for the commit of its
//  fix (QA/minimal/README.md).

#include <testing/testing.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/stream_shift.h>

using namespace kernel;
using namespace testing;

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

RUN_TESTS(
    CASE(fix_b1ad3a783_full_pack),
    CASE(fix_143592928_inout_thread_local),
    CASE(fix_cc4d14e12_unread_family_call),
    CASE(fix_a2700650c_no_prior_index),
    CASE(fix_5a5a7b9ce_after_final_index),
)
