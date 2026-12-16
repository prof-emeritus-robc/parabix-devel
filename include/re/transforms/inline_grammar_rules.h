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
//  The first of the passes: the later passes treat a Name as a leaf (a
//  property or an external stream), and some change a Name's definition in
//  place, which must not reach the grammar's Names, shared by every regular
//  expression of the process (doc/working/rfc-grammars.md, Integration).
RE * inlineGrammarRules(RE * re);

}
