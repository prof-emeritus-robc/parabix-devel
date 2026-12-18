/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <re/parse/parser.h>

//  PXRE (Parabix RE), the default syntax of icgrep and the other tools: the
//  syntax in the Perl style with the Unicode and Parabix extensions, matched
//  without backtracking (doc/pxre.md).  The parsing is that of RE_Parser;
//  PXRE drops the word-boundary escapes \< and \> of the GNU syntaxes.

namespace re {
    class PXRE_Parser : public RE_Parser {
    public:
        PXRE_Parser(const std::string & regular_expression) : RE_Parser(regular_expression) {
            mReSyntax = RE_Syntax::PXRE;
        }
    protected:
        virtual bool isSetEscapeChar(char c) override;
    };
}

