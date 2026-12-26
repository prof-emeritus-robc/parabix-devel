/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include "pretokenizer.h"

#include <re/cc/cc_compiler.h>
#include <re/cc/cc_compiler_target.h>
#include <re/adt/adt.h>
#include <re/adt/re_utility.h>
#include <re/parse/parser.h>
#include <re/unicode/resolve_properties.h>
#include <re/cc/cc_kernel.h>
#include <re/unicode/regex_passes.h>
#include <re/unicode/boundaries.h>
#include <re/analysis/collect_ccs.h>
#include <re/transforms/re_transformer.h>
#include <re/transforms/re_multiplex.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/re/regexp_engine.h>
#include <kernel/unicode/UCD_property_kernel.h>
#include <kernel/unicode/charclasses.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/unicode/boundary_kernels.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <pablo/pablo.h>
#include <llvm/Support/raw_ostream.h>
#include <functional>
#include <map>
#include <vector>
#include <string>
#include <toolchain/toolchain.h>
#include <kernel/streamutils/stream_select.h>
#include "bpe.h"

using namespace llvm;
using namespace codegen;
using namespace kernel;
using namespace pablo;
using namespace re;

//  Debug macros 
#define SHOW_STREAM(name) if (codegen::EnableIllustrator) P.captureBitstream(#name, name)
#define SHOW_BIXNUM(name) if (codegen::EnableIllustrator) P.captureBixNum(#name, name)
#define SHOW_BYTES(name)  if (codegen::EnableIllustrator) P.captureByteData(#name, name)

//  Helper: split-code string for kernel naming 
static std::string SplitCode(SplitBehaviorMode s) {
    if (s == isolated)          return "i";
    if (s == contiguous)        return "c";
    if (s == mergedwithprevious) return "p";
    if (s == mergedwithnext)    return "n";
    if (s == excludewhitespace) return "r";
    if (s == removed)           return "x";
    return "d";
}

//  Kernel classes 

// Remove first position mark from insertion mask
class RemoveFirstMarkKernel : public PabloKernel {
public:
    RemoveFirstMarkKernel(LLVMTypeSystemInterface & ts,
                          StreamSet * inputMask,
                          StreamSet * outputMask)
    : PabloKernel(ts, "removeFirstMarkKernel",
                  {Binding{"inputMask", inputMask}},
                  {Binding{"outputMask", outputMask}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * mask = getInputStreamSet("inputMask")[0];
        PabloAST * notAtFirst = pb.createAdvance(pb.createOnes(), 1);
        PabloAST * result = pb.createAnd(mask, notAtFirst);
        writeOutputStreamSet("outputMask", std::vector<PabloAST*>{result});
    }
};

// The kernel's name: the default LF keeps the old name; any other separator is in the name,
// since the object cache tells kernels apart by name.
static std::string separatorKernelName(uint32_t separator) {
    if (separator == 0x0A) return "addUnicodeLineSeparators";
    char name[48];
    std::snprintf(name, sizeof(name), "addUnicodeSeparators_%X", unsigned(separator));
    return name;
}

// Unicode separator insertion kernel: writes the separator codepoint (default LF, 0x0A) at
// token boundaries
class AddUnicodeLineSeparators : public PabloKernel {
public:
    AddUnicodeLineSeparators(LLVMTypeSystemInterface & ts,
                             StreamSet * insertMask,
                             StreamSet * spreadBasis,
                             StreamSet * finalBasis,
                             uint32_t separator)
    : PabloKernel(ts, separatorKernelName(separator),
                  {Binding{"insertMask", insertMask}, Binding{"spreadBasis", spreadBasis}},
                  {Binding{"finalBasis", finalBasis}})
    , mSeparator(separator) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * insert = getInputStreamSet("insertMask")[0];
        std::vector<PabloAST *> basis = getInputStreamSet("spreadBasis");

        std::vector<PabloAST *> out(basis.size());
        for (unsigned i = 0; i < basis.size(); ++i) out[i] = basis[i];

        // The inserted positions hold zero, so setting the separator's one bits writes it.
        PabloAST * insertMark = pb.createNot(insert);
        for (unsigned i = 0; i < out.size(); ++i) {
            if ((mSeparator >> i) & 1) out[i] = pb.createOr(out[i], insertMark);
        }
        writeOutputStreamSet("finalBasis", out);
    }
private:
    const uint32_t mSeparator;
};

// AND kernel
class AndKernel : public PabloKernel {
public:
    AndKernel(LLVMTypeSystemInterface & ts,
              StreamSet * input1,
              StreamSet * input2,
              StreamSet * output)
    : PabloKernel(ts, "andKernel",
                  {Binding{"input1", input1}, Binding{"input2", input2}},
                  {Binding{"output", output}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * stream1 = getInputStreamSet("input1")[0];
        PabloAST * u8index = getInputStreamSet("input2")[0];
        PabloAST * result = pb.createAnd(stream1, u8index);
        writeOutputStreamSet("output", std::vector<PabloAST*>{result});
    }
};

// NOT kernel
class NotKernel : public PabloKernel {
public:
    NotKernel(LLVMTypeSystemInterface & ts,
              StreamSet * input,
              StreamSet * output)
    : PabloKernel(ts, "notKernel",
                  {Binding{"input", input}},
                  {Binding{"output", output}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * stream = getInputStreamSet("input")[0];
        PabloAST * result = pb.createNot(stream);
        writeOutputStreamSet("output", std::vector<PabloAST*>{result});
    }
};

// OR kernel
class OrKernel : public PabloKernel {
public:
    OrKernel(LLVMTypeSystemInterface & ts,
             StreamSet * input1,
             StreamSet * input2,
             StreamSet * output)
    : PabloKernel(ts, "orKernel",
                  {Binding{"input1", input1}, Binding{"input2", input2}},
                  {Binding{"output", output}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * stream1 = getInputStreamSet("input1")[0];
        PabloAST * stream2 = getInputStreamSet("input2")[0];
        PabloAST * result = pb.createOr(stream1, stream2);
        writeOutputStreamSet("output", std::vector<PabloAST*>{result});
    }
};

// Unicode Alphanumeric Detection kernel (Letter OR Number)
class UnicodeAlphanumericDetector : public PabloKernel {
public:
    UnicodeAlphanumericDetector(LLVMTypeSystemInterface & ts,
                                StreamSet * BasisBits,
                                StreamSet * AlphanumericMask,
                                StreamSet * LetterStream,
                                StreamSet * NumberStream)
    : PabloKernel(ts, "unicodeAlphanumericDetector",
                  {Binding{"LetterStream", LetterStream},
                   Binding{"NumberStream", NumberStream}},
                  {Binding{"AlphanumericMask", AlphanumericMask}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * letter = getInputStreamSet("LetterStream")[0];
        PabloAST * number = getInputStreamSet("NumberStream")[0];
        PabloAST * alphanumeric = pb.createOr(letter, number);
        writeOutputStreamSet("AlphanumericMask", std::vector<PabloAST*>{alphanumeric});
    }
};

// ByteLevel transform: OR bit 8 for codepoints in [0x00, 0x20]
class ByteLevelTransformKernel : public PabloKernel {
public:
    ByteLevelTransformKernel(LLVMTypeSystemInterface & ts,
                              StreamSet * U21codepoints,
                              StreamSet * InvisibleMask,
                              StreamSet * U21transformed)
    : PabloKernel(ts, "byteLevelTransform",
                  {Binding{"codepoints", U21codepoints}, Binding{"invisible", InvisibleMask}},
                  {Binding{"transformed", U21transformed}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> u21 = getInputStreamSet("codepoints");
        PabloAST * invisible = getInputStreamSet("invisible")[0];

        std::vector<PabloAST *> out(21);
        for (unsigned i = 0; i < 21; i++) {
            out[i] = (i == 8) ? pb.createOr(u21[i], invisible) : u21[i];
        }
        writeOutputStreamSet("transformed", out);
    }
};

// ByteLevel GPT-2 byte encoding kernel
class ByteLevelGPT2Kernel : public PabloKernel {
public:
    ByteLevelGPT2Kernel(LLVMTypeSystemInterface & ts,
                        StreamSet * BasisBits,
                        StreamSet * GPT2Codepoints,
                        StreamSet * FirstByteMask)
    : PabloKernel(ts, "byteLevelGPT2",
                  {Binding{"basis", BasisBits}},
                  {Binding{"codepoints", GPT2Codepoints},
                   Binding{"firstbyte",  FirstByteMask}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> b = getInputStreamSet("basis");

        cc::Parabix_CC_Compiler_Builder ccc(b);
        PabloAST * isZone1 = ccc.compileCC(makeByte(0x00, 0x20), pb);
        PabloAST * isZone2 = ccc.compileCC(makeByte(0x7F),        pb);
        PabloAST * isZone3 = ccc.compileCC(makeByte(0x80, 0xA0),  pb);
        PabloAST * isZone4 = ccc.compileCC(makeByte(0xAD),        pb);

        PabloAST * notPass = pb.createOr(isZone2, pb.createOr(isZone3, isZone4));
        PabloAST * isPass  = pb.createNot(notPass);

        PabloAST * c2 = pb.createAnd(b[2], b[1]);
        PabloAST * c3 = pb.createAnd(b[3], c2);
        PabloAST * c4 = pb.createAnd(b[4], c3);
        PabloAST * z3[8];
        z3[0] = b[0];
        z3[1] = pb.createNot(b[1]);
        z3[2] = pb.createXor(b[2], b[1]);
        z3[3] = pb.createXor(b[3], c2);
        z3[4] = pb.createXor(b[4], c3);
        z3[5] = pb.createXor(pb.createNot(b[5]), c4);
        z3[6] = pb.createOr(b[5], c4);
        z3[7] = pb.createZeroes();

        std::vector<PabloAST *> out(21);
        out[8] = pb.createOr(isZone1, pb.createOr(isZone2, pb.createOr(isZone3, isZone4)));
        for (unsigned i = 9; i < 21; i++) out[i] = pb.createZeroes();

        constexpr uint32_t zone2_low = 33;
        constexpr uint32_t zone4_low = 67;
        for (unsigned i = 0; i < 8; i++) {
            PabloAST * pass = pb.createAnd(isPass, b[i]);
            PabloAST * z3c  = pb.createAnd(isZone3, z3[i]);
            PabloAST * z2c  = ((zone2_low >> i) & 1)
                              ? static_cast<PabloAST *>(isZone2)
                              : static_cast<PabloAST *>(pb.createZeroes());
            PabloAST * z4c  = ((zone4_low >> i) & 1)
                              ? static_cast<PabloAST *>(isZone4)
                              : static_cast<PabloAST *>(pb.createZeroes());
            out[i] = pb.createOr(pass, pb.createOr(z3c, pb.createOr(z2c, z4c)));
        }
        writeOutputStreamSet("codepoints", out);

        PabloAST * isCont     = pb.createAnd(b[7], pb.createNot(b[6]));
        PabloAST * isFirstByte = pb.createNot(isCont);
        writeOutputStreamSet("firstbyte", std::vector<PabloAST *>{isFirstByte});
    }
};

// Detect ASCII space (0x20) positions
class WhitespaceDetector : public PabloKernel {
public:
    WhitespaceDetector(LLVMTypeSystemInterface & ts,
                       StreamSet * BasisBits,
                       StreamSet * WhitespaceMask)
    : PabloKernel(ts, "whitespaceDetector" + BasisBits->shapeString(),
                  {Binding{"BasisBits", BasisBits}},
                  {Binding{"WhitespaceMask", WhitespaceMask}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> basis = getInputStreamSet("BasisBits");
        PabloAST * isSpace = basis[5];
        for (unsigned i = 0; i < basis.size(); ++i) {
            if (i == 5) continue;
            isSpace = pb.createAnd(isSpace, pb.createNot(basis[i]));
        }
        writeOutputStreamSet("WhitespaceMask", std::vector<PabloAST*>{isSpace});
    }
};

// Convert split marks to token boundaries according to behavior mode
class SplitMarksToTokens : public PabloKernel {
public:
    SplitMarksToTokens(LLVMTypeSystemInterface & ts,
                       SplitBehaviorMode b,
                       StreamSet * SplitMarks,
                       StreamSet * ResultBoundaries)
    : PabloKernel(ts, "SplitMarksToTokens:" + SplitCode(b),
                  {Binding{"SplitMarks", SplitMarks}},
                  {Binding{"ResultBoundaries", ResultBoundaries}}), mBehavior(b) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * SplitMarks = getInputStreamSet("SplitMarks")[0];
        PabloAST * SplitRun1 = pb.createAnd(pb.createAdvance(pb.createNot(SplitMarks), 1), SplitMarks);
        PabloAST * SplitRunFollow = pb.createAnd(pb.createAdvance(SplitMarks, 1), pb.createNot(SplitMarks));
        PabloAST * result = nullptr;
        if (mBehavior == contiguous)        result = pb.createOr(SplitRun1, SplitRunFollow);
        else if (mBehavior == mergedwithprevious) result = SplitRunFollow;
        else if (mBehavior == excludewhitespace) result = SplitRunFollow;
        else if (mBehavior == mergedwithnext) result = SplitRun1;
        else /* isolated */                 result = pb.createOr(SplitMarks, SplitRunFollow);
        writeOutputStreamSet("ResultBoundaries", std::vector<PabloAST*>{result});
    }
private:
    SplitBehaviorMode mBehavior;
};

// Isolated behavior: token boundaries + space-start boundaries
class IsolatedBehavior : public PabloKernel {
public:
    IsolatedBehavior(LLVMTypeSystemInterface & ts,
                     StreamSet * TokenBoundaries,
                     StreamSet * WhitespaceMask,
                     StreamSet * ResultBoundaries)
    : PabloKernel(ts, "isolatedBehavior",
                  {Binding{"TokenBoundaries", TokenBoundaries}, Binding{"WhitespaceMask", WhitespaceMask}},
                  {Binding{"ResultBoundaries", ResultBoundaries}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * boundaries = getInputStreamSet("TokenBoundaries")[0];
        PabloAST * whitespace = getInputStreamSet("WhitespaceMask")[0];
        PabloAST * spaceStart = pb.createAnd(whitespace, pb.createNot(pb.createAdvance(whitespace, 1)));
        PabloAST * result = pb.createOr(boundaries, spaceStart);
        writeOutputStreamSet("ResultBoundaries", std::vector<PabloAST*>{result});
    }
};

// MergedWithPrevious behavior: attach whitespace to previous word
class MergedWithPreviousBehavior : public PabloKernel {
public:
    MergedWithPreviousBehavior(LLVMTypeSystemInterface & ts,
                               StreamSet * TokenBoundaries,
                               StreamSet * WhitespaceMask,
                               StreamSet * ResultBoundaries)
    : PabloKernel(ts, "mergedWithPreviousBehavior",
                  {Binding{"TokenBoundaries", TokenBoundaries}, Binding{"WhitespaceMask", WhitespaceMask}},
                  {Binding{"ResultBoundaries", ResultBoundaries}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * boundaries = getInputStreamSet("TokenBoundaries")[0];
        PabloAST * whitespace = getInputStreamSet("WhitespaceMask")[0];
        PabloAST * result = pb.createAnd(boundaries, pb.createNot(whitespace));
        writeOutputStreamSet("ResultBoundaries", std::vector<PabloAST*>{result});
    }
};

// MergedWithNext behavior: attach whitespace to next word
class MergedWithNextBehavior : public PabloKernel {
public:
    MergedWithNextBehavior(LLVMTypeSystemInterface & ts,
                           StreamSet * TokenBoundaries,
                           StreamSet * WhitespaceMask,
                           StreamSet * ResultBoundaries)
    : PabloKernel(ts, "mergedWithNextBehavior",
                  {Binding{"TokenBoundaries", TokenBoundaries}, Binding{"WhitespaceMask", WhitespaceMask}},
                  {Binding{"ResultBoundaries", ResultBoundaries}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * boundaries = getInputStreamSet("TokenBoundaries")[0];
        PabloAST * whitespace = getInputStreamSet("WhitespaceMask")[0];
        PabloAST * result = pb.createAnd(boundaries, pb.createNot(pb.createAdvance(whitespace, 1)));
        writeOutputStreamSet("ResultBoundaries", std::vector<PabloAST*>{result});
    }
};

// Contiguous behavior: keep punctuation with words, separate spaces
class ContiguousBehavior : public PabloKernel {
public:
    ContiguousBehavior(LLVMTypeSystemInterface & ts,
                       StreamSet * TokenBoundaries,
                       StreamSet * WhitespaceMask,
                       StreamSet * AlphanumericMask,
                       StreamSet * PunctuationStream,
                       StreamSet * ResultBoundaries)
    : PabloKernel(ts, "contiguousBehavior",
                  {Binding{"TokenBoundaries", TokenBoundaries},
                   Binding{"WhitespaceMask", WhitespaceMask},
                   Binding{"AlphanumericMask", AlphanumericMask, FixedRate(), LookAhead(1)},
                   Binding{"PunctuationStream", PunctuationStream}},
                  {Binding{"ResultBoundaries", ResultBoundaries}}) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * boundaries  = getInputStreamSet("TokenBoundaries")[0];
        PabloAST * alphanumeric = getInputStreamSet("AlphanumericMask")[0];
        PabloAST * punctuation  = getInputStreamSet("PunctuationStream")[0];
        PabloAST * previousIsAlpha = pb.createAdvance(alphanumeric, 1);
        PabloAST * punctAfterAlpha = pb.createAnd(punctuation, previousIsAlpha);
        PabloAST * result = pb.createAnd(boundaries, pb.createNot(punctAfterAlpha));
        writeOutputStreamSet("ResultBoundaries", std::vector<PabloAST*>{result});
    }
};

// HF's Punctuation(behavior): the behaviour acts on the MATCHES of the pre-tokenizer, here
// every punctuation character (BERT class) on its own, and the text between them is one
// non-match piece (HF tokenizers v0.23.3, tokenizer/normalizer.rs NormalizedString::split;
// pattern.rs, the Fn(char) -> bool pattern). The input boundaries are those of "isolated":
// every match and the start of every non-match run. With M the match mask and Mp its value
// at the previous codepoint, a behaviour drops the boundaries that HF merges away:
//   removed            M          the matches are deleted afterwards (stage 2b), so only the
//                                  starts of the non-match runs separate pieces
//   contiguous         M & Mp     two matches in a row form one piece ("!!", "--")
//   mergedwithprevious M & ~Mp    a match right after a non-match piece joins that piece
//   mergedwithnext     ~M & Mp    a non-match piece right after a match takes that match
// "isolated" needs no kernel: the boundaries are already HF's.
class PunctuationBehavior : public PabloKernel {
public:
    PunctuationBehavior(LLVMTypeSystemInterface & ts,
                        SplitBehaviorMode b,
                        StreamSet * TokenBoundaries,
                        StreamSet * MatchMask,
                        StreamSet * ResultBoundaries)
    : PabloKernel(ts, "punctuationBehavior:" + SplitCode(b),
                  {Binding{"TokenBoundaries", TokenBoundaries}, Binding{"MatchMask", MatchMask}},
                  {Binding{"ResultBoundaries", ResultBoundaries}}), mBehavior(b) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * boundaries = getInputStreamSet("TokenBoundaries")[0];
        PabloAST * M  = getInputStreamSet("MatchMask")[0];
        PabloAST * Mp = pb.createAdvance(M, 1);
        PabloAST * drop = nullptr;
        if (mBehavior == removed)                 drop = M;
        else if (mBehavior == contiguous)         drop = pb.createAnd(M, Mp);
        else if (mBehavior == mergedwithprevious) drop = pb.createAnd(M, pb.createNot(Mp));
        else /* mergedwithnext */                 drop = pb.createAnd(pb.createNot(M), Mp);
        PabloAST * result = pb.createAnd(boundaries, pb.createNot(drop));
        writeOutputStreamSet("ResultBoundaries", std::vector<PabloAST*>{result});
    }
private:
    SplitBehaviorMode mBehavior;
};

// Detect positions of a specific delimiter codepoint
class CharDelimiterKernel : public PabloKernel {
public:
    CharDelimiterKernel(LLVMTypeSystemInterface & ts,
                        StreamSet * InputStreams,
                        StreamSet * DelimMask,
                        uint32_t delimCodepoint)
    : PabloKernel(ts, "charDelimiter_" + std::to_string(delimCodepoint)
                       + "_w" + std::to_string(InputStreams->getNumElements()),
                  {Binding{"InputStreams", InputStreams}},
                  {Binding{"DelimMask", DelimMask}}),
      mDelimCodepoint(delimCodepoint) {}

protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> b = getInputStreamSet("InputStreams");
        PabloAST * result = pb.createOnes();
        for (unsigned i = 0; i < b.size(); i++) {
            bool bit_set = (mDelimCodepoint >> i) & 1;
            result = pb.createAnd(result, bit_set ? b[i] : pb.createNot(b[i]));
        }
        writeOutputStreamSet("DelimMask", std::vector<PabloAST*>{result});
    }
private:
    uint32_t mDelimCodepoint;
};

// InFileNonSpaceKernel — nonspace = InFile(NOT space).
//
// GPT2PretokenBoundaryKernel must distinguish "the next codepoint IS a non-space"
// from "there IS no next codepoint". Pablo LookAhead past end-of-input yields 0, so
// NOT(LookAhead(space,1)) is TRUE at the final position — which wrongly splits a
// TRAILING whitespace run, because HF's "\s+(?!\S)" succeeds at EOF and keeps the
// whole run as one pretoken ("a  " → HF "a","ĠĠ"; the buggy form gave "a","Ġ","Ġ").
// InFile() masks the padding past EOF to 0 (it ANDs with NOT EOFmask), so
// LookAhead(nonspace, 1) is 0 at the last codepoint and the run stays intact.
class InFileNonSpaceKernel : public PabloKernel {
public:
    InFileNonSpaceKernel(LLVMTypeSystemInterface & ts,
                         StreamSet * space, StreamSet * nonspace)
    : PabloKernel(ts, "InFileNonSpace",
                  {Binding{"space", space}}, {Binding{"nonspace", nonspace}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * sp = getInputStreamSet("space")[0];
        pb.createAssign(pb.createExtract(getOutputStreamVar("nonspace"), pb.getInteger(0)),
                        pb.createInFile(pb.createNot(sp)));
    }
};

// InFile(ones) at the rate of `ref`: marks every input position, 0 past the end.
class InFileOnesKernel : public PabloKernel {
public:
    InFileOnesKernel(LLVMTypeSystemInterface & ts, StreamSet * ref, StreamSet * ones)
    : PabloKernel(ts, "InFileOnes", {Binding{"ref", ref}}, {Binding{"ones", ones}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        pb.createAssign(pb.createExtract(getOutputStreamVar("ones"), pb.getInteger(0)),
                        pb.createInFile(pb.createOnes()));
    }
};

// --pretok-class-code: the nine GPT-2 classes fall into 10 disjoint categories, coded in 4
// bits (b3 b2 b1 b0), so 4 streams are compressed instead of 9:
//   other 0000, ' 0001, number 0010, whitespace 0100, 0x20 0101,
//   letter 1000, [sdmt] 1001, l 1010, [rv] 1011, e 1100.
// Each code bit is one Unicode set (gpt2ClassCode builds them); class i of kGPT2Classes
// order (space, spaceLit, letter, number, ', sdmt, l, rv, e) decodes from the bits
// k = {b0, b1, b2, b3}.
static PabloAST * gpt2DecodeClass(PabloBuilder & pb, const std::vector<PabloAST *> & k, unsigned i) {
    PabloAST * const b0 = k[0], * const b1 = k[1], * const b2 = k[2], * const b3 = k[3];
    auto n = [&](PabloAST * x) { return pb.createNot(x); };
    switch (i) {
        case 0: return pb.createAnd(n(b3), b2);                                        // space
        case 1: return pb.createAnd(pb.createAnd(n(b3), b2), b0);                      // 0x20
        case 2: return b3;                                                             // letter
        case 3: return pb.createAnd(pb.createAnd(n(b3), n(b2)), pb.createAnd(b1, n(b0)));   // number
        case 4: return pb.createAnd(pb.createAnd(n(b3), n(b2)), pb.createAnd(n(b1), b0));   // '
        case 5: return pb.createAnd(pb.createAnd(b3, n(b2)), pb.createAnd(n(b1), b0));      // [sdmt]
        case 6: return pb.createAnd(pb.createAnd(b3, n(b2)), pb.createAnd(b1, n(b0)));      // l
        case 7: return pb.createAnd(pb.createAnd(b3, n(b2)), pb.createAnd(b1, b0));         // [rv]
        default: return pb.createAnd(b3, b2);                                          // e
    }
}

// GPT2PretokenBoundaryKernel — GPT-2 pretoken STARTS via CHARACTER-CLASS transitions
// (parallel leftmost-longest), replacing the RE_Kernel route which over-marks (it
// matches all positions in parallel, so overlapping arms like " '" vs "'t" and
// " star" vs "star" produce spurious boundaries). A GPT-2 pretoken is: an optional
// SINGLE leading space + a maximal run of ONE class (Letter/Number/Other), or a
// whitespace run, plus the 'contraction glue. For disjoint class-runs, leftmost-longest
// == "boundary at each class transition", computable in one parallel pass.
// Inputs (codepoint domain, 1-bit): space (LookAhead 1 to peek the next codepoint),
//   letter, number, apostrophe. Output: boundary (1 at each pretoken's first codepoint).
class GPT2PretokenBoundaryKernel : public PabloKernel {
public:
    // space    = full \p{White_Space} (the HF \s class: 0x20, tab/newline, NBSP U+00A0,
    //            and the other Unicode White_Space codepoints) — drives run-splitting.
    // spaceLit = the literal 0x20 ONLY (HF's " ?" optional-leading-space is 0x20, not \s)
    //            — the only whitespace that attaches FORWARD to the following word.
    // sdmt/cl/cvr/ce: single-codepoint classes for the contraction suffixes — [sdmt]
    // (single), l, [vr], e (for ll / ve / re). LookAhead(2) so the apostrophe can peek
    // its next 1–2 codepoints. HF's '(?:[sdmt]|ll|ve|re) is lowercase / case-sensitive.
    // nonspace = InFile(NOT space), supplied by InFileNonSpaceKernel. Used INSTEAD of
    // NOT(LookAhead(space,1)) so that "no next codepoint" (EOF) is distinguishable
    // from "next codepoint is a non-space" — see InFileNonSpaceKernel above.
    GPT2PretokenBoundaryKernel(LLVMTypeSystemInterface & ts,
                               StreamSet * space, StreamSet * nonspace,
                               StreamSet * spaceLit,
                               StreamSet * letter, StreamSet * number,
                               StreamSet * apostrophe,
                               StreamSet * sdmt, StreamSet * cl,
                               StreamSet * cvr, StreamSet * ce,
                               StreamSet * boundary)
    : PabloKernel(ts, "GPT2PretokenBoundary",
                  {Binding{"space", space, FixedRate(), LookAhead(1)},
                   Binding{"nonspace", nonspace, FixedRate(), LookAhead(1)},
                   Binding{"spaceLit", spaceLit},
                   Binding{"letter", letter}, Binding{"number", number},
                   Binding{"apostrophe", apostrophe},
                   Binding{"sdmt", sdmt, FixedRate(), LookAhead(2)},
                   Binding{"cl",   cl,   FixedRate(), LookAhead(2)},
                   Binding{"cvr",  cvr,  FixedRate(), LookAhead(2)},
                   Binding{"ce",   ce,   FixedRate(), LookAhead(2)}},
                  {Binding{"boundary", boundary}}), mCombined(false) {}
    // --pretok-compress-classes: the same nine classes as one set, in kGPT2Classes order, or
    // (--pretok-class-code, 4 streams) as the 4-bit code of gpt2ClassCode.
    GPT2PretokenBoundaryKernel(LLVMTypeSystemInterface & ts, StreamSet * classes,
                               StreamSet * nonspace, StreamSet * boundary)
    : PabloKernel(ts, "GPT2PretokenBoundary_c" + std::to_string(classes->getNumElements()),
                  {Binding{"classes", classes, FixedRate(), LookAhead(2)},
                   Binding{"nonspace", nonspace, FixedRate(), LookAhead(1)}},
                  {Binding{"boundary", boundary}}), mCombined(true) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> c;
        if (mCombined) c = getInputStreamSet("classes");
        const bool code4 = mCombined && c.size() == 4;
        // class i at `ahead` codepoints ahead, decoded from the 4-bit code when code4
        std::vector<PabloAST *> codeAt[3];
        auto cls = [&](const char * name, unsigned i, unsigned ahead) -> PabloAST * {
            if (!code4) {
                PabloAST * s = mCombined ? c[i] : getInputStreamSet(name)[0];
                return ahead ? pb.createLookahead(s, ahead) : s;
            }
            std::vector<PabloAST *> & k = codeAt[ahead];
            if (k.empty()) for (PabloAST * s : c) k.push_back(ahead ? pb.createLookahead(s, ahead) : s);
            return gpt2DecodeClass(pb, k, i);
        };
        PabloAST * space    = cls("space", 0, 0);        // full \p{White_Space}
        PabloAST * spaceLit = cls("spaceLit", 1, 0);     // literal 0x20 only
        PabloAST * letter   = cls("letter", 2, 0);
        PabloAST * number   = cls("number", 3, 0);
        PabloAST * apos     = cls("apostrophe", 4, 0);

        PabloAST * nonspace = pb.createNot(space);
        PabloAST * other    = pb.createAnd(nonspace, pb.createNot(pb.createOr(letter, number)));

        // previous-codepoint values (Advance = delay by 1)
        PabloAST * Lp     = pb.createAdvance(letter,   1);
        PabloAST * Np     = pb.createAdvance(number,   1);
        PabloAST * Op     = pb.createAdvance(other,    1);
        PabloAST * Wp     = pb.createAdvance(space,    1);   // prev codepoint is whitespace
        PabloAST * SpLitP = pb.createAdvance(spaceLit, 1);   // prev codepoint is a literal 0x20

        // same non-space class as the previous codepoint (L→L / N→N / O→O = no boundary)
        PabloAST * sameClass = pb.createOr(pb.createAnd(letter, Lp),
                               pb.createOr(pb.createAnd(number, Np),
                                           pb.createAnd(other,  Op)));

        // nonspace[i+1], and FALSE when there is no i+1 at all. The earlier form
        // NOT(LookAhead(space,1)) also fired at end-of-input (LookAhead past EOF is 0),
        // splitting trailing whitespace runs that HF keeps whole via "\s+(?!\S)".
        PabloAST * nonspaceIn = getInputStreamSet("nonspace")[0];
        PabloAST * nsAhead = pb.createLookahead(nonspaceIn, 1);

        // A) LAST whitespace char of a run before a nonspace ALWAYS opens a token. A
        //    literal 0x20 attaches FORWARD into the word (HF " ?\p{L/N}+" / " ?[^\s..]+");
        //    a non-0x20 whitespace (e.g. NBSP U+00A0) CANNOT attach (" ?" is 0x20 only),
        //    so it is a lone "\s+" token. Both cases start a new token at this position.
        PabloAST * wsBeforeNS  = pb.createAnd(space, nsAhead);
        // B) whitespace-run START (prev not whitespace) — opens the run's leading token.
        PabloAST * spaceStart  = pb.createAnd(space, pb.createNot(Wp));
        // C) non-space run start: a class transition, UNLESS the prev codepoint is an
        //    attaching literal 0x20 (then the word joins that space's " ?word" token).
        //    Prev being a non-0x20 whitespace (NBSP) or a different nonspace class → the
        //    word starts fresh (NBSP does not attach), so wordStart fires there.
        PabloAST * wordStart   = pb.createAnd(nonspace,
                                 pb.createAnd(pb.createNot(sameClass), pb.createNot(SpLitP)));

        PabloAST * boundary = pb.createOr(wsBeforeNS, pb.createOr(spaceStart, wordStart));

        // Contraction 's|'t|'d|'m|'ll|'ve|'re — HF's '(?:[sdmt]|ll|ve|re), LOWERCASE and
        // CASE-SENSITIVE, exactly 1 or 2 suffix letters. Because the contraction arm is
        // FIRST in HF's alternation, it wins whenever the scanner RESUMES at the
        // apostrophe. It resumes there unless the previous codepoint swallowed it, which
        // happens in exactly two cases:
        //   prev == literal 0x20 → " ?[^\s\p{L}\p{N}]+" takes " '" (e.g. " 'there")
        //   prev is Other        → that arm's maximal run already absorbed it ("x?'s" → "?'","s")
        // Everything else resumes at the apostrophe and forms a contraction:
        //   prev L / N            → \p{L}+ / \p{N}+ stop before it ("don't", "3's")
        //   prev non-0x20 \s      → " ?" is 0x20-ONLY so it cannot attach; that whitespace
        //                           is a lone "\s+" token ("a\n'default" → "'d","efault";
        //                           same for tab and NBSP)
        //   BOF                   → nothing precedes ("'default" → "'d","efault")
        // Stating it as a NEGATIVE covers BOF for free: at position 0 every Advance is 0,
        // so neither exclusion fires. (The earlier form required prev L|N, which silently
        // dropped the newline / tab / NBSP / BOF cases — one such site was the ONLY
        // divergence in 5.4M tokens over 24 MB of openwebtext: Django "'default':".)
        PabloAST * aposSwallowed = pb.createOr(SpLitP, Op);   // prev 0x20, or prev Other
        PabloAST * wordApos = pb.createAnd(apos, pb.createNot(aposSwallowed));
        // Peek the 1–2 codepoints after the apostrophe (LookAhead on the suffix classes).
        // [sdmt] (single-letter suffix), 'l' (ll), [vr] / 'e' (ve / re), 1 or 2 codepoints on
        PabloAST * single = pb.createAnd(wordApos, cls("sdmt", 5, 1));              // 's 't 'd 'm  (span = 2 cp)
        PabloAST * dbl    = pb.createAnd(wordApos,                                  // 'll 've 're  (span = 3 cp)
                            pb.createOr(pb.createAnd(cls("cl", 6, 1), cls("cl", 6, 2)),
                                        pb.createAnd(cls("cvr", 7, 1), cls("ce", 8, 2))));
        // Suppress the boundary INSIDE the contraction span (its suffix letters join the
        // apostrophe token): +1 for single/double, +2 for the 2nd letter of a double.
        PabloAST * cSuppress = pb.createOr(pb.createAdvance(pb.createOr(single, dbl), 1),
                                           pb.createAdvance(dbl, 2));
        // FORCE a boundary right AFTER the span — the next letter starts a fresh word
        // ("Ne've"+"r", "word's"+"tuff") which sameClass would otherwise glue. Past-EOF
        // Advance yields 0, so a contraction at end of input forces nothing.
        PabloAST * cForce = pb.createOr(pb.createAdvance(single, 2),
                                        pb.createAdvance(dbl, 3));
        boundary = pb.createOr(pb.createAnd(boundary, pb.createNot(cSuppress)), cForce);

        writeOutputStreamSet("boundary", std::vector<PabloAST*>{boundary});
    }
private:
    const bool mCombined;
};

// --pretok-compress-classes: InFileNonSpaceKernel on stream 0 (space) of the class set.
class GPT2NonSpaceKernel : public PabloKernel {
public:
    GPT2NonSpaceKernel(LLVMTypeSystemInterface & ts, StreamSet * classes, StreamSet * nonspace)
    : PabloKernel(ts, "GPT2NonSpace_c" + std::to_string(classes->getNumElements()),
                  {Binding{"classes", classes}}, {Binding{"nonspace", nonspace}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> c = getInputStreamSet("classes");
        PabloAST * space = c.size() == 4 ? gpt2DecodeClass(pb, c, 0) : c[0];   // --pretok-class-code
        pb.createAssign(pb.createExtract(getOutputStreamVar("nonspace"), pb.getInteger(0)),
                        pb.createInFile(pb.createNot(space)));
    }
};

// --pretok-compress-classes: ByteLevelGPT2Kernel's firstbyte output alone (the first byte
// of each UTF-8 sequence), without its 21 codepoint streams.
class GPT2FirstByteKernel : public PabloKernel {
public:
    GPT2FirstByteKernel(LLVMTypeSystemInterface & ts, StreamSet * BasisBits, StreamSet * FirstByteMask)
    : PabloKernel(ts, "GPT2FirstByte",
                  {Binding{"basis", BasisBits}}, {Binding{"firstbyte", FirstByteMask}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> b = getInputStreamSet("basis");
        PabloAST * isCont = pb.createAnd(b[7], pb.createNot(b[6]));
        writeOutputStreamSet("firstbyte", std::vector<PabloAST *>{pb.createNot(isCont)});
    }
};

//  Helper functions

// HF's \w, the Unicode word class of its regex engine (UTS #18): Alphabetic, marks,
// decimal digits, connector punctuation and the joiners ZWNJ/ZWJ. Not Letter + Number +
// '_': that left combining marks out of words (splitting "a" + U+0301, and Devanagari or
// Hebrew words at every vowel sign or point) and let other numbers such as superscript 2
// and 1/2 into them. Checked against HF's Whitespace() and Split(\w+) over every assigned
// codepoint in 4 contexts; what still differs is characters newer than HF's tables.
// onig: the \w of HF's tokenizers.Regex (Oniguruma), which Split() patterns use, instead
// of the Rust regex crate behind Whitespace(): it adds the Latin-1 numbers 2 3 1 1/4 1/2
// 3/4 (U+00B2, U+00B3, U+00B9, U+00BC..U+00BE) and leaves out ZWNJ and ZWJ.
static re::CC * hfWordCC(bool onig) {
    auto * gcObj = llvm::cast<UCD::EnumeratedPropertyObject>(UCD::getPropertyObject(UCD::gc));
    auto binarySet = [](UCD::property_t p) {
        return llvm::cast<UCD::BinaryPropertyObject>(UCD::getPropertyObject(p))->GetCodepointSet("Y");
    };
    UCD::UnicodeSet word = binarySet(UCD::Alpha) + gcObj->GetCodepointSet("M")
                         + gcObj->GetCodepointSet("Nd") + gcObj->GetCodepointSet("Pc");
    if (onig) {
        word = word + UCD::UnicodeSet(0xB2, 0xB3) + UCD::UnicodeSet(0xB9, 0xB9)
                    + UCD::UnicodeSet(0xBC, 0xBE);
    } else {
        word = word + binarySet(UCD::Join_C);
    }
    return re::makeCC(std::move(word), &cc::Unicode);
}

static void whiteSpaceLogic(PipelineBuilder & P,
                             StreamSet * U21Basis,
                             StreamSet * WSmask,
                             StreamSet * results)
{
    // generateRE_TokenizerRule(WhitespaceBoundary) parses the same
    // \w++|[^\w\s]++ string as BertPreTokenizer, which matchSearchPipeline
    // mis-compiles (confirmed: drops punct->word transitions after a short
    // possessive match). Build \w/\W transitions by hand instead, same
    // technique used for simpleWordBoundaries.
    StreamSet * WS_WordClass = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{hfWordCC(false)}, U21Basis, WS_WordClass);
    StreamSet * wsb = P.CreateStreamSet(1);
    P.CreateKernelCall<BoundaryKernel>(WS_WordClass, nullptr, wsb);
    StreamSet * wsFollows = P.CreateStreamSet(1);
    P.CreateKernelCall<SplitMarksToTokens>(excludewhitespace, WSmask, wsFollows);
    P.CreateKernelCall<OrKernel>(wsFollows, wsb, results);
    SHOW_STREAM(results);
}

static void applySplitBehaviorTransformation(
    PipelineBuilder & P,
    SplitBehaviorMode effectiveBehavior,
    StreamSet * spreadBasis,
    StreamSet * spreadWhitespaceMask,
    StreamSet * spreadTokenBoundaries,
    StreamSet * spreadAlphanumericMask,
    StreamSet * spreadPunctuationStream,
    StreamSet *& finalU21codepoints,
    StreamSet *& TransformedBoundaries)
{
    // Currently a pass-through; future behavior transformations applied here.
    finalU21codepoints = spreadBasis;
    TransformedBoundaries = spreadTokenBoundaries;
    SHOW_STREAM(TransformedBoundaries);
}

static StreamSet * buildREBasedTokenizer(
    PipelineBuilder & P,
    const std::string & prefixName,
    re::RE * rule,
    StreamSet * U21Basis)
{
    if (!rule) {
        llvm::errs() << "Error: null RE rule for " << prefixName << "\n";
        return nullptr;
    }
    StreamSet * WordBoundaries = P.CreateStreamSet(1, 1);
    RE_CompilerContext ctxt;
    ctxt.setCodeUnitContext(&cc::Unicode, U21Basis);
    RE_PipelineBuilder RE_PB(P, ctxt);
    RE_PB.matchSearchPipeline(rule, WordBoundaries);
    SHOW_STREAM(WordBoundaries);
    return WordBoundaries;
}

// BERT's punctuation rule = true \p{Punctuation} (Unicode gc=P) OR four
// hardcoded ASCII ranges (!-/, :-@, [-`, {-~). The framework's
// PunctuationBoundary ([[:punct:]]) is \p{Punctuation} ONLY, so it misses 9
// ASCII chars that are Unicode Symbol not Punctuation: $ + < = > ^ ` | ~.
// Confirmed directly against HF on "a~b". Built locally (research/tools/lex only,
// not boundaries.cpp) so other programs keep the narrower POSIX meaning.
//
// This constructs the RE by hand instead of parsing a wider bracket-expr
// string, replicating the parser's own "X++" possessive expansion (see
// parser.cpp extend_item) so it compiles through the exact same
// regex-engine boundary logic as the original pattern: every punctuation
// char isolated individually, INCLUDING from its punctuation neighbors.
// (A first attempt used a CC-transition/BoundaryKernel approach instead --
// that merges runs of consecutive punctuation, e.g. "...", "!!", "()",
// into one token, and regressed corpus accuracy from 53 to 156/200 failing
// lines. The single-char smoke test couldn't catch it.)
//
// HF's punctuation table is Unicode 8.0 (its unicode_categories crate), so the class is
// gc=P restricted to characters of Unicode <= 8.0, plus the two whose category changed
// since: U+166D CANADIAN SYLLABICS CHI SIGN (now So) and U+111C9 SHARADA SANDHI MARK (now
// Mn) were Po then. With the current tables, 142 newer characters split where HF keeps
// them in the word (per-codepoint sweep against Punctuation() and BertPreTokenizer()).
static re::CC * bertPunctuationCC() {
    auto * gcObj = llvm::cast<UCD::EnumeratedPropertyObject>(
        UCD::getPropertyObject(UCD::gc));
    auto * ageObj = llvm::cast<UCD::EnumeratedPropertyObject>(
        UCD::getPropertyObject(UCD::age));
    UCD::UnicodeSet upTo8;
    for (int v = UCD::AGE_ns::V1_1; v <= UCD::AGE_ns::V8_0; v++)
        upTo8 = upTo8 + ageObj->GetCodepointSet(v);
    re::CC * punctCC = re::makeCC((gcObj->GetCodepointSet("P") & upTo8)
                                  + UCD::UnicodeSet(0x166D, 0x166D) + UCD::UnicodeSet(0x111C9, 0x111C9),
                                  &cc::Unicode);
    re::CC * asciiPunctCC = re::makeCC({{0x21,0x2F},{0x3A,0x40},
                                         {0x5B,0x60},{0x7B,0x7E}}, &cc::Unicode);
    return re::makeCC(punctCC, asciiPunctCC);
}

static re::RE * buildBertPunctuationRule() {
    re::CC * bertPunctCC = bertPunctuationCC();
    re::RE * notBertPunctCC = re::makeComplement(bertPunctCC);
    re::RE * possessiveRun = re::makeSeq({
        re::makeRep(notBertPunctCC, 1, re::Rep::UNBOUNDED_REP),
        re::makeNegativeLookAheadAssertion(notBertPunctCC)});
    re::RE * rule = re::makeAlt({bertPunctCC, possessiveRun});
    return UCD::linkAndResolve(rule);
}

struct TokenizerConfig {
    re::RE_TokenizerKind kind;
    std::string prefix;
};

const static std::map<PreTokenizerMode, TokenizerConfig> TokenizerConfigs = {
    {whitespace,   {re::WhitespaceBoundary,    "WS"}},
    {whitespacesplit, {re::WhitespaceSplitBoundary, "WSS"}},
    {bytelevel,    {re::ByteLevelBoundary,      "BL"}},
    {bert,         {re::BertPreTokenizer,       "BERT"}}
};

//  Stage 2a: build token boundaries 

PreTokenizerResult buildPreTokenizerBoundaries(
    PipelineBuilder & P,
    StreamSet * BasisBits,
    StreamSet * U21codepoints,
    PreTokenizerMode preTokenizer,
    SplitBehaviorMode splitBehavior,
    const std::string & delimiterString)
{
    // Number property stream (always needed; may be recomputed for bytelevel)
    auto numberProp = re::makePropertyExpression(PropertyExpression::Kind::Codepoint, "Number");
    numberProp = cast<re::PropertyExpression>(UCD::linkAndResolve(numberProp));
    StreamSet * NumberStream = P.CreateStreamSet(1);
    P.CreateKernelCall<UnicodePropertyKernelBuilder>(numberProp, U21codepoints, NumberStream);
    SHOW_STREAM(NumberStream);

    // Whitespace mask: full \p{White_Space} (HF's \s -- 0x20, tab/newline, NBSP
    // U+00A0, etc.), shared by every pretokenizer mode's "excludewhitespace"/
    // "isolated"/"merged*"/"contiguous" behavior logic below (may be replaced for bytelevel
    // and chardelimiter, which need their own semantics). Previously this was
    // WhitespaceDetector, literal 0x20 ONLY -- correct for bytelevel's "optional
    // leading space" rule, but wrong for every other mode, which must discard
    // tab/newline/NBSP/etc. as plain delimiters the same way HF's Whitespace()
    // and WhitespaceSplit() do. Confirmed by differential test: those chars were
    // surviving as their own stray tokens instead of being discarded.
    auto wsProp = re::makePropertyExpression(PropertyExpression::Kind::Codepoint, "White_Space");
    wsProp = cast<re::PropertyExpression>(UCD::linkAndResolve(wsProp));
    StreamSet * WhitespaceMask = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<UnicodePropertyKernelBuilder>(wsProp, U21codepoints, WhitespaceMask);
    SHOW_STREAM(WhitespaceMask);

    StreamSet * WordBoundaries = nullptr;
    StreamSet * SW_WordClass = nullptr;  // set below iff preTokenizer == simpleWordBoundaries
    StreamSet * PunctMatch = nullptr;    // set below iff preTokenizer == punctuation: the
                                         // BERT punctuation characters, the matches HF's
                                         // Punctuation(behavior) acts on

    if (preTokenizer == simpleWordBoundaries) {
        // CLI help says "Boundaries between \w and \W characters" (a plain
        // character-class transition), NOT full UAX#29 word segmentation --
        // the previous UnicodePropertyLogic("word" boundary) call implemented
        // the latter, which is a different algorithm (confirmed divergent
        // from HF's Split(Regex(r"\w+"), isolated) on a stress sentence).
        // \w = hfWordCC(onig): HF's reference is Split(Regex(r"\w+")). BoundaryKernel
        // marks every transition of that mask, same mechanism already used for
        // chardelimiter below.
        SW_WordClass = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{hfWordCC(true)}, U21codepoints, SW_WordClass);

        WordBoundaries = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<BoundaryKernel>(SW_WordClass, nullptr, WordBoundaries);
    }
    else if (preTokenizer == whitespace) {
        WordBoundaries = P.CreateStreamSet(1, 1);
        whiteSpaceLogic(P, U21codepoints, WhitespaceMask, WordBoundaries);
        SHOW_STREAM(WordBoundaries);
    }
    else if (preTokenizer == bytelevel) {
        // GPT-2 pretoken boundaries via CHARACTER-CLASS transitions (parallel
        // leftmost-longest), NOT RE_Kernel (which over-marks — see kernel comment).
        // Classes are on the ORIGINAL codepoints (before the byte-level Ġ remap below),
        // since \p{L}/\p{N}/\s apply to the source text, not the remapped bytes.
        auto letterProp = re::makePropertyExpression(PropertyExpression::Kind::Codepoint, "Letter");
        letterProp = cast<re::PropertyExpression>(UCD::linkAndResolve(letterProp));
        StreamSet * BL_Letter = P.CreateStreamSet(1);
        P.CreateKernelCall<UnicodePropertyKernelBuilder>(letterProp, U21codepoints, BL_Letter);
        StreamSet * BL_Apostrophe = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<CharClassesKernel>(
            std::vector<re::CC *>{re::makeCC((codepoint_t)0x27)}, U21codepoints, BL_Apostrophe);
        // Contraction-suffix classes (HF's '(?:[sdmt]|ll|ve|re), lowercase): [sdmt] for
        // the single-letter suffix, l / [vr] / e for the double-letter ll / ve / re.
        StreamSet * BL_sdmt = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{
            re::makeCC(re::makeCC((codepoint_t)0x64),                     // d
            re::makeCC(re::makeCC((codepoint_t)0x6D),                     // m
                       re::makeCC((codepoint_t)0x73, (codepoint_t)0x74)))// s, t
            }, U21codepoints, BL_sdmt);
        StreamSet * BL_l = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<CharClassesKernel>(
            std::vector<re::CC *>{re::makeCC((codepoint_t)0x6C)}, U21codepoints, BL_l);   // l
        StreamSet * BL_vr = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<CharClassesKernel>(
            std::vector<re::CC *>{re::makeCC(re::makeCC((codepoint_t)0x72),
                                             re::makeCC((codepoint_t)0x76))}, U21codepoints, BL_vr); // r, v
        StreamSet * BL_e = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<CharClassesKernel>(
            std::vector<re::CC *>{re::makeCC((codepoint_t)0x65)}, U21codepoints, BL_e);   // e
        // Full \p{White_Space} (HF's \s): 0x20, tab/newline, NBSP U+00A0, etc. Drives
        // run-splitting. The shared WhitespaceMask computed above is now this same
        // full set (post-fix), so it's reused directly here instead of rebuilding it.
        StreamSet * BL_WSpace = WhitespaceMask;
        // nonspace = InFile(NOT space): lets the boundary kernel tell "next codepoint
        // is a non-space" apart from "no next codepoint", so a TRAILING whitespace run
        // is not split (HF's "\s+(?!\S)" matches the whole run at end-of-input).
        StreamSet * BL_NonSpace = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<InFileNonSpaceKernel>(BL_WSpace, BL_NonSpace);
        // spaceLit: the literal byte 0x20 ONLY (HF's " ?" optional-leading-space
        // rule) -- narrower than BL_WSpace. Built fresh here via WhitespaceDetector,
        // since the shared WhitespaceMask is now the broad \p{White_Space} set, not
        // this literal one.
        StreamSet * BL_SpaceLit = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<WhitespaceDetector>(U21codepoints, BL_SpaceLit);
        WordBoundaries = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<GPT2PretokenBoundaryKernel>(
            BL_WSpace, BL_NonSpace, BL_SpaceLit, BL_Letter, NumberStream, BL_Apostrophe,
            BL_sdmt, BL_l, BL_vr, BL_e, WordBoundaries);
        SHOW_STREAM(WordBoundaries);

        StreamSet * GPT2Codepoints = P.CreateStreamSet(21, 1);
        StreamSet * FirstByteMask  = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<ByteLevelGPT2Kernel>(BasisBits, GPT2Codepoints, FirstByteMask);
        SHOW_BIXNUM(GPT2Codepoints);

        StreamSet * ByteWordBoundaries = P.CreateStreamSet(1, 1);
        SpreadByMask(P, FirstByteMask, WordBoundaries, ByteWordBoundaries);

        // Switch to byte domain
        U21codepoints  = GPT2Codepoints;
        WordBoundaries = ByteWordBoundaries;

        // Recompute NumberStream in byte domain
        NumberStream = P.CreateStreamSet(1);
        P.CreateKernelCall<UnicodePropertyKernelBuilder>(numberProp, GPT2Codepoints, NumberStream);

        // Zero WhitespaceMask in byte domain (space 0x20 → Ġ 0x120, no longer whitespace)
        re::CC * neverCC = re::makeCC((codepoint_t)0x00);
        StreamSet * BL_WhitespaceMask = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<CharClassesKernel>(
            std::vector<re::CC *>{neverCC}, GPT2Codepoints, BL_WhitespaceMask);
        WhitespaceMask = BL_WhitespaceMask;
    }
    else if (preTokenizer == bert || preTokenizer == sequence_whitespace_punctuation) {
        // HF reference is Sequence([WhitespaceSplit(), Punctuation()]) --
        // WhitespaceSplit splits ONLY on literal whitespace runs (its own
        // "\S+(?!\S)|\s+(?!\s)" rule), unlike Whitespace()'s \w/[^\w\s]
        // word-vs-nonword split. whiteSpaceLogic() implements the latter
        // (correct for the standalone "whitespace" mode below), so reusing
        // it here was wrong: e.g. "<A3>10million" (<A3> is Symbol, not
        // \w and not Punctuation) got isolated as its own token under the
        // \w/[^\w\s] split, but WhitespaceSplit() leaves it attached to
        // "10million" since there's no whitespace inside it. Use the same
        // WhitespaceSplitBoundary rule the (passing) "whitespacesplit"
        // mode uses instead.
        StreamSet * preTokenStrm1 = buildREBasedTokenizer(P, "WSS",
            re::generateRE_TokenizerRule(re::WhitespaceSplitBoundary), U21codepoints);
        StreamSet * preTokenStrm2 = buildREBasedTokenizer(P, "BPC",
            buildBertPunctuationRule(), U21codepoints);
        WordBoundaries = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<OrKernel>(preTokenStrm1, preTokenStrm2, WordBoundaries);
        SHOW_STREAM(WordBoundaries);
    }
    else if (preTokenizer == punctuation) {
        WordBoundaries = buildREBasedTokenizer(P, "BPC",
            buildBertPunctuationRule(), U21codepoints);
        PunctMatch = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{bertPunctuationCC()},
                                              U21codepoints, PunctMatch);
    }
    else if (preTokenizer == chardelimiter) {
        uint32_t delimCP;
        if (delimiterString.empty()) {
            delimCP = (uint32_t)',';
        } else {
            unsigned char c0 = (unsigned char)delimiterString[0];
            if      (c0 < 0x80) delimCP = c0;
            else if (c0 < 0xE0) delimCP = ((c0 & 0x1F) << 6)  | ((unsigned char)delimiterString[1] & 0x3F);
            else if (c0 < 0xF0) delimCP = ((c0 & 0x0F) << 12) | (((unsigned char)delimiterString[1] & 0x3F) << 6)  | ((unsigned char)delimiterString[2] & 0x3F);
            else                delimCP = ((c0 & 0x07) << 18) | (((unsigned char)delimiterString[1] & 0x3F) << 12) | (((unsigned char)delimiterString[2] & 0x3F) << 6) | ((unsigned char)delimiterString[3] & 0x3F);
        }
        StreamSet * CharDelimStream = P.CreateStreamSet(1, 1);
        re::CC * delimCC = re::makeCC(delimCP);
        P.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{delimCC}, U21codepoints, CharDelimStream);
        WordBoundaries = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<BoundaryKernel>(CharDelimStream, nullptr, WordBoundaries);
        WhitespaceMask = CharDelimStream;
        SHOW_STREAM(WordBoundaries);
    }
    else if (preTokenizer == digits) {
        WordBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<SplitMarksToTokens>(isolated, NumberStream, WordBoundaries);
    }
    else {
        // RE-based tokenizers via lookup table
        auto it = TokenizerConfigs.find(preTokenizer);
        if (it != TokenizerConfigs.end()) {
            re::RE * rule = generateRE_TokenizerRule(it->second.kind);
            WordBoundaries = buildREBasedTokenizer(P, it->second.prefix, rule, U21codepoints);
        } else {
            // Default: UAX#29 word boundaries
            WordBoundaries = P.CreateStreamSet(1);
            auto wbProp = re::makePropertyExpression(PropertyExpression::Kind::Boundary, "w");
            wbProp = cast<re::PropertyExpression>(UCD::linkAndResolve(wbProp));
            UnicodePropertyLogic(P, wbProp, U21codepoints, WordBoundaries);
        }
    }

    StreamSet * U21_tokenBoundaries = WordBoundaries;

    // Unicode property streams for behavior kernels
    auto letterProp = re::makePropertyExpression(PropertyExpression::Kind::Codepoint, "Letter");
    letterProp = cast<re::PropertyExpression>(UCD::linkAndResolve(letterProp));
    StreamSet * LetterStream = P.CreateStreamSet(1);
    P.CreateKernelCall<UnicodePropertyKernelBuilder>(letterProp, U21codepoints, LetterStream);
    SHOW_STREAM(LetterStream);

    auto punctuationProp = re::makePropertyExpression(PropertyExpression::Kind::Codepoint, "Punctuation");
    punctuationProp = cast<re::PropertyExpression>(UCD::linkAndResolve(punctuationProp));
    StreamSet * PunctuationStream = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<UnicodePropertyKernelBuilder>(punctuationProp, U21codepoints, PunctuationStream);
    SHOW_STREAM(PunctuationStream);

    StreamSet * AlphanumericMask = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<UnicodeAlphanumericDetector>(U21codepoints, AlphanumericMask, LetterStream, NumberStream);
    SHOW_STREAM(AlphanumericMask);

    // Compute effective behavior (some pretokenizers force "excludewhitespace")
    SplitBehaviorMode effectiveBehavior = splitBehavior;
    if (preTokenizer == bert || preTokenizer == sequence_whitespace_punctuation ||
        preTokenizer == whitespacesplit || preTokenizer == whitespace ||
        preTokenizer == chardelimiter) {
        effectiveBehavior = excludewhitespace;
    }

    // Apply behavior kernel to compute insertion boundaries
    StreamSet * insertionBoundaries = U21_tokenBoundaries;
    if (effectiveBehavior == excludewhitespace) {
        StreamSet * notWhitespaceMask = P.CreateStreamSet(1);
        P.CreateKernelCall<NotKernel>(WhitespaceMask, notWhitespaceMask);
        insertionBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<AndKernel>(U21_tokenBoundaries, notWhitespaceMask, insertionBoundaries);
    } else if (effectiveBehavior == removed && preTokenizer == simpleWordBoundaries) {
        // HF's real Split(pattern, "removed"): the matched run (here, \w+)
        // is deleted entirely, keeping only the gaps. The actual character
        // deletion happens in stage 2b (applyTokenSeparatorInsertion) via
        // FilterByMask on WordClassMask; here we only need to drop the
        // boundary mark at each word-run start so stage 2b's LF-insertion
        // doesn't insert a separator for a run that's about to vanish
        // (leaving a stray empty token).
        StreamSet * notWordClass = P.CreateStreamSet(1);
        P.CreateKernelCall<NotKernel>(SW_WordClass, notWordClass);
        insertionBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<AndKernel>(U21_tokenBoundaries, notWordClass, insertionBoundaries);
    } else if (preTokenizer == punctuation &&
               (effectiveBehavior == removed || effectiveBehavior == contiguous ||
                effectiveBehavior == mergedwithprevious || effectiveBehavior == mergedwithnext)) {
        // HF's Punctuation(behavior): act on the punctuation matches, not on whitespace
        // (see PunctuationBehavior). "removed" deletes the matches in stage 2b.
        insertionBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<PunctuationBehavior>(effectiveBehavior, U21_tokenBoundaries, PunctMatch,
                                                insertionBoundaries);
    } else if (effectiveBehavior == isolated && preTokenizer != digits && preTokenizer != punctuation
               && preTokenizer != simpleWordBoundaries) {
        insertionBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<IsolatedBehavior>(U21_tokenBoundaries, WhitespaceMask, insertionBoundaries);
    } else if (effectiveBehavior == mergedwithprevious && preTokenizer == simpleWordBoundaries) {
        // HF's Split(pattern, "merged_with_previous") merges each MATCH (here,
        // a \w+ run) backward into the non-matching run before it, by dropping
        // the match's own run-start mark -- keep only \W-run starts. The very
        // first run, if it's a word, has nothing to merge into and would need
        // to keep its mark, but RemoveFirstMarkKernel unconditionally clears
        // position 0 afterwards anyway, so no extra case is needed (verified
        // against HF on leading/trailing word and gap combinations).
        StreamSet * notWordClass = P.CreateStreamSet(1);
        P.CreateKernelCall<NotKernel>(SW_WordClass, notWordClass);
        insertionBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<AndKernel>(U21_tokenBoundaries, notWordClass, insertionBoundaries);
    } else if (effectiveBehavior == mergedwithnext && preTokenizer == simpleWordBoundaries) {
        // Mirror of the above: each match merges forward into the following
        // gap, by dropping the GAP's run-start mark instead -- keep only
        // \w-run starts.
        insertionBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<AndKernel>(U21_tokenBoundaries, SW_WordClass, insertionBoundaries);
    } else if (effectiveBehavior == contiguous && preTokenizer == simpleWordBoundaries) {
        // Confirmed identical to "isolated" for a \w+/\W+ alternation (no
        // adjacent same-class runs are possible), so no transformation needed.
        insertionBoundaries = U21_tokenBoundaries;
    } else if (effectiveBehavior == mergedwithprevious) {
        insertionBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<MergedWithPreviousBehavior>(U21_tokenBoundaries, WhitespaceMask, insertionBoundaries);
    } else if (effectiveBehavior == mergedwithnext) {
        insertionBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<MergedWithNextBehavior>(U21_tokenBoundaries, WhitespaceMask, insertionBoundaries);
    } else if (effectiveBehavior == contiguous) {
        insertionBoundaries = P.CreateStreamSet(1);
        P.CreateKernelCall<ContiguousBehavior>(U21_tokenBoundaries, WhitespaceMask, AlphanumericMask,
                                               PunctuationStream, insertionBoundaries);
    }

    // Remove boundary mark at position 0
    StreamSet * insertionBoundariesClean = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<RemoveFirstMarkKernel>(insertionBoundaries, insertionBoundariesClean);

    return PreTokenizerResult{
        insertionBoundariesClean,
        U21_tokenBoundaries,
        WhitespaceMask,
        U21codepoints,
        AlphanumericMask,
        PunctuationStream,
        effectiveBehavior,
        SW_WordClass ? SW_WordClass : PunctMatch
    };
}

// --pretok-byte-domain: GPT2PretokenBoundaryKernel's rules on bytes, evaluated at first bytes.
// This codepoint's class: F. The previous codepoint's: Advance(L, 1) (its last byte is the
// byte before). The next codepoint starts len bytes on (len from the lead byte), so its
// nonspace is a lookahead of 1..4 selected by the lead byte (nonspaceAhead(k): the nonspace
// value k bytes on). The contraction rules only look across ', s, d, m, t, l, v, r, e: one
// byte each, so codepoint and byte distances agree. F must be input streams (Lookahead).
static PabloAST * gpt2ByteBoundaryRules(PabloBuilder & pb, const std::vector<PabloAST *> & b,
                                        const std::vector<PabloAST *> & F, const std::vector<PabloAST *> & L,
                                        PabloAST * first, PabloAST * last, PabloAST * nonspace,
                                        const std::function<PabloAST *(unsigned)> & nonspaceAhead) {
    auto n = [&](PabloAST * x) { return pb.createNot(x); };
    std::vector<PabloAST *> FAhead[3];
    auto clsF = [&](unsigned i, unsigned ahead) {
        std::vector<PabloAST *> & k = FAhead[ahead];
        if (k.empty()) for (PabloAST * s : F) k.push_back(ahead ? pb.createLookahead(s, ahead) : s);
        return gpt2DecodeClass(pb, k, i);
    };
    // this codepoint (at its first byte)
    PabloAST * space    = clsF(0, 0);
    PabloAST * letter   = clsF(2, 0);
    PabloAST * number   = clsF(3, 0);
    PabloAST * apos     = clsF(4, 0);
    PabloAST * other    = pb.createAnd(nonspace, n(pb.createOr(letter, number)));
    // the previous codepoint (at its last byte, one byte back)
    PabloAST * spaceL    = gpt2DecodeClass(pb, L, 0);
    PabloAST * spaceLitL = gpt2DecodeClass(pb, L, 1);
    PabloAST * letterL   = gpt2DecodeClass(pb, L, 2);
    PabloAST * numberL   = gpt2DecodeClass(pb, L, 3);
    PabloAST * otherL    = pb.createAnd(last, n(pb.createOr(spaceL, pb.createOr(letterL, numberL))));
    PabloAST * Lp     = pb.createAdvance(letterL, 1);
    PabloAST * Np     = pb.createAdvance(numberL, 1);
    PabloAST * Op     = pb.createAdvance(otherL, 1);
    PabloAST * Wp     = pb.createAdvance(spaceL, 1);
    PabloAST * SpLitP = pb.createAdvance(spaceLitL, 1);
    PabloAST * sameClass = pb.createOr(pb.createAnd(letter, Lp),
                           pb.createOr(pb.createAnd(number, Np), pb.createAnd(other, Op)));
    // the next codepoint is a non-space: it starts 1..4 bytes on, by this lead byte
    PabloAST * lead = pb.createAnd(b[7], b[6]);
    PabloAST * len1 = n(b[7]);
    PabloAST * len2 = pb.createAnd(lead, n(b[5]));
    PabloAST * len3 = pb.createAnd(pb.createAnd(lead, b[5]), n(b[4]));
    PabloAST * len4 = pb.createAnd(pb.createAnd(lead, b[5]), b[4]);
    PabloAST * nsAhead = pb.createOr(pb.createOr(pb.createAnd(len1, nonspaceAhead(1)),
                                                 pb.createAnd(len2, nonspaceAhead(2))),
                                     pb.createOr(pb.createAnd(len3, nonspaceAhead(3)),
                                                 pb.createAnd(len4, nonspaceAhead(4))));
    // the rules of GPT2PretokenBoundaryKernel (see there)
    PabloAST * wsBeforeNS = pb.createAnd(space, nsAhead);
    PabloAST * spaceStart = pb.createAnd(space, n(Wp));
    PabloAST * wordStart  = pb.createAnd(nonspace, pb.createAnd(n(sameClass), n(SpLitP)));
    PabloAST * boundary = pb.createOr(wsBeforeNS, pb.createOr(spaceStart, wordStart));
    PabloAST * wordApos = pb.createAnd(apos, n(pb.createOr(SpLitP, Op)));
    PabloAST * single = pb.createAnd(wordApos, clsF(5, 1));
    PabloAST * dbl    = pb.createAnd(wordApos, pb.createOr(pb.createAnd(clsF(6, 1), clsF(6, 2)),
                                                           pb.createAnd(clsF(7, 1), clsF(8, 2))));
    PabloAST * cSuppress = pb.createOr(pb.createAdvance(pb.createOr(single, dbl), 1), pb.createAdvance(dbl, 2));
    PabloAST * cForce = pb.createOr(pb.createAdvance(single, 2), pb.createAdvance(dbl, 3));
    boundary = pb.createOr(pb.createAnd(boundary, n(cSuppress)), cForce);
    return pb.createAnd(boundary, first);
}

// --pretok-byte-domain: the GPT-2 boundaries on the bytes themselves, with no compression to
// one slot per codepoint and no spreading back. The classes come at each codepoint's first
// byte (BitMovementMode::LookAhead: CharClassesKernel on the UTF-8 bytes, or UTF8_Decoder and
// CharClassesKernel on its codepoints): the 4 code bits F, then "any" = [\x{0}-\x{10FFFF}], 0
// past EOF. L (the code at each codepoint's last byte) is computed here, F at ASCII bytes, F
// advanced 1, 2 or 3 bytes from 2-, 3- and 4-byte leads, under nested Ifs on the lead bytes
// (the If's carry summary keeps Advance carries across blocks). The next codepoint's nonspace
// is Lookahead(any, k) & ~space(Lookahead(F, k)), so a trailing whitespace run is not split.
// any is only read there, where the lookahead lands on a first byte or on the EOF position:
// from UTF8_Decoder, continuation bytes hold codepoint 0, so any is 1 at them too, and first
// comes from the basis. Valid UTF-8 assumed (as for HF, which takes a decoded string). Only the
// first 5 classes are read; more (the BPE cut classes) may follow, and their number is in the name.
class GPT2ByteBoundaryLAKernel final : public PabloKernel {
public:
    GPT2ByteBoundaryLAKernel(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * classes,
                             StreamSet * boundary)
    : PabloKernel(ts, "GPT2ByteBoundaryLA" + (classes->getNumElements() == 5 ? std::string() : "_c" + std::to_string(classes->getNumElements())),
                  {Binding{"basis", basis, FixedRate(), LookAhead(1)},
                   Binding{"classes", classes, FixedRate(), LookAhead(4)}},
                  {Binding{"boundary", boundary}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        std::vector<PabloAST *> b = getInputStreamSet("basis");
        std::vector<PabloAST *> c = getInputStreamSet("classes");
        const std::vector<PabloAST *> F(c.begin(), c.begin() + 4);
        PabloAST * const any = c[4];
        auto n = [&](PabloAST * x) { return pb.createNot(x); };
        PabloAST * const first = pb.createInFile(n(pb.createAnd(b[7], n(b[6]))));
        PabloAST * const nextCont = pb.createAnd(pb.createLookahead(b[7], 1), n(pb.createLookahead(b[6], 1)));
        PabloAST * const last = pb.createInFile(n(nextCont));
        PabloAST * const ascii = n(b[7]);
        PabloAST * const prefix = pb.createAnd(b[6], b[7], "prefix");
        std::vector<Var *> L(4);
        for (unsigned i = 0; i < 4; i++) L[i] = pb.createVar("L" + std::to_string(i), pb.createAnd(F[i], ascii));
        auto accumulate = [&](PabloBuilder & s, Var * v, PabloAST * x) { s.createAssign(v, s.createOr(v, x)); };
        auto nested = pb.createScope();
        pb.createIf(prefix, nested);
        PabloAST * const prefix34 = nested.createAnd(prefix, b[5], "prefix34");
        PabloAST * const prefix2 = nested.createXor(prefix, prefix34, "prefix2");
        std::vector<PabloAST *> advF(4);
        for (unsigned i = 0; i < 4; i++) advF[i] = nested.createAdvance(F[i], 1);
        PabloAST * const scope2 = nested.createAdvance(prefix2, 1, "scope2");
        for (unsigned i = 0; i < 4; i++) accumulate(nested, L[i], nested.createAnd(scope2, advF[i]));
        auto nested2 = nested.createScope();
        nested.createIf(prefix34, nested2);
        PabloAST * const prefix4 = nested2.createAnd(prefix34, b[4], "prefix4");
        PabloAST * const prefix3 = nested2.createXor(prefix34, prefix4, "prefix3");
        std::vector<PabloAST *> advF2(4);
        for (unsigned i = 0; i < 4; i++) advF2[i] = nested2.createAdvance(advF[i], 1);
        PabloAST * const scope3 = nested2.createAdvance(prefix3, 2, "scope3");
        for (unsigned i = 0; i < 4; i++) accumulate(nested2, L[i], nested2.createAnd(scope3, advF2[i]));
        auto nested3 = nested2.createScope();
        nested2.createIf(prefix4, nested3);
        std::vector<PabloAST *> advF3(4);
        for (unsigned i = 0; i < 4; i++) advF3[i] = nested3.createAdvance(advF2[i], 1);
        PabloAST * const scope4 = nested3.createAdvance(prefix4, 3, "scope4");
        for (unsigned i = 0; i < 4; i++) accumulate(nested3, L[i], nested3.createAnd(scope4, advF3[i]));
        PabloAST * const nonspace = pb.createAnd(first, n(gpt2DecodeClass(pb, F, 0)));
        auto nonspaceAhead = [&](unsigned k) {
            std::vector<PabloAST *> Fk(4);
            for (unsigned i = 0; i < 4; i++) Fk[i] = pb.createLookahead(F[i], k);
            return pb.createAnd(pb.createLookahead(any, k), n(gpt2DecodeClass(pb, Fk, 0)));
        };
        PabloAST * boundary = gpt2ByteBoundaryRules(pb, b, F, std::vector<PabloAST *>(L.begin(), L.end()),
                                                    first, last, nonspace, nonspaceAhead);
        writeOutputStreamSet("boundary", std::vector<PabloAST *>{boundary});
    }
};

// The bytelevel classes of buildPreTokenizerBoundaries (same sets: White_Space, Letter and
// Number as UnicodePropertyKernelBuilder resolves them), at each UTF-8 sequence's last byte,
// where UTF8_Decoder leaves the codepoint and UTF8_index marks it. Filtering them by
// u8index gives exactly what the class kernels compute on the compressed codepoints.
StreamSet * gPretokDumpSource = nullptr;

StreamSet * buildGPT2ByteBoundaries(PipelineBuilder & P, StreamSet * BasisBits, bool classCode, bool byteDomain,
                                    bool utf8Classes, const std::vector<re::CC *> & extraCCs, StreamSet ** classesOut) {
    auto propCC = [](const char * name) {
        auto * pe = re::makePropertyExpression(PropertyExpression::Kind::Codepoint, name);
        pe = cast<re::PropertyExpression>(UCD::linkAndResolve(pe));
        return cast<re::CC>(pe->getResolvedRE());
    };
    std::vector<re::CC *> ccs{
        propCC("White_Space"),                                            // 0 space
        re::makeCC((codepoint_t)0x20),                                    // 1 spaceLit
        propCC("Letter"),                                                 // 2 letter
        propCC("Number"),                                                 // 3 number
        re::makeCC((codepoint_t)0x27),                                    // 4 apostrophe
        re::makeCC(re::makeCC((codepoint_t)0x64),                         // 5 [sdmt]
                   re::makeCC(re::makeCC((codepoint_t)0x6D),
                              re::makeCC((codepoint_t)0x73, (codepoint_t)0x74))),
        re::makeCC((codepoint_t)0x6C),                                    // 6 l
        re::makeCC(re::makeCC((codepoint_t)0x72), re::makeCC((codepoint_t)0x76)), // 7 [rv]
        re::makeCC((codepoint_t)0x65)};                                   // 8 e
    if (classCode) {   // --pretok-class-code: the 4 code bits b0..b3 (see gpt2DecodeClass)
        auto cps = [](std::initializer_list<codepoint_t> list) {
            re::CC * cc = re::makeCC();
            for (codepoint_t cp : list) cc = re::makeCC(cc, re::makeCC(cp));
            return cc;
        };
        ccs = {cps({0x27, 0x20, 0x73, 0x64, 0x6D, 0x74, 0x72, 0x76}),   // b0: ' 0x20 s d m t r v
               re::makeCC(propCC("Number"), cps({0x6C, 0x72, 0x76})),     // b1: Number l r v
               re::makeCC(propCC("White_Space"), cps({0x65})),             // b2: White_Space e
               propCC("Letter")};                                          // b3: Letter
    }
    if (byteDomain && classCode) {   // --pretok-byte-domain
        // the classes at each codepoint's first byte, plus "any" (see GPT2ByteBoundaryLAKernel)
        ccs.push_back(re::makeCC((codepoint_t)0, (codepoint_t)0x10FFFF));
        if (utf8Classes) ccs.insert(ccs.end(), extraCCs.begin(), extraCCs.end());
        StreamSet * classes = P.CreateStreamSet(ccs.size(), 1);
        if (utf8Classes && classesOut && !extraCCs.empty()) *classesOut = classes;
        if (utf8Classes) {
            // --pretok-utf8-classes: the classes compiled to UTF-8 byte sequences, with no UTF8_Decoder
            P.CreateKernelCall<CharClassesKernel>(ccs, BasisBits, classes, pablo::BitMovementMode::LookAhead);
        } else {
            StreamSet * U21 = P.CreateStreamSet(21, 1);
            P.CreateKernelCall<UTF8_Decoder>(BasisBits, U21, pablo::BitMovementMode::LookAhead);
            P.CreateKernelCall<CharClassesKernel>(ccs, U21, classes);
        }
        StreamSet * byteBoundary = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<GPT2ByteBoundaryLAKernel>(BasisBits, classes, byteBoundary);
        if (gPretokDumpSource && std::getenv("BPE_DUMP_CLASSES")) {   // debug: the class streams
            for (unsigned i = 0; i < ccs.size(); i++) {
                StreamSet * const one = P.CreateStreamSet(1, 1);
                P.CreateKernelCall<StreamSelect>(one, Select(classes, std::vector<uint32_t>{i}));
                bpeDumpStream(P, gPretokDumpSource, one, "class" + std::to_string(i));
            }
        }
        return byteBoundary;
    }
    StreamSet * classes = P.CreateStreamSet(ccs.size(), 1);
    StreamSet * U21 = P.CreateStreamSet(21, 1);
    P.CreateKernelCall<UTF8_Decoder>(BasisBits, U21);
    P.CreateKernelCall<CharClassesKernel>(ccs, U21, classes);
    StreamSet * u8index = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<UTF8_index>(BasisBits, u8index);
    StreamSet * classesC = P.CreateStreamSet(ccs.size(), 1);
    FilterByMask(P, u8index, classes, classesC);
    StreamSet * nonspace = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<GPT2NonSpaceKernel>(classesC, nonspace);
    StreamSet * boundary = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<GPT2PretokenBoundaryKernel>(classesC, nonspace, boundary);
    StreamSet * firstByte = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<GPT2FirstByteKernel>(BasisBits, firstByte);
    StreamSet * byteBoundary = P.CreateStreamSet(1, 1);
    SpreadByMask(P, firstByte, boundary, byteBoundary);
    return byteBoundary;
}

// The masks buildGPT2ByteLevelResult needs: the starts without the one at position 0 (no
// separator before the first pre-token), and a zero stream (no whitespace is removed).
class GPT2ByteLevelMasks final : public PabloKernel {
public:
    GPT2ByteLevelMasks(LLVMTypeSystemInterface & ts, StreamSet * starts, StreamSet * clean, StreamSet * zero)
    : PabloKernel(ts, "gpt2ByteLevelMasks", {Binding{"starts", starts}},
                  {Binding{"clean", clean}, Binding{"zero", zero}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * notAtFirst = pb.createAdvance(pb.createOnes(), 1);
        writeOutputStreamSet("clean", std::vector<PabloAST *>{
            pb.createAnd(getInputStreamSet("starts")[0], notAtFirst)});
        writeOutputStreamSet("zero", std::vector<PabloAST *>{pb.createZeroes()});
    }
};

PreTokenizerResult buildGPT2ByteLevelResult(PipelineBuilder & P, StreamSet * BasisBits, bool classCode,
                                            bool byteDomain, bool utf8Classes) {
    StreamSet * starts = buildGPT2ByteBoundaries(P, BasisBits, classCode, byteDomain, utf8Classes);
    StreamSet * clean = P.CreateStreamSet(1, 1);
    StreamSet * zero = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<GPT2ByteLevelMasks>(starts, clean, zero);
    StreamSet * mapped = applyByteLevelEncoding(P, BasisBits);
    return PreTokenizerResult{clean, starts, zero, mapped, zero, zero, isolated, nullptr};
}

//  Stage 2b: spread + insert separators + filter

StreamSet * applyTokenSeparatorInsertion(
    PipelineBuilder & P,
    const PreTokenizerResult & result,
    uint32_t separator)
{
    StreamSet * lineInsertMask = P.CreateStreamSet(1);
    UnitInsertionSpreadMask(P, result.insertionBoundaries, lineInsertMask,
                            kernel::InsertPosition::Before);
    SHOW_STREAM(lineInsertMask);

    StreamSet * spreadBasis = P.CreateStreamSet(21);
    SpreadByMask(P, lineInsertMask, result.U21codepoints, spreadBasis);
    SHOW_BIXNUM(spreadBasis);

    StreamSet * tokenBasis = P.CreateStreamSet(21);
    P.CreateKernelCall<AddUnicodeLineSeparators>(lineInsertMask, spreadBasis, tokenBasis, separator);
    SHOW_BIXNUM(tokenBasis);

    StreamSet * spreadTokenBoundaries = P.CreateStreamSet(1);
    SpreadByMask(P, lineInsertMask, result.U21tokenBoundaries, spreadTokenBoundaries);

    StreamSet * spreadWhitespaceMask = P.CreateStreamSet(1);
    SpreadByMask(P, lineInsertMask, result.WhitespaceMask, spreadWhitespaceMask);

    StreamSet * spreadAlphanumericMask = P.CreateStreamSet(1);
    SpreadByMask(P, lineInsertMask, result.AlphanumericMask, spreadAlphanumericMask);

    StreamSet * spreadPunctuationStream = P.CreateStreamSet(1);
    SpreadByMask(P, lineInsertMask, result.PunctuationStream, spreadPunctuationStream);

    StreamSet * tokenMask = P.CreateStreamSet(1);
    P.CreateKernelCall<NotKernel>(spreadWhitespaceMask, tokenMask);

    // The real slots of the spread stream: the input codepoints and the inserted
    // separators. A slot past the input reads 0 (a trailing U+0000 in punctuation and
    // simplewordboundaries output) and is dropped at the end; a U+0000 that is in the
    // input stays, as in HF. (Filtering every U+0000 deleted real NULs from tokens.)
    StreamSet * inputOnes = P.CreateStreamSet(1);
    P.CreateKernelCall<InFileOnesKernel>(result.WhitespaceMask, inputOnes);
    StreamSet * spreadInput = P.CreateStreamSet(1);
    SpreadByMask(P, lineInsertMask, inputOnes, spreadInput);
    StreamSet * insertedSlots = P.CreateStreamSet(1);
    P.CreateKernelCall<NotKernel>(lineInsertMask, insertedSlots);
    StreamSet * realSlots = P.CreateStreamSet(1);
    P.CreateKernelCall<OrKernel>(spreadInput, insertedSlots, realSlots);

    if (result.effectiveBehavior == excludewhitespace) {
        StreamSet * newBasis = P.CreateStreamSet(21);
        FilterByMask(P, tokenMask, tokenBasis, newBasis);
        tokenBasis = newBasis;
        StreamSet * newBoundaries = P.CreateStreamSet(1);
        FilterByMask(P, tokenMask, spreadTokenBoundaries, newBoundaries);
        spreadTokenBoundaries = newBoundaries;
        StreamSet * newReal = P.CreateStreamSet(1);
        FilterByMask(P, tokenMask, realSlots, newReal);
        realSlots = newReal;
    } else if (result.effectiveBehavior == removed && result.WordClassMask != nullptr) {
        // HF's real "removed": delete the matched characters entirely (\w for
        // simplewordboundaries, punctuation for punctuation), same FilterByMask
        // mechanism as excludewhitespace above, keyed on the match mask instead of
        // whitespace. Guarded on WordClassMask being set (only those two modes
        // populate it) so a stray --behavior=removed on another mode is a safe
        // no-op, not a crash.
        StreamSet * spreadWordClassMask = P.CreateStreamSet(1);
        SpreadByMask(P, lineInsertMask, result.WordClassMask, spreadWordClassMask);
        StreamSet * notWordClassMask = P.CreateStreamSet(1);
        P.CreateKernelCall<NotKernel>(spreadWordClassMask, notWordClassMask);
        StreamSet * newBasis = P.CreateStreamSet(21);
        FilterByMask(P, notWordClassMask, tokenBasis, newBasis);
        tokenBasis = newBasis;
        StreamSet * newBoundaries = P.CreateStreamSet(1);
        FilterByMask(P, notWordClassMask, spreadTokenBoundaries, newBoundaries);
        spreadTokenBoundaries = newBoundaries;
        StreamSet * newReal = P.CreateStreamSet(1);
        FilterByMask(P, notWordClassMask, realSlots, newReal);
        realSlots = newReal;
    }

    StreamSet * finalU21codepoints = tokenBasis;
    StreamSet * TransformedBoundaries = spreadTokenBoundaries;
    applySplitBehaviorTransformation(P, result.effectiveBehavior, tokenBasis, spreadWhitespaceMask,
                                     spreadTokenBoundaries, spreadAlphanumericMask,
                                     spreadPunctuationStream, finalU21codepoints, TransformedBoundaries);
    SHOW_STREAM(TransformedBoundaries);

    // Drop the slots past the input (see realSlots above).
    StreamSet * filteredU21 = P.CreateStreamSet(21);
    FilterByMask(P, realSlots, finalU21codepoints, filteredU21);

    return filteredU21;
}

StreamSet * applyByteLevelEncoding(PipelineBuilder & P, StreamSet * BasisBits) {
    StreamSet * GPT2Codepoints = P.CreateStreamSet(21, 1);
    StreamSet * FirstByteMask  = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<ByteLevelGPT2Kernel>(BasisBits, GPT2Codepoints, FirstByteMask);
    return GPT2Codepoints;
}

