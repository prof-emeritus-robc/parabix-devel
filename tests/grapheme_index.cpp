/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  grapheme_index: the grapheme cluster index (GraphemeClusterIndex) of a UTF-8 file,
//  for grapheme_index_test.py.  The match regions are its lines, or its fields
//  between [ and ], or there are none.
//
//  Output: a byte for each character position: bit 0 the index from the 21-bit Unicode
//  basis, bit 1 from the codes of an alphabet with other CCs.

#include <kernel/basis/p2s_kernel.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/unicode/charclasses.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/util/linebreak_kernel.h>
#include <pablo/pablo.h>
#include <re/adt/adt.h>
#include <re/alphabet/multiplex_CCs.h>
#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/raw_ostream.h>
#include <fcntl.h>
#include <unistd.h>

using namespace llvm;
using namespace kernel;

enum class Regions {None, Lines, Fields};

static codegen::OptionCategory graphemeIndexOptions("grapheme_index Options", "grapheme_index options.");
static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::Required, cl::cat(graphemeIndexOptions));
static cl::opt<Regions> regions("regions", cl::desc("The match regions"), cl::init(Regions::None),
                                cl::values(clEnumValN(Regions::None, "none", "the text as a whole"),
                                           clEnumValN(Regions::Lines, "lines", "its lines"),
                                           clEnumValN(Regions::Fields, "fields", "its fields between [ and ]")),
                                cl::cat(graphemeIndexOptions));

typedef void (*GraphemeIndexFunctionType)(uint32_t fd);

//  The fields: from the position after [ to the next ], from the classes [ and ].
class FieldRegions final : public pablo::PabloKernel {
public:
    FieldRegions(LLVMTypeSystemInterface & ts, StreamSet * brackets, StreamSet * starts, StreamSet * follows)
    : pablo::PabloKernel(ts, "FieldRegions", {Binding{"brackets", brackets}},
                         {Binding{"starts", starts}, Binding{"follows", follows}}) {}
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        const std::vector<pablo::PabloAST *> brackets = getInputStreamSet("brackets");
        writeOutputStreamSet("starts", std::vector<pablo::PabloAST *>{pb.createAdvance(brackets[0], 1)});
        writeOutputStreamSet("follows", std::vector<pablo::PabloAST *>{brackets[1]});
    }
};

//  The two indexes as the low bits of a byte.
class PackMarks final : public pablo::PabloKernel {
public:
    PackMarks(LLVMTypeSystemInterface & ts, StreamSet * fromUnicode, StreamSet * fromCodes, StreamSet * packed)
    : pablo::PabloKernel(ts, "PackMarks", {Binding{"fromUnicode", fromUnicode}, Binding{"fromCodes", fromCodes}},
                         {Binding{"packed", packed}}) {}
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        std::vector<pablo::PabloAST *> packed(8, pb.createZeroes());
        packed[0] = getInputStreamSet("fromUnicode")[0];
        packed[1] = getInputStreamSet("fromCodes")[0];
        writeOutputStreamSet("packed", packed);
    }
};

int main(int argc, char * argv[]) {
    codegen::ParseCommandLineOptions(argc, argv, {&graphemeIndexOptions, codegen::codegen_flags()});
    CPUDriver driver("grapheme_index");
    auto P = CreatePipeline(driver, Input<uint32_t>("fd"));
    StreamSet * const bytes = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<ReadSourceKernel>(P.getInputScalar("fd"), bytes);
    StreamSet * const basis = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(bytes, basis);
    StreamSet * breaks = nullptr;
    if (regions == Regions::Lines) {
        breaks = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<UnixLinesKernelBuilder>(bytes, breaks, UnterminatedLineAtEOF::Add1);
    }
    StreamSet * const u8index = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<UTF8_index>(basis, u8index, breaks);
    StreamSet * const u21_u8indexed = P.CreateStreamSet(21);
    P.CreateKernelCall<UTF8_Decoder>(basis, u21_u8indexed);
    StreamSet * const u21 = P.CreateStreamSet(21);
    FilterByMask(P, u8index, u21_u8indexed, u21);
    StreamSet * starts = nullptr;
    StreamSet * follows = nullptr;
    if (regions != Regions::None) {
        starts = P.CreateStreamSet(1, 1);
        follows = P.CreateStreamSet(1, 1);
        if (breaks) {
            FilterByMask(P, u8index, breaks, follows);
            P.CreateKernelCall<LineStartsKernel>(follows, starts);
        } else {
            StreamSet * const brackets = P.CreateStreamSet(2);
            const std::vector<re::CC *> ccs = {re::makeCC('[', &cc::Unicode), re::makeCC(']', &cc::Unicode)};
            P.CreateKernelFamilyCall<CharClassesKernel>(ccs, u21, brackets);
            P.CreateKernelCall<FieldRegions>(brackets, starts, follows);
        }
    }
    StreamSet * const fromUnicode = P.CreateStreamSet(1, 1);
    GraphemeClusterIndex(P, RE_context{&cc::Unicode, u21, starts, follows}, fromUnicode);

    cc::CC_Set ccs = graphemeClusterCCs();
    ccs.push_back(re::makeCC('a', 'x', &cc::Unicode));
    auto * const mpx = cc::makeMultiplexedAlphabet("mpx", ccs);
    StreamSet * const codes = P.CreateStreamSet(mpx->getMultiplexedCCs().size());
    P.CreateKernelFamilyCall<CharClassesKernel>(mpx->getMultiplexedCCs(), u21, codes);
    StreamSet * const fromCodes = P.CreateStreamSet(1, 1);
    GraphemeClusterIndex(P, RE_context{mpx, codes, starts, follows}, fromCodes);

    StreamSet * const marks = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<PackMarks>(fromUnicode, fromCodes, marks);
    StreamSet * const out = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<P2SKernel>(marks, out);
    P.CreateKernelCall<StdOutKernel>(out);
    GraphemeIndexFunctionType fn = P.compile();
    const int fd = open(inputFile.c_str(), O_RDONLY);
    if (fd == -1) {
        errs() << "grapheme_index: cannot open " << inputFile << "\n";
        return 1;
    }
    fn(fd);
    close(fd);
    return 0;
}
