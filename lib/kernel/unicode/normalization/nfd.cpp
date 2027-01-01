/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <cstdio>
#include <vector>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/IR/Module.h>
#include <re/adt/re_name.h>
#include <re/adt/re_re.h>
#include <pablo/pablo.h>
#include <pablo/bixnum/bixnum.h>
#include <kernel/core/kernel_builder.h>
#include <kernel/pipeline/program_builder.h>
#include <kernel/streamutils/filterbymask.h>
#include <kernel/streamutils/run_replace.h>
#include <kernel/streamutils/spreadbymask.h>
#include <kernel/streamutils/run_index.h>
#include <kernel/streamutils/sentinel.h>
#include <kernel/streamutils/sorting.h>
#include <kernel/streamutils/stream_shift.h>
#include <kernel/streamutils/string_insert.h>
#include <kernel/basis/s2p_kernel.h>
#include <kernel/basis/p2s_kernel.h>
#include <kernel/bitwise/bixlogic.h>
#include <kernel/bitwise/bixnum_kernel.h>
#include <kernel/io/source_kernel.h>
#include <kernel/io/stdout_kernel.h>
#include <kernel/unicode/charclasses.h>
#include <kernel/unicode/normalization/normalization.h>
#include <kernel/unicode/char_replacement.h>
#include <kernel/unicode/utf8gen.h>
#include <kernel/unicode/utf8_decoder.h>
#include <kernel/unicode/utf8_support.h>
#include <kernel/unicode/UCD_property_kernel.h>
#include <re/adt/re_name.h>
#include <re/cc/cc_kernel.h>
#include <re/cc/cc_compiler.h>
#include <re/cc/cc_compiler_target.h>
#include <re/unicode/resolve_properties.h>
#include <string>
#include <toolchain/toolchain.h>
#include <pablo/toolchain/pablo_toolchain.h>
#include <kernel/pipeline/driver/cpudriver.h>
#include <ucd/algo/normalization.h>
#include <ucd/core/unicode_set.h>
#include <ucd/data/PropertyAliases.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <ucd/utf/utf_compiler.h>
#include <ucd/utf/utf_encoder.h>
#include <ucd/utf/transchar.h>
#include <re/toolchain/toolchain.h>

using namespace kernel;
using namespace llvm;
using namespace pablo;

const unsigned S_Index_bits = 14;
const unsigned L_Index_bits = 5;
const unsigned V_Index_bits = 5;
const unsigned T_Index_bits = 5;

//  The Hangul syllables (decomposed algorithmically, not by dm).
static UCD::UnicodeSet HangulSyllables() {
    return UCD::UnicodeSet(Hangul::SBase, Hangul::MaxPrecomposed);
}

//  Without the Hangul syllables (see NFD_PipelineBuilder::setHangulSyllables):
//  the sets with the syllables removed.
static void RemoveHangulSyllables(unicode::BitTranslationSets & sets) {
    const UCD::UnicodeSet syllables = HangulSyllables();
    for (UCD::UnicodeSet & set : sets) set = set - syllables;
}


NFD_BixData::NFD_BixData(UCD::DecompositionOptions opt) {
    UCD::NFD_Engine NFD_engine(opt);
    UCD::StringPropertyObject * decompMappingObj = cast<UCD::StringPropertyObject>(getPropertyObject(UCD::dm));
    auto cps = decompMappingObj->GetExplicitCps();
    for (auto cp : cps) {
        std::u32string decomp;
        NFD_engine.NFD_append1(decomp, cp);
        if (decomp != std::u32string(1, cp)) {
            mDecomposable.insert(cp);
        }
        unsigned NFD_expand = decomp.length() - 1;
        if (NFD_expand > 0) {
            mNFD_expansion.emplace(cp, NFD_expand);
        }
        unsigned UTF8_cp_len = mU8_encoder.encoded_length(cp);
        unsigned UTF8_nfd_len = mU8_encoder.encoded_length(decomp);
        if (UTF8_nfd_len < UTF8_cp_len) {
            mUTF8_deletion.emplace(cp, UTF8_cp_len - UTF8_nfd_len);
        } else if (UTF8_nfd_len > UTF8_cp_len) {
            mUTF8_expansion.emplace(cp, UTF8_nfd_len - UTF8_cp_len);
        }
        // (Canonical decompositions have at most 4 characters; the character
        // maps are only for NFD.)
        for (unsigned i = 0; i < std::min<size_t>(decomp.length(), 4); i++) {
            mNFD_CharMap[i].emplace(cp, decomp[i]);
        }
    }
    for (UCD::codepoint_t cp = Hangul::SBase; cp <= Hangul::MaxPrecomposed; cp += Hangul::TCount) {
        mHangul_Precomposed_LV.insert(cp);
    }
    UCD::UnicodeSet Hangul_Precomposed(Hangul::SBase, Hangul::MaxPrecomposed);
    mHangul_Precomposed_LVT = Hangul_Precomposed - mHangul_Precomposed_LV;
    mDecomposable = mDecomposable + Hangul_Precomposed;
}

re::CC * NFD_BixData::Decomposable_CC() {
    return re::makeCC(mDecomposable, &cc::Unicode);
}

std::vector<re::CC *> NFD_BixData::NFD_Insertion_BixNumCCs() {
    unicode::BitTranslationSets BixNumCCs;
    BixNumCCs.push_back(UCD::UnicodeSet());
    BixNumCCs.push_back(UCD::UnicodeSet());
    for (auto p : mNFD_expansion) {
        auto insert_amt = p.second;
        for (unsigned i = 0; i < BixNumCCs.size(); i++) {
            unsigned bit = 1u << i;
            if ((insert_amt & bit) == bit) {
                BixNumCCs[i].insert(p.first);
            }
        }
    }
    BixNumCCs[0] = BixNumCCs[0] + mHangul_Precomposed_LV;
    BixNumCCs[1] = BixNumCCs[1] + mHangul_Precomposed_LVT;
    return {re::makeCC(BixNumCCs[0], &cc::Unicode),
            re::makeCC(BixNumCCs[1], &cc::Unicode)};
}

std::vector<re::CC *> NFD_BixData::UTF8_Insertion_BixNumCCs(bool hangul) {
    // With the Hangul syllables, at least 4 bits (LVT syllables need 6 bytes);
    // compatibility decompositions need more.
    const UCD::UnicodeSet syllables = HangulSyllables();
    unsigned maxInsert = 0;
    for (auto p : mUTF8_expansion) {
        if (!hangul && syllables.contains(p.first)) continue;
        maxInsert = std::max(maxInsert, p.second);
    }
    unsigned bits = hangul ? 4 : 1;
    while ((maxInsert >> bits) != 0) bits++;
    unicode::BitTranslationSets BixNumCCs(bits);
    for (auto p : mUTF8_expansion) {
        if (!hangul && syllables.contains(p.first)) continue;
        auto insert_amt = p.second;
        for (unsigned i = 0; i < BixNumCCs.size(); i++) {
            unsigned bit = 1u << i;
            if ((insert_amt & bit) == bit) {
                BixNumCCs[i].insert(p.first);
            }
        }
    }
    if (hangul) {
        // Each LV combination requires 3 additional bytes on decompositon; set bits 0 and 1.
        BixNumCCs[0] = BixNumCCs[0] + mHangul_Precomposed_LV;
        BixNumCCs[1] = BixNumCCs[1] + mHangul_Precomposed_LV;
        // Each LVT combination requires 6 additional bytes on decompositon; set bits 1 and 2.
        BixNumCCs[1] = BixNumCCs[1] + mHangul_Precomposed_LVT;
        BixNumCCs[2] = BixNumCCs[2] + mHangul_Precomposed_LVT;
    }
    std::vector<re::CC *> ccs;
    for (const auto & set : BixNumCCs) {
        ccs.push_back(re::makeCC(set, &cc::Unicode));
    }
    return ccs;
}

//
// The encoded length of a decomposition is shorter than the
// original UTF8 length of the codepoint by at most 3, so
// only two bits are required.
std::vector<re::CC *> NFD_BixData::UTF8_Deletion_BixNumCCs() {
    unicode::BitTranslationSets BixNumCCs;
    BixNumCCs.push_back(UCD::UnicodeSet());
    BixNumCCs.push_back(UCD::UnicodeSet());
    for (auto p : mUTF8_deletion) {
        auto delete_amt = p.second;
        if (LLVM_UNLIKELY(delete_amt > 3)) {
            llvm::report_fatal_error("NFD_BixData: a UTF-8 deletion of more than 3 bytes");
        }
        for (unsigned i = 0; i < BixNumCCs.size(); i++) {
            unsigned bit = 1u << i;
            if ((delete_amt & bit) == bit) {
                BixNumCCs[i].insert(p.first);
            }
        }
    }
    return {re::makeCC(BixNumCCs[0], &cc::Unicode),
            re::makeCC(BixNumCCs[1], &cc::Unicode)};
}

unicode::BitTranslationSets NFD_BixData::NFD_1st_BitXorCCs() {
    return unicode::ComputeBitTranslationSets(mNFD_CharMap[0]);
}

unicode::BitTranslationSets NFD_BixData::NFD_2nd_BitCCs() {
    return unicode::ComputeBitTranslationSets(mNFD_CharMap[1], unicode::XlateMode::LiteralBit);
}

unicode::BitTranslationSets NFD_BixData::NFD_3rd_BitCCs() {
    return unicode::ComputeBitTranslationSets(mNFD_CharMap[2], unicode::XlateMode::LiteralBit);
}

unicode::BitTranslationSets NFD_BixData::NFD_4th_BitCCs() {
    return unicode::ComputeBitTranslationSets(mNFD_CharMap[3], unicode::XlateMode::LiteralBit);
}

class NFD_Translation : public pablo::PabloKernel {
public:
    NFD_Translation(LLVMTypeSystemInterface & ts, NFD_BixData & BixData,
                    StreamSet * Basis, StreamSet * Output);
protected:
    void generatePabloMethod() override;
    NFD_BixData & mBixData;
};

NFD_Translation::NFD_Translation (LLVMTypeSystemInterface & ts, NFD_BixData & BixData,
                                  StreamSet * Basis, StreamSet * Output)
: PabloKernel(ts, "NFD_Translation" + std::to_string(Basis->getNumElements()) + "x1" + UTF::kernelAnnotation(),
// inputs
{Binding{"basis", Basis}},
// output
{Binding{"Output", Output}}), mBixData(BixData) {
}

void NFD_Translation::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    UTF::UTF_Compiler unicodeCompiler(getInput(0), pb);
    unicode::BitTranslationSets NFD1 = mBixData.NFD_1st_BitXorCCs();
    unicode::BitTranslationSets NFD2 = mBixData.NFD_2nd_BitCCs();
    unicode::BitTranslationSets NFD3 = mBixData.NFD_3rd_BitCCs();
    unicode::BitTranslationSets NFD4 = mBixData.NFD_4th_BitCCs();
    std::vector<Var *> NFD1_Vars(NFD1.size());
    std::vector<Var *> NFD2_Vars(NFD2.size());
    std::vector<Var *> NFD3_Vars(NFD3.size());
    std::vector<Var *> NFD4_Vars(NFD4.size());
    std::vector<Var *> all_targets(NFD1.size() + NFD2.size() + NFD3.size() + NFD4.size());
    std::vector<UCD::UnicodeSet> all_CCs(NFD1.size() + NFD2.size() + NFD3.size() + NFD4.size());

    for (unsigned i = 0; i < NFD1.size(); i++) {
        Var * v = pb.createVar("NFD1_bit" + std::to_string(i), pb.createZeroes());
        NFD1_Vars[i] = v;
        all_targets[i] = v;
        all_CCs[i] = NFD1[i];
    }
    unsigned base = NFD1.size();
    for (unsigned i = 0; i < NFD2.size(); i++) {
        Var * v = pb.createVar("NFD2_bit" + std::to_string(i), pb.createZeroes());
        NFD2_Vars[i] = v;
        all_targets[base + i] = v;
        all_CCs[base + i] = NFD2[i];
    }
    base = base + NFD2.size();
    for (unsigned i = 0; i < NFD3.size(); i++) {
        Var * v = pb.createVar("NFD3_bit" + std::to_string(i), pb.createZeroes());
        NFD3_Vars[i] = v;
        all_targets[base + i] = v;
        all_CCs[base + i] = NFD3[i];
    }
    base = base + NFD3.size();
    for (unsigned i = 0; i < NFD4.size(); i++) {
        Var * v = pb.createVar("NFD4_bit" + std::to_string(i), pb.createZeroes());
        NFD4_Vars[i] = v;
        all_targets[base + i] = v;
        all_CCs[base + i] = NFD4[i];
    }
    unicodeCompiler.compile(all_targets, all_CCs);
    std::vector<PabloAST *> basis = getInputStreamSet("basis");
    Var * outputVar = getOutputStreamVar("Output");
    std::vector<PabloAST *> output_basis(basis.size());
    for (unsigned i = 0; i < basis.size(); i++) {
        if (i < NFD1.size()) {
            output_basis[i] = pb.createXor(basis[i], NFD1_Vars[i]);
        } else {
            output_basis[i] = basis[i];
        }
        if (i < NFD2.size()) {
            output_basis[i] = pb.createOr(pb.createAdvance(NFD2_Vars[i], 1), output_basis[i]);
        }
        if (i < NFD3.size()) {
            output_basis[i] = pb.createOr(pb.createAdvance(NFD3_Vars[i], 2), output_basis[i]);
        }
        if (i < NFD4.size()) {
            output_basis[i] = pb.createOr(pb.createAdvance(NFD4_Vars[i], 3), output_basis[i]);
        }
        pb.createAssign(pb.createExtract(outputVar, pb.getInteger(i)), output_basis[i]);
    }
}

class LVT_Indexes : public pablo::PabloKernel {
public:
    LVT_Indexes(LLVMTypeSystemInterface & ts,
                StreamSet * U21_Basis, StreamSet * LIndex, StreamSet * VIndex, StreamSet * TIndex);
protected:
    void generatePabloMethod() override;
};

LVT_Indexes::LVT_Indexes (LLVMTypeSystemInterface & ts,
                          StreamSet * Basis, StreamSet * L_index, StreamSet * V_index, StreamSet * T_index)
: PabloKernel(ts, "Hangul::LVT_Indexes21x1",
// inputs
{Binding{"basis", Basis}},
// output
    {Binding{"L_index", L_index}, Binding{"V_index", V_index}, Binding{"T_index", T_index}}) {
}

void LVT_Indexes::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> basis = getInputStreamSet("basis");
    BixNumCompiler bnc0(pb);
    // We identify the Hangul precomposed LV and LVT characters as
    // any of the SCount = 11172 characters in the range from
    // SBase = 0xAC00 to SBase + SCount - 1.   This use 21-bit
    // Bixnum comparison operations UGE and ULT.
    PabloAST * Hangul_precomposed = pb.createAnd(bnc0.UGE(basis, Hangul::SBase), bnc0.ULT(basis, Hangul::SBase + Hangul::SCount));
    BixNum ZeroBasis(basis.size(), pb.createZeroes());

    std::vector<Var *> L_indexVar(L_Index_bits);
    for (unsigned i = 0; i < L_Index_bits; i++) {
        L_indexVar[i] = pb.createVar("L_var" + std::to_string(i), pb.createZeroes());
    }
    std::vector<Var *> V_indexVar(V_Index_bits);
    for (unsigned i = 0; i < V_Index_bits; i++) {
        V_indexVar[i] = pb.createVar("V_var" + std::to_string(i), pb.createZeroes());
    }
    std::vector<Var *> T_indexVar(T_Index_bits);
    for (unsigned i = 0; i < T_Index_bits; i++) {
        T_indexVar[i] = pb.createVar("T_var" + std::to_string(i), pb.createZeroes());
    }

    auto nested = pb.createScope();
    pb.createIf(Hangul_precomposed, nested);
    BixNumCompiler bnc(nested);

    // To extract the LVT indexes, we first calculate a normalized
    // S_Index value by bixnum subtraction of SBase.
    BixNum S_Index = bnc.Select(Hangul_precomposed, bnc.SubModular(basis, Hangul::SBase), ZeroBasis);
    // As there are only S_Index_bits = 14 significant bits in
    // the result, we can optimize our calculations by truncating.
    S_Index = bnc.Truncate(S_Index, S_Index_bits);
    BixNum LV_index;
    BixNum T_index;
    // Bixnum division computes both an integer dividend and remainder.
    // When dividing by TCount = 28, we get an intermediate LV_index
    // and the final T index.
    bnc.Div(S_Index, Hangul::TCount, LV_index, T_index);
    LV_index = bnc.Truncate(LV_index, L_Index_bits + V_Index_bits);
    BixNum L_index;
    BixNum V_index;
    // A further bixnum division computes the separate L and V index values.
    bnc.Div(LV_index, Hangul::VCount, L_index, V_index);
    
    for (unsigned i = 0; i < L_Index_bits; i++) {
        nested.createAssign(L_indexVar[i], L_index[i]);
    }
    for (unsigned i = 0; i < V_Index_bits; i++) {
        nested.createAssign(V_indexVar[i], V_index[i]);
    }
    for (unsigned i = 0; i < T_Index_bits; i++) {
        nested.createAssign(T_indexVar[i], T_index[i]);
    }
    writeOutputStreamSet("L_index", L_indexVar);
    writeOutputStreamSet("V_index", V_indexVar);
    writeOutputStreamSet("T_index", T_indexVar);
}

class LVT2NFD : public pablo::PabloKernel {
public:
    //  With a mask, only the syllables at its positions are decomposed.
    LVT2NFD(LLVMTypeSystemInterface & ts,
               StreamSet * Basis, StreamSet * L_index, StreamSet * V_index, StreamSet * T_index,
               StreamSet * NFD_Basis, StreamSet * Mask = nullptr);
protected:
    void generatePabloMethod() override;
    const bool mHasMask;
};

LVT2NFD::LVT2NFD (LLVMTypeSystemInterface & ts,
                        StreamSet * Basis, StreamSet * L_index, StreamSet * V_index, StreamSet * T_index,
                        StreamSet * NFD_Basis, StreamSet * Mask)
: PabloKernel(ts, "Hangul::LVT2NFD_" + std::to_string(Basis->getNumElements()) + "x1" + (Mask ? "_mask" : ""),
// inputs
[&] {
    Bindings b{Binding{"basis", Basis},
               Binding{"L_index", L_index},
               Binding{"V_index", V_index},
               Binding{"T_index", T_index}};
    if (Mask) b.emplace_back("mask", Mask);
    return b;
}(),
// output
{Binding{"NFD_Basis", NFD_Basis}}), mHasMask(Mask != nullptr) {
    addAttribute(kernel::LocalCarries());
}

void LVT2NFD::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    std::vector<PabloAST *> basis = getInputStreamSet("basis");
    std::vector<PabloAST *> L_index = getInputStreamSet("L_index");
    std::vector<PabloAST *> V_index = getInputStreamSet("V_index");
    std::vector<PabloAST *> T_index = getInputStreamSet("T_index");
    BixNumCompiler bnc0(pb);
    PabloAST * Hangul_precomposed = pb.createAnd(bnc0.UGE(basis, Hangul::SBase), bnc0.ULT(basis, Hangul::SBase + Hangul::SCount));
    if (mHasMask) Hangul_precomposed = pb.createAnd(Hangul_precomposed, getInputStreamSet("mask")[0]);
    // Set up Vars to receive the generated basis values.
    std::vector<Var *> basisVar(21);
    for (unsigned i = 0; i < 21; i++) {
        basisVar[i] = pb.createVar("basisVar" + std::to_string(i), basis[i]);
    }
    auto nested = pb.createScope();
    pb.createIf(Hangul_precomposed, nested);
    BixNumCompiler bnc(nested);
    BixNum LPart = bnc.ZeroExtend(L_index, 21);
    // The LPart will be encoded at the original precomposed position.
    // The bixnum calculation simply adds the L index value to the
    // base codepoint value for Hangul L characters (LBase = 0x1100).
    // Because we have zero-extended to 21 bits, this gives the full
    // Unicode codepoint value.
    LPart = bnc.AddModular(LPart, Hangul::LBase);
    // The V Part, when it exists, is one position after the opening L Part.
    // This position must have been created by insertion step.
    PabloAST * V_position = nested.createAdvance(Hangul_precomposed, 1);
    for (unsigned i = 0; i < V_Index_bits; i++) {
        V_index[i] = nested.createAdvance(V_index[i], 1);
    }
    // Similar to the bixnum calculation of L characters, V and T
    // characters are computed using bixnum addition of the
    // VBase = 0x1161 and TBase = 0x11A7 values, respectively.
    BixNum VPart = bnc.ZeroExtend(V_index, 21);
    VPart = bnc.AddModular(VPart, Hangul::VBase);
    // The T Part, if it exists is two positions after the opening
    // L Part.  A T Part only exists for LVT initials (T != 0).
    PabloAST * T_position = nested.createAdvance(Hangul_precomposed, 2);
    for (unsigned i = 0; i < T_Index_bits; i++) {
        T_index[i] = nested.createAdvance(T_index[i], 2);
    }
    T_position = nested.createAnd(T_position, bnc.NEQ(T_index, 0));
    BixNum TPart = bnc.ZeroExtend(T_index, 21);
    TPart = bnc.AddModular(TPart, Hangul::TBase);
    for (unsigned i = 0; i < 21; i++) {
        PabloAST * bit = nested.createSel(Hangul_precomposed, LPart[i], basis[i]);
        bit = nested.createSel(V_position, VPart[i], bit);
        bit = nested.createSel(T_position, TPart[i], bit);
        nested.createAssign(basisVar[i], bit);
    }
    writeOutputStreamSet("NFD_Basis", basisVar);
}
//
//  Given a canonical combining class (CCC) basis stream and the u8final index stream,
//  identify starts and ends of reorderable character sequences and determine any
//  violations of canonical combining class (CCC) order within these sequences.
//  The positions of non-reorderable characters (CCC=0) as well as start of file
//  and one past end of file are consider to identify potential starts and ends.
//  Any violation within a sequences is marked at the sequence end position
//  (that is, at the next non-reorderable character or one past EOF).
//
//
class CCC_Check : public pablo::PabloKernel {
public:
    CCC_Check(LLVMTypeSystemInterface & ts, StreamSet * CCC_Basis, StreamSet * u8index, StreamSet * EOF_mark, StreamSet * CCC_SeqMarks, StreamSet * CCC_Violation);
protected:
    void generatePabloMethod() override;
private:
    unsigned mCCC_basis_size;
};

CCC_Check::CCC_Check (LLVMTypeSystemInterface & ts, StreamSet * CCC_Basis, StreamSet * u8index, StreamSet * EOF_mark, StreamSet * CCC_SeqMarks, StreamSet * CCC_Violation)
: PabloKernel(ts, "CCC_Check_u8",
// inputs
{Binding{"CCC_Basis", CCC_Basis}, Binding{"u8index", u8index}, Binding{"EOF_mark", EOF_mark, FixedRate(), LookAhead(1)}},
// output
{Binding{"CCC_SeqMarks", CCC_SeqMarks}, Binding{"CCC_Violation", CCC_Violation}}),
mCCC_basis_size(CCC_Basis->getNumElements()) {
}

void CCC_Check::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    BixNum CCC = getInputStreamSet("CCC_Basis");
    PabloAST * u8index = getInputStreamSet("u8index")[0];
    PabloAST * EOF_mark = getInputStreamSet("EOF_mark")[0];
    BixNumCompiler bnc0(pb);
    PabloAST * ZeroCCC = pb.createAnd(bnc0.EQ(CCC, 0), u8index);
    PabloAST * NonZeroCCC = pb.createAnd(pb.createNot(ZeroCCC), u8index);
    auto nested = pb.createScope();
    Var * first_and_last_char = pb.createVar("first_and_last_char", pb.createZeroes());
    Var * violation_mark = pb.createVar("violation_mark", pb.createZeroes());
    pb.createIf(NonZeroCCC, nested);
    //
    PabloAST * startOfFile = nested.createNot(nested.createAdvance(nested.createOnes(), 1));
    PabloAST * firstChar = nested.createScanTo(startOfFile, u8index);
    BixNumCompiler bnc(nested);
    BixNum CCC_advanced(mCCC_basis_size);
    BixNum CCC_ahead(mCCC_basis_size);
    for (unsigned i = 0; i < mCCC_basis_size; i++) {
        CCC_advanced[i] = nested.createIndexedAdvance(CCC[i], u8index, 1);
    }
    PabloAST * lastChar = nested.createLookahead(EOF_mark, 1);
    nested.createAssign(first_and_last_char, nested.createOr(firstChar, lastChar));
    PabloAST * violation = nested.createAnd(bnc.UGT(CCC_advanced, CCC), NonZeroCCC);
    PabloAST * infill = nested.createInFile(nested.createNot(u8index));
    PabloAST * seqEnd = nested.createOr(ZeroCCC, lastChar);
    PabloAST * seqFill = nested.createOr(infill, nested.createNot(seqEnd));
    PabloAST * violation_end = nested.createAnd(nested.createMatchStar(violation, seqFill), seqEnd);
    nested.createAssign(violation_mark, violation_end);
    PabloAST * seqMarks = pb.createOr(ZeroCCC, first_and_last_char);
    pb.createAssign(pb.createExtract(getOutputStreamVar("CCC_SeqMarks"), pb.getInteger(0)), seqMarks);
    pb.createAssign(pb.createExtract(getOutputStreamVar("CCC_Violation"), pb.getInteger(0)), violation_mark);
}

class NFD_Narrow_Focus : public pablo::PabloKernel {
public:
    NFD_Narrow_Focus(LLVMTypeSystemInterface & ts,
                     StreamSet * u8index, StreamSet * DT_Can, StreamSet * ViolationStarts, StreamSet * CCC_SeqMarks,
                     StreamSet * mayChangeOnNFD);
protected:
    void generatePabloMethod() override;
};

NFD_Narrow_Focus::NFD_Narrow_Focus(LLVMTypeSystemInterface & ts,
                                   StreamSet * u8index, StreamSet * DT_Can, StreamSet * ViolationStarts, StreamSet * CCC_SeqMarks,
                                   StreamSet * mayChangeOnNFD)
: PabloKernel(ts, "NFD_Narrow_Focus",
// inputs
{Binding{"u8index", u8index}, Binding{"DT_Can", DT_Can}, Binding{"ViolationStarts", ViolationStarts}, Binding{"CCC_SeqMarks", CCC_SeqMarks}},
// output
{Binding{"mayChangeOnNFD", mayChangeOnNFD}}) {
}

void NFD_Narrow_Focus::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * u8index = getInputStreamSet("u8index")[0];
    PabloAST * DT_Can = getInputStreamSet("DT_Can")[0];
    PabloAST * ViolationStarts = getInputStreamSet("ViolationStarts")[0];
    PabloAST * CCC_SeqMarks = getInputStreamSet("CCC_SeqMarks")[0];
    PabloAST * WorkSeqStarts = pb.createOr(DT_Can, ViolationStarts);
    PabloAST * interior = pb.createMatchStar(pb.createAdvance(WorkSeqStarts, 1), pb.createNot(CCC_SeqMarks));
    PabloAST * work_items = pb.createOr(WorkSeqStarts, pb.createAnd(interior, u8index));
    pb.createAssign(pb.createExtract(getOutputStreamVar("mayChangeOnNFD"), pb.getInteger(0)), work_items);
}

//
//  NFD_Focus identifies UTF0-8 stream positions that potentially play
//  a role in either expansion or reordering during NFD decomposition.
//  These positions include all characters whose Unicode decomposition
//  type is Canonical, all characters whose combining class is nonzero
//  (and hence reorderable), as well as any nonreorderable starter following
//  either of these  (to ensure that such sequences
//  are separated).  NFD_Focus relies on inputs u8index marking the last
//  position of each UTF-8 byte sequence, and DT_Can and CCC_0 marking the
//  characters having dt=Can and the characters that are not reorderable.
//  In the Advance mode, DT_Can and CCC_0 (and the result) mark the last byte of
//  each UTF-8 sequence; in the LookAhead mode, its first byte.
//
class NFD_Focus : public pablo::PabloKernel {
public:
    NFD_Focus(LLVMTypeSystemInterface & ts, StreamSet * u8index, StreamSet * DT_Can, StreamSet * CCC_0, StreamSet * mayChangeOnNFD,
              BitMovementMode m = BitMovementMode::Advance);
protected:
    void generatePabloMethod() override;
private:
    const BitMovementMode mBitMovement;
};

NFD_Focus::NFD_Focus(LLVMTypeSystemInterface & ts, StreamSet * u8index, StreamSet * DT_Can, StreamSet * CCC_0, StreamSet * mayChangeOnNFD,
                     BitMovementMode m)
: PabloKernel(ts, m == BitMovementMode::Advance ? "NFD_Focus" : "NFD_Focus_LookAhead",
// inputs
{Binding{"u8index", u8index}, Binding{"DT_Can", DT_Can}, Binding{"CCC_0", CCC_0}},
// output
{Binding{"mayChangeOnNFD", mayChangeOnNFD}}), mBitMovement(m) {
}

void NFD_Focus::generatePabloMethod() {
    PabloBuilder pb(getEntryScope());
    PabloAST * u8index = getInputStreamSet("u8index")[0];
    PabloAST * DT_Can = getInputStreamSet("DT_Can")[0];
    PabloAST * CCC_0 = getInputStreamSet("CCC_0")[0];
    // the marked byte of each character: the last (Advance) or the first (LookAhead)
    PabloAST * marked = u8index;
    if (mBitMovement == BitMovementMode::LookAhead) {
        // the first byte follows the last byte of the previous character
        marked = pb.createNot(pb.createAdvance(pb.createNot(u8index), 1), "u8initial");
    }
    PabloAST * CCC_Nonzero = pb.createAnd(marked, pb.createNot(CCC_0));
    PabloAST * CanOrNZ_follow = pb.createAdvanceThenScanThru(pb.createOr(DT_Can, CCC_Nonzero), pb.createNot(marked));
    PabloAST * focus = pb.createOr3(CanOrNZ_follow, DT_Can, CCC_Nonzero);
    pb.createAssign(pb.createExtract(getOutputStreamVar("mayChangeOnNFD"), pb.getInteger(0)), focus);
}

static codegen::OptionCategory NormalizationOptionCategory("Normalization Options",
    "Options of the normalization (NFD, NFKD) pipelines.", codegen::OptionCategory::Tier::Developer, codegen::OptionCategory::NormalizationRank);

static cl::opt<BitMovementMode> U8BitMovementOption("u8-bit-movement", cl::init(BitMovementMode::LookAhead),
    cl::desc("Placement of the per-character marks of the NFD and NFKD UTF-8 kernels:"),
    cl::values(clEnumValN(BitMovementMode::Advance, "advance", "on the last byte of each UTF-8 sequence (Advance)"),
               clEnumValN(BitMovementMode::LookAhead, "lookahead", "on the first byte of each UTF-8 sequence (LookAhead; default: "
                                                               "the character-class kernels are then state-free)")),
    cl::cat(NormalizationOptionCategory));

codegen::OptionCategory & NormalizationOptions() {
    return NormalizationOptionCategory;
}

NFD_PipelineBuilder::NFD_PipelineBuilder(PipelineBuilder & P)
: mBitMovement(U8BitMovementOption), mPB(P) {}

//  The UTF-8 sequences of characters marked as given by the mode: U8Spans in the
//  LookAhead mode extends marks on last bytes back over their sequences, and in the
//  Advance mode, marks on first bytes forward.
static BitMovementMode SpanMode(BitMovementMode m) {
    return m == BitMovementMode::Advance ? BitMovementMode::LookAhead : BitMovementMode::Advance;
}


#define SHOW_STREAM(name) if (codegen::EnableIllustrator) mPB.captureBitstream(#name, name)
#define SHOW_BIXNUM(name) if (codegen::EnableIllustrator) mPB.captureBixNum(#name, name)
#define SHOW_BYTES(name) if (codegen::EnableIllustrator) mPB.captureByteData(#name, name)


//  NFD or NFKD on the 21-bit basis (see NFD_U21_Pipeline): the decompositions,
//  the Hangul syllables decomposed (unless hangul is false: then they are left
//  as they are, and the Hangul stages are not built), and the canonical
//  ordering of the runs of nonzero combining classes.  Within a mask, only the
//  characters of the mask are decomposed, and only the runs of the mask (with
//  the positions inserted for the decompositions of its characters) are
//  ordered: a character outside the mask is unchanged, and none moves across it.
static StreamSet * U21_Decomposition(PipelineBuilder & P, UCD::DecompositionOptions form, StreamSet * U21_Basis,
                                     StreamSet * Mask, StreamSet ** SpreadMaskOut, bool hangul) {
    PipelineBuilder & mPB = P;     // (for SHOW_STREAM, SHOW_BIXNUM)
    // Now we have a Unicode-indexed representation of all significant
    // sequences for NFD processing.
    UCD::NFD_Engine NFD_engine(form);
    // Expand to make room for decompositions.
    auto insert_ccs = NFD_engine.UnicodeInsertLengthBixNumSets();
    auto bit_translate_ccs = NFD_engine.UnicodeBitTransformSets();
    if (!hangul) RemoveHangulSyllables(insert_ccs);

    StreamSet * SpreadMask = nullptr;
    StreamSet * NFD_Basis = U21_CharToShortStringPipeline(P, insert_ccs, bit_translate_ccs, U21_Basis, Mask, &SpreadMask);
    if (SpreadMaskOut) *SpreadMaskOut = SpreadMask;
    //  (The mask over the expanded text: the positions inserted are those of
    //  the decompositions of characters within it.)
    if (Mask && SpreadMask) {
        StreamSet * const Spread = P.CreateStreamSet(1);
        SpreadByMask(P, SpreadMask, Mask, Spread);
        StreamSet * const Inserted = P.CreateStreamSet(1);
        P.CreateKernelCall<bixnum::NEQ_immediate>(SpreadMask, 1, Inserted);
        StreamSet * const Expanded = P.CreateStreamSet(1);
        OrCombine(P, Spread, Inserted, Expanded);
        Mask = Expanded;
    }

    if (hangul) {
        //  The Hangul decomposition algorithm calculates replacements for LV and
        //  LVT characters using calculations based on three 5-bit indexes for
        //  the L, V and T characters.
        StreamSet * const LIndexBixNum = P.CreateStreamSet(L_Index_bits);
        StreamSet * const VIndexBixNum = P.CreateStreamSet(V_Index_bits);
        StreamSet * const TIndexBixNum = P.CreateStreamSet(T_Index_bits);
        P.CreateKernelCall<LVT_Indexes>(NFD_Basis, LIndexBixNum, VIndexBixNum, TIndexBixNum);
        SHOW_BIXNUM(LIndexBixNum);
        SHOW_BIXNUM(VIndexBixNum);
        SHOW_BIXNUM(TIndexBixNum);

        // Given the L, V and T indexes, the replacements for LV and LVT characters
        // can be calculated to determine the correct 21-bit representations at
        // <L, V> and <L, V, T> positions (within the mask).
        StreamSet * const Hangul_NFD_Basis = P.CreateStreamSet(21, 1);
        P.CreateKernelCall<LVT2NFD>(NFD_Basis, LIndexBixNum, VIndexBixNum, TIndexBixNum, Hangul_NFD_Basis, Mask);
        SHOW_BIXNUM(Hangul_NFD_Basis);

        NFD_Basis = Hangul_NFD_Basis;
    }

    UCD::EnumeratedPropertyObject * enumObj = llvm::cast<UCD::EnumeratedPropertyObject>(getPropertyObject(UCD::ccc));
    StreamSet * const CCC_Basis = P.CreateStreamSet(enumObj->GetEnumerationBasisSets().size(), 1);
    P.CreateKernelCall<UnicodePropertyBasis>(enumObj, NFD_Basis, CCC_Basis);
    SHOW_BIXNUM(CCC_Basis);

    StreamSet * CCC_NonZero = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<bixnum::NEQ_immediate>(CCC_Basis, 0, CCC_NonZero);
    SHOW_STREAM(CCC_NonZero);
    if (Mask) {
        StreamSet * const Within = P.CreateStreamSet(1, 1);
        AndCombine(P, CCC_NonZero, Mask, Within);
        CCC_NonZero = Within;
    }

    StreamSet * const Sorted_Basis = P.CreateStreamSet(NFD_Basis->getNumElements(), 1);
    SortRuns(P, CCC_NonZero, CCC_Basis, NFD_Basis, Sorted_Basis);
    SHOW_BIXNUM(Sorted_Basis);

    return Sorted_Basis;
}

StreamSet * NFD_PipelineBuilder::NFD_U21_Pipeline(StreamSet * U21_Basis, StreamSet * Mask, StreamSet ** SpreadMask) {
    return U21_Decomposition(mPB, UCD::DecompositionOptions::NFD, U21_Basis, Mask, SpreadMask, mHangul);
}

StreamSet * NFD_PipelineBuilder::NFKD_U21_Pipeline(StreamSet * U21_Basis, StreamSet * Mask, StreamSet ** SpreadMask) {
    return U21_Decomposition(mPB, UCD::DecompositionOptions::NFKD, U21_Basis, Mask, SpreadMask, mHangul);
}

//  With a mask, the candidates within it: the decomposables outside it are not,
//  and the characters outside it count as not reorderable.
static void maskCandidates(PipelineBuilder & P, StreamSet *& Decomposable, StreamSet *& CCC_0, StreamSet * Mask) {
    if (Mask == nullptr) return;
    StreamSet * const within = P.CreateStreamSet(1, 1);
    AndCombine(P, Decomposable, Mask, within);
    Decomposable = within;
    StreamSet * const outside = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<bixnum::EQ_immediate>(Mask, 0, outside);
    StreamSet * const nr = P.CreateStreamSet(1, 1);
    OrCombine(P, CCC_0, outside, nr);
    CCC_0 = nr;
}

void NFD_PipelineBuilder::DetermineNFD_WorkItems(StreamSet * U8_Basis, StreamSet * u8index, StreamSet * NFD_WorkItems, StreamSet * Mask) {
    StreamSet * DT_Can = mPB.CreateStreamSet(1, 1);
    if (mHangul) {
        re::PropertyExpression * dtCanProp = re::makePropertyExpression("dt", "Can");
        dtCanProp = cast<re::PropertyExpression>(UCD::linkAndResolve(dtCanProp));
        mPB.CreateKernelCall<UnicodePropertyKernelBuilder>(dtCanProp, U8_Basis, DT_Can, mBitMovement);
    } else {
        //  (Without the Hangul syllables, which are left as they are.)
        auto * dtObj = cast<UCD::EnumeratedPropertyObject>(UCD::getPropertyObject(UCD::dt));
        const UCD::UnicodeSet decomposable = dtObj->GetCodepointSet(UCD::DT_ns::Can) - HangulSyllables();
        mPB.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{re::makeCC(decomposable, &cc::Unicode)}, U8_Basis, DT_Can, mBitMovement);
    }
    SHOW_STREAM(DT_Can);

    re::PropertyExpression * CCC0_Prop = re::makePropertyExpression("CCC", "NR");
    CCC0_Prop = cast<re::PropertyExpression>(UCD::linkAndResolve(CCC0_Prop));
    StreamSet * CCC_0 = mPB.CreateStreamSet(1, 1);
    mPB.CreateKernelCall<UnicodePropertyKernelBuilder>(CCC0_Prop, U8_Basis, CCC_0, mBitMovement);
    SHOW_STREAM(CCC_0);
    maskCandidates(mPB, DT_Can, CCC_0, Mask);

    mPB.CreateKernelCall<NFD_Focus>(u8index, DT_Can, CCC_0, NFD_WorkItems, mBitMovement);
    SHOW_STREAM(NFD_WorkItems);
}

void NFD_PipelineBuilder::DetermineNFD_WorkSelection(StreamSet * BasisBits, StreamSet * WorkSelectionMask, StreamSet * Mask) {
    StreamSet * const u8index = mPB.CreateStreamSet(1, 1);
    mPB.CreateKernelCall<UTF8_index>(BasisBits, u8index);
    SHOW_STREAM(u8index);

    StreamSet * NFD_WorkItems = mPB.CreateStreamSet(1, 1);
    DetermineNFD_WorkItems(BasisBits, u8index, NFD_WorkItems, Mask);

    mPB.CreateKernelCall<U8Spans>(NFD_WorkItems, u8index, WorkSelectionMask, SpanMode(mBitMovement));
    SHOW_STREAM(WorkSelectionMask);
}

NFD_BixData & NFD_PipelineBuilder::NFKD_Data() {
    if (!mNFKD_Data) {
        mNFKD_Data = std::make_unique<NFD_BixData>(UCD::DecompositionOptions::NFKD);
    }
    return *mNFKD_Data;
}

void NFD_PipelineBuilder::DetermineNFKD_WorkSelection(StreamSet * BasisBits, StreamSet * WorkSelectionMask, StreamSet * Mask) {
    StreamSet * const u8index = mPB.CreateStreamSet(1, 1);
    mPB.CreateKernelCall<UTF8_index>(BasisBits, u8index);
    SHOW_STREAM(u8index);

    // The characters that NFKD decomposes (at their last byte), in place of
    // NFD's dt=Can.
    StreamSet * Decomposable = mPB.CreateStreamSet(1, 1);
    mPB.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{NFKD_Data().Decomposable_CC()}, BasisBits, Decomposable, mBitMovement);
    SHOW_STREAM(Decomposable);

    re::PropertyExpression * CCC0_Prop = re::makePropertyExpression("CCC", "NR");
    CCC0_Prop = cast<re::PropertyExpression>(UCD::linkAndResolve(CCC0_Prop));
    StreamSet * CCC_0 = mPB.CreateStreamSet(1, 1);
    mPB.CreateKernelCall<UnicodePropertyKernelBuilder>(CCC0_Prop, BasisBits, CCC_0, mBitMovement);
    SHOW_STREAM(CCC_0);
    maskCandidates(mPB, Decomposable, CCC_0, Mask);

    StreamSet * const NFKD_WorkItems = mPB.CreateStreamSet(1, 1);
    mPB.CreateKernelCall<NFD_Focus>(u8index, Decomposable, CCC_0, NFKD_WorkItems, mBitMovement);
    SHOW_STREAM(NFKD_WorkItems);

    mPB.CreateKernelCall<U8Spans>(NFKD_WorkItems, u8index, WorkSelectionMask, SpanMode(mBitMovement));
    SHOW_STREAM(WorkSelectionMask);
}

void NFD_PipelineBuilder::ComputeNFKD_WorkPlacementMask(StreamSet * BasisBits, StreamSet * WorkSelectionMask, StreamSet * FinalWorkPlacementMask,
                                                        StreamSet * Mask) {
    mPB.SetStageLabel("placement");
    ComputeWorkPlacement(mPB, NFKD_Data().UTF8_Insertion_BixNumCCs(mHangul), NFKD_Data().UTF8_Deletion_BixNumCCs(), BasisBits, WorkSelectionMask, FinalWorkPlacementMask, mBitMovement, Mask);
    SHOW_STREAM(FinalWorkPlacementMask);
}

void NFD_PipelineBuilder::NFD_FilterStage(StreamSet * BasisBits, StreamSet * WorkSelectionMask, StreamSet * WorkingBasis) {
    mPB.SetStageLabel("focus");
    if (mFillRunGaps > 0) {
        StreamSet * const WorkSpans = mPB.CreateStreamSet(1, 1);
        DetermineNFD_WorkSelection(BasisBits, WorkSpans);
        FillRunGaps(mPB, WorkSpans, mFillRunGaps, WorkSelectionMask);
    } else {
        DetermineNFD_WorkSelection(BasisBits, WorkSelectionMask);
    }

    mPB.SetStageLabel("filter");
    FilterByMask(mPB, WorkSelectionMask, BasisBits, WorkingBasis);
    SHOW_BIXNUM(WorkingBasis);
}

void NFD_PipelineBuilder::ComputeWorkPlacementMask(StreamSet * BasisBits, StreamSet * WorkSelectionMask, StreamSet * FinalWorkPlacementMask,
                                                   StreamSet * Mask, StreamSet * PaddedWorkMask, StreamSet * PaddedOutputMask) {
    mPB.SetStageLabel("placement");
    ComputeWorkPlacement(mPB, NFD_Data.UTF8_Insertion_BixNumCCs(mHangul), NFD_Data.UTF8_Deletion_BixNumCCs(), BasisBits, WorkSelectionMask, FinalWorkPlacementMask, mBitMovement, Mask,
                         PaddedWorkMask, PaddedOutputMask);
    SHOW_STREAM(FinalWorkPlacementMask);
}

//  The UTF-8 bytes of characters given a mask over the characters (21-bit): the
//  mask spread to the bytes of each character, as U21_to_UTF8 encodes them.
class U8_InheritLead final : public pablo::PabloKernel {
public:
    U8_InheritLead(LLVMTypeSystemInterface & ts, StreamSet * Leads, StreamSet * Spread, StreamSet * Bytes)
    : PabloKernel(ts, "U8_InheritLead", {Binding{"Leads", Leads}, Binding{"Spread", Spread}}, {Binding{"Bytes", Bytes}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        PabloAST * const trail = pb.createInFile(pb.createNot(getInputStreamSet("Leads")[0]));
        PabloAST * const lead = getInputStreamSet("Spread")[0];
        PabloAST * const follow = pb.createAnd(pb.createAdvance(lead, 1), trail);
        PabloAST * const runs = pb.createAnd(pb.createMatchStar(follow, trail), trail);
        writeOutputStreamSet("Bytes", std::vector<PabloAST *>{pb.createOr(lead, runs)});
    }
};

static void U21_MaskToU8(PipelineBuilder & P, StreamSet * U21, StreamSet * Mask21, StreamSet * BytesMask) {
    //  (The bytes after the first of each character: 1 for 2 or 4 bytes, 2 for 3 or 4.)
    UCD::UnicodeSet bit0 = UCD::UnicodeSet(0x80, 0x7FF) + UCD::UnicodeSet(0x10000, 0x10FFFF);
    UCD::UnicodeSet bit1 = UCD::UnicodeSet(0x800, 0x10FFFF);
    StreamSet * const Extra = P.CreateStreamSet(2, 1);
    P.CreateKernelCall<CharClassesKernel>(std::vector<re::CC *>{re::makeCC(bit0, &cc::Unicode), re::makeCC(bit1, &cc::Unicode)}, U21, Extra);
    StreamSet * const Leads = P.CreateStreamSet(1, 1);
    InsertionSpreadMask(P, Extra, Leads, kernel::InsertPosition::After);
    StreamSet * const Spread = P.CreateStreamSet(1, 1);
    SpreadByMask(P, Leads, Mask21, Spread);
    P.CreateKernelCall<U8_InheritLead>(Leads, Spread, BytesMask);
}

//  The mask over the result of a decomposition within a mask: the positions
//  inserted are those of characters within it.
static StreamSet * DecomposedMask(PipelineBuilder & P, StreamSet * Mask, StreamSet * SpreadMask) {
    if (SpreadMask == nullptr) return Mask;
    StreamSet * const spread = P.CreateStreamSet(1, 1);
    SpreadByMask(P, SpreadMask, Mask, spread);
    StreamSet * const inserted = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<bixnum::EQ_immediate>(SpreadMask, 0, inserted);
    StreamSet * const result = P.CreateStreamSet(1, 1);
    OrCombine(P, spread, inserted, result);
    return result;
}

void NFD_PipelineBuilder::U8_Decomposition(UCD::DecompositionOptions form, StreamSet * WorkingBasis, StreamSet * TransformedBasis,
                                           StreamSet * Mask, StreamSet * OutputMask) {
    if (OutputMask && Mask == nullptr) llvm::report_fatal_error("NFD: an output mask requires a mask");
    mPB.SetStageLabel("transform");

    StreamSet * const U21_u8indexed = mPB.CreateStreamSet(21, 1);
    mPB.CreateKernelCall<UTF8_Decoder>(WorkingBasis, U21_u8indexed, mBitMovement);
    SHOW_BIXNUM(U21_u8indexed);

    // the positions of the decoded codepoints
    StreamSet * const WorkingU8index = mPB.CreateStreamSet(1, 1);
    if (mBitMovement == BitMovementMode::Advance) {
        mPB.CreateKernelCall<UTF8_index>(WorkingBasis, WorkingU8index);
    } else {
        mPB.CreateKernelCall<UTF8_InitialMask>(WorkingBasis, WorkingU8index);
    }
    SHOW_STREAM(WorkingU8index);

    StreamSet * const U21_focus = mPB.CreateStreamSet(21, 1);
    StreamSet * Mask21 = nullptr;
    if (Mask) {
        Mask21 = mPB.CreateStreamSet(1, 1);
        FilterByMask(mPB, WorkingU8index, {U21_u8indexed, Mask}, {U21_focus, Mask21});
    } else {
        FilterByMask(mPB, WorkingU8index, U21_u8indexed, U21_focus);
    }
    SHOW_BIXNUM(U21_focus);
    StreamSet * SpreadMask = nullptr;
    StreamSet * const Results = U21_Decomposition(mPB, form, U21_focus, Mask21, &SpreadMask, mHangul);

    U21_to_UTF8(mPB, Results, TransformedBasis);
    SHOW_BIXNUM(TransformedBasis);
    if (OutputMask) U21_MaskToU8(mPB, Results, DecomposedMask(mPB, Mask21, SpreadMask), OutputMask);
}

void NFD_PipelineBuilder::NFD_U8_Pipeline(StreamSet * WorkingBasis, StreamSet * TransformedBasis, StreamSet * Mask, StreamSet * OutputMask) {
    U8_Decomposition(UCD::DecompositionOptions::NFD, WorkingBasis, TransformedBasis, Mask, OutputMask);
}

void NFD_PipelineBuilder::NFKD_U8_Pipeline(StreamSet * WorkingBasis, StreamSet * TransformedBasis, StreamSet * Mask, StreamSet * OutputMask) {
    U8_Decomposition(UCD::DecompositionOptions::NFKD, WorkingBasis, TransformedBasis, Mask, OutputMask);
}

StreamSet * NFD_PipelineBuilder::NFD_Masked(UCD::DecompositionOptions form, const FocusOptions & options, StreamSet * Bytes,
                                            StreamSet * Basis, StreamSet * Mask, StreamSet * OutputMask) {
    PipelineBuilder & P = mPB;
    if (!options.Focus) {
        StreamSet * const Transformed = P.CreateStreamSet(8, 1);
        U8_Decomposition(form, Basis, Transformed, Mask, OutputMask);
        StreamSet * const OutputBytes = P.CreateStreamSet(1, 8);
        P.CreateKernelCall<P2SKernel>(Transformed, OutputBytes);
        return OutputBytes;
    }
    const bool nfkd = form == UCD::DecompositionOptions::NFKD;
    const FocusedTransform D(options,
        [this, nfkd, Mask](PipelineBuilder &, StreamSet * basis, StreamSet * workMask) {
            if (nfkd) DetermineNFKD_WorkSelection(basis, workMask, Mask); else DetermineNFD_WorkSelection(basis, workMask, Mask);
        },
        [this, nfkd, Mask](PipelineBuilder &, StreamSet * basis, StreamSet * workMask, StreamSet * placementMask) {
            if (nfkd) ComputeNFKD_WorkPlacementMask(basis, workMask, placementMask, Mask);
            else ComputeWorkPlacementMask(basis, workMask, placementMask, Mask);
        },
        [](PipelineBuilder &, StreamSet *, StreamSet *) {
            llvm::report_fatal_error("NFD_Masked: the transform is applied with the focused mask");
        });
    StreamSet * const workMask = D.focus(P, Basis);
    StreamSet * const focusedBasis = D.filter(P, Bytes, Basis, workMask);
    StreamSet * const focusedMask = P.CreateStreamSet(1, 1);
    FilterByMask(P, workMask, Mask, focusedMask);
    StreamSet * const placementMask = D.placement(P, Basis, workMask);
    StreamSet * const transformedBasis = P.CreateStreamSet(8, 1);
    StreamSet * const transformedMask = OutputMask ? P.CreateStreamSet(1, 1) : nullptr;
    U8_Decomposition(form, focusedBasis, transformedBasis, focusedMask, transformedMask);
    StreamSet * const outputBytes = D.reintegrate(P, workMask, placementMask, Bytes, Basis, transformedBasis);
    if (OutputMask) {
        StreamSet * const notWork = P.CreateStreamSet(1, 1);
        P.CreateKernelCall<bixnum::EQ_immediate>(workMask, 0, notWork);
        StreamSet * const unmodified = P.CreateStreamSet(1, 1);
        FilterByMask(P, notWork, Mask, unmodified);
        MergeByMask(P, placementMask, transformedMask, unmodified, OutputMask);
    }
    return outputBytes;
}

//  The work of a focused decomposition of a 21-bit basis: the decomposables and
//  the reorderable characters (within the mask), and the character after each.
class U21_DecompositionFocus final : public pablo::PabloKernel {
public:
    U21_DecompositionFocus(LLVMTypeSystemInterface & ts, StreamSet * Candidates, StreamSet * Work)
    : PabloKernel(ts, "U21_DecompositionFocus", {Binding{"Candidates", Candidates}}, {Binding{"Work", Work}}) {}
protected:
    void generatePabloMethod() override {
        PabloBuilder pb(getEntryScope());
        const std::vector<PabloAST *> c = getInputStreamSet("Candidates");
        PabloAST * const cand = pb.createOr(c[0], c[1]);
        writeOutputStreamSet("Work", std::vector<PabloAST *>{pb.createInFile(pb.createOr(cand, pb.createAdvance(cand, 1)))});
    }
};

StreamSet * NFD_PipelineBuilder::NFD_U21(UCD::DecompositionOptions form, StreamSet * U21, StreamSet * Mask, StreamSet * OutputMask,
                                         bool focus, StreamSet ** SpreadMaskOut) {
    PipelineBuilder & P = mPB;
    if (OutputMask && Mask == nullptr) llvm::report_fatal_error("NFD_U21: an output mask requires a mask");
    if (!focus) {
        StreamSet * SpreadMask = nullptr;
        StreamSet * const Result = U21_Decomposition(P, form, U21, Mask, &SpreadMask, mHangul);
        if (SpreadMaskOut) *SpreadMaskOut = SpreadMask;
        if (OutputMask) {
            StreamSet * const m = DecomposedMask(P, Mask, SpreadMask);
            AndCombine(P, m, m, OutputMask);
        }
        return Result;
    }
    auto classes = [&](std::vector<re::CC *> ccs, StreamSet * restriction, StreamSet * out) {
        if (restriction) {
            P.CreateKernelCall<CharClassesKernel>(std::move(ccs), U21, StreamMask{restriction, MaskKind::Zeroing}, out);
        } else {
            P.CreateKernelCall<CharClassesKernel>(std::move(ccs), U21, out);
        }
    };
    //  The work: the decomposables and the characters of nonzero ccc, with the
    //  character after each.
    auto * cccObj = cast<UCD::EnumeratedPropertyObject>(UCD::getPropertyObject(UCD::ccc));
    re::CC * decomposable = nullptr;
    if (form == UCD::DecompositionOptions::NFKD) {
        decomposable = NFKD_Data().Decomposable_CC();
    } else {
        auto * dtObj = cast<UCD::EnumeratedPropertyObject>(UCD::getPropertyObject(UCD::dt));
        decomposable = re::makeCC(dtObj->GetCodepointSet(UCD::DT_ns::Can), &cc::Unicode);
    }
    if (!mHangul) decomposable = re::makeCC(static_cast<const UCD::UnicodeSet &>(*decomposable) - HangulSyllables(), &cc::Unicode);
    re::CC * const nonzero = re::makeCC(UCD::UnicodeSet(0, 0x10FFFF) - cccObj->GetCodepointSet(UCD::CCC_ns::NR), &cc::Unicode);
    StreamSet * const Candidates = P.CreateStreamSet(2, 1);
    classes({decomposable, nonzero}, Mask, Candidates);
    StreamSet * const Work = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<U21_DecompositionFocus>(Candidates, Work);
    SHOW_STREAM(Work);
    StreamSet * const Focused = P.CreateStreamSet(21, 1);
    StreamSet * FocusedMask = nullptr;
    if (Mask) {
        FocusedMask = P.CreateStreamSet(1, 1);
        FilterByMask(P, Work, {U21, Mask}, {Focused, FocusedMask});
    } else {
        FilterByMask(P, Work, U21, Focused);
    }
    StreamSet * FocusedSpread = nullptr;
    StreamSet * const Transformed = U21_Decomposition(P, form, Focused, FocusedMask, &FocusedSpread, mHangul);
    //  The placement: the source with the same insertions at the work (within
    //  the mask), whose expanded work positions are those of the result.
    StreamSet * restriction = Work;
    if (Mask) {
        restriction = P.CreateStreamSet(1, 1);
        AndCombine(P, Work, Mask, restriction);
    }
    UCD::NFD_Engine engine(form);
    auto insertSets = engine.UnicodeInsertLengthBixNumSets();
    if (!mHangul) RemoveHangulSyllables(insertSets);
    std::vector<re::CC *> insertCCs;
    for (auto & set : insertSets) insertCCs.push_back(re::makeCC(set, &cc::Unicode));
    StreamSet * const InsertBixNum = P.CreateStreamSet(insertCCs.size(), 1);
    classes(insertCCs, restriction, InsertBixNum);
    StreamSet * const SourceSpread = P.CreateStreamSet(1, 1);
    InsertionSpreadMask(P, InsertBixNum, SourceSpread, kernel::InsertPosition::After);
    StreamSet * const Placement = P.CreateStreamSet(1, 1);
    ExpandFilter(P, SourceSpread, Work, Placement);
    SHOW_STREAM(Placement);
    if (SpreadMaskOut) *SpreadMaskOut = SourceSpread;
    StreamSet * const NotWork = P.CreateStreamSet(1, 1);
    P.CreateKernelCall<bixnum::EQ_immediate>(Work, 0, NotWork);
    StreamSet * const Unmodified = P.CreateStreamSet(21, 1);
    StreamSet * const UnmodifiedMask = OutputMask ? P.CreateStreamSet(1, 1) : nullptr;
    if (OutputMask) {
        FilterByMask(P, NotWork, {U21, Mask}, {Unmodified, UnmodifiedMask});
    } else {
        FilterByMask(P, NotWork, U21, Unmodified);
    }
    StreamSet * const Output = P.CreateStreamSet(21, 1);
    MergeByMask(P, Placement, Transformed, Unmodified, Output);
    if (OutputMask) {
        MergeByMask(P, Placement, DecomposedMask(P, FocusedMask, FocusedSpread), UnmodifiedMask, OutputMask);
    }
    return Output;
}

FocusedTransform NFD_FocusedTransform(NFD_PipelineBuilder & builder, const FocusOptions & options) {
    FocusedTransform NFD(options,
        [&builder](PipelineBuilder &, StreamSet * basis, StreamSet * workMask) {
            builder.DetermineNFD_WorkSelection(basis, workMask);
        },
        [&builder](PipelineBuilder &, StreamSet * basis, StreamSet * workMask, StreamSet * placementMask) {
            builder.ComputeWorkPlacementMask(basis, workMask, placementMask);
        },
        [&builder](PipelineBuilder &, StreamSet * basis, StreamSet * transformedBasis) {
            builder.NFD_U8_Pipeline(basis, transformedBasis);
        });
    //  (Flushing: the ballast is of unchanged starters, so the transform leaves it as it
    //  is, and the placement over the source also places the work within its output.)
    NFD.setPaddedPlacement(
        [&builder](PipelineBuilder &, StreamSet * basis, StreamSet * workMask, StreamSet * paddedWork,
                   StreamSet * placementMask, StreamSet * outputMask) {
            builder.ComputeWorkPlacementMask(basis, workMask, placementMask, nullptr, paddedWork, outputMask);
        });
    return NFD;
}

FocusedTransform NFKD_FocusedTransform(NFD_PipelineBuilder & builder, const FocusOptions & options) {
    return FocusedTransform(options,
        [&builder](PipelineBuilder &, StreamSet * basis, StreamSet * workMask) {
            builder.DetermineNFKD_WorkSelection(basis, workMask);
        },
        [&builder](PipelineBuilder &, StreamSet * basis, StreamSet * workMask, StreamSet * placementMask) {
            builder.ComputeNFKD_WorkPlacementMask(basis, workMask, placementMask);
        },
        [&builder](PipelineBuilder &, StreamSet * basis, StreamSet * transformedBasis) {
            builder.NFKD_U8_Pipeline(basis, transformedBasis);
        });
}
