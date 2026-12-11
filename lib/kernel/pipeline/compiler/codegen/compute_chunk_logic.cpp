#include "../pipeline_compiler.hpp"
#include <llvm/ADT/BitVector.h>
#include <llvm/IR/CFG.h>
#include <map>
#include <tuple>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Dominators.h>
#include <llvm/Transforms/Utils/CodeExtractor.h>
#include <llvm/Transforms/Utils/PromoteMemToReg.h>
#include <llvm/Transforms/Utils/Local.h>

// Compiling a pipeline's compute function in chunks of consecutive partitions
// (doc/working/split-pipeline-compilation.md, Stage 1).
//
// The machine scheduler and register allocator take time growing much faster than the size of
// the function they work on, and a large pipeline's compute function is one function of up to
// hundreds of thousands of instructions.  splitComputeFunction moves runs of consecutive
// partitions into functions of their own, after the compute function is generated and before it
// is optimized.  How the pipeline runs does not change: only the code layout does.
//
//  - Blocks belong to the partition of the last partition entry before them in layout order.
//    The blocks before the second partition of the phase, and those from the end of the phase
//    on, stay in the compute function, as does its entry block.
//  - Values cross a chunk boundary through carry slots: allocas of the compute function, private
//    to the thread running it.  A phi with an incoming block in another chunk is replaced by a
//    load of its slot, stored at the end of each incoming block.  A value used in another chunk
//    is stored to its slot after its definition and loaded before each such use.
//  - Each chunk computes the addresses it uses from the thread's handles again, rather than take
//    the hundreds of addresses the entry block computes (their live ranges spanning the whole
//    function are a large part of the codegen time): address computations of the entry block, and
//    its loads from the thread struct (the compute function's first argument, not written while
//    it runs), are cloned into each chunk that uses them.
//  - A chunk entered at several blocks is entered through a dispatch block switching on a
//    selector, which each edge into the chunk sets.
//  - Allocas of the entry block used in one chunk only are moved to that chunk, so that they are
//    still promoted to registers there.  The compiler keeps its item counts and buffer state in
//    thousands of allocas of the entry block; promoting them over the whole function would cost
//    more than the rest of the split (and than codegen of the chunks).  So a chunk using an alloca
//    that other groups use too works on a copy of its own: loaded on entry, written through to the
//    shared alloca where the value may be read in another group (by liveness), and promoted within
//    the chunk once extracted; a use of the value on entry then loads it where it is used.
//  - The allocas shared by several groups become the fields of one carry struct.
//  - When assertions are checked, the kernel calls are invokes unwinding to the rethrow block of the compute
//    function (CBuilder::WriteDefaultRethrowBlock: catch (...) { throw; }), and CodeExtractor does not extract an
//    invoke whose unwind block is outside the region.  They become calls first: an exception then leaves the
//    chunk and the compute function as it left the rethrow block.

namespace kernel {

namespace {

constexpr int ComputeFunctionGroup = -1;

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief derivesFromArgument
 ** ------------------------------------------------------------------------------------------------------------- */
bool derivesFromArgument(const Value * v, const Argument * const arg) {
    for (;;) {
        if (v == arg) return true;
        if (auto * gep = dyn_cast<GetElementPtrInst>(v)) {
            v = gep->getPointerOperand();
        } else if (auto * cast = dyn_cast<CastInst>(v)) {
            v = cast->getOperand(0);
        } else {
            return false;
        }
    }
}

} // anonymous namespace

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief splitComputeFunction
 *
 * partitionEntries: the entry blocks of the partitions of the phase after the first, in order; phaseEnd: the
 * block after the last partition.
 ** ------------------------------------------------------------------------------------------------------------- */
void splitComputeFunction(Function & F, ArrayRef<std::pair<unsigned, BasicBlock *>> partitionEntries,
                          BasicBlock * const phaseEnd, BasicBlock * const rethrow, const unsigned chunkSize) {

    assert (chunkSize > 0);

    if (rethrow) {
        SmallVector<InvokeInst *, 64> invokes;
        for (User * u : rethrow->users()) {
            if (auto * const ii = dyn_cast<InvokeInst>(u)) {
                if (ii->getFunction() == &F && ii->getUnwindDest() == rethrow) invokes.push_back(ii);
            }
        }
        for (InvokeInst * ii : invokes) {
            changeToCall(ii);
        }
    }

    LLVMContext & C = F.getContext();
    BasicBlock * const entry = &F.getEntryBlock();
    const Argument * const threadStruct = F.arg_begin();

    // ---------------------------------------------------------------------------------------------------------
    // Assign the blocks to partitions in layout order, then the partitions to chunks.
    // ---------------------------------------------------------------------------------------------------------

    DenseMap<const BasicBlock *, unsigned> partitionStart;
    for (const auto & p : partitionEntries) {
        partitionStart.insert(std::make_pair(p.second, p.first));
    }

    struct Partition {
        unsigned Id;
        SmallVector<BasicBlock *, 32> Blocks;
        size_t Instructions = 0;
    };
    std::vector<Partition> partitions;
    bool ended = false;
    for (BasicBlock & bb : F) {
        if (&bb == phaseEnd) {
            ended = true;
        }
        if (ended || &bb == entry) {
            continue;
        }
        const auto f = partitionStart.find(&bb);
        if (f != partitionStart.end()) {
            partitions.emplace_back();
            partitions.back().Id = f->second;
        }
        if (partitions.empty()) {
            continue;
        }
        partitions.back().Blocks.push_back(&bb);
        partitions.back().Instructions += bb.size();
    }

    struct Chunk {
        unsigned FirstPartition = 0;
        unsigned LastPartition = 0;
        std::vector<BasicBlock *> Blocks;
        size_t Instructions = 0;
        BasicBlock * Dispatch = nullptr;
        // the allocas the chunk works on copies of (see below), made when the chunk is extracted
        struct Copy {
            Value * Shared;                         // the alloca, or its field of the carry struct
            Type * Ty;
            Align Alignment;
            unsigned AddressSpace;
            std::string Name;
            SmallVector<Instruction *, 4> WriteThrough; // the writes after which the copy is stored to Shared
        };
        std::vector<Copy> Copies;
        std::vector<AllocaInst *> OwnAllocas;      // allocas used in this chunk only, copies included
        SmallVector<LoadInst *, 16> CopiedIn;       // the loads of the shared allocas on entry
        Function * Extracted = nullptr;
    };
    std::vector<Chunk> chunks;
    for (const Partition & p : partitions) {
        if (chunks.empty() || chunks.back().Instructions >= chunkSize) {
            chunks.emplace_back();
            chunks.back().FirstPartition = p.Id;
        }
        Chunk & c = chunks.back();
        c.LastPartition = p.Id;
        c.Blocks.insert(c.Blocks.end(), p.Blocks.begin(), p.Blocks.end());
        c.Instructions += p.Instructions;
    }
    // A final chunk much smaller than the others joins the one before it.
    if (chunks.size() > 1 && chunks.back().Instructions < chunkSize / 2) {
        Chunk last = std::move(chunks.back());
        chunks.pop_back();
        Chunk & c = chunks.back();
        c.LastPartition = last.LastPartition;
        c.Blocks.insert(c.Blocks.end(), last.Blocks.begin(), last.Blocks.end());
        c.Instructions += last.Instructions;
    }
    if (chunks.size() < 2 && (chunks.empty() || partitions.empty())) {
        return;
    }

    DenseMap<const BasicBlock *, int> group;
    for (BasicBlock & bb : F) {
        group.insert(std::make_pair(&bb, ComputeFunctionGroup));
    }
    for (unsigned i = 0; i < chunks.size(); ++i) {
        for (BasicBlock * bb : chunks[i].Blocks) {
            group[bb] = (int)i;
        }
    }
    // (blocks made by the extraction of a chunk are in the compute function)
    auto groupOf = [&](const BasicBlock * bb) -> int {
        const auto f = group.find(bb);
        return (f == group.end()) ? ComputeFunctionGroup : f->second;
    };

    // ---------------------------------------------------------------------------------------------------------
    // Entry block: which loads may be repeated in a chunk.  The thread struct is not written while the
    // compute function runs; check that nothing in the function stores through it.
    // ---------------------------------------------------------------------------------------------------------

    bool threadStructIsWritten = false;
    for (BasicBlock & bb : F) {
        for (Instruction & I : bb) {
            if (auto * st = dyn_cast<StoreInst>(&I)) {
                if (derivesFromArgument(st->getPointerOperand(), threadStruct)) threadStructIsWritten = true;
            } else if (isa<AtomicRMWInst>(I) || isa<AtomicCmpXchgInst>(I)) {
                if (derivesFromArgument(getLoadStorePointerOperand(&I) ? getLoadStorePointerOperand(&I) : I.getOperand(0), threadStruct)) {
                    threadStructIsWritten = true;
                }
            } else if (auto * call = dyn_cast<CallBase>(&I)) {
                for (Value * a : call->args()) {
                    if (a->getType()->isPointerTy() && derivesFromArgument(a, threadStruct)) threadStructIsWritten = true;
                }
            }
        }
    }

    AllocaInst * carry = nullptr; // the carry struct, made below

    std::function<bool(const Instruction *)> isRepeatable = [&](const Instruction * I) -> bool {
        if (I->getParent() != entry) return false;
        if (I == carry) return true;
        if (isa<GetElementPtrInst>(I) || isa<CastInst>(I)) {
            for (const Value * op : I->operands()) {
                if (auto * oi = dyn_cast<Instruction>(op)) {
                    if (!isRepeatable(oi)) return false;
                } else if (!isa<Constant>(op) && !isa<Argument>(op)) {
                    return false;
                }
            }
            return true;
        }
        if (auto * ld = dyn_cast<LoadInst>(I)) {
            if (threadStructIsWritten || !ld->isSimple()) return false;
            const Value * const ptr = ld->getPointerOperand();
            if (!derivesFromArgument(ptr, threadStruct)) return false;
            if (auto * pi = dyn_cast<Instruction>(ptr)) return isRepeatable(pi);
            return true;
        }
        return false;
    };

    // ---------------------------------------------------------------------------------------------------------
    // Carry slots for phis with an incoming block in another group.
    // ---------------------------------------------------------------------------------------------------------

    std::vector<PHINode *> crossingPhis;
    for (BasicBlock & bb : F) {
        const int g = groupOf(&bb);
        for (PHINode & phi : bb.phis()) {
            for (BasicBlock * in : phi.blocks()) {
                if (groupOf(in) != g) {
                    crossingPhis.push_back(&phi);
                    break;
                }
            }
        }
    }
    for (PHINode * phi : crossingPhis) {
        DemotePHIToStack(phi); // the slot goes at the start of the entry block
    }

    // ---------------------------------------------------------------------------------------------------------
    // Carry slots for values used in another group (other than the entry block's).
    // ---------------------------------------------------------------------------------------------------------

    auto useBlock = [](const Use & U) -> BasicBlock * {
        Instruction * const user = cast<Instruction>(U.getUser());
        if (auto * phi = dyn_cast<PHINode>(user)) {
            return phi->getIncomingBlock(U);
        }
        return user->getParent();
    };

    std::vector<Instruction *> crossingValues;
    for (BasicBlock & bb : F) {
        if (&bb == entry) continue;
        const int g = groupOf(&bb);
        for (Instruction & I : bb) {
            for (const Use & U : I.uses()) {
                if (groupOf(useBlock(U)) != g) {
                    crossingValues.push_back(&I);
                    break;
                }
            }
        }
    }

    for (Instruction * I : crossingValues) {
        if (isa<InvokeInst>(I) || I->isEHPad()) {
            DemoteRegToStack(*I);
            continue;
        }
        const int g = groupOf(I->getParent());
        IRBuilder<> b(&*entry->getFirstInsertionPt());
        AllocaInst * const slot = b.CreateAlloca(I->getType(), nullptr, I->getName() + ".carry");
        Instruction * const ip = isa<PHINode>(I) ? &*I->getParent()->getFirstInsertionPt() : I->getNextNode();
        b.SetInsertPoint(ip);
        b.CreateStore(I, slot);
        SmallVector<Use *, 8> crossing;
        for (Use & U : I->uses()) {
            if (isa<StoreInst>(U.getUser()) && cast<StoreInst>(U.getUser())->getPointerOperand() == slot) continue;
            if (groupOf(useBlock(U)) != g) crossing.push_back(&U);
        }
        for (Use * U : crossing) {
            Instruction * const user = cast<Instruction>(U->getUser());
            b.SetInsertPoint(isa<PHINode>(user) ? useBlock(*U)->getTerminator() : user);
            U->set(b.CreateLoad(I->getType(), slot, I->getName() + ".reload"));
        }
    }

    // ---------------------------------------------------------------------------------------------------------
    // The entry of each chunk: a dispatch block, entered from a stub per edge into the chunk.
    // ---------------------------------------------------------------------------------------------------------

    for (size_t ci = 0; ci < chunks.size(); ++ci) {
        Chunk & chunk = chunks[ci];
        const int g = (int)ci;
        // the edges into the chunk, in block order
        SmallVector<std::pair<BasicBlock *, BasicBlock *>, 8> edges; // (predecessor, entered block)
        SmallVector<BasicBlock *, 4> entered;
        for (BasicBlock * bb : chunk.Blocks) {
            bool isEntered = false;
            for (BasicBlock * pred : predecessors(bb)) {
                if (groupOf(pred) == g) continue;
                if (std::find(edges.begin(), edges.end(), std::make_pair(pred, bb)) != edges.end()) continue;
                edges.emplace_back(pred, bb);
                isEntered = true;
            }
            if (isEntered) {
                entered.push_back(bb);
            }
        }
        if (LLVM_UNLIKELY(edges.empty())) {
            continue; // unreachable (not extracted)
        }

        BasicBlock * const dispatch = BasicBlock::Create(C, "chunk" + std::to_string(chunk.FirstPartition) + ".entry", &F, chunk.Blocks.front());
        IRBuilder<> b(dispatch);
        PHINode * selector = nullptr;
        if (entered.size() > 1) {
            selector = b.CreatePHI(b.getInt32Ty(), edges.size(), "entered");
            SwitchInst * const sw = b.CreateSwitch(selector, entered[0], entered.size() - 1);
            for (unsigned i = 1; i < entered.size(); ++i) {
                sw->addCase(b.getInt32(i), entered[i]);
            }
        } else {
            b.CreateBr(entered[0]);
        }
        for (const auto & e : edges) {
            BasicBlock * const pred = e.first;
            BasicBlock * const target = e.second;
            BasicBlock * const stub = BasicBlock::Create(C, "", &F, dispatch);
            group[stub] = ComputeFunctionGroup;
            IRBuilder<>(stub).CreateBr(dispatch);
            Instruction * const term = pred->getTerminator();
            for (unsigned i = 0; i < term->getNumSuccessors(); ++i) {
                if (term->getSuccessor(i) == target) {
                    term->setSuccessor(i, stub);
                }
            }
            if (selector) {
                const auto k = std::find(entered.begin(), entered.end(), target) - entered.begin();
                selector->addIncoming(b.getInt32(k), stub);
            }
        }
        group[dispatch] = g;

        chunk.Dispatch = dispatch;
    }

    // ---------------------------------------------------------------------------------------------------------
    // Per-chunk copies of the allocas of the entry block used in several groups.  The compiler keeps its
    // item counts and buffer state in allocas of the entry block (thousands, in a large pipeline), which the
    // optimizer promotes to registers.  Promoting them over the whole function costs time growing with the
    // number of allocas times the size of the function; promoted within each chunk, it costs little.  So a
    // chunk works on a copy of its own: loaded from the shared alloca in its dispatch block, and written
    // through to the shared alloca, when another group may read it, at each write from which an exit of the
    // chunk may be reached without another store of the whole copy.  An alloca is copied only if each of its uses
    // loads or stores through it, or through an address derived from it in the same group, or passes it to a
    // call (a kernel's out-parameters: not kept beyond the call).  After extraction, the copies are promoted
    // and each use of a value on entry loads it from the shared alloca where it is used.
    // ---------------------------------------------------------------------------------------------------------


    BEGIN_SCOPED_REGION
    const DataLayout & DL = F.getParent()->getDataLayout();
    constexpr uint64_t MaximumCopiedSize = 64;

    std::vector<bool> canCopy(chunks.size(), true);
    for (size_t ci = 0; ci < chunks.size(); ++ci) {
        canCopy[ci] = (chunks[ci].Dispatch != nullptr);
    }

    // How a use of an address derived from an alloca accesses it: -1 = not copyable, else a mask of
    // Reads (1) and Writes (2).  Derived addresses must be used in their own group.
    constexpr int Reads = 1, Writes = 2;
    std::function<int(const Use &, int)> access = [&](const Use & U, const int g) -> int {
        const Instruction * const user = cast<Instruction>(U.getUser());
        if (auto * ld = dyn_cast<LoadInst>(user)) {
            return ld->isSimple() ? Reads : -1;
        }
        if (auto * st = dyn_cast<StoreInst>(user)) {
            return (st->isSimple() && U.getOperandNo() == st->getPointerOperandIndex()) ? Writes : -1;
        }
        if (auto * call = dyn_cast<CallInst>(user)) {
            return call->isArgOperand(&U) ? (Reads | Writes) : -1;
        }
        if (isa<GetElementPtrInst>(user) || isa<BitCastInst>(user)) {
            int m = 0;
            for (const Use & V : user->uses()) {
                if (isa<PHINode>(V.getUser()) || groupOf(cast<Instruction>(V.getUser())->getParent()) != g) return -1;
                const int k = access(V, g);
                if (k < 0) return -1;
                m |= k;
            }
            return m;
        }
        return -1;
    };

    // per chunk: the copies to load on entry, and those to store back on exit
    std::vector<SmallVector<std::pair<AllocaInst *, AllocaInst *>, 16>> loadIn(chunks.size()), storeOut(chunks.size());
    SmallVector<AllocaInst *, 256> candidates;
    for (Instruction & I : *entry) {
        if (auto * a = dyn_cast<AllocaInst>(&I)) {
            if (a->isStaticAlloca() && !a->isArrayAllocation() && DL.getTypeAllocSize(a->getAllocatedType()) <= MaximumCopiedSize) {
                candidates.push_back(a);
            }
        }
    }
    // The blocks on entry to which an alloca may be read before it is stored as a whole (by a load, a call or
    // an address derived from it): a value stored on an edge into another block is not read.  (Blocks are
    // numbered, and their predecessors listed by number, once: the walks cover tens of millions of blocks in
    // a large pipeline.)
    DenseMap<const BasicBlock *, unsigned> blockNumber;
    for (const BasicBlock & bb : F) {
        blockNumber.insert(std::make_pair(&bb, (unsigned)blockNumber.size()));
    }
    std::vector<SmallVector<unsigned, 2>> predecessorNumbers(blockNumber.size());
    for (const BasicBlock & bb : F) {
        auto & preds = predecessorNumbers[blockNumber[&bb]];
        for (const BasicBlock * pred : predecessors(&bb)) {
            preds.push_back(blockNumber[pred]);
        }
    }
    BitVector kills(blockNumber.size());
    SmallVector<unsigned, 64> killed;
    SmallVector<unsigned, 256> work;
    auto computeLiveIn = [&](AllocaInst * const a, BitVector & live) {
        live.reset();
        auto isWhole = [&](const Instruction * I) {
            auto * const st = dyn_cast<StoreInst>(I);
            return st && st->getPointerOperand() == a;
        };
        work.clear();
        std::function<void(const Instruction *)> reads = [&](const Instruction * R) {
            if (isa<StoreInst>(R)) return;
            if (isa<GetElementPtrInst>(R) || isa<BitCastInst>(R)) {
                for (const User * u : R->users()) reads(cast<Instruction>(u));
                return;
            }
            // read before any whole store in its block?
            for (const Instruction * I = R->getPrevNode(); I; I = I->getPrevNode()) {
                if (isWhole(I)) return;
            }
            const unsigned n = blockNumber[R->getParent()];
            if (!live.test(n)) { live.set(n); work.push_back(n); }
        };
        for (const User * u : a->users()) reads(cast<Instruction>(u));
        killed.clear();
        for (const User * u : a->users()) {
            if (isWhole(cast<Instruction>(u))) {
                const unsigned n = blockNumber[cast<Instruction>(u)->getParent()];
                kills.set(n);
                killed.push_back(n);
            }
        }
        while (!work.empty()) {
            const unsigned n = work.pop_back_val();
            for (const unsigned pred : predecessorNumbers[n]) {
                if (!kills.test(pred) && !live.test(pred)) { live.set(pred); work.push_back(pred); }
            }
        }
        for (const unsigned n : killed) kills.reset(n);
    };

    // Which writes of a chunk are written through: when the alloca is live on entry to a successor of the
    // chunk outside it, each write not followed by a store of the whole alloca in its block.  (Stored back on
    // the chunk's exits instead, every value written in the chunk would be live to them.  Following the paths
    // from each write to the exits would remove few more, at a cost.)
    // the successors outside each chunk, by number
    std::vector<SmallVector<unsigned, 16>> exitSuccessors(chunks.size());
    for (size_t ci = 0; ci < chunks.size(); ++ci) {
        for (const BasicBlock * bb : chunks[ci].Blocks) {
            for (const BasicBlock * succ : successors(bb)) {
                if (groupOf(succ) != (int)ci) exitSuccessors[ci].push_back(blockNumber[succ]);
            }
        }
    }
    auto planWriteThrough = [&](AllocaInst * const a, const int g, const BitVector & live,
                                SmallVector<Instruction *, 4> & writeThrough) {
        SmallVector<Instruction *, 16> writes;
        std::function<void(Instruction *)> findWrites = [&](Instruction * ptr) {
            for (User * u : ptr->users()) {
                auto * const I = cast<Instruction>(u);
                if (groupOf(I->getParent()) != g) continue;
                if (auto * st = dyn_cast<StoreInst>(I)) {
                    if (st->getPointerOperand() == ptr) {
                        writes.push_back(st);
                    }
                } else if (isa<CallInst>(I)) {
                    writes.push_back(I);
                } else if (isa<GetElementPtrInst>(I) || isa<BitCastInst>(I)) {
                    findWrites(I);
                }
            }
        };
        findWrites(a);
        if (writes.empty()) return;
        bool liveOnExit = false;
        for (const unsigned n : exitSuccessors[g]) {
            if (live.test(n)) { liveOnExit = true; break; }
        }
        if (!liveOnExit) return;
        for (Instruction * w : writes) {
            bool killed = false; // by a later store of the whole alloca in the block
            for (const Instruction * I = w->getNextNode(); I; I = I->getNextNode()) {
                if (auto * st = dyn_cast<StoreInst>(I)) {
                    if (st->getPointerOperand() == a) { killed = true; break; }
                }
            }
            if (!killed) writeThrough.push_back(w);
        }
    };

    SmallVector<int, 8> mask;
    BitVector live(blockNumber.size());
    for (AllocaInst * a : candidates) {
        // group -1 (the compute function) is index 0
        mask.assign(chunks.size() + 1, 0);
        bool copyable = true;
        unsigned groups = 0;
        for (const Use & U : a->uses()) {
            const int g = groupOf(useBlock(U));
            const int k = access(U, g);
            if (k < 0 || isa<PHINode>(U.getUser())) { copyable = false; break; }
            if (mask[g + 1] == 0) ++groups;
            mask[g + 1] |= k | 4;
        }
        if (!copyable || groups < 2) continue;
        bool liveComputed = false;
        for (size_t ci = 0; ci < chunks.size(); ++ci) {
            if (mask[ci + 1] == 0 || !canCopy[ci]) continue;
            bool readElsewhere = false;
            for (size_t j = 0; j < mask.size(); ++j) {
                if (j != ci + 1 && (mask[j] & Reads)) { readElsewhere = true; break; }
            }
            chunks[ci].Copies.emplace_back();
            auto & c = chunks[ci].Copies.back();
            c.Shared = a;
            c.Ty = a->getAllocatedType();
            c.Alignment = a->getAlign();
            c.AddressSpace = a->getAddressSpace();
            c.Name = (a->getName() + ".local").str();
            if ((mask[ci + 1] & Writes) && readElsewhere) {
                if (!liveComputed) {
                    computeLiveIn(a, live);
                    liveComputed = true;
                }
                planWriteThrough(a, (int)ci, live, c.WriteThrough);
            }
        }
    }
    END_SCOPED_REGION

    // ---------------------------------------------------------------------------------------------------------
    // The carry struct: the allocas of the entry block used in more than one group (the carry slots made
    // above, and the compiler's own, those copied per chunk included) become the fields of one alloca, so
    // that a chunk takes one pointer for all of them and computes each field's address where it uses it.
    // ---------------------------------------------------------------------------------------------------------

    BEGIN_SCOPED_REGION
    const DataLayout & DL = F.getParent()->getDataLayout();
    SmallVector<AllocaInst *, 64> shared;
    for (Instruction & I : *entry) {
        auto * const a = dyn_cast<AllocaInst>(&I);
        if (a == nullptr || !a->isStaticAlloca() || a->isArrayAllocation()) continue;
        if (a->getAlign() > DL.getABITypeAlign(a->getAllocatedType())) continue;
        int first = std::numeric_limits<int>::min();
        bool several = false;
        for (const Use & U : a->uses()) {
            const int g = groupOf(useBlock(U));
            if (first == std::numeric_limits<int>::min()) {
                first = g;
            } else if (g != first) {
                several = true;
                break;
            }
        }
        if (several) shared.push_back(a);
    }
    if (!shared.empty()) {
        SmallVector<Type *, 64> fields;
        for (AllocaInst * a : shared) {
            fields.push_back(a->getAllocatedType());
        }
        // (named: a literal struct type of thousands of fields would be printed in full at each use, as when
        // the object cache hashes the module's IR)
        StructType * const carryTy = StructType::create(C, fields, (F.getName() + ".carry").str());
        IRBuilder<> b(&*entry->getFirstInsertionPt());
        carry = b.CreateAlloca(carryTy, nullptr, "carry");
        DenseMap<Value *, Value *> fieldOf;
        for (unsigned i = 0; i < shared.size(); ++i) {
            AllocaInst * const a = shared[i];
            Value * const field = b.CreateConstInBoundsGEP2_32(carryTy, carry, 0, i, a->getName());
            a->replaceAllUsesWith(field);
            fieldOf.insert(std::make_pair(a, field));
        }
        for (Chunk & chunk : chunks) {
            for (auto & c : chunk.Copies) {
                const auto f = fieldOf.find(c.Shared);
                if (f != fieldOf.end()) c.Shared = f->second;
            }
        }
        for (AllocaInst * a : shared) {
            a->eraseFromParent(); // (after the loop: the builder inserts before the first of them)
        }
    }
    END_SCOPED_REGION

    // ---------------------------------------------------------------------------------------------------------
    // Extract the chunks, the last first.
    // ---------------------------------------------------------------------------------------------------------

    // allocas of the entry block used in one chunk only move into it
    for (Instruction & I : *entry) {
        auto * const a = dyn_cast<AllocaInst>(&I);
        if (a == nullptr || !a->isStaticAlloca() || a->use_empty()) continue;
        const int g = groupOf(useBlock(*a->use_begin()));
        if (g == ComputeFunctionGroup || chunks[g].Dispatch == nullptr) continue;
        bool onlyHere = true;
        for (const Use & U : a->uses()) {
            if (groupOf(useBlock(U)) != g) { onlyHere = false; break; }
        }
        if (onlyHere) chunks[g].OwnAllocas.push_back(a);
    }

    // One analysis cache for all the extractions, as HotColdSplitting does: what it caches about the blocks
    // concerns only lifetime markers (none in a pipeline's compute function, or it is made for each chunk), and
    // the allocas it lists stay (the copies are promoted after all the chunks are extracted).
    bool hasLifetimeMarkers = false;
    for (const BasicBlock & bb : F) {
        for (const Instruction & I : bb) {
            if (I.isLifetimeStartOrEnd()) { hasLifetimeMarkers = true; break; }
        }
        if (hasLifetimeMarkers) break;
    }
    std::unique_ptr<CodeExtractorAnalysisCache> sharedCEAC;
    if (!hasLifetimeMarkers) {
        sharedCEAC = std::make_unique<CodeExtractorAnalysisCache>(F);
    }

    for (size_t ci = chunks.size(); ci-- > 0; ) {
        Chunk & chunk = chunks[ci];
        const int g = (int)ci;

        if (chunk.Dispatch == nullptr) {
            continue; // unreachable
        }
        BasicBlock * const dispatch = chunk.Dispatch;

        // The chunk's copies: the uses in the chunk use the copy; the dispatch block loads its value on entry;
        // the planned writes are written through.
        for (const auto & c : chunk.Copies) {
            AllocaInst * const copy = new AllocaInst(c.Ty, c.AddressSpace, nullptr, c.Alignment, c.Name);
            copy->insertInto(dispatch, dispatch->getFirstInsertionPt());
            c.Shared->replaceUsesWithIf(copy, [&](Use & U) { return groupOf(useBlock(U)) == g; });
            IRBuilder<> b(dispatch->getTerminator());
            LoadInst * const value = b.CreateAlignedLoad(c.Ty, c.Shared, c.Alignment);
            b.CreateAlignedStore(value, copy, c.Alignment);
            chunk.CopiedIn.push_back(value);
            for (Instruction * w : c.WriteThrough) {
                IRBuilder<> wb(w->getNextNode());
                auto * const st = dyn_cast<StoreInst>(w);
                if (st && st->getPointerOperand() == copy) {
                    wb.CreateAlignedStore(st->getValueOperand(), c.Shared, c.Alignment);
                } else {
                    wb.CreateAlignedStore(wb.CreateAlignedLoad(c.Ty, copy, c.Alignment), c.Shared, c.Alignment);
                }
            }
            chunk.OwnAllocas.push_back(copy);
        }

        // Repeat the entry block's computations in the chunk: its loads of the thread struct once, in the
        // dispatch block, and each address just before its use, in the block of the use (an address
        // computed at the chunk's entry would be live through the whole chunk, and the scheduler's
        // register pressure tracking grows with the number of live values).
        DenseMap<Instruction *, Instruction *> repeatedLoads;
        std::map<std::tuple<BasicBlock *, Instruction *, bool>, Instruction *> repeated;
        std::function<Value *(Instruction *, Instruction *, bool)> repeat = [&](Instruction * I, Instruction * before, bool atEnd) -> Value * {
            if (I == carry) {
                return I; // passed to the chunk
            }
            if (isa<LoadInst>(I)) {
                const auto f = repeatedLoads.find(I);
                if (f != repeatedLoads.end()) return f->second;
                Instruction * const c = I->clone();
                if (auto * oi = dyn_cast<Instruction>(c->getOperand(0))) {
                    c->setOperand(0, repeat(oi, dispatch->getTerminator(), true));
                }
                c->setName(I->getName());
                c->insertInto(dispatch, dispatch->getTerminator()->getIterator());
                repeatedLoads.insert(std::make_pair(I, c));
                return c;
            }
            BasicBlock * const bb = before->getParent();
            const auto key = std::make_tuple(bb, I, atEnd);
            const auto f = repeated.find(key);
            if (f != repeated.end()) return f->second;
            Instruction * const c = I->clone();
            for (unsigned i = 0; i < c->getNumOperands(); ++i) {
                if (auto * oi = dyn_cast<Instruction>(c->getOperand(i))) {
                    c->setOperand(i, repeat(oi, before, atEnd));
                }
            }
            c->setName(I->getName());
            c->insertInto(bb, before->getIterator());
            repeated.insert(std::make_pair(key, c));
            return c;
        };
        for (AllocaInst * a : chunk.OwnAllocas) {
            if (a->getParent() != dispatch) a->moveBefore(*dispatch, dispatch->getFirstInsertionPt());
        }
        SmallVector<BasicBlock *, 0> blocksToRewrite;
        blocksToRewrite.reserve(chunk.Blocks.size() + 1);
        blocksToRewrite.push_back(dispatch); // (its loads of the shared allocas)
        blocksToRewrite.append(chunk.Blocks.begin(), chunk.Blocks.end());
        for (BasicBlock * bb : blocksToRewrite) {
            SmallVector<Instruction *, 64> users;
            for (Instruction & I : *bb) {
                users.push_back(&I);
            }
            for (Instruction * I : users) {
                for (unsigned i = 0; i < I->getNumOperands(); ++i) {
                    auto * const op = dyn_cast<Instruction>(I->getOperand(i));
                    if (op && isRepeatable(op)) {
                        if (auto * phi = dyn_cast<PHINode>(I)) {
                            // a phi uses its incoming value at the end of the incoming block
                            I->setOperand(i, repeat(op, phi->getIncomingBlock(i)->getTerminator(), true));
                        } else {
                            I->setOperand(i, repeat(op, I, false));
                        }
                    }
                }
            }
        }

        SmallVector<BasicBlock *, 0> region;
        region.reserve(chunk.Blocks.size() + 1);
        region.push_back(dispatch);
        region.append(chunk.Blocks.begin(), chunk.Blocks.end());
        std::unique_ptr<CodeExtractorAnalysisCache> ownCEAC;
        if (sharedCEAC == nullptr) {
            ownCEAC = std::make_unique<CodeExtractorAnalysisCache>(F);
        }
        SmallString<32> suffix;
        raw_svector_ostream(suffix) << "_Chunk" << chunk.FirstPartition << '_' << (chunk.LastPartition + 1);
        // (only the arguments common to LLVM 17 and later: the name is set below)
        CodeExtractor CE(region, nullptr, /* AggregateArgs */ true, nullptr, nullptr, nullptr,
                         /* AllowVarArgs */ false, /* AllowAlloca */ true);
        if (LLVM_UNLIKELY(!CE.isEligible())) {
            report_fatal_error(Twine("pipeline compute chunk ") + suffix + " of " + F.getName() + " cannot be extracted");
        }
        Function * const chunkFunc = CE.extractCodeRegion(sharedCEAC ? *sharedCEAC : *ownCEAC);
        if (LLVM_UNLIKELY(chunkFunc == nullptr)) {
            report_fatal_error(Twine("pipeline compute chunk ") + suffix + " of " + F.getName() + " was not extracted");
        }
        chunkFunc->setName(F.getName() + suffix);
        chunkFunc->removeFnAttr(llvm::Attribute::AlwaysInline);
        chunkFunc->addFnAttr(llvm::Attribute::NoInline);
        // (the driver compiles each chunk as a module of its own: splitOutComputeChunks in orc_jit_backend.cpp)
        chunkFunc->addFnAttr(ComputeChunkAttribute);
        // the moved allocas belong in the chunk's entry block, where they are promoted
        BasicBlock & chunkEntry = chunkFunc->getEntryBlock();
        for (AllocaInst * a : chunk.OwnAllocas) {
            a->moveBefore(chunkEntry, chunkEntry.getFirstInsertionPt());
        }
        chunk.Extracted = chunkFunc;
    }
    sharedCEAC.reset();

    // ---------------------------------------------------------------------------------------------------------
    // Promote each chunk's copies, then load each value a copy took on entry where it is used: loaded in the
    // dispatch block, it would be live from the chunk's entry to its last use.  The value loaded there is still
    // the value on entry: a use of it is reached from the entry by no write of the copy, hence by no write
    // through to the shared alloca.
    // ---------------------------------------------------------------------------------------------------------

    for (Chunk & chunk : chunks) {
        if (chunk.Extracted == nullptr || chunk.CopiedIn.empty()) continue;
        Function * const chunkFunc = chunk.Extracted;
        BasicBlock & chunkEntry = chunkFunc->getEntryBlock();
        SmallVector<AllocaInst *, 16> promotable;
        for (AllocaInst * a : chunk.OwnAllocas) {
            if (isAllocaPromotable(a)) promotable.push_back(a);
        }
        if (!promotable.empty()) {
            DominatorTree DT(*chunkFunc);
            PromoteMemToReg(promotable, DT);
        }
        // (an address is computed again before the use; what it is computed from, the carry struct's
        // pointer or a load in the dispatch block, dominates every block of the chunk)
        std::function<Value *(Value *, Instruction *)> rematerialize = [&](Value * v, Instruction * before) -> Value * {
            auto * const I = dyn_cast<Instruction>(v);
            if (I == nullptr || !(isa<GetElementPtrInst>(I) || isa<CastInst>(I)) || I->getParent() == &chunkEntry) {
                return v;
            }
            Instruction * const c = I->clone();
            for (unsigned i = 0; i < c->getNumOperands(); ++i) {
                c->setOperand(i, rematerialize(c->getOperand(i), before));
            }
            c->setName(I->getName());
            c->insertInto(before->getParent(), before->getIterator());
            return c;
        };
        for (LoadInst * value : chunk.CopiedIn) {
            if (value->use_empty()) {
                Value * const ptr = value->getPointerOperand();
                value->eraseFromParent();
                if (auto * pi = dyn_cast<Instruction>(ptr)) RecursivelyDeleteTriviallyDeadInstructions(pi);
                continue;
            }
            Value * const ptr = value->getPointerOperand();
            SmallVector<Use *, 8> uses;
            for (Use & U : value->uses()) uses.push_back(&U);
            for (Use * U : uses) {
                Instruction * const user = cast<Instruction>(U->getUser());
                Instruction * const before = isa<PHINode>(user) ? cast<PHINode>(user)->getIncomingBlock(*U)->getTerminator() : user;
                LoadInst * const reload = cast<LoadInst>(value->clone());
                reload->setOperand(0, rematerialize(ptr, before));
                reload->setName(value->getName());
                reload->insertInto(before->getParent(), before->getIterator());
                U->set(reload);
            }
            value->eraseFromParent();
            if (auto * pi = dyn_cast<Instruction>(ptr)) {
                RecursivelyDeleteTriviallyDeadInstructions(pi);
            }
        }
    }
}

}
