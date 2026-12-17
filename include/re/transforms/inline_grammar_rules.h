/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

namespace re {

class RE;

//  Replaces each grammar rule (a Name marked Name::isGrammarRule, (?&ID:rule))
//  by its definition, the rules it uses replaced in turn.  The definition of a
//  rule is transformed once, and shared by all its uses (the RE stays a DAG).
//
//  Case-insensitive mode respects the grammar's own case folding
//  (doc/working/rfc-grammars.md, decision 5): within a case-insensitive Group
//  ((?i: or -i), a rule's definition is folded by ASCII case only (the
//  folding of ABNF, RFC 5234 §2.3; CCs keep their alphabet), and wrapped in a
//  (?-i: Group, so that resolveCaseInsensitiveMode does not add the Unicode
//  case partners (U+212A KELVIN SIGN for k, U+017F for s).  Outside such a
//  Group, a definition is as the grammar defines it.
//
//  Case-insensitive mode respects the grammar's own case folding
//  (doc/working/rfc-grammars.md, decision 5): within a case-insensitive Group
//  ((?i: or -i), a rule's definition is folded by ASCII case only (the
//  folding of ABNF, RFC 5234 §2.3; CCs keep their alphabet), and wrapped in a
//  (?-i: Group, so that resolveCaseInsensitiveMode does not add the Unicode
//  case partners (U+212A KELVIN SIGN for k, U+017F for s).  Outside such a
//  Group, a definition is as the grammar defines it.
//
//  The first of the passes: the later passes treat a Name as a leaf (a
//  property or an external stream), and some change a Name's definition in
//  place, which must not reach the grammar's Names, shared by every regular
//  expression of the process (doc/working/rfc-grammars.md, Integration).
RE * inlineGrammarRules(RE * re);

}
