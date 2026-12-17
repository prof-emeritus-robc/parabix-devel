/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <map>
#include <memory>
#include <stdexcept>
#include <string>
#include <vector>

namespace re {
class RE;
class Name;
}

//  ABNF grammars (RFC 5234, with the %s and %i strings of RFC 7405) as named
//  regular expressions: each rule of a grammar becomes a re::Name, namespace the
//  grammar ID (RFC3986) and name the rule name as the grammar defines it,
//  marked as a grammar rule (Name::isGrammarRule; printed (?&RFC3986:URI)).
//  doc/working/rfc-grammars.md has the plan and its decisions.
//
//  Translation.
//  - The RE is built as written, with the raw constructors (Seq::Create,
//    Alt::Create, Rep::Create), as the regular expression parser builds its
//    ASTs: simplification is left to the regular expression passes.
//  - concatenation → Seq; / → Alt; n*m, *, n, [ ] → Rep; a rule reference → the
//    rule's Name.  =/ alternatives are added to the rule's Alt.
//  - %x41-5A → a CC; %x61.62 → a String (a Seq of CCs for octets).
//  - "abc" (and %i"abc") → a Seq of CCs, each letter with its two ASCII cases,
//    never a case-insensitive group (whose Unicode folding would add U+212A to
//    k); a string without letters is a String.  %s"abc" → a String.
//  - Terminals are CCs of the grammar's alphabet: Unicode codepoints, or bytes
//    (cc::Byte) for a grammar of octets (code units of the input in a pattern,
//    see re::inlineGrammarRules).
//  - A prose value <...> leaves its rule unavailable, unless it is repeated 0
//    times (path-empty = 0<pchar>, RFC 3986).
//
//  Every grammar implicitly uses the core rules of RFC 5234 Appendix B.1 (ALPHA,
//  DIGIT, CRLF, ...), as the rules of the grammar RFC5234, for any name the
//  grammar does not define itself (a grammar with the ID RFC5234 too: the
//  ABNF of ABNF in RFC 5234 §4 uses them).
//
//  Input is read loosely: a line whose first word (after any indentation) is a
//  rule name followed by = or =/ begins a rule, and other non-blank lines
//  continue the rule before them.  Comments (; to the end of the line) are
//  removed.  Rule names are case-insensitive.
//
//  Recursion (the strongly connected components of the references between
//  rules):
//  - A rule outside any cycle is defined by its body.
//  - A cycle whose rules are all right-linear (each reference into the cycle
//    is the last item of its alternative, or of an optional item there) is
//    solved by Arden's lemma (X = A X | B gives X = A* B), as is a cycle whose
//    rules are all left-linear (X = X A | B gives X = B A*).  Mutually
//    recursive rules are solved by elimination in order of definition; each
//    is then defined in terms of the rules of the cycle defined after it.
//  - Any other cycle (self-embedding recursion, such as RFC 5322's comment,
//    and cycles mixing left and right recursion) leaves its rules unavailable,
//    with the cycle as the reason.
//  A rule using an unavailable rule (its own or an imported one), or an
//  undefined name, is unavailable too; its reason names the rule it uses and
//  the root cause.

namespace re {
namespace abnf {

// The values of a grammar's terminals (doc/working/rfc-grammars.md, decision 6).
enum class TerminalAlphabet {Codepoints, Octets};

struct Rule {
    enum class Status {Direct, RightLinear, LeftLinear, Unavailable};
    // The rule name as first defined.
    std::string spelling;
    // The line of the first definition.
    unsigned line = 0;
    // As written, with the alternatives of =/ added.
    RE * body = nullptr;
    // (?&ID:spelling); defined unless the rule is Unavailable.
    Name * name = nullptr;
    Status status = Status::Unavailable;
    // Unavailable: why.
    std::string reason;
};

struct ParseError {
    unsigned line;
    std::string message;
};

// All the errors of a grammar, reported together.
class ParseErrors : public std::runtime_error {
public:
    explicit ParseErrors(std::vector<ParseError> errors);
    const std::vector<ParseError> & errors() const {return mErrors;}
private:
    std::vector<ParseError> mErrors;
};

class Grammar;

// A rule used from another grammar.
struct Import {
    const Grammar * grammar;
    const Rule * rule;
};

class Grammar {
public:
    // Parses and analyzes the ABNF text of the grammar named id (RFC3986).
    // imports: the rules used from other grammars, by lower-cased name.  A
    // name is looked for among the grammar's own rules, then the imports, then
    // the core rules.  An imported rule that the grammar defines by a prose
    // value alone is the rule imported (its body is the imported rule's Name);
    // one defined otherwise is an error.  Throws ParseErrors.
    static std::unique_ptr<Grammar> parse(const std::string & id, const std::string & text,
                                          TerminalAlphabet alphabet = TerminalAlphabet::Codepoints,
                                          const std::map<std::string, Import> & imports = {});
    // The core rules of RFC 5234 Appendix B.1, as the grammar RFC5234.
    static const Grammar & coreRules(TerminalAlphabet alphabet);
    static const char * const CoreID;

    const std::string & id() const {return mID;}
    TerminalAlphabet alphabet() const {return mAlphabet;}
    // The rules, in order of first definition.
    const std::vector<std::unique_ptr<Rule>> & rules() const {return mRules;}
    // The rule of that name (any case), or nullptr.
    const Rule * lookup(const std::string & ruleName) const;
    // ID:spelling.
    std::string fullName(const Rule & rule) const {return mID + ":" + rule.spelling;}

private:
    Grammar(const std::string & id, TerminalAlphabet alphabet) : mID(id), mAlphabet(alphabet) {}
    friend class GrammarParser;
    // core: the grammar of the core rules, or nullptr for the core rules themselves.
    static std::unique_ptr<Grammar> build(const std::string & id, const std::string & text, TerminalAlphabet alphabet,
                                          const Grammar * core, const std::map<std::string, Import> & imports);
    // Sets the definitions of the rules, or their reasons (abnf_analysis.cpp).
    void analyze();

    const std::string mID;
    const TerminalAlphabet mAlphabet;
    const Grammar * mCore = nullptr;
    std::map<std::string, Import> mImports;
    // The Names of the imported rules used, with their rules.
    std::map<const Name *, Import> mImported;
    std::vector<std::unique_ptr<Rule>> mRules;
    std::map<std::string, Rule *> mIndex;          // lower-cased name -> rule
    // Names used but defined neither here nor in the core rules: lower-cased
    // name -> its Name (with the spelling of its first use).
    std::map<std::string, Name *> mUndefined;
    // The Names standing for prose values.
    std::vector<Name *> mProse;
};

}
}
