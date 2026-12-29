/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <llvm/ADT/ArrayRef.h>
#include <llvm/ADT/SmallString.h>
#include <llvm/ExecutionEngine/ObjectCache.h>
#include <llvm/Support/MemoryBufferRef.h>
#include <llvm/ADT/StringRef.h>
#include <boost/container/flat_set.hpp>
#include <boost/container/flat_map.hpp>
#include <util/not_null.h>
#include <kernel/core/kernel.h>
#include <kernel/pipeline/driver/driver.h>
#include <mutex>
#include <string>
#include <vector>
namespace kernel { class Kernel; }

namespace llvm { 
    class Module;  class MemoryBuffer;  class LLVMContext;  class raw_ostream;
}

// The ParabixObjectCache is a two-level cache compatible with the requirements
// of the LLVM ExecutionEngine as well as the Parabix Kernel builder infrastructure.
//
// The ParabixObjectCache allows the CPUEngineInstance to look up cached modules based on a
// module stub that contains only the necessary Module ID and signature (loadCachedObjectFile).
// If found, the module object file is immediately loaded into the cachedObjectMap,
// and later made available to the ExecutionEngine as needed.  Otherwise, false is
// return to signal that a cached File is not found.  The CPUEngineInstance can then
// apply the necessary kernel builder to build the full module IR before passing
// it to the ExecutionEngine.
//

enum class CacheObjectResult {
    CACHED
    , COMPILED
    , UNCACHED
};

class ParabixObjectCache {
    template <typename K, typename V>
    using Map = boost::container::flat_map<K, V>;
    template <typename K>
    using Set = boost::container::flat_set<K>;
    using Instance = std::unique_ptr<ParabixObjectCache>;
    using LoadResult = std::pair<std::unique_ptr<llvm::MemoryBuffer>, std::unique_ptr<llvm::Module>>;
public:

    friend class BaseDriver;

    using Path = llvm::SmallString<128>;

    // A cached kernel is two files.  <cache name>.kernel holds the kernel's signature and state
    // types, and the name of its object, which is that of its unoptimized IR (see recordIRHash):
    // a kernel whose source has changed, but not its IR, has a new .kernel file and the same
    // object.  <object name>.o holds the object and the optimization levels it was compiled at.
    // One of the requested levels or higher is used as is; otherwise the kernel is compiled anew
    // and its object replaced, for all the .kernel files that name it.

    // With acceptBundles false (MCJIT, which takes one object per module), an entry
    // that is an object bundle is not loaded.
    LoadResult loadCachedObjectFile(kernel::KernelBuilder & builder, kernel::Kernel * kernel, bool acceptBundles = true) noexcept;

    // -VerifyCache: on a cache hit the driver regenerates the kernel's IR anyway and
    // compares a hash of it with the one recorded in the .kernel file when the entry
    // was written.  The entry is read in a private LLVMContext, so that none of its
    // types (in particular the kernel's state types, which declareStateTypes would
    // otherwise find by name and reuse) leak into the regenerated IR.
    struct VerificationEntry {
        std::unique_ptr<llvm::MemoryBuffer> Object; // null if there is no usable entry
        std::string IRHash;                         // empty if the entry records none
        std::string WrittenBy;                      // PARABIX_VERSION of the writer
        std::string FileName;
    };

    VerificationEntry loadCachedObjectFileForVerification(kernel::KernelBuilder & builder, kernel::Kernel * kernel) noexcept;

    // Records the hash of the IR just generated for a kernel in M (before any
    // optimization), and the name of the object to be made of it with PASSES.  Must be
    // called before loadObjectOfSameIR and saveCachedObjectFile.
    void recordIRHash(llvm::Module & M, const kernel::Kernel::SelectedOptimizationPasses & passes);

    // The kernel of M is not in the cache, but its IR may be that of one that is: returns the
    // object of that one, for which M then gets a .kernel file; null if there is none.
    std::unique_ptr<llvm::MemoryBuffer> loadObjectOfSameIR(const llvm::Module & M, bool acceptBundles = true) noexcept;

    // Compares the hash of M, the IR just regenerated for KERNEL, with ENTRY's.
    // Returns true if they match, false if ENTRY records no hash (the kernel must
    // then be compiled anew); a mismatch is a fatal error explaining how to find
    // the dependency missing from the kernel's cache key.
    bool verifyIRHash(const kernel::Kernel * kernel, const llvm::Module & M, const VerificationEntry & entry);

    void saveCachedObjectFile(const llvm::Module & M, llvm::MemoryBufferRef Obj) noexcept;

    // A kernel compiled as several objects (a pipeline compiled in chunks, with
    // --pipeline-chunk-size) is cached as one bundle of them, in its .o file:
    // the magic "PXOBJBDL", the number of objects (8 bytes), the size of each
    // (8 bytes each), then each object, at a multiple of 16 bytes.
    static bool isObjectBundle(llvm::MemoryBufferRef Obj);
    static std::unique_ptr<llvm::MemoryBuffer> makeObjectBundle(llvm::ArrayRef<llvm::MemoryBufferRef> objects);
    // the objects of a bundle; any other object, as the only one (an empty vector for a malformed bundle)
    static std::vector<std::unique_ptr<llvm::MemoryBuffer>> unbundleObjects(std::unique_ptr<llvm::MemoryBuffer> Obj);

protected:

    // COMPILERHASH: the source hash of the code that makes an object of a kernel's IR
    // (parabix::getKernelCompilerHash).
    explicit ParabixObjectCache(const char * compilerHash);
    void loadCacheSettings() noexcept;
    void saveCacheSettings() noexcept;

private:
    LoadResult lookupCachedObjectFile(kernel::KernelBuilder & builder, kernel::Kernel * kernel, llvm::LLVMContext & C,
                                      bool acceptBundles = true) noexcept;
    LoadResult lookupCachedObjectFileIn(const Path & dir, bool system, bool acceptBundles, const std::string & moduleId,
                                        kernel::Kernel * kernel, llvm::LLVMContext & C, llvm::raw_ostream & trace) noexcept;
    using OptLevels = std::pair<unsigned, unsigned>; // --optimization-level, --backend-optimization-level
    std::unique_ptr<llvm::MemoryBuffer> readObject(const std::string & objectName, llvm::StringRef moduleId,
                                                   bool systemOnly, bool acceptBundles,
                                                   OptLevels & levels, llvm::raw_ostream & trace) noexcept;
    void writeKernelFile(const llvm::Module & M) noexcept;
    void initiateCacheCleanUp() noexcept;
    bool requiresCacheCleanUp() noexcept;
    bool cachejanitordAppearsAlive() noexcept;
private:
    static bool         mStartedCacheCleanupDaemon;
    const std::string   mCompilerHash;
    Path                mCachePath;
    // The system-wide cache, read after the user's (mCachePath); empty if none.
    Path                mSystemCachePath;
    // CPUDriverCompiler's worker threads call loadCachedObjectFile/saveCachedObjectFile
    // concurrently, with no lock: each worker parses and writes modules in its own
    // LLVMContext, files are written to unique temporaries and renamed into place, and an
    // object file is checked against the hash in its trailer.  Only the trace output is serialized (traceMutex in object_cache.cpp).
};

