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
            const unsigned skip = llvm::findMaximalSubpartOfIllFormedUTF8Sequence(start, end);
            p = start + (skip == 0 ? 1 : skip);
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
