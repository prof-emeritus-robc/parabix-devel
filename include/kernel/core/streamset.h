/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <llvm/IR/Type.h>  // for Type
#include <llvm/IR/DerivedTypes.h>  // for Type
#include <boost/rational.hpp>
#include <kernel/core/kernel.h>
#include <kernel/core/kernel_builder.h>

namespace IDISA { class IDISA_Builder; }
namespace llvm { class Value; }
namespace llvm { class Constant; }

namespace kernel {

class PipelineKernel;
class KernelBuilder;

// Opt-in hook, null by default: when set, circular (double-mapped) buffers are built by this
// function instead of the default (Mach vm_remap on macOS, a memfd elsewhere; see
// --CircularBufferImpl). The result must be freeable by munmap.
extern uint8_t * (*CircularBufferAllocator)(size_t size, size_t hasUnderflow);

// Unmap the circular buffers that released pipeline buffers left for reuse (--CircularBufferPool).
// Runs at exit; long-running users may call it to give the memory back sooner.
void releaseCircularBufferPool();

class StreamSetBuffer {
public:

    enum class BufferKind : unsigned {
        ExternalBuffer
        , RepeatingBuffer
        , ManagedDynamicBuffer
        , FdBackedDynamicBuffer
    };


    struct StreamSetShape {
        const size_t FieldWidth;
        const size_t ElementCount;
        const size_t AddressSpace;
        StreamSetShape(size_t fw, size_t ec, size_t as)
        : FieldWidth(fw), ElementCount(ec), AddressSpace(as) {}
    };

    using Rational = boost::rational<size_t>;

    using ScalarRef = std::pair<llvm::Value *, llvm::Type *>;

    BufferKind getBufferKind() const {
        return mBufferKind;
    }

    llvm::Type * getType(KernelBuilder & b) const __attribute__((const));

    unsigned getAddressSpace() const {
        return mShape.AddressSpace;
    }

    llvm::PointerType * getPointerType(kernel::KernelBuilder & b)  const;

    bool isLinear() const {
        return mLinear;
    }

    unsigned getId() const {
        return mId;
    }

    unsigned getFieldWidth() const;

    bool isEmptySet() const;

    bool isSingleElementStreamSet() const;

    bool isDynamic() const {
        return (mBufferKind == BufferKind::ManagedDynamicBuffer || mBufferKind == BufferKind::FdBackedDynamicBuffer);
    }

    virtual ~StreamSetBuffer() = 0;

    llvm::Value * getHandle() const {
        return mHandle;
    }

    void setHandle(llvm::Value * const handle) const {
        mHandle = handle;
    }

    void setHandle(ScalarRef handle) const {
        mHandle = handle.first;
    }

    virtual void allocateBuffer(kernel::KernelBuilder & b, llvm::Value * const capacityMultiplier, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) = 0;

    virtual void releaseBuffer(kernel::KernelBuilder & b) const = 0;

    // The number of items that cam be linearly accessed from a given logical stream position.
    virtual llvm::Value * getLinearlyAccessibleItems(kernel::KernelBuilder & b, llvm::Value * fromPosition, llvm::Value * totalItems, llvm::Value * requiredOverflow) const = 0;

    virtual llvm::Value * getLinearlyWritableItems(kernel::KernelBuilder & b, llvm::Value * fromPosition, llvm::Value * consumedItems, llvm::Value * requiredOverflow) const = 0;

    virtual llvm::StructType * getHandleType(kernel::KernelBuilder & b) const __attribute__((const)) = 0;

    llvm::PointerType * getHandlePointerType(kernel::KernelBuilder & b) const;

    virtual llvm::Value * getStreamBlockPtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * streamIndex, llvm::Value * blockIndex) const;

    virtual llvm::Value * getStreamPackPtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * streamIndex, llvm::Value * blockIndex, llvm::Value * packIndex) const;

    virtual llvm::Value * getStreamSetCount(kernel::KernelBuilder & b) const;

    virtual llvm::Value * getBaseAddress(kernel::KernelBuilder & b) const = 0;

    virtual llvm::Value * getMallocAddress(kernel::KernelBuilder & b) const = 0;

    virtual void setBaseAddress(kernel::KernelBuilder & b, llvm::Value * addr) const = 0;

    virtual void setCapacity(kernel::KernelBuilder & b, llvm::Value * size) const = 0;

    virtual llvm::Value * getCapacity(kernel::KernelBuilder & b) const = 0;

    virtual llvm::Value * getInternalCapacity(kernel::KernelBuilder & b) const = 0;

    virtual llvm::Value * modByCapacity(kernel::KernelBuilder & b, llvm::Value * const offset) const = 0;

    virtual llvm::Value * getRawItemPointer(kernel::KernelBuilder & b, llvm::Value * streamIndex, llvm::Value * absolutePosition) const;

    virtual llvm::Value * getVirtualBasePtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * const transferredItems) const = 0;

    virtual void freePendingDeletions(kernel::KernelBuilder & b, llvm::Value * consumed = nullptr) const;

    virtual llvm::Value * reserveCapacity(kernel::KernelBuilder & b, llvm::Value * produced, llvm::Value * consumed, llvm::Value * required, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) const = 0;

    static StreamSetShape resolveType(llvm::Type * const streamSetType, size_t AddressSpace);

    static void linkFunctions(kernel::KernelBuilder & b); // temporary function

    virtual void assertAccessIsWithinStreamSetMemory(kernel::KernelBuilder & b, llvm::Constant * name, llvm::Value * ptr, const size_t size, llvm::Value * const start, llvm::Value * const end) const;

protected:

    StreamSetBuffer(const unsigned id, const BufferKind k, kernel::KernelBuilder & b, llvm::Type * baseType, const bool linear, const unsigned AddressSpace);

private:

    void assertValidStreamIndex(kernel::KernelBuilder & b, llvm::Value * streamIndex) const;

protected:

    const unsigned                  mId;
    const BufferKind                mBufferKind;
    // Each StreamSetBuffer object is local to the Kernel (or pipeline) object at (pre-JIT) "compile time" but
    // by sharing the same handle will refer to the same stream set at (post-JIT) run time.
    mutable llvm::Value *           mHandle;
//    llvm::Type * const              mType;
    const StreamSetShape            mShape;
    const bool                      mLinear;
};

class ExternalBuffer final : public StreamSetBuffer {
public:
    static inline bool classof(const StreamSetBuffer * b) {
        return b->getBufferKind() == BufferKind::ExternalBuffer;
    }

    enum Field { BaseAddress, EffectiveCapacity };

    ExternalBuffer(const unsigned id, kernel::KernelBuilder & b, llvm::Type * const type, const unsigned AddressSpace);

    void allocateBuffer(kernel::KernelBuilder & b, llvm::Value * const capacityMultiplier, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) override;

    void releaseBuffer(kernel::KernelBuilder & b) const override;

    llvm::Value * getVirtualBasePtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * const transferredItems) const override;

    llvm::Value * getLinearlyAccessibleItems(kernel::KernelBuilder & b, llvm::Value * fromPosition, llvm::Value * totalItems, llvm::Value * requiredOverflow) const override;

    llvm::Value * getLinearlyWritableItems(kernel::KernelBuilder & b, llvm::Value * fromPosition, llvm::Value * consumedItems, llvm::Value * requiredOverflow) const override;

    llvm::StructType * getHandleType(kernel::KernelBuilder & b) const override;

    llvm::Value * getBaseAddress(kernel::KernelBuilder & b) const override;

    llvm::Value * getMallocAddress(kernel::KernelBuilder & b) const override;

    void setCapacity(kernel::KernelBuilder & b, llvm::Value * capacity) const override;

    llvm::Value * getCapacity(kernel::KernelBuilder & b) const override;

    llvm::Value * getInternalCapacity(kernel::KernelBuilder & b) const override;

    llvm::Value * modByCapacity(kernel::KernelBuilder & b, llvm::Value * const offset) const override;

    llvm::Value * reserveCapacity(kernel::KernelBuilder & b, llvm::Value * produced, llvm::Value * consumed, llvm::Value * required, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) const override;

    void setBaseAddress(kernel::KernelBuilder & b, llvm::Value * addr) const override;

private:

    void assertValidBlockIndex(kernel::KernelBuilder & b, llvm::Value * blockIndex) const;

};

class InternalBuffer : public StreamSetBuffer {
public:

    static inline bool classof(const StreamSetBuffer * b) {
        return b->getBufferKind() != BufferKind::ExternalBuffer;
    }

    llvm::Value * getStreamBlockPtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * streamIndex, llvm::Value * blockIndex) const final;

    llvm::Value * getStreamPackPtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * streamIndex, llvm::Value * blockIndex, llvm::Value * packIndex) const final;

    llvm::Value * getVirtualBasePtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * const transferredItems) const override;

    llvm::Value * getLinearlyAccessibleItems(kernel::KernelBuilder & b, llvm::Value * fromPosition, llvm::Value * const totalItems, llvm::Value * requiredOverflow) const override;

    llvm::Value * getLinearlyWritableItems(kernel::KernelBuilder & b, llvm::Value * fromPosition, llvm::Value * consumedItems, llvm::Value * requiredOverflow) const override;

protected:

    InternalBuffer(const unsigned id, const BufferKind k, kernel::KernelBuilder & b, llvm::Type * baseType,
                   const bool linear, const unsigned AddressSpace, const bool hasUnderflow);

    const bool HasUnderflow;

};

class ManagedDynamicBuffer final : public InternalBuffer {
public:

    enum MDB_Field {
        LinearMallocedAddress = 0,
        LinearInternalCapacity = 1,
        LinearBaseAddress = 2,
        PendingDeletionStruct = 3,
        PendingDeletionAdditionalStructPointer = 4
    };

    static inline bool classof(const StreamSetBuffer * b) {
        return b->getBufferKind() == BufferKind::ManagedDynamicBuffer;
    }

    ManagedDynamicBuffer(const unsigned id, kernel::KernelBuilder & b, llvm::Type * const type, const bool linear, const unsigned AddressSpace, const bool hasUnderflow);

    llvm::StructType * getHandleType(kernel::KernelBuilder & b) const override;

    void allocateBuffer(kernel::KernelBuilder & b, llvm::Value * const capacityMultiplier, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) override;

    void releaseBuffer(kernel::KernelBuilder & b) const override;

    llvm::Value * getMallocAddress(kernel::KernelBuilder & b) const override;

    llvm::Value * getCapacity(kernel::KernelBuilder & b) const override;

    llvm::Value * getInternalCapacity(kernel::KernelBuilder & b) const override;

    void setCapacity(kernel::KernelBuilder & b, llvm::Value * capacity) const override;

    llvm::Value * modByCapacity(kernel::KernelBuilder & b, llvm::Value * const offset) const override;

    llvm::Value * getVirtualBasePtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * const transferredItems) const override;

    llvm::Value * getBaseAddress(kernel::KernelBuilder & b) const override;

    void setBaseAddress(kernel::KernelBuilder & b, llvm::Value * addr) const override;

    void freePendingDeletions(kernel::KernelBuilder & b, llvm::Value * consumed = nullptr) const override;

    llvm::Value * reserveCapacity(kernel::KernelBuilder & b, llvm::Value * produced, llvm::Value * consumed, llvm::Value * required, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) const override;

    void assertAccessIsWithinStreamSetMemory(kernel::KernelBuilder & b, llvm::Constant * name, llvm::Value * ptr, const size_t size, llvm::Value * const start, llvm::Value * const end) const override;

};

class FdBackedDynamicBuffer final : public InternalBuffer {
public:

    enum FDDB_Field {
        LinearMallocedAddress = 0,
        LinearCapacity = 1,
        PendingDeletionStruct = 2,
        Fd = 3,
    };

    static inline bool classof(const StreamSetBuffer * b) {
        return b->getBufferKind() == BufferKind::FdBackedDynamicBuffer;
    }

    FdBackedDynamicBuffer(const unsigned id, kernel::KernelBuilder & b, llvm::Type * const type, const unsigned AddressSpace);

    llvm::StructType * getHandleType(kernel::KernelBuilder & b) const override;

    void allocateBuffer(kernel::KernelBuilder & b, llvm::Value * const capacityMultiplier, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) override;

    void releaseBuffer(kernel::KernelBuilder & b) const override;

    llvm::Value * getMallocAddress(kernel::KernelBuilder & b) const override;

    llvm::Value * getCapacity(kernel::KernelBuilder & b) const override;

    llvm::Value * getInternalCapacity(kernel::KernelBuilder & b) const override;

    void setCapacity(kernel::KernelBuilder & b, llvm::Value * capacity) const override;

    llvm::Value * modByCapacity(kernel::KernelBuilder & b, llvm::Value * const offset) const override;

    llvm::Value * getVirtualBasePtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * const transferredItems) const override;

    llvm::Value * getBaseAddress(kernel::KernelBuilder & b) const override;

    void setBaseAddress(kernel::KernelBuilder & b, llvm::Value * addr) const override;

    void freePendingDeletions(kernel::KernelBuilder & b, llvm::Value * consumed = nullptr) const override;

    llvm::Value * reserveCapacity(kernel::KernelBuilder & b, llvm::Value * produced, llvm::Value * consumed, llvm::Value * required, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) const override;

};


class RepeatingBuffer final : public InternalBuffer {
public:
    static inline bool classof(const StreamSetBuffer * b) {
        return b->getBufferKind() == BufferKind::RepeatingBuffer;
    }

    enum Field { BaseAddress };

    RepeatingBuffer(const unsigned id, kernel::KernelBuilder & b, llvm::Type * const type, const bool unaligned);

    llvm::Value * modByCapacity(kernel::KernelBuilder & b, llvm::Value * const offset) const override;

    llvm::Value * getVirtualBasePtr(kernel::KernelBuilder & b, llvm::Value * baseAddress, llvm::Value * const transferredItems) const override;

    void allocateBuffer(kernel::KernelBuilder & b, llvm::Value * const capacityMultiplier, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) override;

    void releaseBuffer(kernel::KernelBuilder & b) const override;

    llvm::StructType * getHandleType(kernel::KernelBuilder & b) const override;

    llvm::Value * getBaseAddress(kernel::KernelBuilder & b) const override;

    llvm::Value * getMallocAddress(kernel::KernelBuilder & b) const override;

    void setBaseAddress(kernel::KernelBuilder & b, llvm::Value * addr) const override;

    void setCapacity(kernel::KernelBuilder & b, llvm::Value * capacity) const override;

    llvm::Value * getCapacity(kernel::KernelBuilder & b) const override;

    llvm::Value * getInternalCapacity(kernel::KernelBuilder & b) const override;

    llvm::Value * reserveCapacity(kernel::KernelBuilder & b, llvm::Value * produced, llvm::Value * consumed, llvm::Value * required, llvm::Value * reportCallback, llvm::Value * pipelineHandle, llvm::Value * portNum) const override;

    void setModulus(llvm::Value * const modulus) {
        mModulus = modulus;
    }

    llvm::Value * getModulus() const {
        return mModulus;
    }

private:

    llvm::Value * mModulus;
    const bool mUnaligned;

};

}
