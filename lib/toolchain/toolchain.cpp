/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <toolchain/toolchain.h>
#include <toolchain/filter_regex.h>
#include <toolchain/host_cpus.h>
#include <ucd/core/UCD_Config.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/FileSystem.h>
#include <llvm/Support/Path.h>
#include <llvm/TargetParser/Host.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/Signals.h>
#include <llvm/ADT/SmallVector.h>
#include <unistd.h>
#include <cstdio>
#include <llvm/ADT/StringRef.h>
#include <llvm/ADT/StringExtras.h>
#include <boost/interprocess/mapped_region.hpp>
#include <mutex>
#include <thread>
#include <cstdlib>
#include <map>
#include <set>

#if defined(PARABIX_ARM_TARGET)
#include <llvm/TargetParser/AArch64TargetParser.h>
#include <arm_sve.h>
#endif

using namespace llvm;

#ifndef NDEBUG
#define IN_DEBUG_MODE true
#else
#define IN_DEBUG_MODE false
#endif

// #define FORCE_ASSERTIONS

// #define DISABLE_OBJECT_CACHE

namespace codegen {

llvm::StringMap<bool> GetFeatureNames() {
    StringMap<bool> features;
#if LLVM_VERSION_INTEGER < LLVM_VERSION_CODE(19, 0, 0)
    if (!sys::getHostCPUFeatures(features)) {
#ifdef PARABIX_ARM_TARGET
        std::vector<StringRef> extNames;
            auto info = llvm::AArch64::parseCpu(sys::getHostCPUName());
            if (info) {
                llvm::AArch64::getExtensionFeatures(info->Arch.DefaultExts | info->DefaultExtensions, extNames);
            }
        for (const auto eName : extNames) {
            //llvm::errs() << "Extension: " << eName << "\n";
            if (eName.size() > 1) {
                char op = eName[0];
                if (op == '+' || op == '-') {
                    features[eName.drop_front(1)] = (op == '+');
                }
            }
        }
#else
        llvm::report_fatal_error(
            "codegen::GetFeatureNames() failed to get host CPU features");
#endif
    }
#else
    features = sys::getHostCPUFeatures();
#endif
    ApplyCPUFeatureOptions(features);
    return features;
}

void ApplyCPUFeatureOptions(llvm::StringMap<bool> & features) {
    // Parse a list of feature options basically like "mattrs", comma-separated +X or -X strings, adding them to the map
    // with true/false depending on whether they are +/-. That is, "+sse,-bmi" would map to "sse"=true, "bmi"=false.
    if (!CPUFeatureOptions.empty()) {
        llvm::StringRef ref(CPUFeatureOptions);
        while (!ref.empty()) {
            llvm::StringRef raw;
            std::tie(raw, ref) = ref.split(',');
            std::string feature = raw.trim().lower();
            if (feature.size() > 1) {
                char op = feature[0];
                if (op == '+' || op == '-') {
                    features[feature.substr(1)] = (op == '+');
                }
            }
        }
    }
}

FeatureSet MapFeatureNames(llvm::StringMap<bool> const &namedFeatures) {
    FeatureSet featureSet;

    StringMap<Feature> namesToFeatures = {
#ifdef PARABIX_X86_TARGET
        {"ssse3", Feature::SSSE3},
        {"avx", Feature::AVX},
        {"avx2", Feature::AVX2},
        // if (HasAVX || HasAVX2)...
        {"bmi", Feature::AVX_BMI},
        {"bmi2", Feature::AVX_BMI2},
        // if (HasAVX512F)...
        {"avx512f", Feature::AVX512F},
        {"avx512cd", Feature::AVX512_CD},
        {"avx512bw", Feature::AVX512_BW},
        {"avx512dq", Feature::AVX512_DQ},
        {"avx512vl", Feature::AVX512_VL},
        // AVX512_VBMI, AVX512_VBMI2 and AVX512_VPOPCNTDQ  have not been tested as we
        //did not have hardware support. It should work in theory (tm)
        {"avx512vbmi", Feature::AVX512_VBMI},
        {"avx512vbmi2", Feature::AVX512_VBMI2},
        {"avx512vpopcntdq", Feature::AVX512_VPOPCNTDQ},
        {"avx512bitalg", Feature::AVX512_BITALG},
        {"gfni", Feature::GFNI},
#elif defined(PARABIX_ARM_TARGET)
        {"sve", Feature::SVE},
        {"sve2", Feature::SVE2},
#endif
    };

    // Translate feature list to bit flags
    for (auto const &f : namedFeatures) {
        auto found = namesToFeatures.find(f.first());
        if (f.second && found != namesToFeatures.end()) {
            featureSet.set((size_t)found->second);
        }
    }

    return featureSet;
}

unsigned DefaultBlockSizeForFeatures(const FeatureSet &featureSet) {
#if defined(PARABIX_X86_TARGET)
    if (featureSet.test((size_t)Feature::AVX512F)) {
        return 512;
    } else if (featureSet.test((size_t)Feature::AVX2)) {
        return 256;
    } else {
        return 128;
    }
#elif defined(PARABIX_ARM_TARGET)
    if (featureSet.test((size_t)Feature::SVE)) {
        return HostSVEBitWidth();
    }
    return 128;
#else
    return 64;
#endif
}

// The shared option categories are defined in option_help.cpp.

static cl::bits<InfoFlags>
JIT_InfoFlags(cl::desc("JIT Info Flags"),
              cl::values(clEnumVal(PrintKernelSizes, "Write kernel state object size in bytes to stderr."),
                         clEnumVal(PrintPipelineGraph, "Write PipelineKernel graph in dot file format to stderr.")),
              cl::cat(JIT_InfoOptions));

// The DebugFlags, each in the category of its purpose (DebugOptionIsSet tests them all).
static cl::bits<DebugFlags>
CheckFlags(cl::desc("Checks and debugging aids"),
    cl::values(clEnumVal(EnableAsserts, "Enable the default assertions in the generated code (--asserts=default)."),
               clEnumVal(EnableStreamSetAsserts, "Enable the assertions on streamset I/O (--asserts=streams)."),
               clEnumVal(EnablePipelineAsserts, "Enable the assertions of pipelines (--asserts=pipeline)."),
               clEnumVal(EnableMProtect, "Use mprotect to cause a write fault when erroneously "
                                                  "overwriting kernel state / stream space."),
               clEnumVal(VerifyIR, "Run the IR verification pass."),
               clEnumVal(SerializeThreads, "Force segment threads to run sequentially.")),
    cl::cat(DebuggingOptions));

static cl::bits<AssertionCase>
AssertOption("asserts", cl::CommaSeparated,
    cl::desc("Assertions to compile into the generated code (a comma-separated list):"),
    cl::values(clEnumValN(PipelineAsserts, "pipeline", "item counts, synchronization, termination and buffer growth"),
               clEnumValN(StreamAsserts, "streams", "stream indices, and accesses within stream set memory"),
               clEnumValN(KernelAsserts, "kernels", "kernel state objects, and conditions of particular kernels"),
               clEnumValN(ValueAsserts, "values", "divisors, shift amounts, bit positions and vector element indices"),
               clEnumValN(SystemAsserts, "system", "allocation, mapping, and block memory and I/O calls"),
               clEnumValN(AddressAsserts, "address", "null pointers and stack bounds, at each load and store"),
               clEnumValN(AlignAsserts, "align", "alignment, at each aligned load and store"),
               clEnumValN(DefaultAsserts, "default", "all of these but address and align (as -EnableAsserts)"),
               clEnumValN(AllAsserts, "all", "all of these")),
    cl::cat(DebuggingOptions));

static cl::bits<DebugFlags>
PipelineFlags(cl::desc("Pipeline features to disable"),
    cl::values(clEnumVal(DisableThreadLocalStreamSets, "Disable use of thread-local memory for streamsets within the same partition."),
               clEnumVal(DisableCacheAlignedKernelStructs, "Disable cache alignment of kernel state memory."),
               clEnumVal(DisableInOutAttributes, "Disable In/Out attributes for streamset data buffers.")),
    cl::cat(PipelineOptions));

static cl::bits<DebugFlags>
CodeGenFlags(cl::desc("Code generation features to disable"),
    cl::values(clEnumVal(DisableIndirectBranch, "Disable use of indirect branches in kernel code.")),
    cl::cat(CodeGenOptions));

static cl::bits<DebugFlags>
CacheFlags(cl::desc("Object cache checks"),
    cl::values(clEnumVal(ForcePipelineRecompilation, "Disable object cache lookup for any PipelineKernel."),
               clEnumVal(VerifyCache, "On an object cache hit, regenerate the kernel's IR anyway and check that it matches "
                                               "the IR the cached object was compiled from, reporting any dependency missing "
                                               "from the kernel's cache key.")),
    cl::cat(ObjectCacheOptions), cl::Hidden);

static bool kernelFlagIsSet(const DebugFlags flag) {
    return CheckFlags.isSet(flag) || PipelineFlags.isSet(flag) || CodeGenFlags.isSet(flag) || CacheFlags.isSet(flag);
}

static unsigned kernelFlagBits() {
    return CheckFlags.getBits() | PipelineFlags.getBits() | CodeGenFlags.getBits() | CacheFlags.getBits();
}

static cl::bits<StatisticsFlags>
StatisticsOptions(cl::desc("Statistics gathering options"), 
             cl::values(clEnumVal(EnableCycleCounter, "Count and report CPU cycles per kernel."),
                        clEnumVal(GenerateTransferredItemCountHistogram, "Generate a histogram CSV of each non-Fixed port detailing "
                                                                         "the transfered item count per executed stride."),
                        clEnumVal(GenerateDeferredItemCountHistogram, "Generate a histogram CSV of each deferred port detailing "
                                                                      "the difference between the deferred and total item count "
                                                                      "per executed stride."),
                        #ifdef ENABLE_PAPI
                        clEnumVal(DisplayPAPICounterThreadTotalsOnly, "Disable per-kernel PAPI counters when given a valid PapiCounters list."),
                        #endif
                        clEnumVal(EnableBlockingIOCounter, "Count and report the number of blocked kernel "
                                                           "executions due to insufficient data/space of a "
                                                           "particular stream."),
                        clEnumVal(TraceCounts, "Trace kernel processed, consumed and produced item counts."),
                        clEnumVal(TraceDynamicBuffers, "Trace dynamic buffer allocations and deallocations."),
                        clEnumVal(TraceDynamicMultithreading, "Trace dynamic multithreading thread count state."),
                        clEnumVal(TraceBlockedIO, "Trace kernels prevented from processing any strides "
                                                  "due to insufficient input items / output space."),
                        clEnumVal(TraceStridesPerSegment, "Trace number of strides executed over segments."),
                        clEnumVal(TraceProducedItemCounts, "Trace produced item count deltas over segments."),
                        clEnumVal(TraceUnconsumedItemCounts, "Trace unconsumed item counts over segments.")),
             cl::cat(InstrumentationOptions));

std::string ShowIROption = OmittedOption;
static cl::opt<std::string, true> IROutputOption("ShowIR", cl::location(ShowIROption), cl::ValueOptional,
  cl::desc("Print optimized LLVM IR to stderr (by omitting =<filename>) or a file"),
  cl::value_desc("filename"), cl::cat(JIT_InfoOptions));


std::string ShowUnoptimizedIROption = OmittedOption;
static cl::opt<std::string, true> UnoptimizedIROutputOption("ShowUnoptimizedIR", cl::location(ShowUnoptimizedIROption), cl::ValueOptional,
  cl::desc("Print generated LLVM IR to stderr (by omitting =<filename>) or a file"),
  cl::value_desc("filename"), cl::cat(JIT_InfoOptions));


std::string ShowIRFilter = "";
static cl::opt<std::string, true> ToShowIRFilerOption("ToShow", cl::location(ShowIRFilter), cl::ValueOptional,
  cl::desc("Regex filter to choose which kernels to display when showing LLVM IR"),
  cl::value_desc("regex"), cl::cat(JIT_InfoOptions));

Regex compileFilterRegex(StringRef pattern, StringRef optionName) {
    Regex re(pattern);
    std::string error;
    if (LLVM_UNLIKELY(!re.isValid(error))) {
        // Kernels are compiled on several threads: the first to get here
        // reports the error and exits, the others wait (never unlocked).
        // _Exit: static destructors would run under the other threads.
        static std::mutex reporting;
        reporting.lock();
        errs() << "Invalid regular expression for -" << optionName << ": " << pattern << " (" << error << ")\n";
        std::_Exit(EXIT_FAILURE);
    }
    return re;
}


std::string ThreadLocalPermittedOptions = "";
static cl::opt<std::string, true> optThreadLocalPermittedOption("permitted-thread-local-streamsets", cl::location(ThreadLocalPermittedOptions), cl::ValueOptional,
  cl::desc("Comma delimited list of which streamsets to permit to be thread local (default=all)"),
  cl::value_desc("streamsets"), cl::cat(PipelineOptions));

std::string PreserveAllStreamSetDataOptions = "";
static cl::opt<std::string, true> optPreserveAllStreamSetDataOption("preserve-all-streamset-data", cl::location(PreserveAllStreamSetDataOptions), cl::ValueOptional,
  cl::desc("Comma delimited list of the streamsets (numbers or ranges) whose buffers keep all their data"),
  cl::value_desc("streamsets"), cl::cat(PipelineOptions));

std::string DoubleStreamSetSizeOptions = "";
static cl::opt<std::string, true> optDoubleStreamSetSizeOptions("double-streamset-size", cl::location(DoubleStreamSetSizeOptions), cl::ValueOptional,
  cl::desc("Comma delimited list of the streamsets (numbers or ranges) whose buffers are made twice as large"),
  cl::value_desc("streamsets"), cl::cat(PipelineOptions));

std::string CPUFeatureOptions = "";
static cl::opt<std::string, true> optCPUFeatureOptions("cpu-features", cl::location(CPUFeatureOptions), cl::ValueOptional,
  cl::desc("Comma delimited list of CPU features to enable or disable (+gfni,-avx512f): for the JIT target and the IDISA builder"),
  cl::value_desc("attrs"), cl::cat(CodeGenOptions));

bool UseI64Builder = false;
static cl::opt<bool, true> optUseI64Builder("i64-builder", cl::location(UseI64Builder),
  cl::desc("Force fallback (scalar) path even at larger bit block size"), cl::cat(CodeGenOptions));

#ifdef ENABLE_PAPI
std::string PapiCounterOptions = OmittedOption;
static cl::opt<std::string, true> clPapiCounterOptions("PapiCounters", cl::location(PapiCounterOptions), cl::ValueOptional,
                                                       cl::desc("Comma delimited list of PAPI event names (run papi_avail for options)"),
                                                       cl::value_desc("comma delimited list"), cl::cat(InstrumentationOptions));
#endif

std::string ShowASMOption = OmittedOption;
static cl::opt<std::string, true> ASMOutputFilenameOption("ShowASM", cl::location(ShowASMOption), cl::ValueOptional,
  cl::desc("Print generated assembly code to stderr (by omitting =<filename>) or a file"),
  cl::value_desc("filename"), cl::cat(JIT_InfoOptions));

// Enable Debug Options to be specified on the command line

static cl::opt<CodeGenOptLevel, true>
OptimizationLevel("optimization-level", cl::location(OptLevel), cl::init(CodeGenOptLevel::None), cl::desc("Set the front-end optimization level:"),
                  cl::values(clEnumValN(CodeGenOptLevel::None, "none", "no optimizations (default)"),
                             clEnumValN(CodeGenOptLevel::Less, "less", "trivial optimizations"),
                             clEnumValN(CodeGenOptLevel::Default, "standard", "standard optimizations"),
                             clEnumValN(CodeGenOptLevel::Aggressive, "aggressive", "aggressive optimizations")), cl::cat(CodeGenOptions));
static cl::opt<CodeGenOptLevel, true>
BackEndOptOption("backend-optimization-level", cl::location(BackEndOptLevel), cl::init(CodeGenOptLevel::Default), cl::desc("Set the back-end optimization level:"),
                  cl::values(clEnumValN(CodeGenOptLevel::None, "none", "no optimizations"),
                             clEnumValN(CodeGenOptLevel::Less, "less", "trivial optimizations"),
                             clEnumValN(CodeGenOptLevel::Default, "standard", "standard optimizations (default)"),
                             clEnumValN(CodeGenOptLevel::Aggressive, "aggressive", "aggressive optimizations")), cl::cat(CodeGenOptions));

PipelineCompilationModeOptions PipelineCompilationMode = PipelineCompilationModeOptions::DefaultFast;

static cl::opt<PipelineCompilationModeOptions, true>
PipelineCompilationModeOption("pipeline-optimization-level", cl::location(PipelineCompilationMode),
                  cl::init(PipelineCompilationModeOptions::DefaultFast),
                  cl::desc("Set the pipeline optimization level:"),
                  cl::values(clEnumValN(PipelineCompilationModeOptions::DefaultFast, "fast", "minimal analysis(default)"),
                             clEnumValN(PipelineCompilationModeOptions::Expensive, "aggressive", "full analysis")), cl::cat(PipelineOptions));

CircularBufferImplOptions CircularBufferImpl = CircularBufferImplOptions::Default;
static cl::opt<CircularBufferImplOptions, true>
CircularBufferImplOption("CircularBufferImpl", cl::location(CircularBufferImpl),
                  cl::init(CircularBufferImplOptions::Default),
                  cl::desc("Set how circular stream buffers are built:"),
                  cl::values(clEnumValN(CircularBufferImplOptions::Default, "default", "Mach vm_remap on macOS, memfd elsewhere (default)"),
                             clEnumValN(CircularBufferImplOptions::Memfd, "memfd", "memfd mapping (a temp file in /tmp on macOS)")), cl::cat(PipelineOptions));

unsigned CircularBufferPoolMiB = 64;
static cl::opt<unsigned, true> CircularBufferPoolOption("CircularBufferPool", cl::location(CircularBufferPoolMiB), cl::init(64),
                                                   cl::desc("MiB of released circular buffers kept for reuse by later pipeline runs "
                                                            "(0 = unmap each buffer when released)."), cl::cat(PipelineOptions));

bool PoisonReusedBuffers = false;
static cl::opt<bool, true> PoisonReusedBuffersOption("PoisonReusedBuffers", cl::location(PoisonReusedBuffers), cl::init(false),
                                                   cl::desc("Fill each circular buffer taken from the reuse pool with 0xA5 instead "
                                                            "of zeros (finds code that reads data no kernel wrote)."), cl::cat(DebuggingOptions));

static cl::opt<bool, true> EnableObjectCacheOption("enable-object-cache", cl::location(EnableObjectCache), cl::init(true),
                                                   cl::desc("Enable object caching"), cl::cat(ObjectCacheOptions));

bool UpdateObjectCache = false;
static cl::opt<bool, true> UpdateObjectCacheOption("update-object-cache", cl::location(UpdateObjectCache), cl::init(false),
                                                   cl::desc("Force existing object cache entries to be recompiled and replaced, "
                                                            "rather than reused. (Entries compiled at a lower --optimization-level "
                                                            "or --backend-optimization-level than requested are replaced anyway.)"), cl::cat(ObjectCacheOptions));

static cl::opt<bool, true> EnableModuleInlinerOption("enable-kernel-module-inliner", cl::location(EnableModuleInliner), cl::init(false),
                                                   cl::desc("Run a whole-module inliner pass over each kernel's IR before object generation."), cl::cat(CodeGenOptions));

std::string JITSymbolMapFile;
static cl::opt<std::string, true> JITSymbolMapFileOption("jit-symbol-map", cl::location(JITSymbolMapFile), cl::init(""),
                                                   cl::desc("Write the address, size and name of each symbol of the JIT-linked code "
                                                            "(compiled or loaded from the object cache) to this file, to name the "
                                                            "frames of JIT code in a debugger's backtrace (they carry no debug information)."),
                                                   cl::cat(CodeGenOptions));

// The file to write the branch edges taken by the generated code to (doc/coverage.md).  An
// environment variable, not an option: a test driver sets it for whatever tool it runs.
const std::string JITCoverageFile = [] {
    const char * const file = std::getenv("PARABIX_JIT_COVERAGE_FILE");
    return std::string(file ? file : "");
}();

static cl::opt<bool, true> TraceObjectCacheOption("trace-object-cache", cl::location(TraceObjectCache), cl::init(false),
                                                   cl::desc("Trace object cache retrieval."), cl::cat(ObjectCacheOptions));

static cl::opt<std::string> ObjectCacheDirOption("object-cache-dir", cl::init(""),
                                                 cl::desc("Path to the object cache directory (the only one used: "
                                                          "not the system-wide one)"), cl::cat(ObjectCacheOptions));

bool PrewarmSystemObjectCache = false;
static cl::opt<bool, true> PrewarmSystemObjectCacheOption("prewarm-system-object-cache", cl::location(PrewarmSystemObjectCache), cl::init(false),
                                                          cl::desc("Compile into the system-wide object cache, read by all users "
                                                                   "(done when installing, by share/parabix/prewarm.sh)."),
                                                          cl::cat(ObjectCacheOptions), cl::Hidden);

unsigned ObjectCacheTouchThreshold = 3600;
static cl::opt<unsigned, true> ObjectCacheTouchThresholdOption("object-cache-touch-threshold", cl::location(ObjectCacheTouchThreshold),
                                                               cl::init(3600),
                                                               cl::desc("Seconds: an object cache entry that is used has its modification "
                                                                        "times (by which cachejanitord expires entries a week after their "
                                                                        "last use) updated only if one of its files was last modified at "
                                                                        "least this long ago (0: on every use). Less than a week."),
                                                               cl::value_desc("seconds"), cl::cat(ObjectCacheOptions), cl::Hidden);

std::string ObjectCacheSalt;
static cl::opt<std::string, true> ObjectCacheSaltOption("object-cache-salt", cl::location(ObjectCacheSalt), cl::init(""),
                                                        cl::desc("Extra string added to the key of every object cache entry, so that "
                                                                 "experimental builds or settings get their own entries rather than "
                                                                 "reusing (or overwriting) the normal ones. Letters, digits, '.', '_' "
                                                                 "and '-' only."), cl::cat(ObjectCacheOptions));

// The custom allocator keeps persistent, long-lived exec/data slab pools rather than
// allocating a small dedicated region per compiled object as LLVM's default in-process
// memory manager does. That's a deliberate linking-speed optimization, but from LLVM 20,
// where JITLink began emitting Mach-O compact-unwind info, it can place exec and data
// content too far apart for that info's 32-bit deltas, so it defaults to off there;
// LLVM < 20 is unaffected and defaults to on.
static cl::opt<bool, true> UseCustomJITMemoryManagerOption("use-custom-jit-memory-manager", cl::location(UseCustomJITMemoryManager),
    #if LLVM_VERSION_INTEGER >= LLVM_VERSION_CODE(20, 0, 0)
    cl::init(false),
    #else
    cl::init(true),
    #endif
    cl::desc("Use the custom slab-based JIT memory manager instead of LLVM's default in-process memory manager."),
    cl::cat(CodeGenOptions));

unsigned CompileThreads;
static cl::opt<unsigned, true>
CompileThreadsOption("compile-threads", cl::location(CompileThreads), cl::init(0),
                     cl::desc("Maximum number of threads used for JIT compilation (0: the usable CPUs, at most 8)."),
                     cl::value_desc("integer"), cl::cat(CodeGenOptions));

bool UseMCJIT = false;
static cl::opt<bool, true> UseMCJITOption("use-mcjit", cl::location(UseMCJIT), cl::init(false),
    cl::desc("Use classic single-threaded MCJIT instead of the default multi-threaded ORC JIT backend."),
    cl::cat(CodeGenOptions));

bool EnableDynamicMultithreading;
static cl::opt<bool, true> EnableDynamicMultithreadingOption("dynamic-multithreading", cl::location(EnableDynamicMultithreading), cl::init(false),
                                                   cl::desc("Vary the number of threads running the pipeline while it runs, from 2 to --thread-num (not with phase boundaries)."), cl::cat(PipelineOptions));

float DynamicMultithreadingAddThreshold;
static cl::opt<float, true> DynamicMultithreadingAddThresholdOption("dynamic-multithreading-add-threshold", cl::location(DynamicMultithreadingAddThreshold), cl::init(10.0),
                                                   cl::desc("With --dynamic-multithreading, the threshold (percent) for adding a thread."), cl::cat(PipelineOptions));

float DynamicMultithreadingRemoveThreshold;
static cl::opt<float, true> DynamicMultithreadingRemoveThresholdOption("dynamic-multithreading-remove-threshold", cl::location(DynamicMultithreadingRemoveThreshold), cl::init(15.0),
                                                   cl::desc("With --dynamic-multithreading, the threshold (percent) for removing a thread."), cl::cat(PipelineOptions));

size_t DynamicMultithreadingPeriod;
static cl::opt<size_t, true> DynamicMultithreadingPeriodOption("dynamic-multithreading-period", cl::location(DynamicMultithreadingPeriod), cl::init(100),
                                                   cl::desc("With --dynamic-multithreading, the number of segments between adjustments."), cl::cat(PipelineOptions));

static cl::opt<int, true> FreeCallBisectOption("free-bisect-value", cl::location(FreeCallBisectLimit), cl::init(-1),
                                                    cl::desc("The number of free calls to allow in bisecting"), cl::cat(DebuggingOptions));

static cl::opt<unsigned, true> BlockSizeOption("BlockSize", cl::location(BlockSize), cl::init(0),
                                          cl::desc("Specify a block size (defaults to widest SIMD register width in bits)."), cl::cat(CodeGenOptions));


const unsigned DefaultSegmentSize = 16384;
static cl::opt<unsigned, true> SegmentSizeOption("segment-size", cl::location(SegmentSize),
                                               cl::init(DefaultSegmentSize),
                                               cl::desc("Expected amount of input data to process per segment"), cl::value_desc("positive integer"), cl::cat(ExecutionOptions));

static cl::opt<unsigned, true> BufferSegmentsOption("buffer-segments", cl::location(BufferSegments), cl::init(1),
                                               cl::desc("Number of segments of data each pipeline buffer holds"), cl::value_desc("positive integer"), cl::cat(PipelineOptions));

static cl::opt<unsigned, true> PhaseSegmentLimitOption("phase-segment-limit", cl::location(PhaseSegmentLimit), cl::init(100),
                                               cl::desc("In a pipeline with phase boundaries, the number of segments a thread may process in a phase "
                                                        "before moving to the next one, and the number of segments buffered between phases"),
                                               cl::value_desc("positive integer"), cl::cat(PipelineOptions));

unsigned PipelineChunkSize = 0;
static cl::opt<unsigned, true> PipelineChunkSizeOption("pipeline-chunk-size", cl::location(PipelineChunkSize), cl::init(10000),
                                               cl::desc("Compile the compute function of a pipeline as functions of about this many instructions, "
                                                        "each a run of consecutive partitions (0: one function; "
                                                        "doc/working/split-pipeline-compilation.md)"),
                                               cl::value_desc("instructions"), cl::cat(PipelineOptions));

unsigned MaxSegmentStridesFactor = 4;
static cl::opt<unsigned, true> MaxSegmentStridesFactorOption("max-segment-strides-factor", cl::location(MaxSegmentStridesFactor), cl::init(4),
                                               cl::desc("Bound the strides a partition root with inputs takes in one segment to this many "
                                                        "times its expected strides per segment, leaving the rest to later segments "
                                                        "(0: no bound; doc/normalization.md §6)"),
                                               cl::value_desc("factor"), cl::cat(PipelineOptions));

static cl::opt<unsigned, true> PhaseClaimSegmentsOption("phase-claim-segments", cl::location(PhaseClaimSegments), cl::init(4),
                                               cl::desc("In a pipeline with phase boundaries, the number of segments the most recent earlier "
                                                        "phase must have started since a later phase's last segment before a thread claims "
                                                        "another segment of the later phase (at most --phase-segment-limit)"),
                                               cl::value_desc("positive integer"), cl::cat(PipelineOptions));


static cl::opt<unsigned, true>
MaxTaskThreadsOption("max-task-threads", cl::location(TaskThreads), cl::init(0),
                     cl::desc("Maximum number of threads to assign for separate pipeline tasks (0: the usable CPUs)."),
                     cl::value_desc("integer"), cl::cat(PipelineOptions));

static cl::opt<unsigned, true>
ThreadNumOption("thread-num", cl::location(SegmentThreads), cl::init(0),
                cl::desc("Number of threads running the pipeline (0: $PARABIX_THREADS if set, "
                         "else the performance cores, at most 8)"),
                cl::value_desc("integer"), cl::cat(ExecutionOptions));

static cl::opt<bool>
PrintThreadConfigOption("print-thread-config", cl::init(false),
                        cl::desc("Print the processors detected and the thread counts chosen."),
                        cl::cat(DebuggingOptions));

static cl::opt<unsigned, true> ScanBlocksOption("scan-blocks", cl::location(ScanBlocks), cl::init(4),
                                          cl::desc("Number of blocks per stride for scanning kernels"), cl::value_desc("positive integer"), cl::cat(PipelineOptions));

std::string TraceOption = "";
static cl::opt<std::string, true> TraceValueOption("trace", cl::location(TraceOption),
                                            cl::desc("Trace the values of variables beginning with the given prefix."), cl::value_desc("prefix"), cl::cat(InstrumentationOptions));

UTF8ErrorMode UTF8Errors;
static cl::opt<UTF8ErrorMode, true> InputErrorsOption("input-errors", cl::location(UTF8Errors),
    cl::init(UTF8ErrorMode::UseReplacementChar),
    cl::desc("Treatment of ill-formed input (for UTF-8, each maximal ill-formed subpart):"),
    cl::values(clEnumValN(UTF8ErrorMode::Abort, "abort", "process the input up to the first error, then stop"),
               clEnumValN(UTF8ErrorMode::DropBadInput, "drop", "drop the ill-formed input"),
               clEnumValN(UTF8ErrorMode::UseReplacementChar, "replace",
                          "replace the ill-formed input with U+FFFD (the default, except for gb18030: abort)")),
    cl::cat(InputErrorOptions));
// The earlier name and values of --input-errors.
static cl::opt<UTF8ErrorMode, true> UTF8ErrorsOption("utf8-errors", cl::location(UTF8Errors),
    cl::desc("Same as --input-errors (abort-on-error, drop-bad-characters, use-replacement-char)"),
    cl::values(clEnumValN(UTF8ErrorMode::Abort, "abort-on-error", "--input-errors=abort"),
               clEnumValN(UTF8ErrorMode::DropBadInput, "drop-bad-characters", "--input-errors=drop"),
               clEnumValN(UTF8ErrorMode::UseReplacementChar, "use-replacement-char", "--input-errors=replace")),
    cl::cat(InputErrorOptions), cl::Hidden);

UTF8ErrorMode InputErrors(const UTF8ErrorMode toolDefault) {
    const bool given = (InputErrorsOption.getNumOccurrences() + UTF8ErrorsOption.getNumOccurrences()) > 0;
    return given ? UTF8Errors : toolDefault;
}

bool EnableIllustrator;
static cl::opt<bool, true> OptEnableIllustrator("enable-illustrator", cl::location(EnableIllustrator),
                                                 cl::desc("Enable bitstream illustrator with the default display width."), cl::init(0), cl::cat(InstrumentationOptions));

int IllustratorDisplay;
static cl::opt<int, true> OptIllustratorWidth("illustrator-width", cl::location(IllustratorDisplay),
                                                 cl::desc("Enable bitstream illustrator with the given display width."), cl::init(0), cl::cat(InstrumentationOptions));

std::string CCCOption = "";
static cl::opt<std::string, true> CCTypeOption("ccc-type", cl::location(CCCOption), cl::init("binary"),
                                            cl::desc("The character class compiler"), cl::value_desc("[binary, ternary]"), cl::cat(CharClassOptions));

bool TimeKernelsIsEnabled;
static cl::opt<bool, true> OptCompileTime("time-kernels", cl::location(TimeKernelsIsEnabled),
                                        cl::desc("Times each kernel, printing elapsed time for each on exit"), cl::init(false), cl::cat(InstrumentationOptions));



CodeGenOptLevel OptLevel;
CodeGenOptLevel BackEndOptLevel;

const char * ObjectCacheDir;

unsigned BlockSize;

unsigned SegmentSize;

unsigned BufferSegments;
unsigned PhaseSegmentLimit;
unsigned PhaseClaimSegments;
unsigned TaskThreads;
unsigned SegmentThreads;

unsigned ScanBlocks;

bool EnableObjectCache = true;
bool EnableModuleInliner = false;
bool EnablePipelineObjectCache = true;
bool TraceObjectCache;
bool UseCustomJITMemoryManager = true;

unsigned CacheDaysLimit;

int FreeCallBisectLimit;

unsigned GroupNum;

TargetOptions target_Options;

const OptionCategory * LLVM_READONLY codegen_flags() {
    return &CodeGenOptions;
}

bool LLVM_READONLY DebugOptionIsSet(const DebugFlags flag) {
    #ifdef FORCE_ASSERTIONS
    if (flag == DebugFlags::EnableAsserts) return true;
    #endif
    return kernelFlagIsSet(flag);
}

bool LLVM_READONLY DebugOptionIsSet(const DebugFlags flag1, const DebugFlags flag2) {
    #ifdef FORCE_ASSERTIONS
    if (flag1 == DebugFlags::EnableAsserts) return true;
    if (flag2 == DebugFlags::EnableAsserts) return true;
    #endif
    return kernelFlagIsSet(flag1) || kernelFlagIsSet(flag2);
}

bool LLVM_READONLY StatisticsOptionIsSet(const StatisticsFlags flag) {
    return StatisticsOptions.isSet(flag);
}

bool LLVM_READONLY InfoOptionIsSet(const InfoFlags flag) {
    return JIT_InfoFlags.isSet(flag);
}

bool LLVM_READONLY AnyDebugOptionIsSet() {
    #ifdef FORCE_ASSERTIONS
    return true;
    #endif
    // These do not change the code of a kernel, as debug options do (e.g. by adding
    // instrumentation), nor therefore its name in the object cache.
    const auto kernelFlags = kernelFlagBits() & ~((1u << VerifyIR) | (1u << ForcePipelineRecompilation) | (1u << VerifyCache));
    return (kernelFlags != 0) ||
           (AssertOption.getBits() != 0) ||
           (JIT_InfoFlags.getBits() != 0) || 
           (StatisticsOptions.getBits() != 0);
}

bool LLVM_READONLY AssertionIsEnabled(const AssertionCase assertion) {
    #ifdef FORCE_ASSERTIONS
    return true;
    #endif
    if (LLVM_LIKELY(AssertOption.getBits() == 0 && CheckFlags.getBits() == 0)) {
        return false;
    }
    if (AssertOption.isSet(assertion) || AssertOption.isSet(AllAsserts)) {
        return true;
    }
    const bool defaults = AssertOption.isSet(DefaultAsserts) || kernelFlagIsSet(DebugFlags::EnableAsserts);
    switch (assertion) {
        case PipelineAsserts:
            return defaults || kernelFlagIsSet(DebugFlags::EnablePipelineAsserts);
        case StreamAsserts:
            return defaults || kernelFlagIsSet(DebugFlags::EnableStreamSetAsserts);
        case AddressAsserts:
        case AlignAsserts:
            return false;
        default:
            return defaults;
    }
}

bool LLVM_READONLY AnyAssertionOptionIsSet() {
    for (unsigned i = 0; i < AssertionCaseCount; ++i) {
        if (AssertionIsEnabled(static_cast<AssertionCase>(i))) return true;
    }
    return false;
}

const char * ProgramName;

static inline bool disableObjectCacheDueToCommandLineOptions() {
    if (!TraceOption.empty()) return true;
    if (JIT_InfoFlags.isSet(PrintKernelSizes)) return true;
    if (JIT_InfoFlags.isSet(PrintPipelineGraph)) return true;
    if (ShowIROption != OmittedOption) return true;
    if (ShowUnoptimizedIROption != OmittedOption) return true;
    if (ShowASMOption != OmittedOption) return true;
//    if (pablo::ShowPabloOption != OmittedOption) return true;
//    if (pablo::ShowOptimizedPabloOption != OmittedOption) return true;
    return false;
}

static inline bool disablePipelineObjectCacheDueToCommandLineOptions() {
    if (JIT_InfoFlags.isSet(PrintPipelineGraph)) return true;
    if (kernelFlagIsSet(EnablePipelineAsserts)) return true;
    if (kernelFlagIsSet(DisableThreadLocalStreamSets)) return true;
    if (kernelFlagIsSet(ForcePipelineRecompilation)) return true;
    return false;
}

// Since LLVM 15, cl::opt no longer rejects a repeated single-value option: cl::Optional
// and cl::Required only enforce a minimum, and the last occurrence silently wins. Restore
// the error for every option declared to occur at most once (cl::Optional or cl::Required,
// the cl::opt default), after parsing. cl::list and options explicitly declared
// cl::ZeroOrMore/cl::OneOrMore may still repeat. Options named in TEST_FLAGS
// (testFlagArgs) are exempt, since TEST_FLAGS exists to override a test's own flags.
static void reportRepeatedOptions(const std::vector<std::string> & testFlagArgs, int errorExitCode) {
    std::set<std::string> testFlagNames;
    for (const auto & arg : testFlagArgs) {
        StringRef name(arg);
        if (!name.consume_front("-")) continue;
        name.consume_front("-");
        testFlagNames.insert(name.take_until([](char c) { return c == '='; }).str());
    }
    // An option named by its values (icgrep's -c, -l, -L, ...) is registered under
    // each of them: report it once, with all its names.
    std::map<cl::Option *, std::set<std::string>> names;
    for (auto & entry : cl::getRegisteredOptions()) {
        cl::Option * const O = entry.second;
        // getRegisteredOptions() returns a DenseMap from LLVM 22 (key in .first), and a
        // StringMap before that (key via first()).
        #if LLVM_VERSION_INTEGER >= LLVM_VERSION_CODE(22, 0, 0)
        const std::string name = entry.first.str();
        #else
        const std::string name = entry.first().str();
        #endif
        const auto flag = O->getNumOccurrencesFlag();
        if ((flag == cl::Optional || flag == cl::Required) && O->getNumOccurrences() > 1) {
            names[O].insert(name);
        }
    }
    std::map<std::string, std::pair<cl::Option *, std::set<std::string>>> repeated;   // sorted by name for stable output
    for (auto & [O, optionNames] : names) {
        bool exempt = false;
        for (const auto & name : optionNames) exempt |= testFlagNames.count(name) != 0;
        if (!exempt) repeated.emplace(*optionNames.begin(), std::make_pair(O, optionNames));
    }
    if (LLVM_LIKELY(repeated.empty())) return;
    for (auto & [first, entry] : repeated) {
        auto & [O, optionNames] = entry;
        if (optionNames.size() == 1) {
            O->error("may only occur zero or one times!", first);
        } else {
            std::string list;
            for (const auto & name : optionNames) {
                if (!list.empty()) list += ", ";
                list += (name.size() == 1 ? "-" : "--") + name;
            }
            errs() << sys::path::filename(ProgramName) << ": only one of " << list << " may be given, once\n";
        }
    }
    exit(errorExitCode);
}

static const char * FatalErrorPrefix = "LLVM ERROR: ";
static int FatalErrorExitCode = 1;

void SetFatalErrorReporting(const char * prefix, int exitCode) {
    FatalErrorPrefix = prefix;
    FatalErrorExitCode = exitCode;
}

static void parabixFatalErrorHandler(void *, const char * message, bool) {
    SmallVector<char, 128> buffer;
    raw_svector_ostream OS(buffer);
    OS << FatalErrorPrefix << message << "\n";
    const auto text = OS.str();
    ssize_t written = ::write(2, text.data(), text.size());
    (void)written; // If something went wrong, we deliberately just give up.
    // Remove the files registered with RemoveFileOnSignal.
    sys::RunInterruptHandlers();
    outs().flush();
    std::fflush(nullptr);
    std::_Exit(FatalErrorExitCode);
}

void ParseCommandLineOptions(int argc, const char * const *argv, std::initializer_list<const OptionCategory *> categories, StringRef overview, int errorExitCode) {
    static bool fatalErrorHandlerInstalled = false;
    if (!fatalErrorHandlerInstalled) {
        install_fatal_error_handler(&parabixFatalErrorHandler);
        fatalErrorHandlerInstalled = true;
    }
    AddParabixVersionPrinter();

    codegen::ProgramName = argv[0];
    InstallParabixHelp(categories, overview);

    // Every Parabix tool and test binary funnels its argv through here, so this is a
    // single choke point to uniformly inject extra flags via the TEST_FLAGS environment
    // variable, e.g. `TEST_FLAGS="--use-mcjit" make check` to run the whole test suite
    // under a different backend/setting without editing every test script or
    // CMakeLists.txt COMMAND. Whitespace-separated; appended after argv's own flags, so
    // for a single-value option the TEST_FLAGS value overrides the command line's (the
    // last occurrence wins; see reportRepeatedOptions). A no-op when unset, which is the overwhelming
    // majority of invocations, including every normal (non-test) run of any of these
    // programs -- quoted values containing spaces are not supported, matching the same
    // naive whitespace-splitting convention as CFLAGS/CXXFLAGS-style environment variables
    // elsewhere in the C/C++ build ecosystem.
    std::vector<std::string> extraArgStorage;
    std::vector<const char *> expandedArgv(argv, argv + argc);
    if (const char * const testFlags = std::getenv("TEST_FLAGS")) {
        SmallVector<StringRef, 8> words;
        SplitString(testFlags, words, " \t");
        for (const StringRef word : words) {
            extraArgStorage.push_back(word.str());
        }
        for (const auto & arg : extraArgStorage) {
            if (!arg.empty()) {
                expandedArgv.push_back(arg.c_str());
            }
        }
    }

    // With an error stream, LLVM reports the errors and returns false, rather than exiting with 1.
    if (!cl::ParseCommandLineOptions((int)expandedArgv.size(), expandedArgv.data(), overview, &errs())) {
        exit(errorExitCode);
    }
    reportRepeatedOptions(extraArgStorage, errorExitCode);
    PrintGivenOptions(expandedArgv);
    if(BlockSize == 0) {
        BlockSize = DefaultBlockSizeForFeatures(MapFeatureNames(GetFeatureNames()));
    }
//    if (LLVM_UNLIKELY(!PabloIllustrateBitstreamRegEx.empty() || IllustratorDisplay != 0)) {
//        EnableIllustrator = true;
//    }
    if (disableObjectCacheDueToCommandLineOptions()) {
        EnableObjectCache = false;
    } else if (disablePipelineObjectCacheDueToCommandLineOptions()) {
        EnablePipelineObjectCache = false;
    }
    if (PhaseSegmentLimit == 0) {
        report_fatal_error("--phase-segment-limit must be positive");
    }
    if (PhaseClaimSegments == 0) {
        report_fatal_error("--phase-claim-segments must be positive");
    }
    PhaseClaimSegments = std::min(PhaseClaimSegments, PhaseSegmentLimit);
    resolveThreadCounts();
    if (PrintThreadConfigOption) {
        printThreadConfig(errs());
    }
    ObjectCacheDir = ObjectCacheDirOption.empty() ? nullptr : ObjectCacheDirOption.data();
    // The salt becomes part of each cache file name.
    for (const char c : ObjectCacheSalt) {
        if (!(isalnum(static_cast<unsigned char>(c)) || (c == '.') || (c == '_') || (c == '-'))) {
            report_fatal_error(Twine("--object-cache-salt may contain only letters, digits, '.', '_' and '-': ") + ObjectCacheSalt);
        }
    }
    target_Options.MCOptions.AsmVerbose = true;

    if (UseMCJIT) {
        // --compile-threads and --use-custom-jit-memory-manager only affect the default
        // ORC JIT backend's worker-thread pool and its custom JITLink memory manager;
        // MCJIT compiles single-threaded and has no equivalent knobs, so both are ignored.
        if (CompileThreadsOption.getNumOccurrences() > 0) {
            errs() << "warning: --compile-threads is ignored under --use-mcjit (MCJIT compiles single-threaded)\n";
        }
        if (UseCustomJITMemoryManagerOption.getNumOccurrences() > 0) {
            errs() << "warning: --use-custom-jit-memory-manager is ignored under --use-mcjit\n";
        }
    }

}

void printParabixVersion (raw_ostream & outs) {
    outs << "Parabix revision " << PARABIX_VERSION << "\n";
    outs << "Unicode version " << UCD::UnicodeVersion << "\n";
    llvm::sys::printDefaultTargetAndDetectedCPU(outs);
    // (--version is handled while parsing, before resolveThreadCounts.)
    outs << "  Threads: " << defaultSegmentThreads() << " running a pipeline, up to "
         << defaultCompileThreads() << " compiling (by default, here)\n";
}

//  Thread counts (doc/command-line-options.md, "Thread counts").  0 means
//  automatic for each option; an explicit count is kept as given.

unsigned defaultSegmentThreads() {
    return std::min(hostCPUs().performanceCores, ExecutionThreadCap);
}

unsigned defaultCompileThreads() {
    return std::min(hostCPUs().usable, CompileThreadCap);
}

static const char * SegmentThreadsSource = "--thread-num";
static const char * CompileThreadsSource = "--compile-threads";
static const char * TaskThreadsSource = "--max-task-threads";

void resolveThreadCounts() {
    if (SegmentThreads == 0) {
        SegmentThreads = defaultSegmentThreads();
        SegmentThreadsSource = "automatic";
        if (const char * const env = std::getenv("PARABIX_THREADS")) {
            unsigned n = 0;
            if (StringRef(env).getAsInteger(10, n) || n == 0) {
                errs() << "warning: PARABIX_THREADS must be a positive integer, not \"" << env << "\"; ignored\n";
            } else {
                SegmentThreads = n;
                SegmentThreadsSource = "PARABIX_THREADS";
            }
        }
    }
    if (CompileThreads == 0) {
        CompileThreads = defaultCompileThreads();
        CompileThreadsSource = "automatic";
    }
    if (TaskThreads == 0) {
        TaskThreads = hostCPUs().usable;
        TaskThreadsSource = "automatic";
    }
}

void printThreadConfig(raw_ostream & out) {
    const auto & H = hostCPUs();
    out << "processors: " << H.usable << " usable (" << H.usableSource << "), "
        << H.physicalCores << " physical cores (" << H.physicalSource << "), "
        << H.performanceCores << " performance cores (" << H.performanceSource << ")\n"
        << "threads: " << SegmentThreads << " running a pipeline (" << SegmentThreadsSource << "), "
        << "up to " << CompileThreads << " compiling (" << CompileThreadsSource << "), "
        << "up to " << TaskThreads << " tasks (" << TaskThreadsSource << ")\n";
}

void AddParabixVersionPrinter() {
    cl::AddExtraVersionPrinter(&printParabixVersion);
}

void setTaskThreads(unsigned taskThreads) {
    resolveThreadCounts();
    TaskThreads = std::max(taskThreads, 1u);
    const unsigned coresPerTask = std::max(hostCPUs().usable / TaskThreads, 1u);
    SegmentThreads = std::min(coresPerTask, SegmentThreads);
}

}
