/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/core/idisa_target.h>
#include <boost/filesystem.hpp>
#include <re/cc/cc_compiler.h>
#include <re/cc/cc_compiler_target.h>
#include <re/adt/adt.h>
#include <re/parse/parser.h>
#include <re/unicode/resolve_properties.h>
#include <re/transforms/re_simplifier.h>
#include <re/cc/cc_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/io/source_kernel.h>
#include <kernel/core/streamset.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/unicode/UCD_property_kernel.h>
#include <kernel/streamutils/stream_select.h>
#include <llvm/IR/Function.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/raw_ostream.h>
#include <pablo/pablo.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <grep/grep_kernel.h>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <fileselect/file_select.h>
#include <algorithm>
#include <fcntl.h>
#include <iomanip>
#include <sstream>
#include <iostream>
#include <string>
#include <sys/stat.h>
#include <vector>
#include <map>

namespace fs = boost::filesystem;

using namespace llvm;
using namespace codegen;
using namespace kernel;

static codegen::OptionCategory ucFlags("ucount Options", "");
static codegen::OptionCategory ucImplOptions("ucount Implementation Options", "", codegen::OptionCategory::Tier::Developer);
static argv::RegisterFileSelectOptions FileSelectOptions;
static toolio::RegisterInputOptions InputOptions;
static toolio::RegisterOutputOptions OutputOptions;
// The report, written to the output (toolio::out()) when complete
static std::ostringstream Report;

static cl::opt<std::string> CC_expr(cl::Positional, cl::desc("<Unicode character class expression>"), cl::Required, cl::cat(ucFlags));
static cl::opt<bool> CountOnly("c", cl::desc("Accepted for compatibility with greptest (ucount always counts)"), cl::cat(ucFlags), cl::Hidden);
static cl::list<std::string> inputFiles(cl::Positional, cl::desc("<input file ...>"), cl::ZeroOrMore, cl::cat(ucFlags));

static cl::opt<bool> Lookahead("lookahead", cl::desc("Compile the character class with the UTF compiler's lookahead mode"), cl::cat(ucImplOptions));
static cl::opt<bool> NoS2P("NoS2P", cl::desc("Compile the character class on the bytes, without transposing them to bit streams"), cl::cat(ucImplOptions));
static cl::opt<bool> U21("u21", cl::desc("Compile the character class on the 21-bit Unicode basis"), cl::cat(ucImplOptions));


typedef uint64_t (*UCountFunctionType)(uint32_t useMMap, uint32_t fd);

#define SHOW_STREAM(name) if (codegen::EnableIllustrator) P.captureBitstream(#name, name)
#define SHOW_BIXNUM(name) if (codegen::EnableIllustrator) P.captureBixNum(#name, name)
#define SHOW_BYTES(name) if (codegen::EnableIllustrator) P.captureByteData(#name, name)

UCountFunctionType pipelineGen(CPUDriver & driver, re::Name * CC_name) {

    auto P = CreatePipeline(driver, Input<uint32_t>{"useMMap"}, Input<uint32_t>{"fileDescriptor"}, Output<uint64_t>{"countResult"});

    Scalar * const fileDescriptor = P.getInputScalar("fileDescriptor");

    //  Create a stream set consisting of a single stream of 8-bit units (bytes).
    StreamSet * const ByteStream = P.CreateStreamSet(1, 8);

    //  Read the file into the ByteStream.
    P.CreateKernelCall<FDSourceKernel>(P.getInputScalar("useMMap"), fileDescriptor, ByteStream);

    StreamSet * Source = nullptr;
    if (NoS2P) {
        Source = ByteStream;
    } else {
        //  Create a set of 8 parallel streams of 1-bit units (bits).
        StreamSet * BasisBits = P.CreateStreamSet(8, 1);
        SHOW_BIXNUM(BasisBits);

        //  Transpose the ByteSteam into parallel bit stream form.
        P.CreateKernelCall<S2PKernel>(ByteStream, BasisBits);
        
        Source = BasisBits;

        if (U21) {
            StreamSet * const u21_Basis = P.CreateStreamSet(21, 1);
            P.CreateKernelCall<UTF8_Decoder>(BasisBits, u21_Basis);
            Source = u21_Basis;
            if (LLVM_UNLIKELY(codegen::EnableIllustrator)) {
                P.captureByteData("bytedata", ByteStream, '.');
                for (unsigned i = 0; i < 21; i++) {
                    StreamSet * u21_basis_i = streamutils::Select(P, u21_Basis, i);
                    P.captureBitstream("u21_" + std::to_string(i), u21_basis_i);
                }
            }
        }
    }

    //  Create a character class bit stream.
    StreamSet * CCstream = P.CreateStreamSet(1, 1);

    std::map<std::string, StreamSet *> propertyStreamMap;
    auto nameString = CC_name->getFullName();
    propertyStreamMap.emplace(nameString, CCstream);
    pablo::BitMovementMode mode = Lookahead ? pablo::BitMovementMode::LookAhead : pablo::BitMovementMode::Advance;
    P.CreateKernelFamilyCall<UnicodePropertyKernelBuilder>(CC_name, Source, CCstream, mode);
    SHOW_STREAM(CCstream);

    P.CreateKernelCall<PopcountKernel>(CCstream, P.getOutputScalar("countResult"));

    return P.compile();
}

// Counts a file, returning false (after reporting the error) if it cannot be read.
bool ucount1(UCountFunctionType fn_ptr, const fs::path & path, uint64_t & count) {
    const int fd = argv::openInputFile(path);
    if (LLVM_UNLIKELY(fd == -1)) {
        return false;
    }
    count = fn_ptr(toolio::useMMapFor(fd), fd);
    close(fd);
    return true;
}

int main(int argc, char *argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&ucFlags, &argv::File_Select_Options, &toolio::InputOutputOptions, &codegen::JIT_InfoOptions, &codegen::InstrumentationOptions});
    if (!toolio::openOutput()) {
        return 1;
    }
    CPUDriver driver("wc");

    argv::FileSelectConfig config;
    config.stdinAsPath = true;
    config.useIgnoreFiles = false;
    const argv::FileSelection allFiles(driver, inputFiles, config);
    const auto fileCount = allFiles.size();

    UCountFunctionType uCountFunctionPtr = nullptr;
    re::RE * CC_re = re::simplifyRE(re::RE_Parser::parse(CC_expr));
    CC_re = UCD::linkAndResolve(CC_re);
    CC_re = UCD::externalizeProperties(CC_re);
    if (re::Name * UCD_property_name = dyn_cast<re::Name>(CC_re)) {
        uCountFunctionPtr = pipelineGen(driver, UCD_property_name);
    } else if (re::CC * CC_ast = dyn_cast<re::CC>(CC_re)) {
        uCountFunctionPtr = pipelineGen(driver, makeName(CC_ast));
    } else {
        std::cerr << "Input expression must be a Unicode property or CC but found: " << CC_expr << " instead.\n";
        exit(1);
    }
    
    std::vector<uint64_t> theCounts(fileCount, 0);
    std::vector<bool> counted(fileCount);
    uint64_t totalCount = 0;

    for (unsigned i = 0; i < fileCount; ++i) {
        counted[i] = ucount1(uCountFunctionPtr, allFiles[i], theCounts[i]);
        totalCount += theCounts[i];
    }
    
    if (CountOnly) {
        Report << totalCount << "\n";
    } else {
        const int defaultDisplayColumnWidth = 7;
        int displayColumnWidth = std::to_string(totalCount).size() + 1;
        if (displayColumnWidth < defaultDisplayColumnWidth) displayColumnWidth = defaultDisplayColumnWidth;
        for (unsigned i = 0; i < fileCount; ++i) {
            if (!counted[i]) continue;
            Report << std::setw(displayColumnWidth);
            Report << theCounts[i] << std::setw(displayColumnWidth);
            const auto name = allFiles.displayName(i);
            if (!name.empty()) Report << " " << name;
            Report << std::endl;
        }
        if (allFiles.showTotal()) {
            Report << std::setw(displayColumnWidth-1);
            Report << totalCount;
            Report << " total" << std::endl;
        }
    }

    toolio::out() << Report.str();
    if (!toolio::finishOutput()) {
        return 1;
    }
    return std::all_of(counted.begin(), counted.end(), [](bool c) {return c;}) ? 0 : 1;
}
