#include <objcache/object_cache.h>

#include <objcache/object_cache_util.hpp>
#include <srchash/source_hash.h>
#include <kernel/core/kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/driver/driver.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/MemoryBuffer.h>
#include <llvm/ADT/Twine.h>
#include <llvm/IR/Metadata.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/Support/Debug.h>
#include <llvm/IR/Module.h>
#include <toolchain/toolchain.h>
#include <toolchain/install_paths.h>
#include <llvm/Bitcode/BitcodeReader.h>
#include <llvm/Bitcode/BitcodeWriter.h>
#include <llvm/IR/Verifier.h>
#include <llvm/ADT/STLFunctionalExtras.h>
#include <cctype>
#include <llvm/ADT/StringExtras.h>
#include <llvm/ADT/StringMap.h>
#include <llvm/IR/DerivedTypes.h>
#include <llvm/Support/xxhash.h>
#if LLVM_VERSION_MAJOR < 17
#include <llvm/Support/Host.h>
#else
#include <llvm/TargetParser/Host.h>
#endif
#include <algorithm>
#include <llvm/Support/SHA1.h>
#include <llvm/Support/Endian.h>
#include <cstring>
#include <system_error>
#include <charconv>
#include <csignal>
#include <mutex>
#include <cstdlib>
#include <unistd.h>
#include <llvm/Support/Signals.h>

using namespace llvm;
using namespace boost;



using Path = ParabixObjectCache::Path;

bool ParabixObjectCache::mStartedCacheCleanupDaemon = false;

//===----------------------------------------------------------------------===//
// Object cache (based on tools/lli/lli.cpp, LLVM 3.6.1)
//
// This object cache implementation writes cached objects to disk to the
// directory specified by CacheDir, using a filename provided in the module
// descriptor. The cache tries to load a saved object using that path if the
// file exists.
//

// Lookups and saves run concurrently on the compilation worker threads without a lock (see
// the header); only their traces are serialized, each written in one piece under this mutex.
static std::mutex & traceMutex() {
    static std::mutex M;
    return M;
}

static void emitTrace(const std::string & text) {
    if (!text.empty()) {
        std::lock_guard<std::mutex> L(traceMutex());
        errs() << text;
    }
}

// Each cached kernel is keyed by its cache name, which ends with the kernel's
// source tag (Kernel::getSourceTag): changing the source of a module that can
// shape a kernel's code (or the build configuration) invalidates that kernel's
// entry, and no other.  An --object-cache-salt adds a further component,
// giving experiments their own entries.
//  The name of the files of a module (before the extension): the cache prefix
//  and the module identifier, the kernel name; a name too long for a file
//  (with the extension and the suffix of a temporary file, within 255 bytes)
//  keeps its beginning, and a hash of the whole identifier in place of the
//  rest.  (The signature in the .kernel file is checked on loading.)  E.g. the
//  RE kernel of xlit for '(' } [:RGI_Emoji:] > E.
static std::string cacheFileStem(const std::string & prefix, const std::string & moduleId) {
    constexpr size_t MaxStem = 255 - sizeof(KERNEL_FILE_EXTENSION) - sizeof(".tmp-%%%%%%");
    if (prefix.size() + moduleId.size() <= MaxStem) return prefix + moduleId;
    const std::string hash = toHex(SHA1::hash(arrayRefFromStringRef(moduleId)), true);
    const size_t keep = (MaxStem > prefix.size() + hash.size() + 1) ? MaxStem - prefix.size() - hash.size() - 1 : 0;
    return prefix + moduleId.substr(0, keep) + "~" + hash;
}

static const std::string & cachePrefix() {
    static const std::string prefix = [] {
        std::string p = "parabix-";
        if (!codegen::ObjectCacheSalt.empty()) {
            p += "salt-" + codegen::ObjectCacheSalt + "_";
        }
        // --cpu-features changes the code the builders and the JIT target
        // generate, but not the kernel names: such entries are kept apart
        // ("+gfni,-avx512f" becomes "cpu-pgfni.mavx512f_").
        if (!codegen::CPUFeatureOptions.empty()) {
            std::string f;
            for (const char c : codegen::CPUFeatureOptions) {
                if (c == '+') f += 'p';
                else if (c == '-') f += 'm';
                else if (c == ',') f += '.';
                else if (isalnum(static_cast<unsigned char>(c)) || (c == '_') || (c == '.')) f += c;
            }
            p += "cpu-" + f + "_";
        }
        // Code instrumented for coverage holds addresses of this process: no
        // other process may load it, nor this one load code without counters.
        if (LLVM_UNLIKELY(!codegen::JITCoverageFile.empty())) {
            p += "jitcov" + std::to_string(getpid()) + "_";
        }
        if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
            emitTrace("Object cache prefix: " + p + "\n");
        }
        return p;
    }();
    return prefix;
}

const static auto SIGNATURE = "signature";

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief traceSourceTag
 *
 * Reports where a kernel's source tag comes from: the image defining the kernel's class, plus, for
 * kernels that call nested kernels, the tags of those kernels.
 ** ------------------------------------------------------------------------------------------------------------- */
static void traceSourceTag(const kernel::Kernel * const kernel, raw_ostream & trace) {
    using TypeId = kernel::Kernel::TypeId;
    const void * const vtable = *reinterpret_cast<const void * const *>(kernel);
    const bool hasSourceHash = !parabix::getImageSourceHash(vtable).empty();
    trace << "Source tag of " << kernel->getName() << ": " << kernel->getSourceTag()
          << " (" << (hasSourceHash ? "source hash" : "no source hash, build ID") << " of "
          << parabix::getImageName(vtable);
    const auto id = kernel->getTypeId();
    if (id == TypeId::Pipeline || id == TypeId::OptimizationBranch) {
        trace << ", with the tags of its nested kernels";
    }
    trace << ")\n";
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getSignature
 ** ------------------------------------------------------------------------------------------------------------- */
const MDString * getSignature(const llvm::Module * const M) {
    NamedMDNode * const sig = M->getNamedMetadata(SIGNATURE);
    if (sig) {
        assert ("empty metadata node" && sig->getNumOperands() > 0);
        assert ("metadata should contain precisely one node" && sig->getNumOperands() == 1);
        assert ("no signature payload" && sig->getOperand(0)->getNumOperands() == 1);
        return cast<MDString>(sig->getOperand(0)->getOperand(0));
    }
    return nullptr;
}

inline bool isNonMatchingSignature(const MDString * const received, const StringRef expected) {
    return expected.compare(received->getString()) != 0;
}

// Each .kernel file names the file (without its extension) that holds its object, in a
// single node.  That name is a hash of the unoptimized IR of the kernel and of whatever
// else shapes the code made of it (see recordIRHash), so that kernels of the same IR --
// a kernel before and after a change of source that does not change its IR -- share one
// object.  The levels the object was compiled at are in the object file: not part of the
// name, since one object is kept, which is replaced only when a run asks for a higher
// level; it then serves every .kernel file that names it.
const static auto OBJECT_NAME = "parabix.object";

// Each .kernel file records a hash of the IR its object was compiled from, taken right after
// generation (before any optimization), and the PARABIX_VERSION of the build that wrote it,
// as a single node holding the two strings.  Read only by -VerifyCache.
const static auto IR_HASH = "parabix.ir-hash";

using OptLevels = std::pair<unsigned, unsigned>;

static OptLevels requestedOptLevels() {
    return OptLevels{static_cast<unsigned>(codegen::OptLevel), static_cast<unsigned>(codegen::BackEndOptLevel)};
}

static bool atLeast(const OptLevels & a, const OptLevels & b) {
    return a.first >= b.first && a.second >= b.second;
}

// The name of the object of M; empty if M records none (an entry of an earlier format).
static std::string readObjectName(const Module * const M) {
    const NamedMDNode * const md = M->getNamedMetadata(OBJECT_NAME);
    if (md && md->getNumOperands() == 1 && md->getOperand(0)->getNumOperands() == 1) {
        if (const auto name = dyn_cast<MDString>(md->getOperand(0)->getOperand(0))) {
            // (used as a file name)
            const StringRef text = name->getString();
            if (!text.empty() && !text.contains('/')) return text.str();
        }
    }
    return std::string{};
}

// An object file ends with a trailer (of little-endian numbers): the levels it was compiled
// at, its size, and a hash of all of these.  The object and its levels are thus always
// replaced together, by one rename.  (After the object: its own offsets are unchanged.)
static constexpr char OBJECT_TRAILER_MAGIC[8] = {'P', 'X', 'O', 'B', 'J', 'T', 'R', 'L'};
static constexpr size_t OBJECT_TRAILER_SIZE = sizeof(OBJECT_TRAILER_MAGIC) + 4 + 4 + 8 + 8;

static void makeObjectTrailer(char * const out, const StringRef object, const OptLevels levels) {
    char * p = out;
    std::memcpy(p, OBJECT_TRAILER_MAGIC, sizeof(OBJECT_TRAILER_MAGIC)); p += sizeof(OBJECT_TRAILER_MAGIC);
    support::endian::write32le(p, levels.first); p += 4;
    support::endian::write32le(p, levels.second); p += 4;
    support::endian::write64le(p, object.size()); p += 8;
    support::endian::write64le(p, xxh3_64bits(object));
    support::endian::write64le(p, xxh3_64bits(StringRef(out, OBJECT_TRAILER_SIZE)));
}

// The object in an object file, without its trailer.
class CachedObjectBuffer final : public MemoryBuffer {
public:
    CachedObjectBuffer(std::unique_ptr<MemoryBuffer> file, const size_t size)
    : mFile(std::move(file)) {
        init(mFile->getBufferStart(), mFile->getBufferStart() + size, false);
    }
    StringRef getBufferIdentifier() const override { return mFile->getBufferIdentifier(); }
    BufferKind getBufferKind() const override { return mFile->getBufferKind(); }
private:
    const std::unique_ptr<MemoryBuffer> mFile;
};

// Reads the levels of an object file from its trailer; false if there is none, or if the
// trailer is not that of the object before it.
static bool readObjectTrailer(const StringRef file, OptLevels & levels) {
    if (file.size() <= OBJECT_TRAILER_SIZE) return false;
    const StringRef object = file.drop_back(OBJECT_TRAILER_SIZE);
    const char * const trailer = object.end() + sizeof(OBJECT_TRAILER_MAGIC);
    levels = OptLevels{support::endian::read32le(trailer), support::endian::read32le(trailer + 4)};
    char expected[OBJECT_TRAILER_SIZE];
    makeObjectTrailer(expected, object, levels);
    return std::memcmp(expected, object.end(), OBJECT_TRAILER_SIZE) == 0;
}

static const char * optLevelName(const unsigned level) {
    switch (static_cast<CodeGenOptLevel>(level)) {
        case CodeGenOptLevel::None: return "none";
        case CodeGenOptLevel::Less: return "less";
        case CodeGenOptLevel::Default: return "standard";
        case CodeGenOptLevel::Aggressive: return "aggressive";
    }
    return "unknown";
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief loadCachedObjectFile
 ** ------------------------------------------------------------------------------------------------------------- */
ParabixObjectCache::LoadResult ParabixObjectCache::loadCachedObjectFile(kernel::KernelBuilder & builder, kernel::Kernel * kernel,
                                                                        const bool acceptBundles) noexcept {
    return lookupCachedObjectFile(builder, kernel, builder.getContext(), acceptBundles);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief lookupCachedObjectFile
 *
 * Finds the entry for the kernel, parsing its .kernel file into C.
 ** ------------------------------------------------------------------------------------------------------------- */
ParabixObjectCache::LoadResult ParabixObjectCache::lookupCachedObjectFile(kernel::KernelBuilder & builder, kernel::Kernel * kernel, LLVMContext & C,
                                                                          const bool acceptBundles) noexcept {

    // No lock: see the header.  The trace of the lookup is collected and written in one piece.
    std::string traceText;
    raw_string_ostream trace(traceText);

    if (LLVM_UNLIKELY(codegen::UpdateObjectCache)) {
        if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
            trace << "Forcing recompilation (--update-object-cache): " << kernel->makeCacheName(builder)
                  << KERNEL_FILE_EXTENSION << "\n";
            emitTrace(trace.str());
        }
        return LoadResult{nullptr, nullptr};
    }

    const auto moduleId = kernel->makeCacheName(builder);
    if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
        traceSourceTag(kernel, trace);
    }
    // The user's cache first, then the system-wide one
    auto result = lookupCachedObjectFileIn(mCachePath, false, acceptBundles, moduleId, kernel, C, trace);
    if (result.second == nullptr && !mSystemCachePath.empty()) {
        result = lookupCachedObjectFileIn(mSystemCachePath, true, acceptBundles, moduleId, kernel, C, trace);
    }
    emitTrace(trace.str());
    return result;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief isTrustedSystemCacheFile
 *
 * The system-wide cache holds object code that every user runs, so its files (and directory) are used only if
 * they belong to root, or to the user running the program, and no one else can write them.
 ** ------------------------------------------------------------------------------------------------------------- */
static bool isTrustedSystemCacheFile(const char * const path) {
    struct stat st;
    if (::stat(path, &st) != 0) {
        return false;
    }
    return (st.st_uid == 0 || st.st_uid == ::geteuid()) && (st.st_mode & (S_IWGRP | S_IWOTH)) == 0;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief isTrustedSystemCacheDir
 *
 * A trusted directory, in directories that no one else can replace it in: each belongs to root or to the user,
 * and either no one else can write it or it has the sticky bit (as /tmp).
 ** ------------------------------------------------------------------------------------------------------------- */
static bool isTrustedSystemCacheDir(const StringRef dir) {
    Path real;
    if (sys::fs::real_path(dir, real) || !sys::fs::is_directory(real) || !isTrustedSystemCacheFile(real.c_str())) {
        return false;
    }
    for (StringRef ancestor = sys::path::parent_path(real); !ancestor.empty(); ancestor = sys::path::parent_path(ancestor)) {
        struct stat st;
        const std::string path = ancestor.str();
        if (::stat(path.c_str(), &st) != 0 || (st.st_uid != 0 && st.st_uid != ::geteuid())) {
            return false;
        }
        if ((st.st_mode & (S_IWGRP | S_IWOTH)) != 0 && (st.st_mode & S_ISVTX) == 0) {
            return false;
        }
        if (ancestor == sys::path::root_path(ancestor)) {
            break;
        }
    }
    return true;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief touchCacheFile
 *
 * Updates the modification time of a file, by which cachejanitord expires it, if it was last modified
 * --object-cache-touch-threshold seconds ago or more (a stat costs less than an update).  An object can be that
 * of several .kernel files, and is touched when used by way of any of them.
 ** ------------------------------------------------------------------------------------------------------------- */
static void touchCacheFile(const ParabixObjectCache::Path & fileName) {
    const std::string path = fileName.str().str();
    const auto access_time = currentTime();
    bool touch = codegen::ObjectCacheTouchThreshold == 0;
    if (!touch) {
        struct stat st;
        touch = ::stat(path.c_str(), &st) != 0
                || access_time - st.st_mtime >= static_cast<time_t>(codegen::ObjectCacheTouchThreshold);
    }
    if (touch) {
        // the file may be gone already (cachejanitord): not an error
        std::error_code ec;
        setLastWriteTime(path.c_str(), access_time, ec);
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief readObject
 *
 * Reads the object OBJECTNAME, compiled at the requested levels or higher (in both the front end and the back
 * end), from the user's cache or else the system-wide one (SYSTEMONLY: only that one, for its own .kernel files).
 * Returns null if there is none: the kernel is then compiled at the requested levels, and saveCachedObjectFile
 * replaces the object.
 ** ------------------------------------------------------------------------------------------------------------- */
std::unique_ptr<MemoryBuffer> ParabixObjectCache::readObject(const std::string & objectName, const StringRef moduleId,
                                                             const bool systemOnly, const bool acceptBundles,
                                                             OptLevels & levels, raw_ostream & trace) noexcept {
    const auto requested = requestedOptLevels();
    for (const bool system : {false, true}) {
        const Path & dir = system ? mSystemCachePath : mCachePath;
        if ((systemOnly && !system) || dir.empty()) continue;
        const char * const where = system ? " (system cache)" : "";
        Path fileName(dir);
        sys::path::append(fileName, objectName + OBJECT_FILE_EXTENSION);
        if (LLVM_UNLIKELY(system && !isTrustedSystemCacheFile(fileName.c_str()))) {
            if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
                trace << "Untrusted or missing cache file: " << fileName << "\n";
            }
            continue;
        }
        auto file = MemoryBuffer::getFile(fileName.c_str(), false, false, false);
        if (!file) {
            if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
                trace << "No object file" << where << ": " << objectName << OBJECT_FILE_EXTENSION << "\n";
            }
            continue;
        }
        if (LLVM_UNLIKELY(!readObjectTrailer((*file)->getBuffer(), levels))) {
            if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
                trace << "Invalid object file" << where << ": " << objectName << OBJECT_FILE_EXTENSION << "\n";
            }
            continue;
        }
        if (LLVM_UNLIKELY(!atLeast(levels, requested))) {
            if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
                trace << "Recompiling at a higher optimization level: " << moduleId << KERNEL_FILE_EXTENSION
                      << " (cached " << optLevelName(levels.first) << "/" << optLevelName(levels.second)
                      << ", requested " << optLevelName(requested.first) << "/" << optLevelName(requested.second) << ")\n";
            }
            continue;
        }
        const size_t size = (*file)->getBufferSize() - OBJECT_TRAILER_SIZE;
        auto object = std::make_unique<CachedObjectBuffer>(std::move(*file), size);
        if (LLVM_UNLIKELY(!acceptBundles && isObjectBundle(object->getMemBufferRef()))) {
            if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
                trace << "Object bundle not loaded (one object per module)" << where << ": " << moduleId
                      << KERNEL_FILE_EXTENSION << "\n";
            }
            continue;
        }
        if (!system) {
            touchCacheFile(fileName);
        }
        return object;
    }
    return nullptr;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief loadObjectOfSameIR
 ** ------------------------------------------------------------------------------------------------------------- */
std::unique_ptr<MemoryBuffer> ParabixObjectCache::loadObjectOfSameIR(const Module & M, const bool acceptBundles) noexcept {
    if (LLVM_UNLIKELY(codegen::UpdateObjectCache)) {
        return nullptr;
    }
    const auto objectName = readObjectName(&M);
    if (LLVM_UNLIKELY(objectName.empty())) {
        return nullptr;
    }
    std::string traceText;
    raw_string_ostream trace(traceText);
    OptLevels levels;
    auto object = readObject(objectName, M.getModuleIdentifier(), false, acceptBundles, levels, trace);
    if (object) {
        if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
            trace << "Object of the same IR: " << M.getModuleIdentifier() << KERNEL_FILE_EXTENSION
                  << " (" << optLevelName(levels.first) << "/" << optLevelName(levels.second) << ")\n";
        }
        writeKernelFile(M);
    }
    emitTrace(trace.str());
    return object;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief lookupCachedObjectFileIn
 *
 * Finds the entry for the kernel in the cache directory DIR: the user's, or the system-wide one (SYSTEM), which
 * is only read.
 ** ------------------------------------------------------------------------------------------------------------- */
ParabixObjectCache::LoadResult ParabixObjectCache::lookupCachedObjectFileIn(const Path & dir, const bool system, const bool acceptBundles,
                                                                            const std::string & moduleId,
                                                                            kernel::Kernel * kernel, LLVMContext & C,
                                                                            raw_ostream & trace) noexcept {
    const char * const where = system ? " (system cache)" : "";
    Path fileName(dir);
    sys::path::append(fileName, cacheFileStem(cachePrefix(), moduleId));
    fileName.append(KERNEL_FILE_EXTENSION);
    if (LLVM_UNLIKELY(system && sys::fs::exists(fileName) && !isTrustedSystemCacheFile(fileName.c_str()))) {
        if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
            trace << "Untrusted cache file (owner or permissions): " << fileName << "\n";
        }
        return LoadResult{nullptr, nullptr};
    }
    auto kernelBuffer = MemoryBuffer::getFile(fileName, false, false, false);
    if (kernelBuffer) {
        auto loadedFile = parseBitcodeFile((*kernelBuffer)->getMemBufferRef(), C);
        if (LLVM_LIKELY(loadedFile)) {

            std::unique_ptr<Module> H{std::move(*loadedFile)};
            // An entry not used (of another signature, compiled at lower levels, without
            // its object, ...) leaves the named struct types of its module in C, the
            // context in which the kernel is then compiled, which finds its state types
            // by name (Kernel::constructStateTypes): those of the entry (of the levels it
            // was compiled at) would be taken for its own.  The parse created all of the
            // module's identified types (the reader renames a type whose name is taken),
            // so their names are released.
            struct TypeNameRelease {
                Module * module;
                ~TypeNameRelease() {
                    if (module) for (StructType * t : module->getIdentifiedStructTypes()) t->setName("");
                }
            } release{H.get()};

            if (LLVM_UNLIKELY(kernel->hasSignature())) {
                const MDString * const sig = kernel::Kernel::readSignatureFromModule(H.get());
                assert ("signature is missing from kernel file: possible module naming conflict or change in the LLVM metadata storage policy?" && sig);
                if (LLVM_UNLIKELY(isNonMatchingSignature(sig, kernel->getSignature()))) {
                    if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
                        trace << "Mismatched signature in cache file: " << moduleId << KERNEL_FILE_EXTENSION << "\n"
                                 "Expected: " << kernel->getSignature() << "\n"
                                 "Loaded:   " << sig->getString() << "\n";
                    }
                    return LoadResult{nullptr, nullptr};
                }
            }
            // Its object, if compiled at the requested levels or higher, is used as is.
            const auto objectName = readObjectName(H.get());
            OptLevels cachedLevels;
            auto obj = objectName.empty() ? nullptr
                                          : readObject(objectName, moduleId, system, acceptBundles, cachedLevels, trace);
            if (LLVM_LIKELY(obj != nullptr)) {
                if (!system) {
                    touchCacheFile(fileName);
                }

                if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
                    trace << "Read cache file" << where << ": " << moduleId << KERNEL_FILE_EXTENSION
                          << " (" << optLevelName(cachedLevels.first) << "/" << optLevelName(cachedLevels.second) << ")\n";
                    if (LLVM_UNLIKELY(codegen::DebugOptionIsSet(codegen::VerifyCache) && !kernel->hasDeterministicCodeGeneration())) {
                        trace << "Not verified (nondeterministic code generation): " << cachePrefix() << moduleId
                              << KERNEL_FILE_EXTENSION << "\n";
                    }
                }

                release.module = nullptr;
                return std::make_pair(std::move(obj), std::move(H));
            }
        } else if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
            // (the error of the reader, which must be taken)
            consumeError(loadedFile.takeError());
            trace << "Failed to load cache file" << where << ": " << moduleId << KERNEL_FILE_EXTENSION << "\n";
        }
    } else if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
        trace << "No cache file" << where << ": " << moduleId << KERNEL_FILE_EXTENSION << "\n";
    }
    return LoadResult{nullptr, nullptr};
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief computeIRHash
 *
 * A SHA-1 of the printed module, less its name (and the source file name, which is the same): that holds the
 * source tag of the kernel, and is not part of the code.
 *
 * The suffix LLVM appends to make the name of a struct type unique within its LLVMContext (e.g. %Foo.3) depends
 * on whatever else that context holds, which varies from run to run.  So each struct type of the module is given
 * a new name wherever it occurs: that without the suffix, and the type's number among those whose names then
 * are the same, in order of occurrence.  Different names remain different, as they must: a module whose hash is
 * that of another gets its object.  Quoted strings, other than quoted names, are left alone.
 ** ------------------------------------------------------------------------------------------------------------- */
static std::string computeIRHash(const Module & M) {
    std::string ir;
    raw_string_ostream out(ir);
    M.print(out, nullptr);
    out.flush();

    StringMap<std::string> renamed; // as printed (without quotes, and with its escapes)
    for (const StructType * const type : M.getIdentifiedStructTypes()) {
        if (type->hasName()) {
            std::string name;
            raw_string_ostream escaped(name);
            printEscapedString(type->getName(), escaped);
            renamed.try_emplace(escaped.str());
        }
    }
    StringMap<unsigned> count;
    auto rename = [&](const StringRef name) -> StringRef {
        const auto f = renamed.find(name);
        if (f == renamed.end()) return StringRef{};
        if (f->second.empty()) {
            const StringRef digits = name.take_back(name.size() - std::min(name.size(), name.find_last_not_of("0123456789") + 1));
            StringRef base = name;
            if (!digits.empty() && digits.size() + 1 < name.size() && name[name.size() - digits.size() - 1] == '.') {
                base = name.drop_back(digits.size() + 1);
            }
            // (no printed name holds a '\1')
            f->second = (base + "\1" + Twine(count[base]++)).str();
        }
        return f->second;
    };
    auto isIdentChar = [](const char c) {
        return isAlnum(c) || c == '_' || c == '.' || c == '$' || c == '-';
    };

    std::string normal;
    normal.reserve(ir.size() + ir.size() / 16);
    const StringRef text(ir);
    size_t i = 0;
    while (text.substr(i).starts_with("; ModuleID = ") || text.substr(i).starts_with("source_filename = ")) {
        i = std::min(text.find('\n', i), text.size() - 1) + 1;
    }
    const size_t n = text.size();
    // the name (quoted or not) at i, less any quotes
    auto takeName = [&]() -> StringRef {
        size_t start = i, end;
        if (i < n && text[i] == '"') {
            start = i + 1;
            end = std::min(text.find('"', start), n);
            i = std::min(end + 1, n);
        } else {
            while (i < n && isIdentChar(text[i])) ++i;
            end = i;
        }
        return text.slice(start, end);
    };
    bool lineStart = true;
    while (i < n) {
        const char c = text[i];
        const size_t start = i;
        if (c == '%') {
            ++i;
        } else if (!(lineStart && (c == '"' || isIdentChar(c)))) {
            lineStart = (c == '\n');
            if (c == '"') {
                takeName(); // a string (a quote within one is printed as \22)
            } else {
                ++i;
            }
            normal.append(ir, start, i - start);
            continue;
        }
        // a name, or a label at the start of a line, which is a name without its %
        const StringRef name = takeName();
        const StringRef to = (c == '%' || (i < n && text[i] == ':')) ? rename(name) : StringRef{};
        if (to.empty()) {
            normal.append(ir, start, i - start);
        } else {
            if (c == '%') normal.push_back('%');
            normal.append(to.data(), to.size());
        }
        lineStart = false;
    }
    SHA1 hash;
    hash.update(normal);
    const auto digest = hash.final();
    return toHex(ArrayRef<uint8_t>(digest.data(), digest.size()), /*LowerCase=*/true);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief hostTarget
 *
 * The processor, and its features, that the JIT compiles for.  (Those of --cpu-features are in cachePrefix.)
 ** ------------------------------------------------------------------------------------------------------------- */
static const std::string & hostTarget() {
    static const std::string target = [] {
        std::string t = sys::getHostCPUName().str();
        #if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(19, 0, 0)
        StringMap<bool> features;
        sys::getHostCPUFeatures(features);
        #else
        const StringMap<bool> features = sys::getHostCPUFeatures();
        #endif
        std::vector<std::string> names;
        for (const auto & f : features) {
            if (f.second) names.push_back(f.first().str());
        }
        std::sort(names.begin(), names.end());
        for (const auto & name : names) {
            t += "," + name;
        }
        return t;
    }();
    return target;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief recordIRHash
 ** ------------------------------------------------------------------------------------------------------------- */
void ParabixObjectCache::recordIRHash(Module & M, const kernel::Kernel::SelectedOptimizationPasses & passes) {
    LLVMContext & C = M.getContext();
    const auto hash = computeIRHash(M);

    // All that shapes the object of a kernel, given its IR, but the optimization levels (see
    // OBJECT_NAME).  --trace, --ShowIR and the like turn the cache off.
    std::string key;
    raw_string_ostream out(key);
    out << "1\n" // the format of the object files, to be changed with it
        << hash << '\n' << mCompilerHash << '\n' << hostTarget() << "\npasses";
    for (const auto pass : passes) {
        out << ' ' << static_cast<unsigned>(pass);
    }
    // (the MCJIT backend selects instructions for a generic processor with the host's features)
    out << "\nmcjit " << codegen::UseMCJIT
        << "\ninliner " << codegen::EnableModuleInliner
        << "\nassertions " << codegen::AnyAssertionOptionIsSet()
        << "\nchunks " << codegen::PipelineChunkSize << '\n';
    const auto name = cachePrefix() + "obj-" + toHex(SHA1::hash(arrayRefFromStringRef(out.str())), true);

    auto record = [&](const char * const what, ArrayRef<Metadata *> ops) {
        NamedMDNode * const md = M.getOrInsertNamedMetadata(what);
        md->clearOperands();
        md->addOperand(MDNode::get(C, ops));
    };
    record(IR_HASH, {MDString::get(C, hash), MDString::get(C, PARABIX_VERSION)});
    record(OBJECT_NAME, {MDString::get(C, name)});

    // The object holds the source file name, which is by default the module's name: leave
    // out the source tag at its end, so that what is in an object is what its name stands for.
    const StringRef id = M.getModuleIdentifier();
    M.setSourceFileName(id.substr(0, id.rfind('_')));
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief loadCachedObjectFileForVerification
 ** ------------------------------------------------------------------------------------------------------------- */
ParabixObjectCache::VerificationEntry ParabixObjectCache::loadCachedObjectFileForVerification(kernel::KernelBuilder & builder, kernel::Kernel * kernel) noexcept {
    VerificationEntry entry;
    LLVMContext C;
    auto loaded = lookupCachedObjectFile(builder, kernel, C);
    if (loaded.second) {
        entry.Object = std::move(loaded.first);
        const NamedMDNode * const md = loaded.second->getNamedMetadata(IR_HASH);
        if (md && md->getNumOperands() == 1 && md->getOperand(0)->getNumOperands() == 2) {
            const MDNode * const node = md->getOperand(0);
            if (const auto hash = dyn_cast<MDString>(node->getOperand(0))) {
                entry.IRHash = hash->getString().str();
            }
            if (const auto writer = dyn_cast<MDString>(node->getOperand(1))) {
                entry.WrittenBy = writer->getString().str();
            }
        }
        // a module parsed from a file is named after it
        entry.FileName = loaded.second->getModuleIdentifier();
    }
    // the module must go before the context it lives in
    loaded.second.reset();
    return entry;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief verifyIRHash
 ** ------------------------------------------------------------------------------------------------------------- */
bool ParabixObjectCache::verifyIRHash(const kernel::Kernel * kernel, const Module & M, const VerificationEntry & entry) {
    // Called on compilation worker threads: write each trace line in one piece.
    auto trace = [&](StringRef what) {
        if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
            emitTrace((what + sys::path::filename(entry.FileName) + "\n").str());
        }
    };
    if (LLVM_UNLIKELY(entry.IRHash.empty())) {
        trace("Cannot verify (no IR hash recorded), recompiling: ");
        return false;
    }
    if (LLVM_LIKELY(computeIRHash(M) == entry.IRHash)) {
        trace("Verified cache file: ");
        return true;
    }

    // PARABIX_VERSION is "parabixgit-<commit>" as of configure time.
    auto commitOf = [](StringRef version) {
        const auto dash = version.rfind('-');
        return dash == StringRef::npos ? version : version.substr(dash + 1);
    };
    const StringRef writtenBy = entry.WrittenBy.empty() ? StringRef("unknown") : StringRef(entry.WrittenBy);
    const StringRef thisCommit = commitOf(PARABIX_VERSION);
    const StringRef thatCommit = commitOf(writtenBy);

    const void * const vtable = *reinterpret_cast<const void * const *>(kernel);
    const auto image = parabix::getImageName(vtable);
    const auto modules = parabix::getImageModules(vtable);
    const auto id = kernel->getTypeId();
    const bool callsKernels = (id == kernel::Kernel::TypeId::Pipeline || id == kernel::Kernel::TypeId::OptimizationBranch);

    std::string msg;
    raw_string_ostream out(msg);
    out << sys::path::filename(codegen::ProgramName) << " ERROR: object cache verification (-VerifyCache) failed for kernel " << kernel->getName() << "\n"
           "\n"
           "  cache entry: " << entry.FileName << "\n"
           "  written by:  " << writtenBy << " (revision at configure time); this is " << PARABIX_VERSION << "\n"
           "  source tag:  " << kernel->getSourceTag() << ", from the source hash of " << image << "\n"
           "\n"
           "The IR generated for this kernel now differs from the IR its cached object was compiled\n"
           "from, although both have the same cache name: something that shapes this kernel's code\n"
           "is missing from its cache key.  Either\n"
           "\n"
           "  - source outside the modules in the key changed, and code from it runs while this kernel\n"
           "    is generated.  The key covers these modules (all that " << image << " links, transitively):\n"
           "      " << (modules.empty() ? std::string("(none registered)") : modules) << "\n"
           "    Add the module holding that code to the DEPS of the target that builds " << image << ";\n";
    if (callsKernels) {
        out << "\n"
               "  - or, since this kernel calls nested kernels, a property of one of them that its code\n"
               "    depends on is missing from its source tag (see getSourceTag);\n";
    }
    out << "\n"
           "  - or a parameter or command-line option changes the generated IR without changing the\n"
           "    kernel's name or signature: record it in the name (the kernel's constructor, or\n"
           "    Kernel::annotateKernelNameWithDebugFlags) or in its signature.\n"
           "\n"
           "To narrow it down:\n"
           "\n";
    if (thatCommit != thisCommit) {
        out << "  1. List what changed since the entry was written, and look for files outside the\n"
               "     modules above:\n"
               "       git diff --stat " << thatCommit << " -- lib include tools\n";
    } else {
        out << "  1. The entry was written by a build configured at this same revision, so the change is\n"
               "     in uncommitted work or in commits made since configuring: look through git status\n"
               "     and git diff for files outside the modules above.\n";
    }
    out << "  2. If no source outside those modules changed, compare the command-line options of the\n"
           "     run that wrote the entry with this one's.\n"
           "  3. To see the difference itself, run with -enable-object-cache=0 -ShowUnoptimizedIR=new.ll,\n"
           "     build the writer's revision and run it the same way with -ShowUnoptimizedIR=old.ll,\n"
           "     then diff the definitions for " << kernel->getName() << ".\n"
           "\n"
           "Without -VerifyCache the entry is used as is; --update-object-cache recompiles it.\n";
    out.flush();
    // This runs on a compilation worker thread: exit() (as report_fatal_error's handlers call)
    // would run static destructors under the other threads' feet, so leave without them.
    const auto written = ::write(STDERR_FILENO, msg.data(), msg.size());
    (void)written;
    sys::RunInterruptHandlers();
    std::_Exit(EXIT_FAILURE);
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief writeCacheFileAtomically
 *
 * Writes to a uniquely-named temporary file in the same directory as finalPath, then renames it into
 * place. saveCachedObjectFile can run concurrently in unrelated processes that share this cache
 * directory (e.g. parallel test targets), and rename() on the same filesystem is atomic: a concurrent
 * loadCachedObjectFile() in another process only ever sees the old (or absent) file or the fully-written
 * new one, never a partially-written one. Writing straight to finalPath let a reader observe a torn
 * object file mid-write (e.g. "section header table goes past the end of the file", or missing symbols).
 ** ------------------------------------------------------------------------------------------------------------- */
static void writeCacheFileAtomically(const ParabixObjectCache::Path & finalPath, llvm::function_ref<void(raw_fd_ostream &)> write) {
    SmallString<256> tempPath;
    int tempFD;
    std::error_code EC = sys::fs::createUniqueFile(Twine(finalPath) + ".tmp-%%%%%%", tempFD, tempPath);
    if (LLVM_UNLIKELY(EC)) {
        SmallVector<char, 512> tmp;
        llvm::raw_svector_ostream msg(tmp);
        msg << "Could not create a temporary file for \""
            << finalPath.str()
            << "\" in object cache directory.\n\n"
            "Reason: " << EC.message() << "\n\n"
            "Rerun " << codegen::ProgramName << " with --enable-object-cache=0";
        report_fatal_error(Twine(msg.str()));
    }
    {
        raw_fd_ostream out(tempFD, true);
        write(out);
    }
    // The system-wide cache is read by all users
    if (LLVM_UNLIKELY(codegen::PrewarmSystemObjectCache)) {
        sys::fs::setPermissions(tempPath, sys::fs::all_read | sys::fs::owner_write);
    }
    EC = sys::fs::rename(tempPath, finalPath);
    if (LLVM_UNLIKELY(EC)) {
        sys::fs::remove(tempPath);
        SmallVector<char, 512> tmp;
        llvm::raw_svector_ostream msg(tmp);
        msg << "Could not finalize \""
            << finalPath.str()
            << "\" in object cache directory.\n\n"
            "Reason: " << EC.message() << "\n\n"
            "Rerun " << codegen::ProgramName << " with --enable-object-cache=0";
        report_fatal_error(Twine(msg.str()));
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief saveCachedObjectFile
 *
 * A new module has been compiled. If it is cacheable and no conflicting module exists, write it out.
 ** ------------------------------------------------------------------------------------------------------------- */
void ParabixObjectCache::saveCachedObjectFile(const Module & M, llvm::MemoryBufferRef Obj) noexcept {

    // No lock: see the header.

    const auto objectName = readObjectName(&M);
    if (LLVM_UNLIKELY(objectName.empty())) {
        report_fatal_error(Twine("object cache: no IR hash was recorded for ") + M.getModuleIdentifier());
    }
    const auto levels = requestedOptLevels();
    Path fileName(mCachePath);
    sys::path::append(fileName, objectName + OBJECT_FILE_EXTENSION);

    // Another process, or thread, may have written the object meanwhile, at higher levels:
    // it is kept.  (One written between this check and the rename can still be replaced by
    // one of lower levels, which costs a later run a compilation.)
    bool keep = false;
    if (LLVM_LIKELY(!codegen::UpdateObjectCache)) {
        OptLevels found;
        auto file = MemoryBuffer::getFile(fileName.c_str(), false, false, false);
        keep = file && readObjectTrailer((*file)->getBuffer(), found) && atLeast(found, levels)
            // (MCJIT cannot use a bundle, and replaces it)
            && isObjectBundle((*file)->getMemBufferRef()) == isObjectBundle(Obj);
    }
    if (LLVM_LIKELY(!keep)) {
        writeCacheFileAtomically(fileName, [&](raw_fd_ostream & out) {
            const StringRef object(Obj.getBufferStart(), Obj.getBufferSize());
            char trailer[OBJECT_TRAILER_SIZE];
            makeObjectTrailer(trailer, object, levels);
            out << object;
            out.write(trailer, OBJECT_TRAILER_SIZE);
        });
    }

    // After its object, so that a reader finds that of any .kernel file.
    writeKernelFile(M);

    if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
        std::string traceText;
        raw_string_ostream trace(traceText);
        trace << "Wrote cache file: " << M.getModuleIdentifier() << KERNEL_FILE_EXTENSION
              << " (" << optLevelName(levels.first) << "/" << optLevelName(levels.second) << ")\n";
        emitTrace(trace.str());
    }
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief writeKernelFile
 ** ------------------------------------------------------------------------------------------------------------- */
void ParabixObjectCache::writeKernelFile(const Module & M) noexcept {

    const auto & moduleId = M.getModuleIdentifier();

    Path fileName(mCachePath);
    sys::path::append(fileName, cacheFileStem(cachePrefix(), moduleId));
    fileName.append(KERNEL_FILE_EXTENSION);

    // Clone the function prototypes and metadata to minimize the size of the stored .kernel file.
    std::unique_ptr<Module> H(new Module(moduleId, M.getContext()));
    H->setTargetTriple(M.getTargetTriple());
    H->setDataLayout(M.getDataLayout());
//    for (const Function & f : M.getFunctionList()) {
//        if (f.hasExternalLinkage() && !f.empty()) {
//            Function::Create(f.getFunctionType(), Function::ExternalLinkage, f.getName(), H.get());
//        }
//    }
    for (const auto & og : M.named_metadata()) {
        NamedMDNode * const md = H->getOrInsertNamedMetadata(og.getName());
        const auto n = og.getNumOperands();
        for (unsigned i = 0; i < n; ++i) {
            md->addOperand(og.getOperand(i));
        }
    }

    writeCacheFileAtomically(fileName, [&](raw_fd_ostream & out) {
        WriteBitcodeToFile(*H, out);
    });
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief object bundles (see the header)
 ** ------------------------------------------------------------------------------------------------------------- */
static constexpr char OBJECT_BUNDLE_MAGIC[8] = {'P', 'X', 'O', 'B', 'J', 'B', 'D', 'L'};
static constexpr size_t OBJECT_BUNDLE_ALIGNMENT = 16;

static inline size_t alignBundleOffset(const size_t n) {
    return (n + OBJECT_BUNDLE_ALIGNMENT - 1) & ~(OBJECT_BUNDLE_ALIGNMENT - 1);
}

bool ParabixObjectCache::isObjectBundle(MemoryBufferRef Obj) {
    return Obj.getBufferSize() >= sizeof(OBJECT_BUNDLE_MAGIC) + 8
        && std::memcmp(Obj.getBufferStart(), OBJECT_BUNDLE_MAGIC, sizeof(OBJECT_BUNDLE_MAGIC)) == 0;
}

std::unique_ptr<MemoryBuffer> ParabixObjectCache::makeObjectBundle(ArrayRef<MemoryBufferRef> objects) {
    const size_t header = alignBundleOffset(sizeof(OBJECT_BUNDLE_MAGIC) + 8 + 8 * objects.size());
    size_t total = header;
    for (const auto & o : objects) {
        total = alignBundleOffset(total + o.getBufferSize());
    }
    auto bundle = WritableMemoryBuffer::getNewMemBuffer(total, "object bundle");
    char * const out = bundle->getBufferStart();
    std::memset(out, 0, total);
    std::memcpy(out, OBJECT_BUNDLE_MAGIC, sizeof(OBJECT_BUNDLE_MAGIC));
    support::endian::write64le(out + sizeof(OBJECT_BUNDLE_MAGIC), objects.size());
    size_t offset = header;
    for (size_t i = 0; i < objects.size(); ++i) {
        const auto n = objects[i].getBufferSize();
        support::endian::write64le(out + sizeof(OBJECT_BUNDLE_MAGIC) + 8 + 8 * i, n);
        std::memcpy(out + offset, objects[i].getBufferStart(), n);
        offset = alignBundleOffset(offset + n);
    }
    return bundle;
}

std::vector<std::unique_ptr<MemoryBuffer>> ParabixObjectCache::unbundleObjects(std::unique_ptr<MemoryBuffer> Obj) {
    std::vector<std::unique_ptr<MemoryBuffer>> objects;
    if (!isObjectBundle(Obj->getMemBufferRef())) {
        objects.push_back(std::move(Obj));
        return objects;
    }
    const char * const in = Obj->getBufferStart();
    const size_t size = Obj->getBufferSize();
    const uint64_t count = support::endian::read64le(in + sizeof(OBJECT_BUNDLE_MAGIC));
    const size_t header = sizeof(OBJECT_BUNDLE_MAGIC) + 8;
    if (count == 0 || count > (size - header) / 8) {
        return objects; // malformed
    }
    size_t offset = alignBundleOffset(header + 8 * count);
    for (uint64_t i = 0; i < count; ++i) {
        const uint64_t n = support::endian::read64le(in + header + 8 * i);
        if (offset > size || n > size - offset) {
            objects.clear();
            return objects; // malformed
        }
        // (a copy of its own: the JIT linker takes each object's buffer)
        objects.push_back(MemoryBuffer::getMemBufferCopy(StringRef(in + offset, n), Obj->getBufferIdentifier()));
        offset = alignBundleOffset(offset + n);
    }
    return objects;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief cachejanitordAppearsAlive
 *
 * A cheap, best-effort check for whether a cachejanitord is already running, to avoid
 * needlessly forking+exec'ing+daemonizing a redundant one. This is NOT airtight: two
 * processes launched close enough together can still both pass it before either's
 * daemon has actually relocked the pid file (see requiresCacheCleanUp's own fcntl-based
 * check, which is race-prone the same way -- the daemon's own internal lock is the only
 * thing that actually guarantees at most one janitor ever runs its cleanup loop). But
 * since ParabixObjectCache's constructor runs once per process, and this repo's test
 * suite launches many short-lived tool invocations in quick succession, this closes the
 * overwhelmingly common case: a prior janitor from an earlier invocation is still alive,
 * so nothing needs to be spawned at all.
 ** ------------------------------------------------------------------------------------------------------------- */
inline bool ParabixObjectCache::cachejanitordAppearsAlive() noexcept {
    std::ifstream in((fs::path{mCachePath.c_str()} / DAEMON_FILE).string());
    if (!in) return false;
    pid_t pid = 0;
    in >> pid;
    if (pid <= 0) return false;
    return kill(pid, 0) == 0;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief requiresCacheCleanUp
 ** ------------------------------------------------------------------------------------------------------------- */
inline bool ParabixObjectCache::requiresCacheCleanUp() noexcept {
    if (LLVM_UNLIKELY(mStartedCacheCleanupDaemon)) {
        return false;
    }
    if (cachejanitordAppearsAlive()) {
        return false;
    }
    // if we cannot lock the pid file then an earlier process
    // must have acquired it.
    return FileLock{fs::path{mCachePath.c_str()}}.locked();
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief initiateCacheCleanUp
 ** ------------------------------------------------------------------------------------------------------------- */
void ParabixObjectCache::initiateCacheCleanUp() noexcept {
    // The system-wide cache is filled when installing, and never expires.
    if (LLVM_UNLIKELY(codegen::PrewarmSystemObjectCache)) {
        return;
    }
    // Coverage runs each have a cache of their own, deleted after the run.
    if (LLVM_UNLIKELY(!codegen::JITCoverageFile.empty())) {
        return;
    }
    // The janitor installed with Parabix (or in the build tree), never one
    // found on the PATH; without one the cache is not cleaned up.
    const std::string janitorPath = codegen::findInstalledFile(codegen::InstallDir::Libexec, CACHE_JANITOR_FILE_NAME);
    if (janitorPath.empty()) {
        return;
    }
    if (LLVM_UNLIKELY(requiresCacheCleanUp())) {
        mStartedCacheCleanupDaemon = true;
        const auto pid = fork();
        if (pid == 0) {
            char * const cachePath = const_cast<char *>(mCachePath.c_str());
            char * args[3] = {const_cast<char *>(CACHE_JANITOR_FILE_NAME), cachePath, nullptr};
            if (execv(janitorPath.c_str(), args) < 0) {
                #ifndef NDEBUG
                SmallVector<char, 1024> tmp;
                raw_svector_ostream out(tmp);
                out << "failed to exec cache cleanup deamon \"" << janitorPath << "\"";
                perror(reinterpret_cast<const char *>(out.str().bytes().begin()));
                #endif
                exit(errno);
            }
        } else if (pid < 0) {
            #ifndef NDEBUG
            perror("failed to fork cache cleanup deamon process");
            #endif
        }
    }
}

#if 0
/** ------------------------------------------------------------------------------------------------------------- *
 * @brief getConfigPath
 ** ------------------------------------------------------------------------------------------------------------- */
inline Path getConfigPath() {
    // $HOME/.config/parabix/cache.cfg
    Path configPath;
    sys::path::home_directory(configPath);
    sys::path::append(configPath, ".config", "parabix");
    sys::fs::create_directories(configPath);
    sys::path::append(configPath, "cache.cfg");
    return configPath;
}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief loadCacheSettings
 ** ------------------------------------------------------------------------------------------------------------- */
inline size_t parseInt(const StringRef & str, const StringRef & label) {
    size_t value = 0;
    const auto result = std::from_chars(str.begin(), str.end(), value);
    if (result.ec != std::errc() || result.ptr != str.end()) {
        errs() << "configuration for " << label << " must be an integer";
        exit(-1);
    }
    return value;
}

#endif

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief loadCacheSettings
 ** ------------------------------------------------------------------------------------------------------------- */
inline void ParabixObjectCache::loadCacheSettings() noexcept {
    // An entry in use must not expire: it is touched at least once per
    // threshold, so the threshold is less than the expiry period.
    if (codegen::ObjectCacheTouchThreshold >= CACHE_ENTRY_EXPIRY_PERIOD) {
        report_fatal_error(Twine("--object-cache-touch-threshold must be less than ") + Twine(CACHE_ENTRY_EXPIRY_PERIOD)
                           + " seconds (the expiry period of the object cache)");
    }
    if (LLVM_UNLIKELY(codegen::PrewarmSystemObjectCache)) {
        // Compiling into the system-wide cache (when installing): it is the only one.
        const auto systemDir = codegen::getSystemObjectCacheDir();
        if (systemDir.empty()) {
            report_fatal_error("--prewarm-system-object-cache: there is no system-wide object cache");
        }
        mCachePath.assign(systemDir);
    } else if (codegen::ObjectCacheDir) {
        // The only cache: not the system-wide one.
        mCachePath.assign(codegen::ObjectCacheDir);
        // the cache cleanup daemon is handed this path; resolve it now
        sys::fs::make_absolute(mCachePath);
    } else {
        mCachePath.assign(codegen::getDefaultObjectCacheDir());
        const auto systemDir = codegen::getSystemObjectCacheDir();
        if (!systemDir.empty() && sys::fs::exists(systemDir)) {
            if (isTrustedSystemCacheDir(systemDir)) {
                mSystemCachePath.assign(systemDir);
            } else if (LLVM_UNLIKELY(codegen::TraceObjectCache)) {
                errs() << "Not using the untrusted system-wide object cache (owner or permissions): " << systemDir << "\n";
            }
        }
    }
    #if 0

    const auto configPath = getConfigPath();
    auto configFile = MemoryBuffer::getFile(configPath);

    // default: $HOME/.cache/parabix/
    sys::path::home_directory(mCachePath);
    sys::path::append(mCachePath, ".cache", "parabix");
    // default: 1 week
    mCacheExpirationDelay = CACHE_ENTRY_EXPIRY_PERIOD;

    if (LLVM_UNLIKELY(!!configFile)) {
        const StringRef config = (*configFile)->getBuffer();
        #define ASCII_WHITESPACE " \f\n\r\t\v"
        #define ASCII_WHITESPACE_OR_EQUALS (ASCII_WHITESPACE "+")
        size_t nameStart = 0;
        for (;;) {

            const auto nameEnd = config.find_first_of(ASCII_WHITESPACE_OR_EQUALS, nameStart);
            if (nameEnd == StringRef::npos) break;
            const auto afterEquals = config.find_first_of('=', nameEnd) + 1;
            if (LLVM_UNLIKELY(afterEquals == StringRef::npos)) break;
            const auto valueStart = config.find_first_not_of(ASCII_WHITESPACE, afterEquals);
            if (LLVM_UNLIKELY(valueStart == StringRef::npos)) break;
            const auto valueEnd = config.find_first_of(ASCII_WHITESPACE, valueStart);
            if (LLVM_UNLIKELY(valueEnd == StringRef::npos)) break;
            const auto name = config.slice(nameStart, nameEnd);
            const auto value = config.slice(valueStart, valueEnd);

            if (name.equals_lower("cachepath")) {
                mCachePath.assign(value);
            } else if (name.equals_lower("cachedayslimit")) {
                mCacheExpirationDelay = parseInt(value, "cachedayslimit");
            }
            // get the next name start
            nameStart = config.find_first_not_of(ASCII_WHITESPACE, valueEnd + 1);
        }
    }
    #endif

    const auto err = sys::fs::create_directories(mCachePath, true);
    if (LLVM_UNLIKELY(codegen::PrewarmSystemObjectCache && !err)) {
        sys::fs::setPermissions(mCachePath, sys::fs::all_read | sys::fs::all_exe | sys::fs::owner_write);
    }

    if (LLVM_UNLIKELY(err)) {
        std::string tmp;
        llvm::raw_string_ostream msg(tmp);
        msg << "Could not create object cache directory \""
            << mCachePath.str() << "\" with read/write permissions.\n\n"
            "Reason: " << err.message() << "\n\n"
            "Rerun " << codegen::ProgramName << " with --enable-object-cache=0";
        report_fatal_error(Twine(msg.str()));
    }

}

/** ------------------------------------------------------------------------------------------------------------- *
 * @brief saveCachePath
 ** ------------------------------------------------------------------------------------------------------------- */
inline void ParabixObjectCache::saveCacheSettings() noexcept {


}

ParabixObjectCache::ParabixObjectCache(const char * const compilerHash)
: mCompilerHash(compilerHash) {
    loadCacheSettings();
    initiateCacheCleanUp();
}
