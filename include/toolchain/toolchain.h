/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#if defined(PARABIX_ARM_TARGET)
#include <arm_sve.h>
#endif

#include <llvm/ADT/StringMap.h>
#include <llvm/ADT/StringRef.h>
#include <llvm/Support/CodeGen.h>
#include <llvm/Target/TargetOptions.h>
#include <llvm/Target/TargetMachine.h>

#include <bitset>

#ifndef LLVM_VERSION_CODE
// #defines for comparison with LLVM_VERSION_INTEGER
#define LLVM_VERSION_CODE(major, minor, point) ((10000 * major) + (100 * minor) + point)
#endif

#include <toolchain/option_category.h>

namespace codegen {

// The shared option categories are declared in toolchain/option_category.h.
const OptionCategory * LLVM_READONLY codegen_flags();

// Command Parameters
enum InfoFlags {
    PrintPipelineGraph,
    PrintKernelSizes,
    InfoFlagSentinel
};

enum DebugFlags {
    VerifyIR,
    SerializeThreads,
    EnableAsserts,
    EnableStreamSetAsserts,
    EnablePipelineAsserts,
    EnableMProtect,
    DisableIndirectBranch,
    DisableThreadLocalStreamSets,
    DisableCacheAlignedKernelStructs,
    DisableInOutAttributes,
    ForcePipelineRecompilation,
    VerifyCache,
    DebugFlagSentinel
};

// The assertions compiled into the generated code, by what they check (--asserts).
enum AssertionCase {
    PipelineAsserts,    // item counts, synchronization, termination and buffer growth of pipelines
    StreamAsserts,      // stream indices, and accesses within the memory of a stream set
    KernelAsserts,      // the state objects of kernels, and conditions of particular kernels
    ValueAsserts,       // divisors, shift amounts, bit positions, and vector element indices
    SystemAsserts,      // allocation, mapping, and block memory and I/O calls (memcpy, read, ...)
    AddressAsserts,     // the pointer of each load and store: not null, and within its stack object
    AlignAsserts,       // the pointer of each aligned load and store: aligned
    AssertionCaseCount,
    // groups of cases, only for the command line
    DefaultAsserts = AssertionCaseCount,    // all but AddressAsserts and AlignAsserts
    AllAsserts
};

enum StatisticsFlags {
    EnableCycleCounter,
    GenerateTransferredItemCountHistogram,
    GenerateDeferredItemCountHistogram,
    #ifdef ENABLE_PAPI
    DisplayPAPICounterThreadTotalsOnly,
    #endif
    EnableBlockingIOCounter,
    TraceCounts,
    TraceDynamicBuffers,
    TraceDynamicMultithreading,
    TraceStridesPerSegment,
    TraceProducedItemCounts,
    TraceUnconsumedItemCounts,
    TraceBlockedIO,
    StatisticsFlagSentinel
};

enum PipelineCompilationModeOptions {
    DefaultFast
    , Expensive
};

// How circular (double-mapped) stream buffers are built: Default is Mach vm_remap on macOS
// and a memfd mapping elsewhere; Memfd always uses the memfd mapping (a temp file on macOS).
enum class CircularBufferImplOptions {
    Default
    , Memfd
};

// not an exhaustive list; can be extended but keep __Count as the last entry
enum class Feature : size_t {
    SSSE3,
    // ---------------
    AVX,
    AVX_BMI,
    AVX_BMI2,
    // ---------------
    AVX2,
    // ---------------
    AVX512F,
    AVX512_CD,
    AVX512_BW,
    AVX512_DQ,
    AVX512_VL,
    AVX512_VBMI,
    AVX512_VBMI2,
    AVX512_VPOPCNTDQ,
    AVX512_BITALG,
    // ---------------
    GFNI,       // Galois field instructions (vgf2p8affineqb): SSE, VEX and EVEX forms
    // ---------------
    SVE,
    // ---------------
    SVE2,
    __Count
};

using FeatureSet = std::bitset<(size_t)Feature::__Count>;

#if defined(PARABIX_ARM_TARGET)
__attribute__((target ("+sve")))
static inline unsigned HostSVEBitWidth() {
    return svcntb() * 8;
}
#endif

llvm::StringMap<bool> GetFeatureNames();
// The changes of --cpu-features ("+gfni,-avx512f"), applied to a map of
// feature names: the features of the host as the JIT targets and the IDISA
// builder see them, so that a feature turned off is used by neither.
void ApplyCPUFeatureOptions(llvm::StringMap<bool> & features);
FeatureSet MapFeatureNames(llvm::StringMap<bool> const &namedFeatures);
unsigned DefaultBlockSizeForFeatures(const FeatureSet &featureSet);

bool LLVM_READONLY DebugOptionIsSet(const DebugFlags flag);

bool LLVM_READONLY DebugOptionIsSet(const DebugFlags flag1, const DebugFlags flag2);

bool LLVM_READONLY InfoOptionIsSet(const InfoFlags flag);

bool LLVM_READONLY StatisticsOptionIsSet(const StatisticsFlags flag);

bool LLVM_READONLY AnyDebugOptionIsSet();

bool LLVM_READONLY AnyAssertionOptionIsSet();

// Whether the generated code is to have the assertions of a case: by --asserts, by
// -EnableAsserts (the default cases), -EnablePipelineAsserts or -EnableStreamSetAsserts.  The cases
// hold for the whole program: some change the signatures of the kernel functions.
bool LLVM_READONLY AssertionIsEnabled(const AssertionCase assertion);

// Options for generating IR or ASM to files
const std::string OmittedOption = ".";
extern std::string ShowUnoptimizedIROption;
extern std::string ShowIROption;
extern std::string ShowIRFilter;
extern std::string TraceOption;

extern std::string CCCOption;
extern std::string ThreadLocalPermittedOptions;
extern std::string PreserveAllStreamSetDataOptions;
extern std::string DoubleStreamSetSizeOptions;
extern std::string CPUFeatureOptions;
extern bool UseI64Builder;
extern PipelineCompilationModeOptions PipelineCompilationMode;
extern CircularBufferImplOptions CircularBufferImpl;  // set from command line: --CircularBufferImpl
extern unsigned CircularBufferPoolMiB;  // set from command line: --CircularBufferPool
extern bool PoisonReusedBuffers;  // set from command line: --PoisonReusedBuffers
#ifdef ENABLE_PAPI
extern std::string PapiCounterOptions;
#endif
extern std::string ShowASMOption;
extern const char * ObjectCacheDir;
extern std::string ObjectCacheSalt;  // set from command line: --object-cache-salt
extern unsigned ObjectCacheTouchThreshold;  // set from command line: --object-cache-touch-threshold (seconds)
extern unsigned CacheDaysLimit;  // set from command line

// The treatment of ill-formed UTF-8 input (--utf8-errors), as for GB 18030
// input (see gb18030): each maximal ill-formed subpart (as in the Unicode
// Standard, section 3.9) stops the processing of the input before it
// (Abort), is dropped (DropBadInput), or is a character U+FFFD
// (UseReplacementChar, the default).  See kernel::UTF8_index.
enum class UTF8ErrorMode {Abort, DropBadInput, UseReplacementChar};
extern UTF8ErrorMode UTF8Errors;           // --input-errors (default UseReplacementChar)
// --input-errors, if given, else the tool's own default.
UTF8ErrorMode InputErrors(UTF8ErrorMode toolDefault);
extern int FreeCallBisectLimit;  // set from command line
extern llvm::CodeGenOptLevel OptLevel;  // set from command line
extern llvm::CodeGenOptLevel BackEndOptLevel;  // set from command line
const unsigned LaneWidth = 64;
extern unsigned BlockSize;  // set from command line
extern unsigned SegmentSize; // set from command line
extern unsigned BufferSegments;
extern unsigned PhaseSegmentLimit; // set from command line: --phase-segment-limit
extern unsigned PhaseClaimSegments; // set from command line: --phase-claim-segments
extern unsigned PipelineChunkSize; // set from command line: --pipeline-chunk-size
extern unsigned MaxSegmentStridesFactor; // set from command line: --max-segment-strides-factor
extern unsigned TaskThreads;
extern unsigned SegmentThreads;
extern unsigned ScanBlocks;
extern bool EnableObjectCache;
extern bool EnableModuleInliner;
extern bool EnablePipelineObjectCache;
extern bool UseCustomJITMemoryManager;
extern bool UpdateObjectCache;  // set from command line: --update-object-cache
extern unsigned CompileThreads;
extern bool UseMCJIT;
extern bool EnableDynamicMultithreading;
extern bool TraceObjectCache;
extern std::string JITSymbolMapFile;  // set from command line: --jit-symbol-map=<file>
extern const std::string JITCoverageFile;  // set from the environment: $PARABIX_JIT_COVERAGE_FILE
extern bool PrewarmSystemObjectCache;  // set from command line: --prewarm-system-object-cache
extern unsigned GroupNum;
extern const char * ProgramName;
extern llvm::TargetOptions target_Options;
extern bool TimeKernelsIsEnabled;
extern bool EnableIllustrator;
extern int IllustratorDisplay;
extern float DynamicMultithreadingAddThreshold;
extern float DynamicMultithreadingRemoveThreshold;
extern size_t DynamicMultithreadingPeriod;

// Parses the command line (LLVM's cl::ParseCommandLineOptions, with the Parabix
// additions).  On a command line error (unknown option, bad value, missing
// argument), the errors are reported and the program exits with errorExitCode.
// categories: the option categories of the tool, those that --help shows (of the
// user tier; see toolchain/option_category.h); overview: shown by --help.
void ParseCommandLineOptions(int argc, const char *const *argv, std::initializer_list<const OptionCategory *> categories = {}, llvm::StringRef overview = "", int errorExitCode = 1);

// A fatal error (llvm::report_fatal_error, UnsupportedRE, ...) is reported on
// stderr after prefix, and ends the program with exitCode (by default
// "LLVM ERROR: " and 1).  ParseCommandLineOptions installs the handler; a tool
// with its own prefix or code calls this first.  The program ends without
// running static destructors (std::_Exit, after flushing the output): the
// error may come from a JIT compile worker while the others still run, and
// they would use what exit() destroys (a mutex: "mutex lock failed").
void SetFatalErrorReporting(const char * prefix, int exitCode);

void AddParabixVersionPrinter();
// The Parabix lines of --version (revision, Unicode version, target), for a
// tool that sets a version printer of its own (cl::SetVersionPrinter, after
// which LLVM prints no extra version printer).
void printParabixVersion(llvm::raw_ostream & outs);

// Thread counts: --thread-num (SegmentThreads), --compile-threads and
// --max-task-threads are 0 by default, meaning automatic, and resolved from the
// processors detected (toolchain/host_cpus.h) at the end of
// ParseCommandLineOptions.  resolveThreadCounts may be called again: it only
// resolves counts still 0.  (doc/command-line-options.md, "Thread counts")
const unsigned ExecutionThreadCap = 8;
const unsigned CompileThreadCap = 8;
unsigned defaultSegmentThreads();   // the performance cores, at most ExecutionThreadCap
unsigned defaultCompileThreads();   // the usable CPUs, at most CompileThreadCap
void resolveThreadCounts();
void printThreadConfig(llvm::raw_ostream & out);

// Shares the usable CPUs among taskThreads pipeline tasks: SegmentThreads is
// reduced to the CPUs of a task.
void setTaskThreads(unsigned taskThreads);
}

