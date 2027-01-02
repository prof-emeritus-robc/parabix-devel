#include <grep/grep_toolchain.h>
#include <llvm/Support/CommandLine.h>
#include <toolchain/toolchain.h>

using namespace llvm;

constexpr auto DefaultByteCClimit = 6;

namespace grep {

bool UnicodeIndexing;
static cl::opt<bool, true> OptUnicodeIndexing("UnicodeIndexing", cl::location(UnicodeIndexing),
                                              cl::desc("Enable CC multiplexing and Unicode indexing."), cl::init(false), cl::cat(codegen::RE_EngineOptions));

bool UnicodeBasisMode;
static cl::opt<bool, true> OptUnicodeBasis("UnicodeBasisMode", cl::location(UnicodeBasisMode),
                                              cl::desc("Require the full Unicode basis."), cl::init(false), cl::cat(codegen::RE_EngineOptions));

RE_ForcedMode ForcedREMode;
static cl::opt<RE_ForcedMode, true> OptForcedREMode("re-mode", cl::location(ForcedREMode),
    cl::desc("The indexing mode of the regular expression, for tests and measurements: an error where it cannot match it"),
    cl::values(clEnumValN(RE_ForcedMode::Auto, "auto", "chosen by the engine (default)"),
               clEnumValN(RE_ForcedMode::Byte, "byte", "UTF-8 code units (for well-formed input)"),
               clEnumValN(RE_ForcedMode::UTF8Indexed, "utf8", "UTF-8 code units with an index of the characters"),
               clEnumValN(RE_ForcedMode::UnicodeIndexed, "unicode", "one position for each character")),
    cl::init(RE_ForcedMode::Auto), cl::cat(codegen::RE_EngineOptions));

bool PropertyKernels;
static cl::opt<bool, true> OptPropertyKernels("enable-property-kernels", cl::location(PropertyKernels),
                                              cl::desc("Enable Unicode property kernels."), cl::init(true), cl::cat(codegen::RE_EngineOptions));

bool MultithreadedSimpleRE;
static cl::opt<bool, true> OptMultithreadedSimpleRE("enable-simple-RE-kernels", cl::location(MultithreadedSimpleRE),
                                                    cl::desc("Enable individual CC kernels for simple REs."), cl::init(false), cl::cat(codegen::RE_EngineOptions));

int ScanMatchBlocks;
static cl::opt<int, true> OptScanMatchBlocks("scanmatch-blocks", cl::location(ScanMatchBlocks),
                                             cl::desc("Blocks per stride of the kernel scanning the matches for output (default 4)"), cl::init(4), cl::cat(codegen::RE_EngineOptions));

int MatchCoordinateBlocks;
static cl::opt<int, true> OptMatchCoordinateBlocks("match-coordinates", cl::location(MatchCoordinateBlocks),
                                                   cl::desc("Enable experimental MatchCoordinates kernels with a given number of blocks per stride"), cl::init(0), cl::cat(codegen::RE_EngineOptions));

int FileBatchSegments;
static cl::opt<int, true> OptFileBatchSegments("file-batch-segments", cl::location(FileBatchSegments),
                                                   cl::desc("Max total size (as a multiple of segment size) for processing small files as a batch"), cl::init(4), cl::cat(codegen::RE_EngineOptions));

unsigned ByteCClimit;
static cl::opt<unsigned, true> OptByteCClimit("byte-CC-limit", cl::location(ByteCClimit),
                                              cl::desc("Max number of CCs for byte CC pipeline."), cl::init(DefaultByteCClimit), cl::cat(codegen::RE_EngineOptions));
bool TraceFiles;
static cl::opt<bool, true> OptTraceFiles("TraceFiles", cl::location(TraceFiles),
                                         cl::desc("Report files as they are opened."), cl::init(false), cl::cat(codegen::JIT_InfoOptions));
bool ShowExternals;
static cl::opt<bool, true> OptShowExternals("ShowExternals", cl::location(ShowExternals),
                                         cl::desc("Show externals as they are declared."), cl::init(false), cl::cat(codegen::JIT_InfoOptions));

bool UseByteFilterByMask;
static cl::opt<bool, true> OptUseByteFilterByMask("UseByteFilterByMask", cl::location(UseByteFilterByMask),
                                         cl::desc("Use ByteFilterByMask."), cl::init(false), cl::cat(codegen::RE_EngineOptions));

bool UseNestedColourizationPipeline;
static cl::opt<bool, true> OptUsePipelinedColourization("UseNestedColourizationPipeline", cl::location(UseNestedColourizationPipeline),
                                         cl::desc("Use a nested pipeline for colourization."), cl::init(true), cl::cat(codegen::RE_EngineOptions));

bool ColourizeByTemplate;
static cl::opt<bool, true> ColourizeByTemplateOption("ColourizeByTemplate", cl::location(ColourizeByTemplate),
                                                     cl::desc("Insert colour escapes by merging a repeating template, as csv2json does (default: true)."), cl::init(true), cl::cat(codegen::RE_EngineOptions));

bool UsePhaseForColourization;
static cl::opt<bool, true> UsePhaseForColourizationOption("UsePhaseForColourization", cl::location(UsePhaseForColourization),
                                                          cl::desc("Use independent phase for colourization"), cl::init(true), cl::cat(codegen::RE_EngineOptions));


}
