/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>
#include <llvm/IR/Value.h>
#include <string>
#include <vector>
#include <kernel/scan/base.h>
#include <kernel/streamutils/stream_select.h>
namespace kernel { class PipelineBuilder; }
namespace kernel { class Scalar; }
namespace kernel { class StreamSet; }

namespace kernel {

enum class StreamExpandOptimization {None, NullCheck};

/*  SpreadByMask - spread out the bits of input streams according to a mask.
    Outputs are 1-to-1 with mask positions.   For a mask bit of 0, the corresponding
    output bits are always 0.   Otherwise, the nth 1 bit in the mask selects
    an input bit from position n in the input stream.

    Input stream:    abcdef
    Mask stream:     ...1.1...111..1..     . represents 0
    Output stream:   ...a.b...cde..f..     . represents 0

    The input stream is processed at the Popcount rate of the mask stream.

    The number of streams to process is governed by the size of the output stream set.
    The input streams to process are selected sequentially from the stream set toSpread,
    starting from the position indicated by the streamOffset value.

    If zeroExtend is set, the input stream will be zeroExtended as required
    to match the mask stream.

    Depending on the expected density of the mask stream, different optimizations
    can be chosen.   The expansionFieldWidth parameter may also affect performance.

    Bit streams are spread by one kernel (BitSpreadKernel, spreadbymask.cpp), which looks at
    each block of the mask: blocks of all 0s and all 1s take little time, so that there is no
    need for StreamExpandOptimization.  With an expansionFieldWidth other than 64, or
    -spread-mode=separate, StreamExpandKernel is followed by FieldDepositKernel instead.

    The mask may be a repeating stream set (P.CreateRepeatingStreamSet), which has
    no end of its own.  The output then ends immediately after the mask position
    of the last input item (TruncateRepeatingMask), so that, for example, the
    repeating mask 001111 spreads 4n items into 6n positions.  A repeating mask
    cannot be combined with zeroExtend.

 */
void SpreadByMask(PipelineBuilder & P,
                  StreamSet * mask, StreamSet * toSpread, StreamSet * outputs,
                  unsigned streamOffset = 0,
                  bool zeroExtend = false,
                  StreamExpandOptimization opt = StreamExpandOptimization::None,
                  unsigned expansionFieldWidth = 64,
                  ProcessingRateProbabilityDistribution itemsPerOutputUnit = GammaDistribution(5.0f, 0.1f));

struct SpreadByMaskOptions {
    // The field width for expansion, before the bits of each field are deposited.  With
    // another width than 64, each stream set is spread by itself, by two kernels.
    unsigned fieldWidth = 64;
    ProcessingRateProbabilityDistribution itemsPerOutputUnit = GammaDistribution(5.0f, 0.1f);
};

/*  SpreadByMask of several stream sets by one mask: outputs[i] is inputs[i] spread, with
    the same number of streams and field width.  Give the stream sets to be spread by the
    same mask together where one does not depend on the output of another: the bit streams
    of all of them are then spread by one kernel.  */
void SpreadByMask(PipelineBuilder & P, StreamSet * mask,
                  const std::vector<StreamSet *> & inputs,
                  const std::vector<StreamSet *> & outputs,
                  const SpreadByMaskOptions & options = SpreadByMaskOptions());

/*  What the output of MergeByMask has at the positions where the mask is 0.  */
class Unmarked {
public:
    enum class Kind {Fill, InPlace, Compacted};
    /*  A constant.  For bit streams, bit i of value is the bit of stream i (0 for the
        streams from the 64th on), and nothing is set after the end of the mask.  For wider
        elements, value is the element, in every stream.  */
    static Unmarked Fill(uint64_t value = 0) { return Unmarked(Kind::Fill, value, nullptr); }
    /*  The item of base at the same position.  The output replaces base (an InOut
        attribute), which is read by the other kernels before that: base can be replaced only
        once, and no kernel that reads it can depend on the output.  It must also not be the
        output of a kernel that the pipeline merges with an identical one, unless both outputs
        are read only before it is replaced (relationship_analysis.cpp orders the readers before
        it merges the kernels).  */
    static Unmarked InPlace(StreamSet * base) { return Unmarked(Kind::InPlace, 0, base); }
    /*  The next item of items, which has one for each 0 bit of the mask.  */
    static Unmarked Compacted(StreamSet * items) { return Unmarked(Kind::Compacted, 0, items); }

    Kind kind() const { return mKind; }
    uint64_t value() const { return mValue; }
    StreamSet * streamSet() const { return mStreamSet; }
private:
    Unmarked(Kind kind, uint64_t value, StreamSet * streamSet) : mKind(kind), mValue(value), mStreamSet(streamSet) {}
    Kind mKind;
    uint64_t mValue;
    StreamSet * mStreamSet;
};

/*  One output of MergeByMask: the next item of marked (a stream set, or a selection of
    streams: stream_select.h) at each 1 bit of the mask, and unmarked at each 0 bit.  With
    zeroExtend, marked is extended with 0s as required to match the mask (bit streams only,
    and not with Compacted).  */
struct MaskedItem {
    MaskedItem(StreamSet * marked, StreamSet * output, Unmarked unmarked = Unmarked::Fill(0), bool zeroExtend = false);
    MaskedItem(SelectOperation marked, StreamSet * output, Unmarked unmarked = Unmarked::Fill(0), bool zeroExtend = false);
    SelectOperation marked;
    StreamSet * output;
    Unmarked unmarked;
    bool zeroExtend;
};

/*  The general form of spreading and merging: several outputs by one mask.  SpreadByMask,
    ExpandFilter and MergeByMask of two stream sets are the cases Fill(0), Fill(1) and
    Compacted.  A repeating mask cannot be used with Compacted.  */
void MergeByMask(PipelineBuilder & P, StreamSet * mask, const std::vector<MaskedItem> & items,
                 const SpreadByMaskOptions & options = SpreadByMaskOptions());

/*   Applying the given spreadmask, spread a filter mask, filling in 1 bits at the
     inserted positions.  */
void ExpandFilter(PipelineBuilder & P,
                  StreamSet * spreadMask, StreamSet * filter, StreamSet * expanded);

/*   Merge a and b: the next item of a at each 1 bit of the mask, and the next item of b
     at each 0 bit.  */
void MergeByMask(PipelineBuilder & P, StreamSet * mask, StreamSet * a, StreamSet *b, StreamSet * merged);

/*  Create a spread mask for inserting a single item into a stream for each position
    in the given insertion mask that is nonzero.   The insertion mask may be
    a bixnum; in this case the spread mask will have a single insert position
    for each position at which the bixnum is greater than zero.    */

enum class InsertPosition {Before, After};

void UnitInsertionSpreadMask(PipelineBuilder & P,
                             StreamSet * insertion_mask,
                             StreamSet * spread_mask,
                             InsertPosition p = InsertPosition::Before);

/*   Prepare a spread mask for inserting data into bit streams.
     At each stream position, a bixnum encodes the number of items
     to be inserted at that position.   The resulting spread mask
     will have a 1 bit for every original position in the stream,
     plus a 0 bit for every position at which data is inserted.
     The total number of 0 bits is thus the sum of the numbers
     of items to be inserted at each position.   Let the number
     of positions to be inserted at a given position n.   For each
     source position sequentially, the spread mask will consist
     of either n 0 bits followed by a 1 bit (InsertPostion::Before)
     or a 1 bit followed by n 0 bits (InsertPosition::After).    */

void InsertionSpreadMask(PipelineBuilder & P,
                         StreamSet * bixNumInsertCount,
                         StreamSet * spread_mask,
                         InsertPosition p = InsertPosition::Before);

class UnitInsertionSpreadMaskKernel final : public BlockOrientedKernel {
public:
    UnitInsertionSpreadMaskKernel(LLVMTypeSystemInterface & ts,
                                 StreamSet * insertion_mask, StreamSet * spread_mask, InsertPosition p = InsertPosition::Before);
protected:
    const unsigned pack_width = 64;
    void generateDoBlockMethod(KernelBuilder & b) override;
    void generateFinalBlockMethod(KernelBuilder & b, llvm::Value * const remainingBytes) override;
private:
    const InsertPosition mInsertPos;
};

class InsertionSpreadMaskKernel final : public TwoLevelScanKernel {
public:
    InsertionSpreadMaskKernel(LLVMTypeSystemInterface & ts,
                              StreamSet * insertion_counts, StreamSet * spread_mask,
                              InsertPosition p = InsertPosition::Before);
protected:
    static const unsigned ScanWordWidth = 64;
    void initialize(KernelBuilder & b) override;
    void wordPrologueLogic(KernelBuilder & b,
                           llvm::Value * absWordPos,
                           std::vector<llvm::Value *> indexWord,
                           std::vector<llvm::Value *> & loopVars) override;
    void generateProcessingLogic(KernelBuilder & b,
                                 llvm::Value * absItemPos,
                                 std::vector<llvm::Value *> & loopVars) override;
    void finalize(KernelBuilder & b, std::vector<llvm::Value *> & loopVarFinalValues) override;

private:
    const unsigned mBixBits;
    const unsigned mExpansionWidth;
    const InsertPosition mInsertPos;
    enum LoopVars {bn_processed = 0, sm_produced = 1, sm_pending = 2};
    // Values initialized in scan word prologue for use
    // throughout item processing logic.
    std::vector<llvm::Value *> mMasks;
};

/* The following kernels are used by SpreadByMask internally. */

//  Copy a repeating (unbounded) mask, ending it immediately after the 1 bit
//  that selects the last item of source (consumed at the popcount rate of the mask).
class TruncateRepeatingMask final : public MultiBlockKernel {
public:
    TruncateRepeatingMask(LLVMTypeSystemInterface & ts, StreamSet * mask, StreamSet * source, StreamSet * truncated);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

class StreamExpandKernel final : public MultiBlockKernel {
public:
    StreamExpandKernel(LLVMTypeSystemInterface & ts,
                       StreamSet * mask,
                       StreamSet * source,
                       StreamSet * expanded,
                       Scalar * base,
                       bool zeroExtend,
                       const StreamExpandOptimization = StreamExpandOptimization::None,
                       const unsigned FieldWidth = sizeof(size_t) * 8,
                       ProcessingRateProbabilityDistribution itemsPerOutputUnitProbability = UniformDistribution());
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfBlocks) override;
private:
    const unsigned mFieldWidth;
    const unsigned mSelectedStreamCount;
    const StreamExpandOptimization mOptimization;
};

class StreamMergeKernel final : public MultiBlockKernel {
public:
    StreamMergeKernel(LLVMTypeSystemInterface & ts,
                       StreamSet * mask,
                       StreamSet * source1,
                       StreamSet * source2,
                       StreamSet * merged,
                       Scalar * base,
                       const unsigned FieldWidth = sizeof(size_t) * 8);
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfBlocks) override;
private:
    void generateWordMerge(KernelBuilder & kb, llvm::Value * const numOfStrides);
    const unsigned mFieldWidth;
    const unsigned mSelectedStreamCount;
};

class FieldDepositKernel final : public MultiBlockKernel {
public:
    FieldDepositKernel(LLVMTypeSystemInterface & ts, StreamSet * mask, StreamSet * input, StreamSet * output, const unsigned fieldWidth = sizeof(size_t) * 8);
protected:
    void generateMultiBlockLogic(KernelBuilder & kb, llvm::Value * const numOfStrides) override;
private:
    const unsigned mFieldWidth;
    const unsigned mStreamCount;
};


class ByteSpreadByMaskKernel final : public MultiBlockKernel {
public:
    ByteSpreadByMaskKernel(LLVMTypeSystemInterface & b, StreamSet * const byteStream, StreamSet * const spread, StreamSet * const output, Scalar * streamOffset = nullptr);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

class ByteReplaceByMask final : public MultiBlockKernel {
public:
    ByteReplaceByMask(LLVMTypeSystemInterface & b, StreamSet * mask, StreamSet * ToFill, StreamSet * Filler, StreamSet * Filled);
protected:
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

}

