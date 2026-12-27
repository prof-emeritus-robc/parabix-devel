/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */


#include <algorithm>
#include <cstdio>
#include <map>
#include <vector>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/IR/Module.h>
#include <re/adt/re_name.h>
#include <re/adt/re_re.h>
#include <pablo/pablo.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/run_index.h>
#include <kernel/streamutils/string_insert.h>
#include <kernel/streamutils/stream_shift.h>
#include <kernel/unicode/char_replacement.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/core/streamsetptr.h>
#include <kernel/unicode/charclasses.h>
#include <kernel/unicode/utf8gen.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/unicode/utf8_charmap.h>
#include <kernel/unicode/utf8_wellformed.h>
#include <re/adt/re_name.h>
#include <re/cc/cc_kernel.h>
#include <re/cc/cc_compiler.h>
#include <re/cc/cc_compiler_target.h>
#include <string>
#include <toolchain/toolchain.h>
#include <toolchain/toolio.h>
#include <fcntl.h>
#include <unistd.h>
#include <iostream>
#include <kernel/pipeline/driver/cpudriver.h>
#include <ucd/data/PropertyAliases.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <ucd/utf/utf_compiler.h>
#include <ucd/utf/transchar.h>
#include <util/utf_convert.h>
#include <re/toolchain/toolchain.h>

using namespace kernel;
using namespace llvm;
using namespace pablo;

//  These declarations are for command line processing.
//  See the LLVM CommandLine Library Manual https://llvm.org/docs/CommandLine.html
static codegen::OptionCategory Xch_Options("xch Options", "Character transformation options.");
static codegen::OptionCategory XchImplOptions("xch Implementation Options", "", codegen::OptionCategory::Tier::Developer);
static cl::opt<std::string> SrcChars("src", cl::desc("The characters to translate"), cl::cat(Xch_Options), cl::init(""));
static cl::opt<std::string> TgtChars("tgt", cl::desc("The characters to translate them to (one for each)"), cl::cat(Xch_Options), cl::init(""));
static cl::opt<std::string> XfrmProperty("prop", cl::desc("Translate by a Unicode mapping property (as Uppercase_Mapping)"), cl::cat(Xch_Options), cl::init(""));
static cl::opt<bool> U21("u21", cl::desc("Translate on the 21-bit Unicode basis"),  cl::cat(XchImplOptions));
static cl::alias U21Alias("U21", cl::desc("Alias for --u21"), cl::aliasopt(U21), cl::Hidden);
static cl::opt<bool> Buffering("buf", cl::desc("Buffer the output of the pipeline"),  cl::cat(XchImplOptions));
static cl::opt<std::string> inputFile(cl::Positional, cl::desc("<input file>"), cl::cat(Xch_Options));
static toolio::RegisterInputOptions InputOptions;
static toolio::RegisterOutputOptions OutputOptions;

#define SHOW_STREAM(name) if (codegen::EnableIllustrator) P.captureBitstream(#name, name)
#define SHOW_BIXNUM(name) if (codegen::EnableIllustrator) P.captureBixNum(#name, name)
#define SHOW_BYTES(name) if (codegen::EnableIllustrator) P.captureByteData(#name, name)

typedef void (*XfrmFunctionType)(StreamSetPtr & ss_buf, uint32_t useMMap, uint32_t fd);


XfrmFunctionType generateU21_pipeline(CPUDriver & driver,
                                      std::vector<unicode::BitTranslationSets> tr,
                                      unicode::BitTranslationSets ins_bixnum) {

    auto P = CreatePipeline(driver, Output<streamset_t>("OutputBytes",  1, 8, ReturnedBuffer(1)), Input<uint32_t>("useMMap"), Input<uint32_t>("inputFileDecriptor"));

    //  The program will use a file descriptor as an input.
    Scalar * fileDescriptor = P.getInputScalar("inputFileDecriptor");
    // File data from mmap
    StreamSet * ByteStream = P.CreateStreamSet(1, 8);
    //  FDSourceKernel is a Parabix Kernel that produces a stream of bytes
    //  from a file descriptor, mapping the file into memory or reading it.
    P.CreateKernelCall<FDSourceKernel>(P.getInputScalar("useMMap"), fileDescriptor, ByteStream);
    SHOW_BYTES(ByteStream);

    //  The Parabix basis bits representation is created by the Parabix S2P kernel.
    StreamSet * BasisBits = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(ByteStream, BasisBits);
    SHOW_BIXNUM(BasisBits);

    StreamSet * u8index = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<UTF8_index>(BasisBits, u8index);
    SHOW_STREAM(u8index);

    StreamSet * U21_u8indexed = P.CreateStreamSet(21, 1);
    P.CreateKernelCall<UTF8_Decoder>(BasisBits, U21_u8indexed);

    StreamSet * U21 = P.CreateStreamSet(21, 1);
    FilterByMask(P, u8index, U21_u8indexed, U21);
    SHOW_BIXNUM(U21);

    StreamSet * ResultBasis = U21_CharToShortStringPipeline(P, ins_bixnum, tr, U21);

    StreamSet * const OutputBasis = P.CreateStreamSet(8);
    U21_to_UTF8(P, ResultBasis, OutputBasis);

    SHOW_BIXNUM(OutputBasis);
    StreamSet * OutputBytes =  P.getOutputStreamSet("OutputBytes");
    P.CreateKernelCall<P2SKernel>(OutputBasis, OutputBytes);
    return P.compile();
}

XfrmFunctionType generateU21_pipeline(CPUDriver & driver,
                                      unicode::BitTranslationSets tr) {

    auto P = CreatePipeline(driver, Output<streamset_t>("OutputBytes",  1, 8, ReturnedBuffer(1)), Input<uint32_t>("useMMap"), Input<uint32_t>("inputFileDecriptor"));

    //  The program will use a file descriptor as an input.
    Scalar * fileDescriptor = P.getInputScalar("inputFileDecriptor");
    // File data from mmap
    StreamSet * ByteStream = P.CreateStreamSet(1, 8);
    //  FDSourceKernel is a Parabix Kernel that produces a stream of bytes
    //  from a file descriptor, mapping the file into memory or reading it.
    P.CreateKernelCall<FDSourceKernel>(P.getInputScalar("useMMap"), fileDescriptor, ByteStream);
    SHOW_BYTES(ByteStream);

    //  The Parabix basis bits representation is created by the Parabix S2P kernel.
    StreamSet * BasisBits = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(ByteStream, BasisBits);
    SHOW_BIXNUM(BasisBits);

    StreamSet * u8index = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<UTF8_index>(BasisBits, u8index);
    SHOW_STREAM(u8index);

    StreamSet * U21_u8indexed = P.CreateStreamSet(21, 1);
    P.CreateKernelCall<UTF8_Decoder>(BasisBits, U21_u8indexed);

    StreamSet * U21 = P.CreateStreamSet(21, 1);
    FilterByMask(P, u8index, U21_u8indexed, U21);
    SHOW_BIXNUM(U21);

    std::vector<re::CC *> xfrm_ccs;
    for (auto & b : tr) {
        xfrm_ccs.push_back(re::makeCC(b, &cc::Unicode));
    }
    StreamSet * XfrmBasis = P.CreateStreamSet(xfrm_ccs.size());
    P.CreateKernelCall<CharClassesKernel>(xfrm_ccs, U21, XfrmBasis);
    SHOW_BIXNUM(XfrmBasis);

    StreamSet * u32basis = P.CreateStreamSet(21, 1);
    XorCombine(P, U21, XfrmBasis, u32basis);
    SHOW_BIXNUM(u32basis);

    StreamSet * const OutputBasis = P.CreateStreamSet(8);
    U21_to_UTF8(P, u32basis, OutputBasis);

    SHOW_BIXNUM(OutputBasis);
    StreamSet * OutputBytes =  P.getOutputStreamSet("OutputBytes");
    P.CreateKernelCall<P2SKernel>(OutputBasis, OutputBytes);
    return P.compile();
}

//  The UTF-8 path: the map applied to the UTF-8 basis bits by
//  kernel::UTF8_CharMapPipeline, as xlit applies the character maps of
//  transforms (doc/xlit.md), after ill-formed input is replaced by U+FFFD.
XfrmFunctionType generateUTF8_pipeline(CPUDriver & driver, const UTF8_CharMap & map) {

    auto P = CreatePipeline(driver, Output<streamset_t>("OutputBytes", 1, 8, ReturnedBuffer(1)), Input<uint32_t>("useMMap"), Input<uint32_t>("inputFileDecriptor"));

    Scalar * fileDescriptor = P.getInputScalar("inputFileDecriptor");
    StreamSet * ByteStream = P.CreateStreamSet(1, 8);
    P.CreateKernelCall<FDSourceKernel>(P.getInputScalar("useMMap"), fileDescriptor, ByteStream);
    SHOW_BYTES(ByteStream);

    StreamSet * BasisBits = P.CreateStreamSet(8, 1);
    P.CreateKernelCall<S2PKernel>(ByteStream, BasisBits);
    SHOW_BIXNUM(BasisBits);

    StreamSet * WellFormed = WellFormedUTF8(P, BasisBits, codegen::UTF8ErrorMode::UseReplacementChar);
    StreamSet * Translated = UTF8_CharMapPipeline(P, map, WellFormed);
    SHOW_BIXNUM(Translated);

    StreamSet * OutputBytes = P.getOutputStreamSet("OutputBytes");
    P.CreateKernelCall<P2SKernel>(Translated, OutputBytes);
    return P.compile();
}

//  A map of codepoints as a UTF-8 character map: the characters mapped to
//  each target, those mapped to themselves left out.
static UTF8_CharMap charMapOf(const unicode::TranslationMap & map) {
    std::map<UCD::codepoint_t, UCD::UnicodeSet> byTarget;
    for (const auto & m : map) {
        if (m.first != m.second) byTarget[m.second].insert(m.first);
    }
    UTF8_CharMap result;
    for (const auto & t : byTarget) {
        result.emplace_back(t.second, std::u32string(1, static_cast<char32_t>(t.first)));
    }
    return result;
}

//  The explicit mappings of a codepoint property: those of the codepoints
//  neither mapped to themselves nor to the null string.
static unicode::TranslationMap explicitMap(const UCD::CodePointPropertyObject & p) {
    unicode::TranslationMap map;
    const UCD::UnicodeSet mapped = ~(p.GetReflexiveSet() + p.GetNullSet());
    for (const auto & range : mapped) {
        for (UCD::codepoint_t cp = range.first; cp <= range.second; cp++) {
            map.emplace(cp, p.GetCodePointValue(cp));
        }
    }
    return map;
}

int main(int argc, char *argv[]) {
    //  ParseCommandLineOptions uses the LLVM CommandLine processor, but we also add
    //  standard Parabix command line options such as -help, -ShowPablo and many others.
    codegen::ParseCommandLineOptions(argc, argv, {&Xch_Options, &toolio::InputOutputOptions, &codegen::JIT_InfoOptions, &codegen::InstrumentationOptions});

    std::vector<unicode::BitTranslationSets> xfrms;
    unicode::BitTranslationSets insertion_bixnum;
    UTF8_CharMap utf8Map;
    if (XfrmProperty != "") {
        std::string canon = UCD::canonicalize_value_name(XfrmProperty);
        UCD::property_t prop = UCD::getPropertyCode(canon);
        if (prop == UCD::Undefined) {
            llvm::report_fatal_error(llvm::StringRef("Unknown property: " + XfrmProperty));
        }
        UCD::PropertyObject * propObj = UCD::getPropertyObject(prop);
        if (UCD::CodePointPropertyObject * p = dyn_cast<UCD::CodePointPropertyObject>(propObj)) {
            if (U21) {
                xfrms.push_back(p->GetBitTransformSets());
            } else {
                utf8Map = charMapOf(explicitMap(*p));
            }
        } else if (UCD::StringOverridePropertyObject * p = dyn_cast<UCD::StringOverridePropertyObject>(propObj)) {
            U21 = true;
            for (unsigned i = 0; i < p->MaxUnicodeInsertLength(); i++) {
                xfrms.push_back(p->GetBitTransformSets(i));
            }
            insertion_bixnum = p->GetUnicodeInsertLengthBixNumSets();
        } else {
            llvm::report_fatal_error("Specified property is neither codepoint nor string override property.");
        }
    } else if (SrcChars != "" && TgtChars != "") {
        unicode::TranslationMap charmap;
        std::u32string src = util::utf8ToUTF32(SrcChars);
        std::u32string tgt = util::utf8ToUTF32(TgtChars);
        if (src.empty() || tgt.empty()) {
            llvm::report_fatal_error("The source and target characters must be well-formed UTF-8.");
        }
        for (unsigned i = 0; i < src.size(); i++) {
            charmap.emplace(UCD::codepoint_t(src[i]), UCD::codepoint_t(tgt[std::min<size_t>(i, tgt.size() - 1)]));
        }
        if (U21) {
            xfrms.push_back(unicode::ComputeBitTranslationSets(charmap));
        } else {
            utf8Map = charMapOf(charmap);
        }
    } else {
        llvm::report_fatal_error("Need either a codepoint property (prop=...) or a source-target (src=..., tgt=...) mapping.");
    }
    toolio::Input in;
    if (!toolio::openInput(inputFile, in) || !toolio::openOutput()) {
        return 1;
    }
    CPUDriver driver("xfrm_function");
    //  Build and compile the Parabix pipeline by calling the Pipeline function above.
    XfrmFunctionType fn;
    StreamSetPtr xlated;
    if (U21) {
        fn = generateU21_pipeline(driver, xfrms, insertion_bixnum);
    } else {
        fn = generateUTF8_pipeline(driver, utf8Map);
    }
    fn(xlated, in.useMMap, in.fd);
    toolio::closeInput(in);
    toolio_write(toolio::outputFD(), xlated.data(), xlated.length());
    return toolio::finishOutput() ? 0 : 1;
}
