/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Name-Any: the escapes \N{name} of a UTF-8 text replaced by the characters
//  named, working on the UTF-8 code units (no 21-bit codepoint streams).
//
//  Names are matched loosely (UAX #44 LM2: ASCII case, whitespace, underscores
//  and medial hyphens ignored), but the output is always the character the
//  name denotes, in well-formed UTF-8; an escape naming no character is left
//  unchanged.  ICU's Name-Any is a comparison, not the specification: where
//  this accepts more than ICU, the difference is documented with the tests.

#pragma once

#include <kernel/core/kernel.h>
#include <pablo/pablo.h>
#include <string>
#include <vector>

namespace re { class RE; }

namespace kernel {

class PipelineBuilder;

//  The pattern of the candidate escapes: \N, optional ASCII whitespace, {, a
//  nonempty name of ASCII letters, digits, whitespace, '-', '_', '<' and '>'
//  (those of names and code point labels, loosely), then }.  A name excludes
//  '\' and '}': an escape not closed before another character is not one,
//  and a \N{ within it may begin one (as ICU rescans).  ASCII case is spelled
//  out: case-insensitive classes would add non-ASCII characters (U+017F for
//  s, U+212A for k), and the engine would no longer work on the bytes.
re::RE * NameEscapePattern();

//  The candidate escapes of a UTF-8 text, given its basis bits: starts marks
//  the '\' of each, ends its '}', and spans its bytes from the '\' through the
//  '}'.  regionStarts and regionFollows: the match regions (see RE_context),
//  or null for the text as a whole.
void NameEscapeCandidates(PipelineBuilder & P, StreamSet * Basis,
                          StreamSet * starts, StreamSet * ends, StreamSet * spans,
                          StreamSet * regionStarts = nullptr, StreamSet * regionFollows = nullptr);

//  The ends and spans of the candidate escapes, given their starts: each
//  escape ends at the first '}' after its start (a name has none).
class NameEscapeSpans final : public pablo::PabloKernel {
public:
    NameEscapeSpans(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * starts,
                    StreamSet * ends, StreamSet * spans);
protected:
    void generatePabloMethod() override;
};

//  The loose matching key of a name (UAX #44 LM2): upper case, without
//  whitespace, underscores and medial hyphens (a hyphen between two letters
//  or digits), except the hyphen of HANGUL JUNGSEONG O-E.
std::string LooseNameKey(const std::string & name);

//  The fast paths of Name-Any: escapes whose names are decoded in place, on
//  the UTF-8 code units, by a regular expression (whose matches are found by
//  their starts) and a decoder kernel each.  An escape is decoded only when
//  its decoding cannot depend on the Name lookup: the other escapes are left
//  to it (the lookup's own loose matching then applies).  The names, in either
//  case, with words separated by whitespace or '_', and at most
//  FastPathTrailingSpace whitespace characters before the '}':
//   - LATIN CAPITAL LETTER x, LATIN SMALL LETTER x (the letter, its case set);
//   - an algorithmic name prefix (NamePrefix) followed by 4 to 6 hexadecimal
//     digits, of the kinds whose names no individual name matches loosely
//     (see HexFastPathKinds): any value but a surrogate, up to 10FFFF,
//     whatever the kind's range (a loose reading, unlike ICU's);
//   - any code point label: '<', the characters of a name (but '<' and '>'),
//     '-', the digits, '>' (<control-0009>, <private-use-E000>, ICU's
//     <private use area-E000> and <unassigned-0378>, ...), whatever kind it
//     claims, the value likewise;
//   - HANGUL SYLLABLE followed by the Jamo short names of a syllable.
//  The decoded character is written in the first positions of a window
//  within the escape (the letter; the hexadecimal digits; the 2 positions
//  before the Hangul syllable letters, and the first of them).
constexpr unsigned FastPathTrailingSpace = 8;

//  The kinds of algorithmic names (with hexadecimal codepoints) decoded by
//  the fast path: those for which no individually named character has a name
//  whose loose key is the kind's prefix followed by hexadecimal digits (e.g.
//  not the Egyptian hieroglyphs, with names such as EGYPTIAN HIEROGLYPH A001).
const std::vector<unsigned> & HexFastPathKinds();

//  The regular expressions of the fast paths.
re::RE * CapitalLetterNamePattern();
re::RE * SmallLetterNamePattern();
re::RE * HexNamePattern();
re::RE * HangulNamePattern();

//  The fast paths applied to a UTF-8 text (Basis, with ends: the '}' of the
//  candidate escapes, see NameEscapeCandidates): BasisOut, the text with the
//  decoded characters written in their windows; decodedStarts, the starts of
//  the escapes decoded; windows, the positions of the decoded characters.
//  regionStarts and regionFollows: as for NameEscapeCandidates.
void NameAnyFastPaths(PipelineBuilder & P, StreamSet * Basis, StreamSet * ends,
                      StreamSet * BasisOut, StreamSet * decodedStarts, StreamSet * windows,
                      StreamSet * regionStarts = nullptr, StreamSet * regionFollows = nullptr);

//  The decoder kernels of the fast paths.  Each copies the basis, with the
//  characters decoded written in the windows of the escapes that start at
//  starts (the matches of its pattern) and end at ends; windows marks the
//  positions written.
class LetterNameDecoder final : public pablo::PabloKernel {
public:
    LetterNameDecoder(LLVMTypeSystemInterface & ts, bool capital, StreamSet * Basis, StreamSet * starts,
                      StreamSet * ends, StreamSet * BasisOut, StreamSet * windows);
protected:
    void generatePabloMethod() override;
private:
    const bool mCapital;
};

class HexNameDecoder final : public pablo::PabloKernel {
public:
    HexNameDecoder(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * starts,
                   StreamSet * ends, StreamSet * BasisOut, StreamSet * windows);
protected:
    void generatePabloMethod() override;
};

class HangulNameDecoder final : public pablo::PabloKernel {
public:
    HangulNameDecoder(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * starts,
                      StreamSet * ends, StreamSet * BasisOut, StreamSet * windows);
protected:
    void generatePabloMethod() override;
};

//  The character named in an escape (the text between its braces), or -1.
//  A code point label (a name enclosed in '<' and '>', whitespace and '_'
//  ignored) is never looked up: '<', anything, '-', 4 to 6 hexadecimal digits,
//  '>' is the code point of the digits, whatever kind the label claims (the
//  Unicode Standard's <control-0009>, <private-use-E000>, <reserved-0378>, ICU's
//  <private use area-E000> and <unassigned-0378>, ...), and any other label
//  names no character.  Other names are, in this order:
//   - the Name property, the name aliases (Name_Alias: all of each
//     codepoint's, e.g. LINE FEED, LF, NEW LINE, END OF LINE, EOL), and the
//     ASCII letters, matched loosely (by LooseNameKey);
//   - the algorithmic names (an algorithmic name prefix with 4 to 6
//     hexadecimal digits, HANGUL SYLLABLE with Jamo short names), matched
//     loosely;
//   - failing these, any name ending with '-' then 4 to 6 hexadecimal digits
//     (and possibly whitespace), as the value: a loose reading of names in
//     algorithmic form.
//  A value beyond 10FFFF, or a surrogate, names no character.
int64_t NameAnyLookup(const std::string & name);

//  The longest escape (from the '\' to the '}') looked up by NameAnyLookup;
//  longer ones are left unchanged.
constexpr unsigned NameLookupLimit = 256;

//  The escapes of candidates other than those of fastStarts (decoded by the
//  fast paths), looked up (NameAnyLookup) and the characters found written
//  in their windows (the first positions of the escapes), as by the decoders
//  of the fast paths; decodedStarts marks the starts of these escapes.
class NameLookupDecoder final : public MultiBlockKernel {
public:
    NameLookupDecoder(LLVMTypeSystemInterface & ts, StreamSet * Basis, StreamSet * candidates, StreamSet * fastStarts,
                      StreamSet * BasisOut, StreamSet * windows, StreamSet * decodedStarts);
protected:
    void linkExternalMethods(KernelBuilder & b) override;
    void generateMultiBlockLogic(KernelBuilder & b, llvm::Value * const numOfStrides) override;
};

//  Name-Any on a UTF-8 text (Basis): Decoded, the text with the characters of
//  the escapes decoded written in their windows, and keep, the positions to
//  keep (the rest of those escapes deleted).  regionStarts and regionFollows:
//  as for NameEscapeCandidates.
void NameAnyPipeline(PipelineBuilder & P, StreamSet * Basis, StreamSet * Decoded, StreamSet * keep,
                     StreamSet * regionStarts = nullptr, StreamSet * regionFollows = nullptr);

//  The positions kept when the decoded escapes are deleted: all but those of
//  the escapes decoded (from decodedStarts to their ends), except their
//  windows.
class NameAnyKeep final : public pablo::PabloKernel {
public:
    NameAnyKeep(LLVMTypeSystemInterface & ts, StreamSet * decodedStarts, StreamSet * ends,
                StreamSet * windows, StreamSet * keep);
protected:
    void generatePabloMethod() override;
};

}
