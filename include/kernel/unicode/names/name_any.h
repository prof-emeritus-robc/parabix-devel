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

}
