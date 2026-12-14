/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

// Conversions between UTF-8 and UTF-32 strings, over llvm/Support/ConvertUTF.h.
// Ill-formed input is skipped: each maximal subpart of an ill-formed UTF-8
// sequence (Unicode 16, §3.9), and each surrogate or value above 10FFFF in
// UTF-32.  (LLVM's convertUTF32ToUTF8String fails as a whole on ill-formed
// input and drops a leading U+FEFF; neither suits these callers.)

#include <string>
#include <string_view>
#include <llvm/Support/ConvertUTF.h>

namespace util {

// The length of the maximal subpart of the ill-formed UTF-8 sequence at
// [p, end): the longest prefix of a well-formed sequence that p begins with
// (Unicode 16, Table 3-7), and at least 1.  LLVM has this function, but only
// as a static in ConvertUTF.cpp.
inline unsigned maximalSubpartOfIllFormedUTF8(const unsigned char * p, const unsigned char * const end) {
    const unsigned char b0 = *p;
    unsigned length;
    unsigned char lo = 0x80, hi = 0xBF;      // the range of the second byte
    if (b0 >= 0xC2 && b0 <= 0xDF) length = 2;
    else if (b0 >= 0xE0 && b0 <= 0xEF) {
        length = 3;
        if (b0 == 0xE0) lo = 0xA0;
        else if (b0 == 0xED) hi = 0x9F;
    } else if (b0 >= 0xF0 && b0 <= 0xF4) {
        length = 4;
        if (b0 == 0xF0) lo = 0x90;
        else if (b0 == 0xF4) hi = 0x8F;
    } else return 1;
    unsigned i = 1;
    for (; i < length && p + i < end; ++i) {
        const unsigned char b = p[i];
        if (b < lo || b > hi) break;
        lo = 0x80; hi = 0xBF;
    }
    return i;
}

inline std::u32string utf8ToUTF32(const std::string_view s) {
    std::u32string result;
    result.reserve(s.size());
    auto p = reinterpret_cast<const llvm::UTF8 *>(s.data());
    const auto end = p + s.size();
    while (p < end) {
        llvm::UTF32 cp;
        const llvm::UTF8 * const start = p;
        if (llvm::convertUTF8Sequence(&p, end, &cp, llvm::strictConversion) == llvm::conversionOK) {
            result.push_back(static_cast<char32_t>(cp));
        } else {
            p = start + maximalSubpartOfIllFormedUTF8(start, end);
        }
    }
    return result;
}

inline std::string utf32ToUTF8(const std::u32string_view s) {
    std::string result;
    result.reserve(s.size());
    for (const char32_t cp : s) {
        char buf[UNI_MAX_UTF8_BYTES_PER_CODE_POINT];
        char * out = buf;
        if (llvm::ConvertCodePointToUTF8(static_cast<unsigned>(cp), out)) {
            result.append(buf, out);
        }
    }
    return result;
}

} // namespace util
