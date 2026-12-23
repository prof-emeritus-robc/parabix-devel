/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <vector>
#include <kernel/core/kernel.h>

namespace kernel {

//  RegionRearrangementKernel: rearranges the regions of records (a copy of
//  DataRearrangementKernel, for regions marked by their starts and follows
//  rather than fields between separators).
//
//  Two bit streams mark the regions of the data streamset <K x iM> (M a
//  power of 2, at least 8): Starts, the first position of each region, and
//  Follows, the position after its last.  The regions are in order and do not
//  overlap; every N of them, in turn, form a record.  At a position with both
//  bits, the follow ends the region open (if any) before the start opens the
//  next, so that adjacent regions share the position; a start and a follow at
//  a position with no region open mark an empty region there.  A follow with
//  no region open and no start is ignored.
//
//  The rearrangement specification is N and a vector V of distinct region
//  numbers (1-based), |V| <= N.  Each input record produces an output record
//  of |V| regions, in which output region i is a copy of input region V[i].
//  The output has the regions only: no separators, and nothing of the data
//  outside the regions.
//
//  In place (inPlace), the data outside the regions is written too, in its
//  order: each record's regions, in the order of V, are written where its first
//  region starts, then the data between its regions (if any), in order.  Where
//  the regions of each record are adjacent and V has all N, each record keeps
//  its place and length, and the output is as long as the input.
//
//  A record is written when the follow of its last region is reached.  The
//  data input is deferred to the start of an incomplete record, so a record may
//  extend over any number of strides and segments.  As V is without
//  repetitions, an output record is no longer than its input record, and the
//  output has BoundedRate(0,1); the pipeline provides output space for the
//  input held back by the deferred data input.
//
//  At the end of the input, an unterminated final record is completed: a
//  region open ends at the end of the input, and the missing regions are empty.
//
class RegionRearrangementKernel : public MultiBlockKernel {
public:
    RegionRearrangementKernel(LLVMTypeSystemInterface & ts,
                              unsigned numRegions, const std::vector<unsigned> & regionOrder,
                              StreamSet * const Starts, StreamSet * const Follows, StreamSet * const Data,
                              StreamSet * const Rearranged, bool inPlace = false, unsigned strideBlocks = 8);
private:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
    const unsigned mNumRegions;
    const std::vector<unsigned> mRegionOrder;
    const bool mInPlace;
    const unsigned mStreamCount;
    const unsigned mFieldWidth;
};

}
