/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <kernel/util/hex_convert.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/until_n.h>
#include <llvm/IR/Module.h>
#include <llvm/Support/raw_ostream.h>
#include <pablo/bixnum/bixnum.h>
#include <toolchain/toolchain.h>
#include <re/adt/re_re.h>
#include <re/cc/cc_compiler_target.h>
#include <re/cc/cc_compiler.h>
#include <functional>
#include <sstream>

using namespace kernel;
using namespace llvm;
using namespace pablo;

HexToBinary::HexToBinary(LLVMTypeSystemInterface & ts, StreamSet * hexStream, StreamSet * binStream)
: BlockOrientedKernel(ts, "HexToBinary",
                   {Binding{"hexdata", hexStream, FixedRate()}},
                   {Binding{"binary_data", binStream, FixedRate(4)}},
{}, {}, {}) {}

void HexToBinary::generateDoBlockMethod(KernelBuilder & b) {
    Type * i8Ty = b.getInt8Ty();
    Constant * const ZERO = b.getSize(0);
    const unsigned bytesPerBlock = b.getBitBlockWidth()/8;
    Constant * splat_0 = b.getSplat(bytesPerBlock, ConstantInt::get(i8Ty, '0'));
    Constant * splat_9 = b.getSplat(bytesPerBlock, ConstantInt::get(i8Ty, '9'));
    Constant * case_shift = b.getSplat(bytesPerBlock, ConstantInt::get(i8Ty, 'a' - 'A'));
    Constant * splat_a = b.getSplat(bytesPerBlock, ConstantInt::get(i8Ty, 'a'));
    Constant * splat_f = b.getSplat(bytesPerBlock, ConstantInt::get(i8Ty, 'f'));
    Constant * af_cvt = b.getSplat(bytesPerBlock, ConstantInt::get(i8Ty, 'a' - 10));

    for (unsigned i = 0; i < 4; i++) {
        Value * hexPack[2];
        hexPack[0] = b.loadInputStreamPack("hexdata", ZERO, b.getInt32(2*i));
        hexPack[1] = b.loadInputStreamPack("hexdata", ZERO, b.getInt32(2*i + 1));
        Value * base_val[2];
        for (unsigned j = 0; j < 2; j++) {
            Value * lc_hex = b.simd_or(hexPack[j], case_shift); // valid only for [A-Za-z]=>[a-z]
            Value * range_09 = b.simd_and(b.simd_ule(8, splat_0, hexPack[j]), b.simd_ule(8, hexPack[j], splat_9));
            Value * range_af = b.simd_and(b.simd_ule(8, splat_a, lc_hex), b.simd_ule(8, lc_hex, splat_f));
            base_val[j] = b.simd_or(b.simd_and(range_09, b.simd_sub(8, hexPack[j], splat_0)),
                                    b.simd_and(range_af, b.simd_sub(8, lc_hex, af_cvt)));
        }
        Value * binary_pack = b.bitCast(b.hsimd_packl(8, base_val[0], base_val[1]));
        b.storeOutputStreamBlock("binary_data", ZERO, b.getSize(i), binary_pack);
    }
}

BinaryToHex::BinaryToHex(LLVMTypeSystemInterface & ts, StreamSet * binStream, StreamSet * hexStream)
: BlockOrientedKernel(ts, "BinaryToHex",
                   {Binding{"binary_data", binStream, FixedRate(4)}},
                   {Binding{"hexdata", hexStream, FixedRate(), RoundUpTo(1)}},
                   {}, {}, {}) {}


void BinaryToHex::generateDoBlockMethod(KernelBuilder & b) {
    Type * i8Ty = b.getInt8Ty();
    Constant * const ZERO = b.getSize(0);
    const unsigned bytesPerBlock = b.getBitBlockWidth()/8;
    Constant * splatCh_0 = b.getSplat(bytesPerBlock, ConstantInt::get(i8Ty, '0'));
    Constant * splat_9 = b.getSplat(bytesPerBlock, ConstantInt::get(i8Ty, 9));
    Constant * splatCh_a = b.getSplat(bytesPerBlock, ConstantInt::get(i8Ty, 'a'-10));
    for (unsigned i = 0; i < 4; i++) {
        Value * bit_data = b.loadInputStreamBlock("binary_data", ZERO, b.getInt32(i));
        Value * nybble_0 = b.fwCast(8, b.esimd_mergel(4, bit_data, b.allZeroes()));
        Value * nybble_1 = b.fwCast(8, b.esimd_mergeh(4, bit_data, b.allZeroes()));
        Value * data_09 = b.simd_add(8, nybble_0, splatCh_0);
        Value * data_af = b.simd_add(8, nybble_0, splatCh_a);
        Value * hex_data = b.bitCast(b.CreateSelect(b.CreateICmpULE(nybble_0, splat_9), data_09, data_af));
        b.storeOutputStreamPack("hexdata", ZERO, b.getInt32(2*i), hex_data);
        data_09 = b.simd_add(8, nybble_1, splatCh_0);
        data_af = b.simd_add(8, nybble_1, splatCh_a);
        hex_data = b.bitCast(b.CreateSelect(b.CreateICmpULE(nybble_1, splat_9), data_09, data_af));
        b.storeOutputStreamPack("hexdata", ZERO, b.getInt32(2*i + 1), hex_data);
    }
}

void BinaryToHex::generateFinalBlockMethod(KernelBuilder & b, Value * const remainingBits) {
    Value * priorProduced = b.getProducedItemCount("hexdata");
    RepeatDoBlockLogic(b);
    Value * remainingHexDigits = b.CreateUDiv(b.CreateAdd(remainingBits, b.getSize(3)), b.getSize(4));
    Value * toZero = b.CreateSub(b.getSize(b.getBitBlockWidth()), remainingHexDigits);
    b.CreateMemZero(b.getRawOutputPointer("hexdata", b.CreateAdd(priorProduced, remainingHexDigits)), toZero);
}

//
// Decode UTF-8 Data to an 8-bit natural binary representation
// as well as an insertion length code.
//
// Under natural binary:
// ASCII bytes are unchanged
// 2-byte sequences 110pqrst 10uvwxyz =>
//                  00000pqr stuvwxyz
// 3-byte sequences 1110jklm 10npqrst 10uvwxyz =>
//                  00000000 jklmnpqr stuvwxyz
// 4-byte sequences 11110def 10ghjklm 10npqrst 10uvwxyz =>
//                  00000000 000defgh jklmnpqr stuvwxyz
//
// Insertion length codes at the first byte of the
// UTF-8 sequence give the amount needed to expand
// the sequence to 4 positions.
// ASCII code is 11  (add 3)
// Two-byte prefix code is 10 (add 2)
// Three-byte prefix code is 01 (add 1)
// Four-byte prefix code is 00
//

class U8_DecodeToBinary final : public pablo::PabloKernel {
public:
    U8_DecodeToBinary(LLVMTypeSystemInterface & ts, StreamSet * u8_basis, StreamSet * binary_basis, StreamSet * diffcode);
protected:
    void generatePabloMethod() override;
};

U8_DecodeToBinary::U8_DecodeToBinary(LLVMTypeSystemInterface & ts,
                               StreamSet * u8_basis,
                               StreamSet * binary_basis,
                               StreamSet * diffcode)
        : PabloKernel(ts, "U8_DecodeToBinary",
                      {Binding{"u8_basis", u8_basis}},
                      {Binding{"binary_basis", binary_basis}, Binding{"diffcode", diffcode}}) {
                              addAttribute(kernel::LocalCarries());
                      }

void U8_DecodeToBinary::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> u8_basis = getInputStreamSet("u8_basis");
    PabloAST * ASCII = pb.createInFile(pb.createNot(u8_basis[7]));
    PabloAST * prefix = pb.createAnd(u8_basis[7], u8_basis[6]);
    PabloAST * prefix34 = pb.createAnd(prefix, u8_basis[5]);
    PabloAST * prefix2 = pb.createXor(prefix, prefix34);
    PabloAST * prefix4 = pb.createAnd(prefix34, u8_basis[4]);
    PabloAST * prefix3 = pb.createXor(prefix34, prefix4);

    std::vector<PabloAST *> diffcode(2);
    diffcode[1] = pb.createOr(ASCII, prefix2);
    diffcode[0] = pb.createOr(ASCII, prefix3);

    std::vector<Var *> outVar(8);
    // Initialize based on ASCII, otherwise 0.
    for (unsigned i = 0; i < 8; i++) {
        outVar[i] = pb.createVar("out" + std::to_string(i), pb.createAnd(ASCII, u8_basis[i]));
    }

    auto nested = pb.createScope();
    pb.createIf(prefix, nested);
    std::vector<PabloAST *> low4Advanced(4);
    for (unsigned i = 0; i < 4; i++) {
        low4Advanced[i] = nested.createAdvance(u8_basis[i], 1);
    }
    PabloAST * scope22 = nested.createAdvance(prefix2, 1);
    PabloAST * scope33 = nested.createAdvance(prefix3, 2);
    PabloAST * scope44 = nested.createAdvance(prefix4, 3);
    PabloAST * scope_final = nested.createOr3(scope22, scope33, scope44);
    //
    // Final positions have the low 6 bits unchanged, high 2 bits from
    // previous byte.
    //
    PabloAST * outBasis[8];
    for (unsigned i = 0; i < 6; i++) {
        outBasis[i] = nested.createAnd(scope_final, u8_basis[i]);
    }
    for (unsigned i = 6; i < 8; i++) {
        outBasis[i] = nested.createAnd(scope_final, low4Advanced[i-6]);
    }
    // Second last positions have 4 bits shifted down and
    // possibly 4 bits from the previous byte
    //
    PabloAST * scope32 = nested.createAdvance(prefix3, 1);
    PabloAST * scope43 = nested.createAdvance(prefix4, 2);
    PabloAST * scope_secondlast = nested.createOr(scope32, scope43);
    PabloAST * secondlast = nested.createOr(prefix2, scope_secondlast);
    for (unsigned i = 0; i < 4; i++) {
        outBasis[i] = nested.createOr(outBasis[i], nested.createAnd(secondlast, u8_basis[i+2]));
        outBasis[i+4] = nested.createOr(outBasis[i+4], nested.createAnd(scope_secondlast, low4Advanced[i]));
    }
    //
    // Now the upper bits for 4 byte sequences.
    // Low 2 bits are moved down 4 positions, remaining 3 bits are shifted.
    PabloAST * scope42 = nested.createAdvance(prefix4, 1);
    for (unsigned i = 0; i < 2; i++) {
        outBasis[i] = nested.createOr(outBasis[i], nested.createAnd(scope42, u8_basis[i+4]));
    }
    for (unsigned i = 2; i < 5; i++) {
        outBasis[i] = nested.createOr(outBasis[i], nested.createAnd(scope42, low4Advanced[i-2]));
    }
    // Update the basis vars in the outer scope.
    for (unsigned i = 0; i < 8; i++) {
        nested.createAssign(outVar[i], nested.createOr(outVar[i], outBasis[i]));
    }
    writeOutputStreamSet("binary_basis", outVar);
    writeOutputStreamSet("diffcode", diffcode);
}


static std::string bixSplitUniqueName(StreamSet * bixData, StreamSet * bixPairData) {
    unsigned inBits = bixData->getNumElements();
    unsigned outBits = bixPairData->getNumElements();
    assert((outBits < inBits) && (inBits <= 2 * outBits));
    std::stringstream ss;
    ss << "bixSplit_" << inBits << "_x1->" << outBits << "x1";
    return ss.str();
}

BixSplit::BixSplit(LLVMTypeSystemInterface & ts, StreamSet * bixData, StreamSet * bixPairData)
: BlockOrientedKernel(ts, bixSplitUniqueName(bixData, bixPairData),
                   {Binding{"bixData", bixData, FixedRate()}},
                   {Binding{"bixPairData", bixPairData, FixedRate(2)}},
{}, {}, {}), mInputBits(bixData->getNumElements()), mOutputBits(bixPairData->getNumElements()) {}

void BixSplit::generateDoBlockMethod(KernelBuilder & b) {
    Constant * const ZERO = b.getSize(0);
    for (unsigned out_bit = 0; out_bit < mOutputBits; out_bit++) {
        //  Output bit out_bit of the first (high) hex digit of each byte comes from
        //  bit out_bit + 4 of the byte, the second (low) digit from bit out_bit.
        Value * input[2];
        for (unsigned i = 0; i < 2; i++) {
            unsigned input_bit = out_bit + mOutputBits * (1 - i);
            if (input_bit >= mInputBits) {
                input[i] = b.allZeroes();
            } else {
                input[i] = b.loadInputStreamBlock("bixData", b.getInt32(input_bit), ZERO);
            }
        }

        Value * pack[2];
        pack[0] = b.esimd_mergel(1, input[0], input[1]);
        pack[1] = b.esimd_mergeh(1, input[0], input[1]);
        for (unsigned i = 0; i < 2; i++) {
            //  The output rate is 2, so each pack is a full block of output; pack i
            //  goes to block offset i (a pack index would address the next stream).
            b.storeOutputStreamBlock("bixPairData", b.getInt32(out_bit), b.getSize(i), pack[i]);
        }
    }
}

static BixNum Bix4toASCII_Hex(pablo::PabloBuilder & pb, BixNum & bix4Data, bool LowerHex = false) {
    BixNumCompiler bnc(pb);
    //  Given a 4-bit bixnum, a position is in the hex A-F range when its binary code is >= 10.
    PabloAST * hexA_F = bnc.UGE(bix4Data, 10, "hexA_F");
    //  If a number is in the hexA_F range, the low 4 bits are determined by subtracting 9.
    BixNum lo = bnc.Select(hexA_F, bnc.SubModular(bix4Data, 9), bix4Data);
    //
    // Now we will extend to 8 bits and insert the appropriate bits of the
    // ASCII representation.
    BixNum hexBasis = bnc.ZeroExtend(lo, 8);
    // Now compute the high 4 bits of the hexBasis.
    // High 4 bits are 0x40 for hex A-F, 0x60 for hex a-f, 0x30 for hex 0-9,
    hexBasis[7] = pb.createZeroes();  // the high bit (bit 7) is always zero for ASCII
    hexBasis[6] = hexA_F;
    if (LowerHex) {
        hexBasis[5] = pb.createOnes();
    } else {
        hexBasis[5] = pb.createNot(hexA_F);
    }
    hexBasis[4] = pb.createNot(hexA_F);
    return hexBasis;
}

Bix4toHex::Bix4toHex(LLVMTypeSystemInterface & ts,
                     StreamSet * bix4Data, StreamSet * hexBasis, bool LowerHex)
        : PabloKernel(ts, LowerHex ? "Bix4toHex_lc" : "Bix4toHex",
                      {Binding{"bix4Data", bix4Data}},
                      {Binding{"hexBasis", hexBasis}}), mLowerHex(LowerHex) {}

void Bix4toHex::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> bix4Data = getInputStreamSet("bix4Data");
    std::vector<PabloAST *> hexBasis = Bix4toASCII_Hex(pb, bix4Data, mLowerHex);
    writeOutputStreamSet("hexBasis", hexBasis);
}

class UnicodeEscapedHex final : public pablo::PabloKernel {
public:
    UnicodeEscapedHex(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * hexBasis, StreamSet * filterMask);
protected:
    void generatePabloMethod() override;
};

UnicodeEscapedHex::UnicodeEscapedHex(LLVMTypeSystemInterface & ts,
                                     StreamSet * bix4Data,
                                     StreamSet * hexBasis, StreamSet * filterMask)
        : PabloKernel(ts, "UnicodeEscapedHex",
                      {Binding{"bix4Data", bix4Data}},
                      {Binding{"hexBasis", hexBasis}, Binding{"filterMask", filterMask}}) {}

void UnicodeEscapedHex::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    // Get the input stream sets.
    std::vector<PabloAST *> bix4Data = getInputStreamSet("bix4Data");
    //
    // First convert the 4-bit bixnum values to an 8-bit hex-ASCII basis.
    BixNum hexBasis = Bix4toASCII_Hex(pb, bix4Data);

    //  Mark the start of every 8th value
    PabloAST * Umark = pb.createRepeat(1, pb.getInteger(0x01, 8));
    // Encode ASCII U = 0x55, given hexBasis value is digit 0 (0x30);
    hexBasis[6] = pb.createOr(hexBasis[6], Umark);
    hexBasis[5] = pb.createXor(hexBasis[5], Umark);  // flip bit 5
    hexBasis[2] = pb.createOr(hexBasis[2], Umark);
    hexBasis[0] = pb.createOr(hexBasis[0], Umark);
    //
    // Now deal with the "+" mark following U (+ = 0x2b)
    PabloAST * Uplus = pb.createAdvance(Umark, 1);
    hexBasis[4] = pb.createXor(hexBasis[4], Uplus);  // flip bit 4
    hexBasis[3] = pb.createOr(hexBasis[3], Uplus);
    hexBasis[1] = pb.createOr(hexBasis[1], Uplus);
    hexBasis[0] = pb.createOr(hexBasis[0], Uplus);
    //
    // Now determine whether we need to delete excess leading zeroes.
    PabloAST * leadingDigit = pb.createAdvance(Uplus, 1);
    PabloAST * sourceZeroes = bnc.EQ(bix4Data, 0);
    PabloAST * deleteLeading = pb.createAnd(leadingDigit, sourceZeroes);
    PabloAST * deleteSecond = pb.createAnd(pb.createAdvance(deleteLeading, 1), sourceZeroes);
    PabloAST * filterMask = pb.createInFile(pb.createNot(pb.createOr(deleteLeading, deleteSecond)));
    //
    writeOutputStreamSet("hexBasis", hexBasis);
    writeOutputStreamSet("filterMask", std::vector<PabloAST *>{filterMask});
}

ZeroExtendASCII_to_U21::ZeroExtendASCII_to_U21(LLVMTypeSystemInterface & ts,
                                     StreamSet * AsciiData,
                                     StreamSet * U21)
        : PabloKernel(ts, "ZeroExtendASCII_to_U21",
                      {Binding{"AsciiData", AsciiData}},
                      {Binding{"U21", U21}}) {}

void ZeroExtendASCII_to_U21::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    std::vector<PabloAST *> ASCIIData = getInputStreamSet("AsciiData");
    std::vector<PabloAST *> U21data = bnc.ZeroExtend(ASCIIData, 21);
    writeOutputStreamSet("U21", U21data);
}

static void UTF8_To_Bix4x8_Pipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * Bix4x8) {
    StreamSet * Binary = P.CreateStreamSet(8);
    StreamSet * InsBixNum = P.CreateStreamSet(2);
    P.CreateKernelCall<U8_DecodeToBinary>(Basis, Binary, InsBixNum);

    StreamSet * spreadMask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, InsBixNum, spreadMask, kernel::InsertPosition::Before);

    SpreadByMask(P, spreadMask, Binary, Bix4x8);
}

static void Unicode_To_Bix4x8_Pipeline(PipelineBuilder & P, StreamSet * U21, StreamSet * Bix4x8) {
    StreamSet * Bix2x16 = P.CreateStreamSet(16);
    P.CreateKernelCall<BixSplit>(U21, Bix2x16);

    P.CreateKernelCall<BixSplit>(Bix2x16, Bix4x8);
}

void kernel::UnicodeHexPipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * Out, bool UTF8) {

    StreamSet * Bix4x8 = P.CreateStreamSet(8);

    if (UTF8) {
        UTF8_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    } else {
        Unicode_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    }

    StreamSet * Bix8x4 = P.CreateStreamSet(4);
    P.CreateKernelCall<BixSplit>(Bix4x8, Bix8x4);

    StreamSet * Hex8 = P.CreateStreamSet(8);
    StreamSet * filterMask = P.CreateStreamSet(1);
    P.CreateKernelCall<UnicodeEscapedHex>(Bix8x4, Hex8, filterMask);

    StreamSet * EncodedU8 = UTF8 ? Out : P.CreateStreamSet(8);
    FilterByMask(P, filterMask, Hex8, EncodedU8);

    if (!UTF8) {
        P.CreateKernelCall<ZeroExtendASCII_to_U21>(EncodedU8, Out);
    }
}

//
//  Any-Hex/Java: the characters as UTF-16 code units, on the layout of 4
//  positions of 8 bits per character (see UTF8_To_Bix4x8_Pipeline and
//  Unicode_To_Bix4x8_Pipeline): the codepoint big-endian, 00, 000defgh (the
//  plane), then bits 15..8 and 7..0.  A supplementary character becomes its
//  surrogate pair in its 4 positions: the high surrogate
//  110110 (plane - 1)[4 bits] bits[15..10] and the low surrogate
//  110111 bits[9..0].  A character of the basic multilingual plane keeps its
//  last 2 positions, as keep says (its first 2, zeroes, are to be deleted).
//  The layout repeats every 4 positions from the start, so the positions
//  within a character are those of a repeating pattern.
//
class Bix4x8ToUTF16 final : public pablo::PabloKernel {
public:
    Bix4x8ToUTF16(LLVMTypeSystemInterface & ts, StreamSet * bix4x8, StreamSet * units, StreamSet * keep);
protected:
    void generatePabloMethod() override;
};

Bix4x8ToUTF16::Bix4x8ToUTF16(LLVMTypeSystemInterface & ts, StreamSet * bix4x8, StreamSet * units, StreamSet * keep)
        : PabloKernel(ts, "Bix4x8ToUTF16",
                      {Binding{"bix4x8", bix4x8, FixedRate(), LookAhead(1)}},
                      {Binding{"units", units}, Binding{"keep", keep}}) {}

void Bix4x8ToUTF16::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    std::vector<PabloAST *> bytes = getInputStreamSet("bix4x8");
    std::vector<PabloAST *> ahead(8);
    for (unsigned i = 0; i < 8; i++) {
        ahead[i] = pb.createLookahead(bytes[i], 1);
    }
    PabloAST * pos0 = pb.createRepeat(1, pb.getInteger(0x11, 8));
    PabloAST * pos1 = pb.createRepeat(1, pb.getInteger(0x22, 8));
    //  The supplementary characters (plane 1 to 16), at their first 3 positions.
    BixNum plane = bnc.Truncate(bytes, 5);
    BixNum planeAhead = bnc.Truncate(ahead, 5);
    PabloAST * supp0 = pb.createAnd(pos0, bnc.NEQ(planeAhead, 0), "supp0");
    PabloAST * supp1 = pb.createAnd(pos1, bnc.NEQ(plane, 0), "supp1");
    PabloAST * supp2 = pb.createAdvance(supp1, 1, "supp2");
    std::vector<Var *> units(8);
    for (unsigned i = 0; i < 8; i++) {
        units[i] = pb.createVar("unit" + std::to_string(i), bytes[i]);
    }
    auto nested = pb.createScope();
    BixNumCompiler bnc1(nested);
    //  The plane less 1 (4 bits), at the first position (by the plane ahead)
    //  and at the second.
    BixNum q0 = bnc1.Truncate(bnc1.SubModular(planeAhead, 1), 4);
    BixNum q1 = bnc1.Truncate(bnc1.SubModular(plane, 1), 4);
    PabloAST * anySupp = nested.createOr3(supp0, supp1, supp2);
    PabloAST * notSupp = nested.createNot(anySupp);
    //  First position: 110110 (plane - 1)[3..2], i.e. 0xD8 | q >> 2.
    //  Second position: (plane - 1)[1..0] and bits 15..10 (bits 7..2 of the next).
    //  Third position: 110111 and bits 9..8, i.e. 0xDC | its own bits 1..0.
    PabloAST * hi = nested.createOr(supp0, supp2);  // bits 7, 6, 4, 3 of D8 and DC
    for (unsigned i = 0; i < 8; i++) {
        PabloAST * bit = nested.createAnd(notSupp, bytes[i]);
        if (i == 7 || i == 6 || i == 4 || i == 3) bit = nested.createOr(bit, hi);
        if (i == 2) bit = nested.createOr(bit, supp2);
        if (i < 2) {
            bit = nested.createOr(bit, nested.createAnd(supp0, q0[i + 2]));
            bit = nested.createOr(bit, nested.createAnd(supp2, bytes[i]));
        }
        if (i < 6) {
            bit = nested.createOr(bit, nested.createAnd(supp1, ahead[i + 2]));
        } else {
            bit = nested.createOr(bit, nested.createAnd(supp1, q1[i - 6]));
        }
        nested.createAssign(units[i], bit);
    }
    pb.createIf(pb.createOr3(supp0, supp1, supp2), nested);
    writeOutputStreamSet("units", units);
    //  The first 2 positions are kept only for the supplementary characters.
    PabloAST * first2 = pb.createOr(pos0, pos1);
    PabloAST * keep = pb.createInFile(pb.createOr3(pb.createNot(first2), supp0, supp1));
    writeOutputStreamSet("keep", std::vector<PabloAST *>{keep});
}

class JavaEscapedHex final : public pablo::PabloKernel {
public:
    JavaEscapedHex(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * mask001111, StreamSet * hexBasis);
protected:
    void generatePabloMethod() override;
};

JavaEscapedHex::JavaEscapedHex(LLVMTypeSystemInterface & ts,
                               StreamSet * bix4Data,
                               StreamSet * mask001111,
                               StreamSet * hexBasis)
        : PabloKernel(ts, "JavaEscapedHex",
                      {Binding{"bix4Data", bix4Data}, Binding{"mask001111", mask001111}},
                      {Binding{"hexBasis", hexBasis}}) {}

void JavaEscapedHex::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    // Get the input stream sets.
    std::vector<PabloAST *> bix4Data = getInputStreamSet("bix4Data");
    PabloAST * mask001111 = getInputStreamSet("mask001111")[0];
    //
    // First convert the 4-bit bixnum values to an 8-bit hex-ASCII basis.
    BixNum hexBasis = Bix4toASCII_Hex(pb, bix4Data);

    PabloAST * mask110000 = pb.createNot(mask001111);
    PabloAST * mask010000 = pb.createAnd(mask110000, pb.createAdvance(mask110000, 1));
    PabloAST * mask100000 = pb.createXor(mask110000, mask010000);

    // At each mask100000 position, we need an \ (0x5c)
    // Note: hexBasis value is digit 0 (0x30);
    hexBasis[6] = pb.createOr(hexBasis[6], mask100000);
    hexBasis[5] = pb.createXor(hexBasis[5], mask100000);  // flip bit 5
    hexBasis[3] = pb.createOr(hexBasis[3], mask100000);
    hexBasis[2] = pb.createOr(hexBasis[2], mask100000);
    //
    // Now deal with the "u" mark following \ (u = 0x75)
    hexBasis[6] = pb.createOr(hexBasis[6], mask010000);
    // Bits 4, 5 already set by digit 0 (0x30)
    hexBasis[2] = pb.createOr(hexBasis[2], mask010000);
    hexBasis[0] = pb.createOr(hexBasis[0], mask010000);
    //
    writeOutputStreamSet("hexBasis", hexBasis);
}

void kernel::JavaHexPipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * Out, bool UTF8) {

    StreamSet * Bix4x8 = P.CreateStreamSet(8);
    if (UTF8) {
        UTF8_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    } else {
        Unicode_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    }

    StreamSet * Units = P.CreateStreamSet(8);
    StreamSet * keep = P.CreateStreamSet(1);
    P.CreateKernelCall<Bix4x8ToUTF16>(Bix4x8, Units, keep);

    StreamSet * UTF16_bytes = P.CreateStreamSet(8);
    FilterByMask(P, keep, Units, UTF16_bytes);

    StreamSet * Bix8x4 = P.CreateStreamSet(4);
    P.CreateKernelCall<BixSplit>(UTF16_bytes, Bix8x4);

    //  Each group of 4 hex digits is preceded by 2 positions for the backslash and u.
    //  SpreadByMask ends its output with the data (the mask itself repeats indefinitely).
    std::vector<uint64_t> expand_pattern = {0, 0, 1, 1, 1, 1};
    StreamSet * expand_mask = P.CreateRepeatingStreamSet(1, expand_pattern);

    StreamSet * ExpandedBix4 = P.CreateStreamSet(4);
    SpreadByMask(P, expand_mask, Bix8x4, ExpandedBix4);

    StreamSet * Hex8 = UTF8 ? Out : P.CreateStreamSet(8);
    P.CreateKernelCall<JavaEscapedHex>(ExpandedBix4, expand_mask, Hex8);

    if (!UTF8) {
        P.CreateKernelCall<ZeroExtendASCII_to_U21>(Hex8, Out);
    }
}

class CHexInsertMarks final : public pablo::PabloKernel {
public:
    CHexInsertMarks(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * insertMarks);
protected:
    void generatePabloMethod() override;
};

CHexInsertMarks::CHexInsertMarks(LLVMTypeSystemInterface & ts,
                                     StreamSet * bix4Data,
                                     StreamSet * insertMarks)
        : PabloKernel(ts, "CHexInsertMarks",
                      {Binding{"bix4Data", bix4Data, FixedRate(), LookAhead(3)}},
                      {Binding{"insertMarks", insertMarks}}) {}

void CHexInsertMarks::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    // Get the input stream sets.
    std::vector<PabloAST *> bix4Data = getInputStreamSet("bix4Data");
    //
    // Identify the start of each 8 x 4bit group.
    PabloAST * startMarks = pb.createRepeat(1, pb.getInteger(0x01, 8));
    //
    // We have 8 positions of 4-bit data, which must be expanded to
    // 10 positions when the codedpoint is 0x10000 or greater.
    // This will occur whenever the 3rd or 4th 4-bit bixnum is
    // non-zero.  Calculate at the startMarks position.
    std::vector<PabloAST *> bixDataAhead2(4);
    std::vector<PabloAST *> bixDataAhead3(4);
    for (unsigned i = 0; i < 4; i++) {
        bixDataAhead2[i] = pb.createLookahead(bix4Data[i], 2);
        bixDataAhead3[i] = pb.createLookahead(bix4Data[i], 3);
    }
    PabloAST * above0x10000 =
        pb.createAnd(startMarks, pb.createOr(bnc.NEQ(bixDataAhead2, 0),
                                             bnc.NEQ(bixDataAhead3, 0)));
    PabloAST * insertMarks = pb.createOr(above0x10000, pb.createAdvance(above0x10000, 1));
    writeOutputStreamSet("insertMarks", std::vector<PabloAST *>{insertMarks});
}

class CEscapedHex final : public pablo::PabloKernel {
public:
    CEscapedHex(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * spreadMask,
                                              StreamSet * hexBasis, StreamSet * filterMask);
protected:
    void generatePabloMethod() override;
};

CEscapedHex::CEscapedHex(LLVMTypeSystemInterface & ts,
                                     StreamSet * bix4Data, StreamSet * spreadMask,
                                     StreamSet * hexBasis, StreamSet * filterMask)
        : PabloKernel(ts, "CEscapedHex",
                      {Binding{"bix4Data", bix4Data}, Binding{"spreadMask", spreadMask, FixedRate(), LookAhead(2)}},
                      {Binding{"hexBasis", hexBasis}, Binding{"filterMask", filterMask}}) {}

void CEscapedHex::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    // Get the input stream sets.
    std::vector<PabloAST *> bix4Data = getInputStreamSet("bix4Data");
    //
    // First convert the 4-bit bixnum values to an 8-bit hex-ASCII basis.
    BixNum hexBasis = Bix4toASCII_Hex(pb, bix4Data);

    PabloAST * spreadMask = getInputStreamSet("spreadMask")[0];
    // The spreadmask for a group of 10 is .1.1111111
    PabloAST * startOf8 = pb.createEveryNth(spreadMask, pb.getInteger(8), "startOf8");
    PabloAST * startOf10 = pb.createInFile(pb.createNot(pb.createOr(spreadMask, pb.createLookahead(spreadMask, 2)), "startOf10"));
    startOf8 = pb.createAnd(startOf8, pb.createNot(pb.createAdvance(startOf10, 1)), "startOf8_2");
    PabloAST * escapePos = pb.createOr(startOf10, startOf8);

    // At each escapePos position, we need an \ (0x5c)
    // Note: hexBasis value is digit 0 (0x30);
    hexBasis[6] = pb.createOr(hexBasis[6], escapePos);
    hexBasis[5] = pb.createXor(hexBasis[5], escapePos);  // flip bit 5
    hexBasis[3] = pb.createOr(hexBasis[3], escapePos);
    hexBasis[2] = pb.createOr(hexBasis[2], escapePos);

    PabloAST * big_U = pb.createAdvance(startOf10, 1);
    PabloAST * small_u = pb.createAdvance(startOf8, 1);
    PabloAST * uU = pb.createOr(big_U, small_u);

    // Encode ASCII U/u = 0x55/0x75, given hexBasis value is digit 0 (0x30);
    hexBasis[6] = pb.createOr(hexBasis[6], uU);
    hexBasis[5] = pb.createXor(hexBasis[5], big_U);  // flip bit 5 for 0x55
    hexBasis[2] = pb.createOr(hexBasis[2], uU);
    hexBasis[0] = pb.createOr(hexBasis[0], uU);
    //
    // Now create a filter mask to delete 2 positions after \u
    PabloAST * delMarks = pb.createOr(pb.createAdvance(small_u, 1), pb.createAdvance(small_u, 2));
    PabloAST * filterMask = pb.createInFile(pb.createNot(delMarks));
    //
    writeOutputStreamSet("hexBasis", hexBasis);
    writeOutputStreamSet("filterMask", std::vector<PabloAST *>{filterMask});
}

void kernel::CHexPipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * Out, bool UTF8) {

    StreamSet * Bix4x8 = P.CreateStreamSet(8);

    if (UTF8) {
        UTF8_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    } else {
        Unicode_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    }

    StreamSet * Bix8x4 = P.CreateStreamSet(4);
    P.CreateKernelCall<BixSplit>(Bix4x8, Bix8x4);

    // When a supplementary plane character exists, we need 10 total
    // positions for the hex encoding.  Account for this by marking
    // the first two positions for insertion.
    StreamSet * insertMarks = P.CreateStreamSet(1);
    P.CreateKernelCall<CHexInsertMarks>(Bix8x4, insertMarks);

    StreamSet * spreadMask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, insertMarks, spreadMask, kernel::InsertPosition::Before);

    StreamSet * expandedBix4 = P.CreateStreamSet(4);
    SpreadByMask(P, spreadMask, Bix8x4, expandedBix4);

    StreamSet * Hex8 = P.CreateStreamSet(8);
    StreamSet * filterMask = P.CreateStreamSet(1);
    //
    P.CreateKernelCall<CEscapedHex>(expandedBix4, spreadMask, Hex8, filterMask);

    StreamSet * EncodedU8 = UTF8 ? Out : P.CreateStreamSet(8);
    FilterByMask(P, filterMask, Hex8, EncodedU8);

    if (!UTF8) {
        P.CreateKernelCall<ZeroExtendASCII_to_U21>(EncodedU8, Out);
    }
}

class XMLEscapedHex final : public pablo::PabloKernel {
public:
    XMLEscapedHex(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * spreadMask,
                                              StreamSet * hexBasis, StreamSet * filterMask);
protected:
    void generatePabloMethod() override;
};

XMLEscapedHex::XMLEscapedHex(LLVMTypeSystemInterface & ts,
                                     StreamSet * bix4Data, StreamSet * spreadMask,
                                     StreamSet * hexBasis, StreamSet * filterMask)
        : PabloKernel(ts, "XMLEscapedHex",
                      {Binding{"bix4Data", bix4Data, FixedRate(), LookAhead(1)},
                       Binding{"spreadMask", spreadMask, FixedRate(), LookAhead(2)}},
                      {Binding{"hexBasis", hexBasis}, Binding{"filterMask", filterMask}}) {}

void XMLEscapedHex::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    // Get the input stream sets.
    std::vector<PabloAST *> bix4Data = getInputStreamSet("bix4Data");
    //
    // Data bits must move ahead 1 position to make way for the
    // final semicolon.
    std::vector<PabloAST *> bixDataAhead1(4);
    for (unsigned i = 0; i < 4; i++) {
        bixDataAhead1[i] = pb.createLookahead(bix4Data[i], 1);
    }
    // Now convert the 4-bit bixnum values to an 8-bit hex-ASCII basis.
    BixNum hexBasis = Bix4toASCII_Hex(pb, bixDataAhead1);

    PabloAST * spreadMask = getInputStreamSet("spreadMask")[0];
    // The spreadmask for a group of 10 is .1.1111111
    PabloAST * startOf8 = pb.createEveryNth(spreadMask, pb.getInteger(8), "startOf8");
    PabloAST * startOf10 = pb.createInFile(pb.createNot(pb.createOr(spreadMask, pb.createLookahead(spreadMask, 2)), "startOf10"));
    startOf8 = pb.createAnd(startOf8, pb.createNot(pb.createAdvance(startOf10, 1)), "startOf8_2");

    // Mark positions for prefixing encoded values with &#x
    PabloAST * escapePos = pb.createOr(startOf10, startOf8);
    PabloAST * hashPos = pb.createAdvance(escapePos, 1);
    PabloAST * xPos = pb.createAdvance(hashPos, 1);
    // Mark the position of the final digit, as well as the
    // position to receive the trailing semicolon.
    PabloAST * lastDigitPos = pb.createOr(pb.createAdvance(startOf10, 8),
                                         pb.createAdvance(startOf8, 6));
    PabloAST * semiColonPos = pb.createAdvance(lastDigitPos, 1);

    // At each escapePos position, we need an & (0x26)
    // Note: hexBasis value is digit 0 (0x30).
    hexBasis[4] = pb.createXor(hexBasis[4], escapePos);  // flip bit 4
    hexBasis[2] = pb.createOr(hexBasis[2], escapePos);
    hexBasis[1] = pb.createOr(hexBasis[1], escapePos);

    // At hashPos, encode ASCII # = 0x23, given hexBasis value is 0x30.
    hexBasis[4] = pb.createXor(hexBasis[4], hashPos);  // flip bit 4
    hexBasis[1] = pb.createOr(hexBasis[1], hashPos);
    hexBasis[0] = pb.createOr(hexBasis[0], hashPos);

    // At xPos, encode ASCII x = 0x78, given hexBasis value is 0x30.
    hexBasis[6] = pb.createOr(hexBasis[6], xPos);
    hexBasis[3] = pb.createOr(hexBasis[3], xPos);

    // At semiColonPos, encode ASCII ; = 0x3b, aware that any
    // hex value may be at this location.
    PabloAST * notSemiColonPos = pb.createNot(semiColonPos);
    hexBasis[6] = pb.createAnd(hexBasis[6], notSemiColonPos);
    hexBasis[5] = pb.createOr(hexBasis[5], semiColonPos);
    hexBasis[4] = pb.createOr(hexBasis[4], semiColonPos);
    hexBasis[3] = pb.createOr(hexBasis[3], semiColonPos);
    hexBasis[2] = pb.createAnd(hexBasis[2], notSemiColonPos);
    hexBasis[1] = pb.createOr(hexBasis[1], semiColonPos);
    hexBasis[0] = pb.createOr(hexBasis[0], semiColonPos);

    //
    // Now create a filter mask to delete all leading zeroes (except for
    // the least significant position - &#x0; encodes codepoint 0.
    PabloAST * isZero = bnc.EQ(bixDataAhead1, 0);
    PabloAST * mayDelete = pb.createAnd(isZero, pb.createNot(lastDigitPos));
    PabloAST * firstZero = pb.createAnd(isZero, pb.createAdvance(xPos, 1));
    PabloAST * toDelete = pb.createAnd(pb.createMatchStar(firstZero, mayDelete), mayDelete);
    PabloAST * filterMask = pb.createInFile(pb.createNot(toDelete));
    //
    writeOutputStreamSet("hexBasis", hexBasis);
    writeOutputStreamSet("filterMask", std::vector<PabloAST *>{filterMask});
}

void kernel::XMLHexPipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * Out, bool UTF8) {

    StreamSet * Bix4x8 = P.CreateStreamSet(8);

    if (UTF8) {
        UTF8_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    } else {
        Unicode_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    }

    StreamSet * Bix8x4 = P.CreateStreamSet(4);
    P.CreateKernelCall<BixSplit>(Bix4x8, Bix8x4);

    // When a codepoint above 0xFFFFF exists, we need 10 total
    // positions for the hex encoding.  Nine positions are needed
    // for codepoints in the range 0x10000-0xFFFFF.  However,
    // it is safe and simpler to expand to length 10 for both.
    StreamSet * insertMarks = P.CreateStreamSet(1);
    P.CreateKernelCall<CHexInsertMarks>(Bix8x4, insertMarks);

    StreamSet * spreadMask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, insertMarks, spreadMask, kernel::InsertPosition::Before);

    StreamSet * expandedBix4 = P.CreateStreamSet(4);
    SpreadByMask(P, spreadMask, Bix8x4, expandedBix4);

    StreamSet * Hex8 = P.CreateStreamSet(8);
    StreamSet * filterMask = P.CreateStreamSet(1);

    P.CreateKernelCall<XMLEscapedHex>(expandedBix4, spreadMask, Hex8, filterMask);

    StreamSet * EncodedU8 = UTF8 ? Out : P.CreateStreamSet(8);
    FilterByMask(P, filterMask, Hex8, EncodedU8);

    if (!UTF8) {
        P.CreateKernelCall<ZeroExtendASCII_to_U21>(EncodedU8, Out);
    }
}

//
//  Any-Hex/XML10: each codepoint as &#, its value in decimal and ;  (1 to 7
//  digits, without leading zeroes).  The codepoint, on the layout of 4
//  positions of 8 bits per character (see Bix4x8ToUTF16), is converted to 8
//  decimal digits of 4 bits (BCD, the first being 0) by BixNum division, 2
//  digits to a position, the most significant first, which the XML pipeline
//  then splits, spreads and converts to ASCII as it does hexadecimal digits.
//  The value is assembled at the first position of each character from the
//  3 positions after it, and its digits are moved to their positions.
//
class Bix4x8ToBCD final : public pablo::PabloKernel {
public:
    Bix4x8ToBCD(LLVMTypeSystemInterface & ts, StreamSet * bix4x8, StreamSet * BCD);
protected:
    void generatePabloMethod() override;
};

Bix4x8ToBCD::Bix4x8ToBCD(LLVMTypeSystemInterface & ts, StreamSet * bix4x8, StreamSet * BCD)
        : PabloKernel(ts, "Bix4x8ToBCD", {Binding{"bix4x8", bix4x8, FixedRate(), LookAhead(3)}}, {Binding{"BCD", BCD}}) {}

void Bix4x8ToBCD::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    std::vector<PabloAST *> bytes = getInputStreamSet("bix4x8");
    //  The codepoint: bits 20..16, 15..8 and 7..0 at 1, 2 and 3 positions ahead.
    BixNum value(21);
    for (unsigned i = 0; i < 8; i++) {
        value[i] = pb.createLookahead(bytes[i], 3);
        value[8 + i] = pb.createLookahead(bytes[i], 2);
        if (i < 5) value[16 + i] = pb.createLookahead(bytes[i], 1);
    }
    // The widths of the successive quotients by 10 of a codepoint (at most
    // 1114111): 111411 < 2^17, 11141 < 2^14, 1114 < 2^11, 111 < 2^7, 11 < 2^4.
    // Division keeps the width of the dividend, so the quotients are
    // truncated to these.  The last quotient, at most 1, is the 7th digit.
    const unsigned quotientWidth[6] = {17, 14, 11, 7, 4, 1};
    std::vector<PabloAST *> bcd(32, pb.createZeroes());
    for (unsigned d = 0; d < 6; d++) {
        BixNum quotient, remainder;
        bnc.Div(value, 10, quotient, remainder);
        assert (remainder.size() == 4);
        for (unsigned i = 0; i < 4; i++) {
            bcd[4 * d + i] = remainder[i];
        }
        value = bnc.Truncate(quotient, quotientWidth[d]);
    }
    bcd[24] = value[0];
    //  Position k of a character (0 to 3) receives bits 8 * (3 - k) to
    //  8 * (3 - k) + 7 of the BCD value, computed at position 0.
    PabloAST * pos0 = pb.createRepeat(1, pb.getInteger(0x11, 8));
    std::vector<PabloAST *> out(8);
    for (unsigned i = 0; i < 8; i++) {
        PabloAST * bit = pb.createAnd(pos0, bcd[24 + i]);
        for (unsigned k = 1; k < 4; k++) {
            bit = pb.createOr(bit, pb.createAdvance(pb.createAnd(pos0, bcd[8 * (3 - k) + i]), k));
        }
        out[i] = bit;
    }
    writeOutputStreamSet("BCD", out);
}

//  Two positions are inserted before each group of 8 x 4-bit digits, before its
//  first two digits (as for codepoints of 0x10000 or more in CHexInsertMarks),
//  for the &# and ; around the (at most) 7 decimal digits.
class DecimalInsertMarks final : public pablo::PabloKernel {
public:
    DecimalInsertMarks(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * insertMarks);
protected:
    void generatePabloMethod() override;
};

DecimalInsertMarks::DecimalInsertMarks(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * insertMarks)
        : PabloKernel(ts, "DecimalInsertMarks", {Binding{"bix4Data", bix4Data}}, {Binding{"insertMarks", insertMarks}}) {}

void DecimalInsertMarks::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    PabloAST * insertMarks = pb.createInFile(pb.createRepeat(1, pb.getInteger(0x03, 8)));
    writeOutputStreamSet("insertMarks", std::vector<PabloAST *>{insertMarks});
}

class XMLEscapedDecimal final : public pablo::PabloKernel {
public:
    XMLEscapedDecimal(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * spreadMask,
                      StreamSet * decBasis, StreamSet * filterMask);
protected:
    void generatePabloMethod() override;
};

XMLEscapedDecimal::XMLEscapedDecimal(LLVMTypeSystemInterface & ts,
                                     StreamSet * bix4Data, StreamSet * spreadMask,
                                     StreamSet * decBasis, StreamSet * filterMask)
        : PabloKernel(ts, "XMLEscapedDecimal",
                      {Binding{"bix4Data", bix4Data, FixedRate(), LookAhead(1)},
                       Binding{"spreadMask", spreadMask, FixedRate(), LookAhead(2)}},
                      {Binding{"decBasis", decBasis}, Binding{"filterMask", filterMask}}) {}

void XMLEscapedDecimal::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    std::vector<PabloAST *> bix4Data = getInputStreamSet("bix4Data");
    //
    // Data bits move ahead 1 position to make way for the final semicolon.
    std::vector<PabloAST *> bixDataAhead1(4);
    for (unsigned i = 0; i < 4; i++) {
        bixDataAhead1[i] = pb.createLookahead(bix4Data[i], 1);
    }
    // The digits (0 to 9) as ASCII.
    BixNum decBasis = Bix4toASCII_Hex(pb, bixDataAhead1);

    PabloAST * spreadMask = getInputStreamSet("spreadMask")[0];
    // The spreadmask of each group of 10 is .1.1111111; after the move ahead, the
    // group is &, #, the 7 digits (the first, of the zero 8th digit, being
    // replaced by #) and ;.
    PabloAST * ampPos = pb.createInFile(pb.createNot(pb.createOr(spreadMask, pb.createLookahead(spreadMask, 2))), "startOf10");
    PabloAST * hashPos = pb.createAdvance(ampPos, 1);
    PabloAST * lastDigitPos = pb.createAdvance(ampPos, 8);
    PabloAST * semiColonPos = pb.createAdvance(ampPos, 9);

    // At ampPos, an & (0x26), given the digit value 0 (0x30).
    decBasis[4] = pb.createXor(decBasis[4], ampPos);  // flip bit 4
    decBasis[2] = pb.createOr(decBasis[2], ampPos);
    decBasis[1] = pb.createOr(decBasis[1], ampPos);

    // At hashPos, # (0x23), given the digit value 0 (0x30).
    decBasis[4] = pb.createXor(decBasis[4], hashPos);  // flip bit 4
    decBasis[1] = pb.createOr(decBasis[1], hashPos);
    decBasis[0] = pb.createOr(decBasis[0], hashPos);

    // At semiColonPos, ; (0x3b), given the digit value 0 (0x30).
    decBasis[3] = pb.createOr(decBasis[3], semiColonPos);
    decBasis[1] = pb.createOr(decBasis[1], semiColonPos);
    decBasis[0] = pb.createOr(decBasis[0], semiColonPos);

    // Delete the leading zeroes, except for the last digit (&#0; encodes codepoint 0).
    PabloAST * isZero = bnc.EQ(bixDataAhead1, 0);
    PabloAST * mayDelete = pb.createAnd(isZero, pb.createNot(lastDigitPos));
    PabloAST * firstZero = pb.createAnd(isZero, pb.createAdvance(hashPos, 1));
    PabloAST * toDelete = pb.createAnd(pb.createMatchStar(firstZero, mayDelete), mayDelete);
    PabloAST * filterMask = pb.createInFile(pb.createNot(toDelete));
    writeOutputStreamSet("decBasis", decBasis);
    writeOutputStreamSet("filterMask", std::vector<PabloAST *>{filterMask});
}

void kernel::XMLDecimalPipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * Out, bool UTF8) {

    StreamSet * Bix4x8 = P.CreateStreamSet(8);
    if (UTF8) {
        UTF8_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    } else {
        Unicode_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    }

    StreamSet * BCD = P.CreateStreamSet(8);
    P.CreateKernelCall<Bix4x8ToBCD>(Bix4x8, BCD);

    StreamSet * Bix8x4 = P.CreateStreamSet(4);
    P.CreateKernelCall<BixSplit>(BCD, Bix8x4);

    // Every codepoint takes 10 positions: &# and ; around 7 digits.
    StreamSet * insertMarks = P.CreateStreamSet(1);
    P.CreateKernelCall<DecimalInsertMarks>(Bix8x4, insertMarks);

    StreamSet * spreadMask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, insertMarks, spreadMask, kernel::InsertPosition::Before);

    StreamSet * expandedBix4 = P.CreateStreamSet(4);
    SpreadByMask(P, spreadMask, Bix8x4, expandedBix4);

    StreamSet * Dec8 = P.CreateStreamSet(8);
    StreamSet * filterMask = P.CreateStreamSet(1);
    P.CreateKernelCall<XMLEscapedDecimal>(expandedBix4, spreadMask, Dec8, filterMask);

    StreamSet * EncodedU8 = UTF8 ? Out : P.CreateStreamSet(8);
    FilterByMask(P, filterMask, Dec8, EncodedU8);

    if (!UTF8) {
        P.CreateKernelCall<ZeroExtendASCII_to_U21>(EncodedU8, Out);
    }
}

class PerlEscapedHex final : public pablo::PabloKernel {
public:
    PerlEscapedHex(LLVMTypeSystemInterface & ts, StreamSet * bix4Data, StreamSet * spreadMask,
                                              StreamSet * hexBasis, StreamSet * filterMask);
protected:
    void generatePabloMethod() override;
};

PerlEscapedHex::PerlEscapedHex(LLVMTypeSystemInterface & ts,
                                     StreamSet * bix4Data, StreamSet * spreadMask,
                                     StreamSet * hexBasis, StreamSet * filterMask)
        : PabloKernel(ts, "PerlEscapedHex",
                      {Binding{"bix4Data", bix4Data, FixedRate(), LookAhead(1)},
                       Binding{"spreadMask", spreadMask, FixedRate(), LookAhead(2)}},
                      {Binding{"hexBasis", hexBasis}, Binding{"filterMask", filterMask}}) {}

void PerlEscapedHex::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    BixNumCompiler bnc(pb);
    // Get the input stream sets.
    std::vector<PabloAST *> bix4Data = getInputStreamSet("bix4Data");
    //
    // Data bits must move ahead 1 position to make way for the
    // final semicolon.
    std::vector<PabloAST *> bixDataAhead1(4);
    for (unsigned i = 0; i < 4; i++) {
        bixDataAhead1[i] = pb.createLookahead(bix4Data[i], 1);
    }
    // Now convert the 4-bit bixnum values to an 8-bit hex-ASCII basis.
    BixNum hexBasis = Bix4toASCII_Hex(pb, bixDataAhead1);

    PabloAST * spreadMask = getInputStreamSet("spreadMask")[0];
    // The spreadmask for a group of 10 is .1.1111111
    PabloAST * startOf8 = pb.createEveryNth(spreadMask, pb.getInteger(8), "startOf8");
    PabloAST * startOf10 = pb.createInFile(pb.createNot(pb.createOr(spreadMask, pb.createLookahead(spreadMask, 2)), "startOf10"));
    startOf8 = pb.createAnd(startOf8, pb.createNot(pb.createAdvance(startOf10, 1)), "startOf8_2");

    // Mark positions for prefixing encoded values with "\x{"
    PabloAST * escapePos = pb.createOr(startOf10, startOf8);
    PabloAST * pos2 = pb.createAdvance(escapePos, 1);
    PabloAST * pos3 = pb.createAdvance(pos2, 1);
    // Mark the position of the final digit, as well as the
    // position to receive the trailing semicolon.
    PabloAST * lastDigitPos = pb.createOr(pb.createAdvance(startOf10, 8),
                                         pb.createAdvance(startOf8, 6));
    PabloAST * closingPos = pb.createAdvance(lastDigitPos, 1);

    // At each escapePos position, we need a \ (0x5c)
    // Note: hexBasis value is digit 0 (0x30).
    hexBasis[6] = pb.createOr(hexBasis[6], escapePos);
    hexBasis[5] = pb.createXor(hexBasis[5], escapePos);  // flip bit 5
    hexBasis[3] = pb.createOr(hexBasis[3], escapePos);
    hexBasis[2] = pb.createOr(hexBasis[2], escapePos);

    // At pos2, encode ASCII x = 0x78, given hexBasis value is 0x30.
    hexBasis[6] = pb.createOr(hexBasis[6], pos2);
    hexBasis[3] = pb.createOr(hexBasis[3], pos2);

    // At pos3, encode ASCII { = 0x7b, given hexBasis value is 0x30.
    hexBasis[6] = pb.createOr(hexBasis[6], pos3);
    hexBasis[3] = pb.createOr(hexBasis[3], pos3);
    hexBasis[1] = pb.createOr(hexBasis[1], pos3);
    hexBasis[0] = pb.createOr(hexBasis[0], pos3);

    // At closingPos, encode ASCII } = 0x7d, aware that any
    // hex value may be at this location.
    hexBasis[6] = pb.createOr(hexBasis[6], closingPos);
    hexBasis[5] = pb.createOr(hexBasis[5], closingPos);
    hexBasis[4] = pb.createOr(hexBasis[4], closingPos);
    hexBasis[3] = pb.createOr(hexBasis[3], closingPos);
    hexBasis[2] = pb.createOr(hexBasis[2], closingPos);
    hexBasis[1] = pb.createAnd(hexBasis[1], pb.createNot(closingPos));
    hexBasis[0] = pb.createOr(hexBasis[0], closingPos);

    //
    // Now create a filter mask to delete all leading zeroes (except for
    // the least significant position - &#x0; encodes codepoint 0.
    PabloAST * isZero = bnc.EQ(bixDataAhead1, 0);
    PabloAST * mayDelete = pb.createAnd(isZero, pb.createNot(lastDigitPos));
    PabloAST * firstZero = pb.createAnd(isZero, pb.createAdvance(pos3, 1));
    PabloAST * toDelete = pb.createAnd(pb.createMatchStar(firstZero, mayDelete), mayDelete);
    PabloAST * filterMask = pb.createInFile(pb.createNot(toDelete));
    //
    writeOutputStreamSet("hexBasis", hexBasis);
    writeOutputStreamSet("filterMask", std::vector<PabloAST *>{filterMask});
}

void kernel::PerlHexPipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * Out, bool UTF8) {

    StreamSet * Bix4x8 = P.CreateStreamSet(8);

    if (UTF8) {
        UTF8_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    } else {
        Unicode_To_Bix4x8_Pipeline(P, Basis, Bix4x8);
    }

    StreamSet * Bix8x4 = P.CreateStreamSet(4);
    P.CreateKernelCall<BixSplit>(Bix4x8, Bix8x4);

    // When a codepoint above 0xFFFFF exists, we need 10 total
    // positions for the hex encoding.  Nine positions are needed
    // for codepoints in the range 0x10000-0xFFFFF.  However,
    // it is safe and simpler to expand to length 10 for both.
    StreamSet * insertMarks = P.CreateStreamSet(1);
    P.CreateKernelCall<CHexInsertMarks>(Bix8x4, insertMarks);

    StreamSet * spreadMask = P.CreateStreamSet(1);
    InsertionSpreadMask(P, insertMarks, spreadMask, kernel::InsertPosition::Before);

    StreamSet * expandedBix4 = P.CreateStreamSet(4);
    SpreadByMask(P, spreadMask, Bix8x4, expandedBix4);

    StreamSet * Hex8 = P.CreateStreamSet(8);
    StreamSet * filterMask = P.CreateStreamSet(1);

    P.CreateKernelCall<PerlEscapedHex>(expandedBix4, spreadMask, Hex8, filterMask);

    StreamSet * EncodedU8 = UTF8 ? Out : P.CreateStreamSet(8);
    FilterByMask(P, filterMask, Hex8, EncodedU8);

    if (!UTF8) {
        P.CreateKernelCall<ZeroExtendASCII_to_U21>(EncodedU8, Out);
    }
}

namespace {

//  The value of the hexadecimal digits of each span (a run of hexSpans) up to
//  each position, in 21 bits: of its last 6 digits, the first contributing its
//  low bit, so at the last digit of a span, its value (if the digits before
//  the last 6 are leading zeros).  The digits are ASCII, on a basis of
//  codepoints (HexDecode) or of UTF-8 code units.
BixNum hexSpanValue(PabloBuilder & pb, const std::vector<PabloAST *> & basis, PabloAST * hexSpans) {
    BixNumCompiler bnc(pb);
    cc::Parabix_CC_Compiler_Builder ccc(basis);
    // The value of a hex digit: its low 4 bits, plus 9 for the letters.
    PabloAST * hex_letter = ccc.compileCC(re::makeCC(re::makeCC('A', 'F'), re::makeCC('a', 'f')), pb);
    BixNum low4 = bnc.Truncate(basis, 4);
    BixNum hexVal = bnc.Select(hex_letter, bnc.AddModular(low4, 9), low4);

    // The value of the digits of the span up to each position, by doubling: of
    // the last 2 (basis8), 4 (basis16) and 6 (basis21) digits, each part taken
    // where the span covers the positions it comes from.
    PabloAST * runOf2 = pb.createAnd(hexSpans, pb.createAdvance(hexSpans, 1));
    BixNum basis8 = bnc.ZeroExtend(hexVal, 8);
    for (unsigned i = 0; i < 4; i++) {
        basis8[i+4] = pb.createAnd(runOf2, pb.createAdvance(hexVal[i], 1));
    }

    PabloAST * runOf3 = pb.createAnd(hexSpans, pb.createAdvance(runOf2, 1));
    BixNum basis16 = bnc.ZeroExtend(basis8, 16);
    for (unsigned i = 0; i < 8; i++) {
        basis16[i+8] = pb.createAnd(runOf3, pb.createAdvance(basis8[i], 2));
    }

    PabloAST * runOf5 = pb.createAnd(runOf2, pb.createAdvance(runOf3, 2));
    BixNum basis21 = bnc.ZeroExtend(basis16, 21);
    for (unsigned i = 0; i < 5; i++) {
        basis21[i+16] = pb.createAnd(runOf5, pb.createAdvance(basis8[i], 4));
    }
    return basis21;
}

//  The value of the decimal digits of each span (a run of decSpans) up to each
//  position, in 27 bits: of its last 8 digits (DecimalDecode, and on UTF-8
//  code units likewise).
BixNum decimalSpanValue(PabloBuilder & pb, const std::vector<PabloAST *> & basis, PabloAST * decSpans) {
    BixNumCompiler bnc(pb);
    //  27 bits hold the values of 8 decimal digits.
    constexpr unsigned W = 27;
    auto advance = [&](BixNum v, unsigned n) {
        for (PabloAST *& b : v) b = pb.createAdvance(b, n);
        return v;
    };
    //  The value of the digits of the span up to each position, by doubling: of
    //  the last 2, 4 and 8 digits, each part taken where the span covers the
    //  positions it comes from (as for HexDecode).
    BixNum digit = bnc.ZeroExtend(bnc.Truncate(basis, 4), W);
    PabloAST * runOf2 = pb.createAnd(decSpans, pb.createAdvance(decSpans, 1));
    BixNum value2 = bnc.AddModular(digit, bnc.MulModular(bnc.Select(runOf2, advance(digit, 1)), 10));
    PabloAST * runOf3 = pb.createAnd(decSpans, pb.createAdvance(runOf2, 1));
    BixNum value4 = bnc.AddModular(value2, bnc.MulModular(bnc.Select(runOf3, advance(value2, 2)), 100));
    PabloAST * runOf5 = pb.createAnd(runOf2, pb.createAdvance(runOf3, 2));
    BixNum value8 = bnc.AddModular(value4, bnc.MulModular(bnc.Select(runOf5, advance(value4, 4)), 10000));
    return value8;
}

}

HexDecode::HexDecode(LLVMTypeSystemInterface & ts,
                                     StreamSet * sourceBasis, StreamSet * hexSpans,
                                     StreamSet * decoded)
        : PabloKernel(ts, "HexDecode" + sourceBasis->shapeString(),
                      {Binding{"sourceBasis", sourceBasis}, Binding{"hexSpans", hexSpans, FixedRate(), LookAhead(1)}},
                      {Binding{"decoded", decoded}}) {
                      assert(sourceBasis->getNumElements() == 21);
                      }

void HexDecode::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    // Get the input stream sets.
    std::vector<PabloAST *> sourceBasis = getInputStreamSet("sourceBasis");
    PabloAST * hexSpans = getInputStreamSet("hexSpans")[0];
    //
    std::vector<Var *> outputVars(sourceBasis.size());
    for (unsigned i = 0; i < sourceBasis.size(); i++) {
        outputVars[i] = pb.createVar("outVar" + std::to_string(i), sourceBasis[i]);
    }
    auto nested = pb.createScope();

    BixNumCompiler bnc(nested);
    // We accumulate the 21 basis bits at the last position of the hexspan
    PabloAST * spanEnd = nested.createAnd(hexSpans, nested.createNot(nested.createLookahead(hexSpans, 1)));
    BixNum basis21 = bnc.Select(spanEnd, hexSpanValue(nested, sourceBasis, hexSpans), sourceBasis);

    for (unsigned i = 0; i < 21; i++) {
        nested.createAssign(outputVars[i], basis21[i]);
    }

    pb.createIf(hexSpans, nested);
    for (unsigned i = 0; i < sourceBasis.size(); i++) {
        pb.createAssign(pb.createExtract(getOutput(0), i), outputVars[i]);
    }
}

DecimalDecode::DecimalDecode(LLVMTypeSystemInterface & ts, StreamSet * sourceBasis, StreamSet * decSpans,
                             StreamSet * decoded, StreamSet * overflow)
        : PabloKernel(ts, "DecimalDecode" + sourceBasis->shapeString(),
                      {Binding{"sourceBasis", sourceBasis}, Binding{"decSpans", decSpans, FixedRate(), LookAhead(1)}},
                      {Binding{"decoded", decoded}, Binding{"overflow", overflow}}) {
    assert(sourceBasis->getNumElements() == 21);
}

void DecimalDecode::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> sourceBasis = getInputStreamSet("sourceBasis");
    PabloAST * decSpans = getInputStreamSet("decSpans")[0];
    BixNumCompiler bnc(pb);
    PabloAST * spanEnd = pb.createAnd(decSpans, pb.createNot(pb.createLookahead(decSpans, 1)));
    const BixNum value8 = decimalSpanValue(pb, sourceBasis, decSpans);
    PabloAST * overflow = pb.createAnd(spanEnd, bnc.UGT(value8, 0x10FFFF));
    BixNum decoded = bnc.Select(pb.createAnd(spanEnd, pb.createNot(overflow)), bnc.Truncate(value8, 21), sourceBasis);
    for (unsigned i = 0; i < 21; i++) {
        pb.createAssign(pb.createExtract(getOutputStreamVar("decoded"), pb.getInteger(i)), decoded[i]);
    }
    pb.createAssign(pb.createExtract(getOutputStreamVar("overflow"), pb.getInteger(0)), overflow);
}

namespace {

//  The longest escape of the Hex-Any forms: 10 positions (\UXXXXXXXX).
constexpr unsigned HexEscapeLookahead = 10;

//  The escapes of the Hex-Any forms found by hexEscapeStreams.
struct HexEscapeStreams {
    PabloAST * hexSpans;    // the hexadecimal digits of the escapes
    PabloAST * decSpans;    // the decimal digits (XML10)
    PabloAST * remove;      // the prefixes, the digits other than the last, the terminators
    PabloAST * ends;        // the last digits of the escapes, but those of overEnds
    PabloAST * overEnds;    // the last digits of the hexadecimal escapes of a value beyond 10FFFF
};

//  The escapes of the given forms (see HexEscapeForm), each recognized at its
//  first position from cls(k, cc), the class cc of the characters k positions
//  ahead (within the mask, if any).  The characters of an escape are ASCII, so
//  the same recognition serves a basis of codepoints (HexEscapes) and one of
//  UTF-8 code units: the two modes recognize the same escapes.
HexEscapeStreams hexEscapeStreams(PabloBuilder & pb, const unsigned forms,
                                  const std::function<PabloAST * (unsigned, re::CC *)> & cls) {
    re::CC * const hex = re::makeCC(re::makeCC(re::makeCC('0', '9'), re::makeCC('A', 'F')), re::makeCC('a', 'f'));
    re::CC * const dec = re::makeCC('0', '9');
    re::CC * const hexNonzero = re::makeCC(re::makeCC(re::makeCC('1', '9'), re::makeCC('A', 'F')), re::makeCC('a', 'f'));
    re::CC * const hexAtLeast2 = re::makeCC(re::makeCC(re::makeCC('2', '9'), re::makeCC('A', 'F')), re::makeCC('a', 'f'));
    re::CC * const one = re::makeCC('1');
    struct Form {
        unsigned flag;
        std::vector<re::CC *> prefix;
        bool decimal;
        unsigned minDigits, maxDigits;
        re::CC * terminator;            // or nullptr
    };
    const std::vector<Form> table = {
        {HexEscapeJava | HexEscapeC, {re::makeCC('\\'), re::makeCC('u')}, false, 4, 4, nullptr},
        {HexEscapeC, {re::makeCC('\\'), re::makeCC('U')}, false, 8, 8, nullptr},
        {HexEscapePerl, {re::makeCC('\\'), re::makeCC('x'), re::makeCC('{')}, false, 1, 6, re::makeCC('}')},
        {HexEscapeUnicode, {re::makeCC('U'), re::makeCC('+')}, false, 4, 6, nullptr},
        {HexEscapeXML, {re::makeCC('&'), re::makeCC('#'), re::makeCC('x')}, false, 1, 6, re::makeCC(';')},
        {HexEscapeXML10, {re::makeCC('&'), re::makeCC('#')}, true, 1, 7, re::makeCC(';')},
    };
    PabloAST * hexSpans = pb.createZeroes();
    PabloAST * decSpans = pb.createZeroes();
    PabloAST * remove = pb.createZeroes();
    PabloAST * ends = pb.createZeroes();
    PabloAST * overEnds = pb.createZeroes();
    for (const Form & f : table) {
        if ((f.flag & forms) == 0) continue;
        const unsigned a = f.prefix.size();
        re::CC * const digit = f.decimal ? dec : hex;
        PabloAST * prefix = pb.createOnes();
        for (unsigned k = 0; k < a; k++) prefix = pb.createAnd(prefix, cls(k, f.prefix[k]));
        for (unsigned n = f.minDigits; n <= f.maxDigits; n++) {
            //  An escape of n digits starting here: the digits, then the
            //  terminator, or (without one) a character other than a digit,
            //  unless the escape has the most digits (taken as they come).
            PabloAST * start = prefix;
            for (unsigned k = 0; k < n; k++) start = pb.createAnd(start, cls(a + k, digit));
            if (f.terminator) {
                start = pb.createAnd(start, cls(a + n, f.terminator));
            } else if (n < f.maxDigits) {
                start = pb.createAnd(start, pb.createNot(cls(a + n, digit)));
            }
            //  A hex value beyond 10FFFF: of 6 digits, 2 or more, or 1 then not 0;
            //  of 8, also not two leading zeros.
            PabloAST * over = pb.createZeroes();
            if (!f.decimal && n >= 6) {
                const unsigned d = a + n - 6;
                over = pb.createOr(cls(d, hexAtLeast2), pb.createAnd(cls(d, one), cls(d + 1, hexNonzero)));
                for (unsigned k = a; k < d; k++) over = pb.createOr(over, cls(k, hexNonzero));
                over = pb.createAnd(start, over);
            }
            for (unsigned k = 0; k < a; k++) remove = pb.createOr(remove, pb.createAdvance(start, k));
            for (unsigned k = 0; k < n; k++) {
                PabloAST * const at = pb.createAdvance(start, a + k);
                if (f.decimal) decSpans = pb.createOr(decSpans, at); else hexSpans = pb.createOr(hexSpans, at);
                if (k + 1 < n) remove = pb.createOr(remove, at);
            }
            overEnds = pb.createOr(overEnds, pb.createAdvance(over, a + n - 1));
            if (f.terminator) remove = pb.createOr(remove, pb.createAdvance(start, a + n));
            ends = pb.createOr(ends, pb.createAdvance(pb.createAnd(start, pb.createNot(over)), a + n - 1));
        }
    }
    return HexEscapeStreams{hexSpans, decSpans, remove, ends, overEnds};
}

}

//  The escapes of the given forms (see HexEscapeForm), on a basis of
//  codepoints (21 streams) or of UTF-8 code units (8 streams), as
//  hexEscapeStreams finds them: the spans of their hex and decimal digits, the
//  positions to remove (the prefixes, the digits other than the last, the
//  terminators), the last digits of all the escapes (ends), and of the hex
//  escapes of a value beyond 10FFFF (overEnds; bad input, as the decimal values
//  beyond 10FFFF that DecimalDecode or HexEscapeValues find).  An escape is
//  recognized at its first position, from the classes of the characters ahead
//  (with a mask, an escape counts only if all its positions are in it).
class HexEscapes final : public pablo::PabloKernel {
public:
    HexEscapes(LLVMTypeSystemInterface & ts, unsigned forms, StreamSet * basis, StreamSet * mask,
               StreamSet * hexSpans, StreamSet * decSpans, StreamSet * remove, StreamSet * ends, StreamSet * overEnds)
        : PabloKernel(ts, "HexEscapes" + std::to_string(basis->getNumElements()) + "_" + std::to_string(forms) + (mask ? "m" : ""),
                      [&] {
                          Bindings b{Binding{"basis", basis, FixedRate(), LookAhead(HexEscapeLookahead)}};
                          if (mask) b.emplace_back("mask", mask, FixedRate(), LookAhead(HexEscapeLookahead));
                          return b;
                      }(),
                      {Binding{"hexSpans", hexSpans}, Binding{"decSpans", decSpans}, Binding{"remove", remove},
                       Binding{"ends", ends}, Binding{"overEnds", overEnds}}),
          mForms(forms), mHasMask(mask != nullptr) {}
protected:
    void generatePabloMethod() override;
private:
    const unsigned mForms;
    const bool mHasMask;
};

void HexEscapes::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    const std::vector<PabloAST *> basis = getInputStreamSet("basis");
    PabloAST * const mask = mHasMask ? getInputStreamSet("mask")[0] : nullptr;
    //  The classes of the characters k positions ahead (within the mask).
    std::vector<std::unique_ptr<cc::Parabix_CC_Compiler_Builder>> ahead(HexEscapeLookahead + 1);
    std::map<std::pair<unsigned, std::string>, PabloAST *> memo;
    auto cls = [&](unsigned k, re::CC * cc) -> PabloAST * {
        auto & m = memo[{k, cc->canonicalName()}];
        if (m) return m;
        if (!ahead[k]) {
            std::vector<PabloAST *> bits(basis.size());
            for (unsigned b = 0; b < basis.size(); b++) bits[b] = k ? pb.createLookahead(basis[b], k) : basis[b];
            ahead[k] = std::make_unique<cc::Parabix_CC_Compiler_Builder>(bits);
        }
        PabloAST * c = ahead[k]->compileCC(cc, pb);
        if (mask) c = pb.createAnd(c, k ? pb.createLookahead(mask, k) : mask);
        return m = c;
    };
    const HexEscapeStreams s = hexEscapeStreams(pb, mForms, cls);
    auto out = [&](const char * name, PabloAST * v) {
        pb.createAssign(pb.createExtract(getOutputStreamVar(name), pb.getInteger(0)), v);
    };
    out("hexSpans", s.hexSpans);
    out("decSpans", s.decSpans);
    out("remove", s.remove);
    out("ends", pb.createOr(s.ends, s.overEnds));
    out("overEnds", s.overEnds);
}

namespace {

char modeLetter(codegen::UTF8ErrorMode mode) {
    switch (mode) {
        case codegen::UTF8ErrorMode::UseReplacementChar: return 'r';
        case codegen::UTF8ErrorMode::DropBadInput: return 'd';
        default: return 'a';
    }
}

}

//  Unicode mode: the positions kept and the ends of the escapes.  A bad escape
//  (a hex value beyond 10FFFF, overEnds, or a decimal one, overflow, null
//  without decimal escapes) is bad input, as --utf8-errors says: deleted
//  (DropBadInput), or its last position kept and marked in badEnds, for U+FFFD
//  (UseReplacementChar) or the end of the text (Abort) (see CombineSurrogates).
//  decodedEnds: the last digits of the other escapes.
class HexEscapesKept final : public pablo::PabloKernel {
public:
    HexEscapesKept(LLVMTypeSystemInterface & ts, StreamSet * remove, StreamSet * ends, StreamSet * overEnds,
                   StreamSet * overflow, StreamSet * keep, StreamSet * decodedEnds, StreamSet * badEnds,
                   codegen::UTF8ErrorMode mode)
        : PabloKernel(ts, std::string("HexEscapesKept") + (overflow ? "" : "NoOverflow") + "_" + modeLetter(mode),
                      [&] {
                          Bindings b{Binding{"remove", remove}, Binding{"ends", ends}, Binding{"overEnds", overEnds}};
                          if (overflow) b.emplace_back("overflow", overflow);
                          return b;
                      }(),
                      {Binding{"keep", keep}, Binding{"decodedEnds", decodedEnds}, Binding{"badEnds", badEnds}}),
          mHasOverflow(overflow != nullptr), mDrop(mode == codegen::UTF8ErrorMode::DropBadInput) {}
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        PabloAST * const remove = getInputStreamSet("remove")[0];
        PabloAST * const ends = getInputStreamSet("ends")[0];
        PabloAST * bad = getInputStreamSet("overEnds")[0];
        if (mHasOverflow) bad = pb.createOr(bad, pb.createAnd(ends, getInputStreamSet("overflow")[0]));
        PabloAST * const removed = mDrop ? pb.createOr(remove, bad) : remove;
        pb.createAssign(pb.createExtract(getOutputStreamVar("keep"), pb.getInteger(0)), pb.createInFile(pb.createNot(removed)));
        pb.createAssign(pb.createExtract(getOutputStreamVar("decodedEnds"), pb.getInteger(0)), pb.createAnd(ends, pb.createNot(bad)));
        pb.createAssign(pb.createExtract(getOutputStreamVar("badEnds"), pb.getInteger(0)), mDrop ? pb.createZeroes() : bad);
    }
private:
    const bool mHasOverflow;
    const bool mDrop;
};

//  Unicode mode, the escapes decoded and filtered: the surrogates decoded (at
//  ends), a high one followed by a low one making the codepoint of the pair (the
//  low one then not kept), and the bad input, the other (lone) surrogates and
//  the bad escapes (at bad), as --utf8-errors says: U+FFFD
//  (UseReplacementChar), deleted (DropBadInput: bad has none, HexEscapesKept
//  deletes the escapes), or in errors, where the text ends (Abort).
class CombineSurrogates final : public pablo::PabloKernel {
public:
    CombineSurrogates(LLVMTypeSystemInterface & ts, StreamSet * U21, StreamSet * ends, StreamSet * bad,
                      StreamSet * combined, StreamSet * keep, StreamSet * errors, codegen::UTF8ErrorMode mode)
        : PabloKernel(ts, std::string("CombineSurrogates_") + modeLetter(mode),
                      {Binding{"U21", U21, FixedRate(), LookAhead(1)}, Binding{"ends", ends, FixedRate(), LookAhead(1)},
                       Binding{"bad", bad}},
                      [&] {
                          Bindings b{Binding{"combined", combined}, Binding{"keep", keep}};
                          if (errors) b.emplace_back("errors", errors);
                          return b;
                      }()),
          mMode(mode) {
        assert((errors != nullptr) == (mode == codegen::UTF8ErrorMode::Abort));
    }
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        BixNumCompiler bnc(pb);
        const std::vector<PabloAST *> basis = getInputStreamSet("U21");
        PabloAST * const ends = getInputStreamSet("ends")[0];
        PabloAST * const bad = getInputStreamSet("bad")[0];
        std::vector<PabloAST *> next(basis.size());
        for (unsigned b = 0; b < basis.size(); b++) next[b] = pb.createLookahead(basis[b], 1);
        cc::Parabix_CC_Compiler_Builder here(basis);
        cc::Parabix_CC_Compiler_Builder ahead(next);
        PabloAST * const surrogate = pb.createAnd(ends, here.compileCC(re::makeCC(0xD800, 0xDFFF), pb));
        PabloAST * const high = pb.createAnd(ends, here.compileCC(re::makeCC(0xD800, 0xDBFF), pb));
        PabloAST * const lowNext = pb.createAnd(pb.createLookahead(ends, 1), ahead.compileCC(re::makeCC(0xDC00, 0xDFFF), pb));
        PabloAST * const pair = pb.createAnd(high, lowNext);
        PabloAST * const second = pb.createAdvance(pair, 1);
        PabloAST * const lone = pb.createAnd(surrogate, pb.createNot(pb.createOr(pair, second)));
        PabloAST * const badInput = pb.createOr(lone, bad);
        //  0x10000 + (high - D800) * 0x400 + (low - DC00).
        BixNum pairValue(21);
        for (unsigned b = 0; b < 10; b++) {
            pairValue[b] = next[b];
            pairValue[b + 10] = basis[b];
        }
        pairValue[20] = pb.createZeroes();
        pairValue = bnc.AddModular(pairValue, 0x10000);
        BixNum out = bnc.Select(pair, pairValue, basis);
        PabloAST * removed = second;
        if (mMode == codegen::UTF8ErrorMode::UseReplacementChar) {
            out = bnc.Select(badInput, bnc.ZeroExtend(bnc.Create(0xFFFD), 21), out);
        } else if (mMode == codegen::UTF8ErrorMode::DropBadInput) {
            removed = pb.createOr(removed, lone);
        } else {
            pb.createAssign(pb.createExtract(getOutputStreamVar("errors"), pb.getInteger(0)), badInput);
        }
        for (unsigned i = 0; i < 21; i++) {
            pb.createAssign(pb.createExtract(getOutputStreamVar("combined"), pb.getInteger(i)), out[i]);
        }
        pb.createAssign(pb.createExtract(getOutputStreamVar("keep"), pb.getInteger(0)), pb.createInFile(pb.createNot(removed)));
    }
private:
    const codegen::UTF8ErrorMode mMode;
};

//  The positions kept, but not the first error (Abort: the text then ends; first
//  is truncated at it, so the pipeline stops there).
class KeepBeforeError final : public pablo::PabloKernel {
public:
    KeepBeforeError(LLVMTypeSystemInterface & ts, StreamSet * keep, StreamSet * first, StreamSet * kept)
        : PabloKernel(ts, "KeepBeforeError", {Binding{"keep", keep}, Binding{"first", first}}, {Binding{"kept", kept}}) {}
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        PabloAST * const k = pb.createAnd(getInputStreamSet("keep")[0], pb.createNot(getInputStreamSet("first")[0]));
        pb.createAssign(pb.createExtract(getOutputStreamVar("kept"), pb.getInteger(0)), pb.createInFile(k));
    }
};

void kernel::HexAnyPipeline(PipelineBuilder & P, unsigned forms, StreamSet * U21, StreamSet * mask, StreamSet * U21_out,
                            std::vector<StreamSet *> & keeps, codegen::UTF8ErrorMode mode) {
    StreamSet * const hexSpans = P.CreateStreamSet(1);
    StreamSet * const decSpans = P.CreateStreamSet(1);
    StreamSet * const remove = P.CreateStreamSet(1);
    StreamSet * const ends = P.CreateStreamSet(1);
    StreamSet * const overEnds = P.CreateStreamSet(1);
    P.CreateKernelCall<HexEscapes>(forms, U21, mask, hexSpans, decSpans, remove, ends, overEnds);
    StreamSet * decoded = U21;
    if (forms & ~HexEscapeXML10) {
        StreamSet * const hexDecoded = P.CreateStreamSet(21, 1);
        P.CreateKernelCall<HexDecode>(decoded, hexSpans, hexDecoded);
        decoded = hexDecoded;
    }
    //  (Only decimal escapes have an overflow stream: without them, none.)
    StreamSet * overflow = nullptr;
    if (forms & HexEscapeXML10) {
        StreamSet * const decDecoded = P.CreateStreamSet(21, 1);
        overflow = P.CreateStreamSet(1);
        P.CreateKernelCall<DecimalDecode>(decoded, decSpans, decDecoded, overflow);
        decoded = decDecoded;
    }
    StreamSet * const keep = P.CreateStreamSet(1);
    StreamSet * const decodedEnds = P.CreateStreamSet(1);
    StreamSet * const badEnds = P.CreateStreamSet(1);
    P.CreateKernelCall<HexEscapesKept>(remove, ends, overEnds, overflow, keep, decodedEnds, badEnds, mode);
    StreamSet * const kept = P.CreateStreamSet(21, 1);
    StreamSet * const keptEnds = P.CreateStreamSet(1);
    StreamSet * const keptBad = P.CreateStreamSet(1);
    FilterByMask(P, keep, {decoded, decodedEnds, badEnds}, {kept, keptEnds, keptBad});
    keeps.push_back(keep);
    StreamSet * const combined = P.CreateStreamSet(21, 1);
    StreamSet * const keep2 = P.CreateStreamSet(1);
    if (mode != codegen::UTF8ErrorMode::Abort) {
        P.CreateKernelCall<CombineSurrogates>(kept, keptEnds, keptBad, combined, keep2, nullptr, mode);
        FilterByMask(P, keep2, combined, U21_out);
        keeps.push_back(keep2);
        return;
    }
    //  Abort: the text before the first bad input (the pipeline then stops), as
    //  WellFormedUTF8 does for ill-formed UTF-8.
    StreamSet * const errors = P.CreateStreamSet(1);
    P.CreateKernelCall<CombineSurrogates>(kept, keptEnds, keptBad, combined, keep2, errors, mode);
    StreamSet * const first = P.CreateTruncatedStreamSet(errors);
    P.CreateKernelCall<UntilNkernel>(P.CreateConstant(P.getSize(1)), errors, first,
                                     UntilNkernel::Mode::ReportAcceptedLengthAtAndBeforeN);
    StreamSet * const keep3 = P.CreateStreamSet(1);
    P.CreateKernelCall<KeepBeforeError>(keep2, first, keep3);
    FilterByMask(P, keep3, combined, U21_out);
    keeps.push_back(keep3);
}

HexAnyUTF8Decode::HexAnyUTF8Decode(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * u4End, StreamSet * U8End,
                                   StreamSet * mask, StreamSet * decoded, StreamSet * keep, codegen::UTF8ErrorMode mode)
: PabloKernel(ts, std::string("HexAnyUTF8Decode") + (mask ? "m" : "") + (U8End ? "" : "j") +
                  (mode == codegen::UTF8ErrorMode::UseReplacementChar ? "r" : "d"),
              [&] {
                  Bindings b{Binding{"basis", basis}, Binding{"u4End", u4End, FixedRate(), LookAhead(5)}};
                  if (U8End) b.emplace_back("U8End", U8End, FixedRate(), LookAhead(9));
                  if (mask) b.emplace_back("mask", mask, FixedRate(), LookAhead(mask && U8End ? 9 : 5));
                  return b;
              }(),
              {Binding{"decoded", decoded}, Binding{"keep", keep}}),
  mHasMask(mask != nullptr), mHasU8(U8End != nullptr), mReplace(mode == codegen::UTF8ErrorMode::UseReplacementChar) {
    assert(basis->getNumElements() == 8 && decoded->getNumElements() == 8);
    assert(mode != codegen::UTF8ErrorMode::Abort);
}

void HexAnyUTF8Decode::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    const std::vector<PabloAST *> basis = getInputStreamSet("basis");
    PabloAST * const u4End = getInputStreamSet("u4End")[0];
    PabloAST * const mask = mHasMask ? getInputStreamSet("mask")[0] : nullptr;

    std::vector<Var *> outVars(8);
    for (unsigned i = 0; i < 8; i++) {
        outVars[i] = pb.createVar("outVar" + std::to_string(i), basis[i]);
    }
    Var * const deletedVar = pb.createVar("deleted", pb.createZeroes());

    //  The starts of the escapes (from their ends, by look-ahead): the first
    //  position of an escape \uXXXX or \UXXXXXXXX, which has all its positions
    //  in the mask, if any.  From these starts, the rest works forward.
    //  Without U8End (Hex-Any/Java), nothing of the \U escapes is generated:
    //  the streams below that only they set (start8, s8, O, big) are null, and
    //  the operations on them (orZ, andZ, withoutZ, put) take null as zero.  A
    //  \u escape is at most FFFF: it has no value beyond 10FFFF, and its
    //  bad input is only the isolated surrogates (HexAnyUTF8Surrogates).
    PabloAST * const start4 = pb.createLookahead(u4End, 5);
    PabloAST * const start8 = mHasU8 ? pb.createLookahead(getInputStreamSet("U8End")[0], 9) : nullptr;

    auto nested = pb.createScope();
    auto adv = [&](PabloAST * x, unsigned k) -> PabloAST * {return k == 0 ? x : nested.createAdvance(x, k);};
    auto both = [&](PabloAST * a, PabloAST * b) {return nested.createAnd(a, b);};
    auto either = [&](PabloAST * a, PabloAST * b) {return nested.createOr(a, b);};
    auto without = [&](PabloAST * a, PabloAST * b) {return nested.createAnd(a, nested.createNot(b));};
    //  (null: a stream of the \U escapes, without them)
    auto orZ = [&](PabloAST * a, PabloAST * b) -> PabloAST * {return !a ? b : !b ? a : either(a, b);};
    auto andZ = [&](PabloAST * a, PabloAST * b) -> PabloAST * {return a && b ? both(a, b) : nullptr;};
    auto withoutZ = [&](PabloAST * a, PabloAST * b) -> PabloAST * {return b ? without(a, b) : a;};

    PabloAST * s4 = start4;
    PabloAST * s8 = start8;
    if (mask) {
        PabloAST * window = mask;
        PabloAST * w4 = nullptr;
        for (unsigned k = 1; k < (mHasU8 ? 10u : 6u); k++) {
            window = nested.createAnd(window, nested.createLookahead(mask, k));
            if (k == 5) w4 = window;
        }
        s4 = both(start4, w4);
        if (mHasU8) s8 = both(start8, window);
    }

    //  The value of each hex digit (within an escape, where the digits are
    //  known to be hex digits: a letter has bit 6 set), and tests of it.
    BixNumCompiler bnc(nested);
    BixNum low4 = bnc.Truncate(basis, 4);
    BixNum v = bnc.Select(basis[6], bnc.AddModular(low4, 9), low4);
    PabloAST * const nonzero = either(either(v[0], v[1]), either(v[2], v[3]));
    //  The value (bit j) of the digit k positions before.
    auto w = [&](unsigned k, unsigned j) {return adv(v[j], k);};
    auto nz = [&](unsigned k) {return adv(nonzero, k);};

    //  The first 6 positions of a \U escape and the first 2 of a \u escape are
    //  deleted.  The first 4 digits of a \U escape are in them: they are
    //  tested at the 4th (the position 5 of the escape), without look-ahead.
    PabloAST * deleted = either(s4, adv(s4, 1));
    //  The last 4 positions of the escapes (i = 1..4), with the \U ones (U)
    //  apart, and those of a \U escape beyond 10FFFF (O).
    PabloAST * F[5];
    PabloAST * O[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
    PabloAST * big[5] = {nullptr, nullptr, nullptr, nullptr, nullptr};
    if (mHasU8) {
        for (unsigned k = 0; k < 6; k++) deleted = either(deleted, adv(s8, k));
        //  (A value beyond 10FFFF: the first four digits above 0010.)
        PabloAST * const atLeast2 = either(either(v[1], v[2]), v[3]);
        PabloAST * const over5 = both(adv(s8, 5), either(either(nz(3), nz(2)), either(adv(atLeast2, 1), both(nz(1), nonzero))));
        PabloAST * U[5];
        for (unsigned i = 1; i <= 4; i++) {
            O[i] = adv(over5, i);
            U[i] = without(adv(s8, 5 + i), O[i]);
            F[i] = either(adv(s4, 1 + i), U[i]);
        }
        //  The value of an escape is at least 0x10000 if one of the two digits (of
        //  the \U escapes) before its 4 digits is not zero (the first two of these
        //  digits are in the first 6 positions of the escape).
        for (unsigned i = 1; i <= 4; i++) big[i] = both(either(nz(i), nz(i + 1)), U[i]);
    } else {
        for (unsigned i = 1; i <= 4; i++) F[i] = adv(s4, 1 + i);
    }
    //  The classes of the positions: the 4th last position is the prefix F or
    //  deleted; the 3rd last the prefix E, a suffix or deleted; the 2nd last the
    //  prefix C or D, a suffix or deleted; the last an ASCII character or a suffix.
    //  (Without \U escapes, values are at most FFFF: no prefix F, no suffix 2.)
    PabloAST * const prefixF = andZ(F[1], big[1]);
    deleted = either(deleted, withoutZ(F[1], big[1]));
    PabloAST * const ge800_2 = orZ(either(nz(1), v[3]), big[2]);
    PabloAST * const suffix2 = andZ(F[2], big[2]);
    PabloAST * const prefixE = withoutZ(both(F[2], ge800_2), big[2]);
    deleted = either(deleted, without(F[2], ge800_2));
    PabloAST * const ge800_3 = orZ(either(w(1, 3), nz(2)), big[3]);
    PabloAST * const ge80_3 = either(either(ge800_3, nz(1)), v[3]);
    PabloAST * const suffix3 = both(F[3], ge800_3);
    PabloAST * const prefixCD = without(both(F[3], ge80_3), ge800_3);
    deleted = either(deleted, without(F[3], ge80_3));
    PabloAST * const ge80_4 = orZ(either(w(1, 3), either(nz(2), nz(3))), big[4]);
    PabloAST * const suffix4 = both(F[4], ge80_4);
    PabloAST * const ascii = without(F[4], ge80_4);

    //  The bytes: bit b of the output at each class of position.
    std::vector<PabloAST *> contribution(8, nested.createZeroes());
    auto put = [&](unsigned b, PabloAST * where, PabloAST * what = nullptr) {
        if (where == nullptr) return;
        contribution[b] = either(contribution[b], what ? both(where, what) : where);
    };
    PabloAST * modified = orZ(orZ(prefixF, suffix2), either(prefixE, either(suffix3, prefixCD)));
    modified = either(modified, either(ascii, suffix4));
    //  last: 0xxxxxxx (ASCII: the low 7 bits) or 10xxxxxx
    for (unsigned j = 0; j < 4; j++) put(j, F[4], v[j]);
    put(4, F[4], w(1, 0));
    put(5, F[4], w(1, 1));
    put(6, ascii, w(1, 2));
    put(7, suffix4);
    //  3rd last: 110xxxxx (cp bits 10..6) or 10xxxxxx (bits 11..6)
    PabloAST * const third = either(prefixCD, suffix3);
    put(0, third, v[2]);
    put(1, third, v[3]);
    put(2, third, w(1, 0));
    put(3, third, w(1, 1));
    put(4, third, w(1, 2));
    put(5, suffix3, w(1, 3));
    put(6, prefixCD);
    put(7, third);
    //  2nd last: 1110xxxx (bits 15..12) or 10xxxxxx (bits 17..12)
    PabloAST * const second = orZ(prefixE, suffix2);
    for (unsigned j = 0; j < 4; j++) put(j, second, w(1, j));
    put(4, suffix2, w(2, 0));
    put(5, prefixE);
    put(5, suffix2, w(2, 1));
    put(6, prefixE);
    put(7, second);
    //  4th last: 11110xxx (bits 20..18)
    put(0, prefixF, w(1, 2));
    put(1, prefixF, w(1, 3));
    put(2, prefixF, w(2, 0));
    for (unsigned b = 4; b < 8; b++) put(b, prefixF);
    //  An escape beyond 10FFFF: bad input (as ill-formed UTF-8 is: xlit follows
    //  --utf8-errors here, where ICU deletes it; doc/ICU-uconv-CLDR-issues.md,
    //  "Planned differences from ICU").  Its 4th last position is deleted, and
    //  its last 3 are U+FFFD (EF BF BD) or deleted.  (Only \U escapes.)
    if (mHasU8) {
        deleted = either(deleted, O[1]);
        if (mReplace) {
            //  EF: 11101111, BF: 10111111, BD: 10111101
            for (unsigned b = 0; b < 8; b++) {
                PabloAST * where = nullptr;
                const unsigned EF = 0xEF, BF = 0xBF, BD = 0xBD;
                if ((EF >> b) & 1) where = O[2];
                if ((BF >> b) & 1) where = where ? either(where, O[3]) : O[3];
                if ((BD >> b) & 1) where = where ? either(where, O[4]) : O[4];
                if (where) put(b, where);
            }
            modified = either(modified, either(O[2], either(O[3], O[4])));
        } else {
            deleted = either(deleted, either(O[2], either(O[3], O[4])));
        }
    }

    for (unsigned b = 0; b < 8; b++) {
        nested.createAssign(outVars[b], either(without(basis[b], modified), contribution[b]));
    }
    nested.createAssign(deletedVar, deleted);

    pb.createIf(mHasU8 ? pb.createOr(start4, start8) : start4, nested);
    for (unsigned b = 0; b < 8; b++) {
        pb.createAssign(pb.createExtract(getOutputStreamVar("decoded"), pb.getInteger(b)), outVars[b]);
    }
    pb.createAssign(pb.createExtract(getOutputStreamVar("keep"), pb.getInteger(0)),
                    pb.createInFile(pb.createNot(deletedVar)));
}

HexAnyUTF8Surrogates::HexAnyUTF8Surrogates(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * decoded, StreamSet * keep,
                                           codegen::UTF8ErrorMode mode, StreamSet * bad, StreamSet * errors)
: PabloKernel(ts, std::string("HexAnyUTF8Surrogates") + (mode == codegen::UTF8ErrorMode::UseReplacementChar ? "r" :
                                                         mode == codegen::UTF8ErrorMode::DropBadInput ? "d" : "a"),
              [&] {
                  Bindings b{Binding{"basis", basis, FixedRate(), LookAhead(4)}};
                  if (bad) b.emplace_back("bad", bad);
                  return b;
              }(),
              [&] {
                  Bindings b{Binding{"decoded", decoded}, Binding{"keep", keep}};
                  if (errors) b.emplace_back("errors", errors);
                  return b;
              }()),
  mReplace(mode == codegen::UTF8ErrorMode::UseReplacementChar), mAbort(mode == codegen::UTF8ErrorMode::Abort) {
    assert(basis->getNumElements() == 8 && decoded->getNumElements() == 8);
    assert(mAbort == (bad != nullptr && errors != nullptr));
}

void HexAnyUTF8Surrogates::generatePabloMethod() {
    pablo::PabloBuilder pb(getEntryScope());
    const std::vector<PabloAST *> basis = getInputStreamSet("basis");
    std::vector<Var *> outVars(8);
    for (unsigned i = 0; i < 8; i++) {
        outVars[i] = pb.createVar("outVar" + std::to_string(i), basis[i]);
    }
    Var * const deletedVar = pb.createVar("deleted", pb.createZeroes());
    Var * const loneVar = pb.createVar("lone", pb.createZeroes());
    //  ED: 11101101
    auto isED = [&](PabloBuilder & b, unsigned k) -> PabloAST * {
        PabloAST * r = nullptr;
        for (unsigned i = 0; i < 8; i++) {
            PabloAST * bit = k ? b.createLookahead(basis[i], k) : basis[i];
            if (!((0xED >> i) & 1)) bit = b.createNot(bit);
            r = r ? b.createAnd(r, bit) : bit;
        }
        return r;
    };
    PabloAST * const ed = isED(pb, 0);

    auto nested = pb.createScope();
    auto adv = [&](PabloAST * x, unsigned k) -> PabloAST * {return k == 0 ? x : nested.createAdvance(x, k);};
    auto both = [&](PabloAST * a, PabloAST * b) {return nested.createAnd(a, b);};
    auto either = [&](PabloAST * a, PabloAST * b) {return nested.createOr(a, b);};
    auto without = [&](PabloAST * a, PabloAST * b) {return nested.createAnd(a, nested.createNot(b));};
    //  The second byte, k positions ahead: A0..AF (high surrogate) or B0..BF (low): 101x xxxx, with bit 4 telling which.
    auto second = [&](unsigned k, bool low) -> PabloAST * {
        PabloAST * const b4 = nested.createLookahead(basis[4], k);
        PabloAST * const b5 = nested.createLookahead(basis[5], k);
        PabloAST * const b6 = nested.createLookahead(basis[6], k);
        PabloAST * const b7 = nested.createLookahead(basis[7], k);
        return both(both(b7, nested.createNot(b6)), both(b5, low ? b4 : nested.createNot(b4)));
    };
    PabloAST * const high = both(ed, second(1, false));
    PabloAST * const low = both(ed, second(1, true));
    //  A high surrogate followed 3 positions later by a low one.
    PabloAST * const lowAt3 = both(isED(nested, 3), second(4, true));
    PabloAST * const pairHigh = both(high, lowAt3);
    PabloAST * const pairLow = adv(pairHigh, 3);
    PabloAST * const lone = either(without(high, pairHigh), without(low, pairLow));
    //  (The 6 positions of a pair: 0 and 1 deleted; 2, 3 and 4 become the bytes of the codepoint: 5 is the same.)
    PabloAST * deleted = either(pairHigh, adv(pairHigh, 1));
    PabloAST * const P2 = adv(pairHigh, 2);
    PabloAST * const P3 = adv(pairHigh, 3);
    PabloAST * const P4 = adv(pairHigh, 4);
    //  The plane: (the top 4 bits of the high surrogate's 10) + 1: the 2nd byte of it (10 10 h9 h8 h7 h6), 1 position before the 3rd.
    BixNumCompiler bnc(nested);
    BixNum top(4);
    for (unsigned j = 0; j < 4; j++) top[j] = adv(basis[j], 1);
    BixNum plane = bnc.AddModular(bnc.ZeroExtend(top, 5), 1);
    std::vector<PabloAST *> contribution(8, nested.createZeroes());
    auto put = [&](unsigned b, PabloAST * where, PabloAST * what = nullptr) {
        contribution[b] = either(contribution[b], what ? both(where, what) : where);
    };
    //  3rd: 11110 u4 u3 u2
    put(0, P2, plane[2]);
    put(1, P2, plane[3]);
    put(2, P2, plane[4]);
    for (unsigned b = 4; b < 8; b++) put(b, P2);
    //  4th: 10 u1 u0 h5 h4 h3 h2 (h5..h2 the bits 5..2 of the position before)
    for (unsigned j = 0; j < 4; j++) put(j, P3, adv(basis[2 + j], 1));
    put(4, P3, adv(plane[0], 1));
    put(5, P3, adv(plane[1], 1));
    put(7, P3);
    //  5th: 10 h1 h0 l9 l8 l7 l6 (h1, h0 from 2 positions before; l9..l6 as they are)
    for (unsigned j = 0; j < 4; j++) put(j, P4, basis[j]);
    put(4, P4, adv(basis[0], 2));
    put(5, P4, adv(basis[1], 2));
    put(7, P4);
    PabloAST * modified = either(P2, either(P3, P4));
    //  An isolated surrogate: bad input, as in ill-formed UTF-8, so --utf8-errors
    //  decides (EF BF BD, or deleted), where ICU leaves it in its UTF-16 text for
    //  the converter to UTF-8 to fail on or replace: the output is well-formed
    //  whatever the escapes (doc/ICU-uconv-CLDR-issues.md, "Planned differences
    //  from ICU").  The same for Hex-Any/Java and /C.
    PabloAST * const L1 = adv(lone, 1);
    PabloAST * const L2 = adv(lone, 2);
    if (mReplace) {
        for (unsigned b = 0; b < 8; b++) {
            PabloAST * where = nullptr;
            if ((0xEF >> b) & 1) where = lone;
            if ((0xBF >> b) & 1) where = where ? either(where, L1) : L1;
            if ((0xBD >> b) & 1) where = where ? either(where, L2) : L2;
            if (where) put(b, where);
        }
        modified = either(modified, either(lone, either(L1, L2)));
    } else if (mAbort) {
        //  (Abort: an error at its first byte, where the text ends.)
        nested.createAssign(loneVar, lone);
    } else {
        deleted = either(deleted, either(lone, either(L1, L2)));
    }
    for (unsigned b = 0; b < 8; b++) {
        nested.createAssign(outVars[b], either(without(basis[b], modified), contribution[b]));
    }
    nested.createAssign(deletedVar, deleted);

    pb.createIf(ed, nested);
    for (unsigned b = 0; b < 8; b++) {
        pb.createAssign(pb.createExtract(getOutputStreamVar("decoded"), pb.getInteger(b)), outVars[b]);
    }
    pb.createAssign(pb.createExtract(getOutputStreamVar("keep"), pb.getInteger(0)),
                    pb.createInFile(pb.createNot(deletedVar)));
    if (mAbort) {
        //  The errors: the lone surrogates and the bad escapes (bad, their kept last positions).
        pb.createAssign(pb.createExtract(getOutputStreamVar("errors"), pb.getInteger(0)),
                        pb.createOr(loneVar, getInputStreamSet("bad")[0]));
    }
}

//  -----------------------------------------------------------------------
//  Hex-Any in UTF-8 mode, every form of escape:
//  the escapes recognized on the UTF-8 code units as in Unicode mode
//  (hexEscapeStreams), their values computed at their last digits, and the
//  UTF-8 bytes of each value written over the last positions of its escape,
//  the others deleted.

namespace {

//  The values of the escapes (21 bits) at their last digits, from the spans of
//  their hex digits (hex) and of their decimal digits (dec), and decOverflow,
//  marking a decimal value beyond 10FFFF (at its last digit).  Elsewhere the
//  values are of no use.
class HexEscapeValues final : public pablo::PabloKernel {
public:
    HexEscapeValues(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * hexSpans, StreamSet * decSpans,
                    StreamSet * values, StreamSet * decOverflow, bool hex, bool dec)
    : PabloKernel(ts, std::string("HexEscapeValues") + (hex ? "h" : "") + (dec ? "d" : ""),
                  {Binding{"basis", basis}, Binding{"hexSpans", hexSpans}, Binding{"decSpans", decSpans}},
                  {Binding{"values", values}, Binding{"decOverflow", decOverflow}}),
      mHex(hex), mDec(dec) {
        assert(basis->getNumElements() == 8 && values->getNumElements() == 21 && (hex || dec));
    }
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> basis = getInputStreamSet("basis");
        PabloAST * const hexSpans = getInputStreamSet("hexSpans")[0];
        PabloAST * const decSpans = getInputStreamSet("decSpans")[0];
        std::vector<Var *> valueVars(21);
        for (unsigned i = 0; i < 21; i++) valueVars[i] = pb.createVar("value" + std::to_string(i), pb.createZeroes());
        Var * const overflowVar = pb.createVar("overflow", pb.createZeroes());
        auto nested = pb.createScope();
        BixNumCompiler bnc(nested);
        BixNum value;
        if (mHex) value = hexSpanValue(nested, basis, hexSpans);
        if (mDec) {
            const BixNum d = decimalSpanValue(nested, basis, decSpans);
            nested.createAssign(overflowVar, nested.createAnd(decSpans, bnc.UGT(d, 0x10FFFF)));
            const BixNum d21 = bnc.Truncate(d, 21);
            value = mHex ? bnc.Select(hexSpans, value, d21) : d21;
        }
        for (unsigned i = 0; i < 21; i++) nested.createAssign(valueVars[i], value[i]);
        pb.createIf(mHex && mDec ? pb.createOr(hexSpans, decSpans) : (mHex ? hexSpans : decSpans), nested);
        for (unsigned i = 0; i < 21; i++) {
            pb.createAssign(pb.createExtract(getOutputStreamVar("values"), pb.getInteger(i)), valueVars[i]);
        }
        pb.createAssign(pb.createExtract(getOutputStreamVar("decOverflow"), pb.getInteger(0)), overflowVar);
    }
private:
    const bool mHex;
    const bool mDec;
};

//  The UTF-8 bytes of the values of the escapes, written over the last 1 to 4
//  positions of each escape, up to its last digit (an escape always has as
//  many: a value of 2 UTF-8 bytes needs 2 hex digits or 3 decimal ones, of 3
//  bytes 3 or 4, of 4 bytes 5, and every prefix has 2 or 3 characters; U+FFFD,
//  for a bad escape, has 3, and such an escape at least 6 digits), and keep,
//  for FilterByMask: the positions
//  written and those of no escape.  A surrogate is written as its 3 bytes
//  (ED A0..BF xx), for HexAnyUTF8Surrogates.  A bad escape (a hex value beyond
//  10FFFF, overEnds, or a decimal one, decOverflow) is U+FFFD (EF BF BD) in its
//  last 3 positions (UseReplacementChar), deleted (DropBadInput), or its last
//  position kept as it is and marked in errors, where the text ends (Abort).  The last
//  digits of two escapes are at least 4 positions apart (the shortest escape,
//  &#9;, has 4), so each position is in the window of at most one.
class HexEscapeUTF8Bytes final : public pablo::PabloKernel {
public:
    HexEscapeUTF8Bytes(LLVMTypeSystemInterface & ts, StreamSet * basis, StreamSet * values, StreamSet * ends,
                       StreamSet * overEnds, StreamSet * decOverflow, StreamSet * remove,
                       StreamSet * decoded, StreamSet * keep, codegen::UTF8ErrorMode mode, StreamSet * errors = nullptr)
    : PabloKernel(ts, std::string("HexEscapeUTF8Bytes") + modeLetter(mode),
                  {Binding{"basis", basis}, Binding{"values", values, FixedRate(), LookAhead(3)},
                   Binding{"ends", ends, FixedRate(), LookAhead(3)}, Binding{"overEnds", overEnds, FixedRate(), LookAhead(3)},
                   Binding{"decOverflow", decOverflow, FixedRate(), LookAhead(3)}, Binding{"remove", remove}},
                  [&] {
                      Bindings b{Binding{"decoded", decoded}, Binding{"keep", keep}};
                      if (errors) b.emplace_back("errors", errors);
                      return b;
                  }()),
      mReplace(mode == codegen::UTF8ErrorMode::UseReplacementChar), mAbort(mode == codegen::UTF8ErrorMode::Abort) {
        assert(basis->getNumElements() == 8 && values->getNumElements() == 21);
        assert(mAbort == (errors != nullptr));
    }
protected:
    void generatePabloMethod() override {
        pablo::PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> basis = getInputStreamSet("basis");
        const std::vector<PabloAST *> values = getInputStreamSet("values");
        PabloAST * const ends = getInputStreamSet("ends")[0];
        PabloAST * const overEnds = getInputStreamSet("overEnds")[0];
        PabloAST * const decOverflow = getInputStreamSet("decOverflow")[0];
        PabloAST * const remove = getInputStreamSet("remove")[0];
        std::vector<Var *> outVars(8);
        for (unsigned b = 0; b < 8; b++) outVars[b] = pb.createVar("outVar" + std::to_string(b), basis[b]);
        Var * const writtenVar = pb.createVar("written", pb.createZeroes());
        Var * const markedVar = pb.createVar("marked", pb.createZeroes());

        auto nested = pb.createScope();
        auto la = [&](PabloAST * s, unsigned k) -> PabloAST * {return k ? nested.createLookahead(s, k) : s;};
        auto both = [&](PabloAST * a, PabloAST * b) {return nested.createAnd(a, b);};
        auto either = [&](PabloAST * a, PabloAST * b) {return nested.createOr(a, b);};
        auto without = [&](PabloAST * a, PabloAST * b) {return nested.createAnd(a, nested.createNot(b));};
        //  For an escape ending k positions ahead: its value (bit j), whether it
        //  is good or bad, and whether its UTF-8 form has 2, 3 or 4 bytes.
        PabloAST * good[4], * bad[4], * ge2[4], * ge3[4], * ge4[4];
        std::vector<std::vector<PabloAST *>> v(4, std::vector<PabloAST *>(21));
        for (unsigned k = 0; k < 4; k++) {
            PabloAST * const end = la(ends, k);
            bad[k] = either(la(overEnds, k), both(la(decOverflow, k), end));
            good[k] = without(end, bad[k]);
            for (unsigned j = 0; j < 21; j++) v[k][j] = la(values[j], k);
            auto any = [&](unsigned from) {
                PabloAST * r = v[k][from];
                for (unsigned j = from + 1; j < 21; j++) r = either(r, v[k][j]);
                return r;
            };
            ge2[k] = any(7);
            ge3[k] = any(11);
            ge4[k] = any(16);
        }
        //  The kinds of positions, by the byte written there.
        PabloAST * const ascii0 = without(good[0], ge2[0]);     // 0xxxxxxx: bits 6..0
        PabloAST * const cont0 = both(good[0], ge2[0]);         // 10xxxxxx: bits 5..0
        PabloAST * const lead2 = without(both(good[1], ge2[1]), ge3[1]);    // 110xxxxx: bits 10..6
        PabloAST * const cont1 = both(good[1], ge3[1]);         // 10xxxxxx: bits 11..6
        PabloAST * const lead3 = without(both(good[2], ge3[2]), ge4[2]);    // 1110xxxx: bits 15..12
        PabloAST * const cont2 = both(good[2], ge4[2]);         // 10xxxxxx: bits 17..12
        PabloAST * const lead4 = both(good[3], ge4[3]);         // 11110xxx: bits 20..18
        std::vector<PabloAST *> contribution(8, nested.createZeroes());
        auto put = [&](unsigned b, PabloAST * where, PabloAST * what = nullptr) {
            contribution[b] = either(contribution[b], what ? both(where, what) : where);
        };
        for (unsigned b = 0; b < 7; b++) put(b, ascii0, v[0][b]);
        for (unsigned b = 0; b < 6; b++) put(b, cont0, v[0][b]);
        put(7, cont0);
        for (unsigned b = 0; b < 5; b++) put(b, lead2, v[1][6 + b]);
        put(6, lead2);
        put(7, lead2);
        for (unsigned b = 0; b < 6; b++) put(b, cont1, v[1][6 + b]);
        put(7, cont1);
        for (unsigned b = 0; b < 4; b++) put(b, lead3, v[2][12 + b]);
        for (unsigned b = 5; b < 8; b++) put(b, lead3);
        for (unsigned b = 0; b < 6; b++) put(b, cont2, v[2][12 + b]);
        put(7, cont2);
        for (unsigned b = 0; b < 3; b++) put(b, lead4, v[3][18 + b]);
        for (unsigned b = 4; b < 8; b++) put(b, lead4);
        PabloAST * written = either(either(either(ascii0, cont0), either(lead2, cont1)), either(either(lead3, cont2), lead4));
        if (mReplace) {
            //  U+FFFD: EF (11101111), BF (10111111), BD (10111101) at the last 3 positions.
            const unsigned FFFD[3] = {0xBD, 0xBF, 0xEF};
            for (unsigned k = 0; k < 3; k++) {
                for (unsigned b = 0; b < 8; b++) if ((FFFD[k] >> b) & 1) put(b, bad[k]);
                written = either(written, bad[k]);
            }
        }
        for (unsigned b = 0; b < 8; b++) {
            nested.createAssign(outVars[b], either(without(basis[b], written), contribution[b]));
        }
        nested.createAssign(writtenVar, written);
        if (mAbort) nested.createAssign(markedVar, bad[0]);

        PabloAST * anyEnd = ends;
        for (unsigned k = 1; k < 4; k++) anyEnd = pb.createOr(anyEnd, pb.createLookahead(ends, k));
        pb.createIf(anyEnd, nested);
        for (unsigned b = 0; b < 8; b++) {
            pb.createAssign(pb.createExtract(getOutputStreamVar("decoded"), pb.getInteger(b)), outVars[b]);
        }
        //  Kept: the positions written, and those of no escape (neither removed
        //  nor a last digit).
        PabloAST * const inEscape = pb.createOr(remove, ends);
        PabloAST * kept = pb.createOr(writtenVar, pb.createNot(inEscape));
        if (mAbort) {
            kept = pb.createOr(kept, markedVar);
            pb.createAssign(pb.createExtract(getOutputStreamVar("errors"), pb.getInteger(0)), markedVar);
        }
        pb.createAssign(pb.createExtract(getOutputStreamVar("keep"), pb.getInteger(0)), pb.createInFile(kept));
    }
private:
    const bool mReplace;
    const bool mAbort;
};

}

void kernel::HexAnyUTF8Pipeline(PipelineBuilder & P, unsigned forms, StreamSet * Basis, StreamSet * mask, StreamSet * Out,
                                std::vector<StreamSet *> & keeps, codegen::UTF8ErrorMode mode) {
    StreamSet * const hexSpans = P.CreateStreamSet(1);
    StreamSet * const decSpans = P.CreateStreamSet(1);
    StreamSet * const remove = P.CreateStreamSet(1);
    StreamSet * const ends = P.CreateStreamSet(1);
    StreamSet * const overEnds = P.CreateStreamSet(1);
    P.CreateKernelCall<HexEscapes>(forms, Basis, mask, hexSpans, decSpans, remove, ends, overEnds);
    StreamSet * const values = P.CreateStreamSet(21, 1);
    StreamSet * const decOverflow = P.CreateStreamSet(1);
    P.CreateKernelCall<HexEscapeValues>(Basis, hexSpans, decSpans, values, decOverflow,
                                        (forms & ~HexEscapeXML10) != 0, (forms & HexEscapeXML10) != 0);
    const bool abort = (mode == codegen::UTF8ErrorMode::Abort);
    StreamSet * const decoded = P.CreateStreamSet(8, 1);
    StreamSet * const keep = P.CreateStreamSet(1);
    StreamSet * const escapeErrors = abort ? P.CreateStreamSet(1) : nullptr;
    P.CreateKernelCall<HexEscapeUTF8Bytes>(Basis, values, ends, overEnds, decOverflow, remove, decoded, keep, mode, escapeErrors);
    StreamSet * const kept = P.CreateStreamSet(8, 1);
    StreamSet * const keptErrors = abort ? P.CreateStreamSet(1) : nullptr;
    if (abort) {
        FilterByMask(P, keep, {decoded, escapeErrors}, {kept, keptErrors});
    } else {
        FilterByMask(P, keep, decoded, kept);
    }
    keeps.push_back(keep);
    StreamSet * const combined = P.CreateStreamSet(8, 1);
    StreamSet * const keep2 = P.CreateStreamSet(1);
    if (!abort) {
        P.CreateKernelCall<HexAnyUTF8Surrogates>(kept, combined, keep2, mode);
        FilterByMask(P, keep2, combined, Out);
        keeps.push_back(keep2);
        return;
    }
    //  Abort: the text before the first bad input (the pipeline then stops), as
    //  WellFormedUTF8 does for ill-formed UTF-8.
    StreamSet * const errors = P.CreateStreamSet(1);
    P.CreateKernelCall<HexAnyUTF8Surrogates>(kept, combined, keep2, mode, keptErrors, errors);
    StreamSet * const first = P.CreateTruncatedStreamSet(errors);
    P.CreateKernelCall<UntilNkernel>(P.CreateConstant(P.getSize(1)), errors, first,
                                     UntilNkernel::Mode::ReportAcceptedLengthAtAndBeforeN);
    StreamSet * const keep3 = P.CreateStreamSet(1);
    P.CreateKernelCall<KeepBeforeError>(keep2, first, keep3);
    FilterByMask(P, keep3, combined, Out);
    keeps.push_back(keep3);
}
