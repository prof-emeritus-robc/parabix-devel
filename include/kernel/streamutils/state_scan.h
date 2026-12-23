/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include <kernel/core/kernel.h>
#include <pablo/compiler/pablo_kernel.h>

//  A finite-state scan over a stream: the state after each position, given at
//  each position the state after it as a function of the state before it (a
//  transition map), from the state before the first position, 0.
//
//  A map of numStates states, with codes of codeBits bits (numStates <=
//  2^codeBits), is a stream set of numStates * codeBits streams: stream
//  i * codeBits + k holds bit k of the code of the state after the position
//  for the state i before it.  A code that is not a state's (numStates or
//  more) is not given.
//
//  BlockPrefixMaps composes the maps within each block (a parallel prefix of
//  log2(block width) steps): at each position, the map from the state before
//  the block's first position to the state after the position.  Its carries
//  reach back less than a block (LocalCarries).  BlockEntryScan applies them
//  block by block (sequentially): the code of the state after each position,
//  from the state before the block's first position, which it keeps from the
//  previous block (0 before the first).  The state before a position is the
//  state after the position before it: Advance(StateAfter, 1), whose carry is
//  the state before the block's first position.

namespace kernel {

class BlockPrefixMaps final : public pablo::PabloKernel {
public:
    BlockPrefixMaps(LLVMTypeSystemInterface & ts, unsigned numStates, unsigned codeBits, StreamSet * Maps, StreamSet * Prefix);
protected:
    void generatePabloMethod() override;
private:
    const unsigned mStates;
    const unsigned mBits;
};

class BlockEntryScan final : public BlockOrientedKernel {
public:
    BlockEntryScan(LLVMTypeSystemInterface & ts, unsigned numStates, unsigned codeBits, StreamSet * Prefix, StreamSet * StateAfter);
protected:
    void generateDoBlockMethod(KernelBuilder & b) override;
private:
    const unsigned mStates;
    const unsigned mBits;
};

}
