/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <ucd/algo/name_algorithms.h>
#include <ucd/algo/normalization.h>
#include <ucd/data/PropertyObjects.h>
#include <ucd/data/PropertyObjectTable.h>
#include <initializer_list>
#include <iomanip>
#include <sstream>

namespace UnicodeNames {

const std::vector<std::string> AlgorithmicNamePrefix =
    {"HANGUL SYLLABLE ",
    "CJK UNIFIED IDEOGRAPH-",
    "CJK COMPATIBILITY IDEOGRAPH-",
    "EGYPTIAN HIEROGLYPH-",
    "TANGUT IDEOGRAPH-",
    "KHITAN SMALL SCRIPT CHARACTER-",
    "JURCHEN CHARACTER-",
    "NUSHU CHARACTER-",
    "SMALL SEAL CHARACTER-",
    "<control-",
    "<noncharacter-",
    "<private-use-",
    "<surrogate-",
    "<reserved-"};

const std::string & NamePrefix(NameKind k) {
       return AlgorithmicNamePrefix[k];
}

const std::vector<std::string> LSuffix = {
    "G", "GG", "N", "D", "DD", "R", "M", "B", "BB", "S", "SS",
    "", "J", "JJ", "C", "K", "T", "P", "H"};

const std::vector<std::string> VSuffix = {
    "A", "AE", "YA", "YAE", "EO", "E", "YEO", "YE", "O", "WA", "WAE",
    "OE", "YO", "U", "WEO", "WE", "WI", "YU", "EU", "YI", "I"};

const std::vector<std::string> TSuffix = {
    "", "G", "GG", "GS", "N", "NJ", "NH", "D", "L", "LG", "LM", "LB",
    "LS", "LT", "LP", "LH", "M", "B", "BS", "S", "SS", "NG", "J",
    "C", "K", "T", "P", "H"};

const std::string & Hangul_L_suffix(unsigned Lindex) {
   return LSuffix[Lindex];
}

const std::string & Hangul_V_suffix(unsigned Vindex) {
   return VSuffix[Vindex];
}

const std::string & Hangul_T_suffix(unsigned Tindex) {
   return TSuffix[Tindex];
}

static std::vector<std::vector<UCD::interval_t>> AlgorithmicNameData = {
	// Hangul
    {{0xAC00,0xD7A3}},
	// CJK_Unified
    {{0x3400,0x4DBF}, {0x4E00,0x9FFF}, {0x20000,0x2A6DF}, {0x2A700,0x2B73F}, {0x2B740,0x2B81E},
        {0x2B820,0x2CEAD}, {0x2CEB0,0x2EBE0}, {0x2EBF0,0x2EE5D}, {0x30000,0x3134A}, {0x31350,0x323AF}, {0x323B0,0x33479}},
	// CJK_Compat
    {{0xF900,0xFA6D}, {0xFA70,0xFAD9}, {0x2F800,0x2FA1D}},
    // Hieroglyph
    {{0x13460,0x143FA}},
    // Tangut
    {{0x17000,0x187FF}, {0x18D00,0x18D20}},
    // Khitan
    {{0x18B00,0x18CDA}, {0x18CFF, 0x18CFF}},
    // Jurchen
    {{0x18E00,0x19191}},
    // Nushu
    {{0x1B170,0x1B2FB}},
    // Small Seal
    {{0x3D000,0x3FC3F}},
    // Control
    {{0x0000,0x001F}, {0x007F,0x009F}},
    // Noncharacter - Section 23.7 of Unicode Standard
    {{0xFDD0, 0xFDEF}, {0xFFFE, 0xFFFF}, {0x1FFFE, 0x1FFFF}, {0x2FFFE, 0x2FFFF}, {0x3FFFE, 0x3FFFF},
    {0x4FFFE, 0x4FFFF}, {0x5FFFE, 0x5FFFF}, {0x6FFFE, 0x6FFFF}, {0x7FFFE, 0x7FFFF},
    {0x8FFFE, 0x8FFFF}, {0x9FFFE, 0x9FFFF}, {0xAFFFE, 0xAFFFF}, {0xBFFFE, 0xBFFFF},
    {0xCFFFE, 0xCFFFF}, {0xDFFFE, 0xDFFFF}, {0xEFFFE, 0xEFFFF}, {0xFFFFE, 0xFFFFF},
    {0x10FFFE, 0x10FFFF}},
     // PrivateUse - Section 3.5.10 of Unicode Standard
    {{0xE000,0xF8FF}, {0xF0000,0xFFFFD}, {0x100000,0x10FFFD}},
    // Surrogate
    {{0xD800,0xDFFF}},
    // Reserved - dynamically computed from property unassigned
    {}};

std::vector<UCD::UnicodeSet> AlgorithmicNameSets(AlgorithmicNameData.size());

UCD::UnicodeSet & AlgorithmicCodepointSet(NameKind k) {
    if (AlgorithmicNameSets[k].empty()) {
        if (k == Reserved) {
            AlgorithmicNameSets[Reserved] =
                UCD::getPropertyObject(UCD::gc)->GetCodepointSet("Cn")
                - AlgorithmicCodepointSet(Noncharacter);
        } else {
            AlgorithmicNameSets[k] = UCD::UnicodeSet(AlgorithmicNameData[k].begin(), AlgorithmicNameData[k].end());
        }
    }
    return AlgorithmicNameSets[k];
}

std::string AlgorithmicName(UCD::codepoint_t cp) {
    std::ostringstream oss;
    for (unsigned k = static_cast<unsigned>(CJK_Unified); k <= static_cast<unsigned>(Reserved); k++) {
        if (AlgorithmicCodepointSet(static_cast<NameKind>(k)).contains(cp)) {
            oss << AlgorithmicNamePrefix[k] << std::uppercase << std::hex << std::setw(4) << std::setfill('0') << cp;
            if (AlgorithmicNamePrefix[k][0] == '<') {
                oss << ">";
            }
            return oss.str();
        }
    }
    if (AlgorithmicCodepointSet(Hangul).contains(cp)) {
        oss << AlgorithmicNamePrefix[Hangul];
        unsigned SIndex = cp - Hangul::SBase;
        unsigned LIndex = SIndex / Hangul::NCount;
        unsigned VIndex = (SIndex % Hangul::NCount) / Hangul::TCount;
        unsigned TIndex = SIndex % Hangul::TCount;
        oss << Hangul_L_suffix(LIndex) << Hangul_V_suffix(VIndex) << Hangul_T_suffix(TIndex);
        return oss.str();
    }
    return oss.str();
}
}

