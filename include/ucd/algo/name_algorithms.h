/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once
#include <string>
#include <vector>
#include <ucd/core/UCD_Config.h>
#include <ucd/core/unicode_set.h>
namespace UnicodeNames {

// Unicode Standard section 4.8.1 specifies algorithms for determining
// names or code point labels associated with particular codepoints.

// The different kinds of names that can be algorithmically determined.
enum NameKind {Hangul, CJK_Unified, CJK_Compat, Hieroglyph, Tangut, Khitan, 
               Jurchen, Nushu, SmallSeal,
               Control, Noncharacter, PrivateUse, Surrogate, Reserved};

// The name prefix that applies to all codepoints of a given NameKind.
const std::string & NamePrefix(NameKind k);

// The set of codepoints whose names are derived according to NameKind.
UCD::UnicodeSet & AlgorithmicCodepointSet(NameKind k);

// The 1 to 3 character suffix components for Hangul names
const std::string & Hangul_L_suffix(unsigned Lindex);
const std::string & Hangul_V_suffix(unsigned Vindex);
const std::string & Hangul_T_suffix(unsigned Tindex);

// Determine the name or codepoint label algorithmically specified by
// the Unicode Standard, returning an empty string if the name must
// be determined from the UnicodeData.txt data table.

std::string AlgorithmicName(UCD::codepoint_t cp);

}
