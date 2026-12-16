/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <string>

namespace re {

class RE;

//  Printing an RE in the syntax of the Parabix regular expression parser (the
//  default PCRE-based syntax of icgrep), so that the text reparses to an
//  equivalent RE.  Printer_RE (re_printer.h) prints the AST for debugging; this
//  printer gives the pattern a user would write.
//
//  Covered: CC, String, Seq, Alt, Rep, Name, Start, End, Any and the
//  case-insensitive Group; anything else is a fatal error.  The structure is
//  printed as built (raw Seq and Alt nodes are not simplified), adding only the
//  groups that precedence requires.
//  - A Name marked as a grammar rule (Name::isGrammarRule) prints as
//    (?&ns:rule), or with inlineGrammarRules, as its definition.
//  - Any other Name prints as its definition (it must have one).
//  - Characters other than printable ASCII, the space included, print as
//    \x{HH}.  A CC of the byte alphabet prints its values in the same way
//    (the parser has no syntax for byte classes).
//  - The empty set (an empty Alt or CC) prints as [^\x{0}-\x{10FFFF}].
struct SyntaxPrinterOptions {
    bool inlineGrammarRules = false;
};

std::string printRegexSyntax(const RE * re, const SyntaxPrinterOptions & options = SyntaxPrinterOptions());

}
