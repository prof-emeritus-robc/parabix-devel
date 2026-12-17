/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/abnf/abnf_grammar.h>

#include <re/adt/adt.h>
#include <re/alphabet/alphabet.h>
#include <llvm/Support/Casting.h>
#include <algorithm>
#include <cctype>
#include <sstream>

namespace re {
namespace abnf {

const char * const Grammar::CoreID = "RFC5234";

ParseErrors::ParseErrors(std::vector<ParseError> errors)
: std::runtime_error(errors.empty() ? "ABNF parse errors" :
                     "line " + std::to_string(errors.front().line) + ": " + errors.front().message)
, mErrors(std::move(errors)) {}

const Rule * Grammar::lookup(const std::string & ruleName) const {
    std::string key(ruleName);
    std::transform(key.begin(), key.end(), key.begin(), [](unsigned char c) {return std::tolower(c);});
    const auto f = mIndex.find(key);
    return f == mIndex.end() ? nullptr : f->second;
}

namespace {

//  RFC 5234 Appendix B.1.
const char * const CoreRulesText = R"(
ALPHA          =  %x41-5A / %x61-7A   ; A-Z / a-z
BIT            =  "0" / "1"
CHAR           =  %x01-7F
CR             =  %x0D
CRLF           =  CR LF
CTL            =  %x00-1F / %x7F
DIGIT          =  %x30-39
DQUOTE         =  %x22
HEXDIG         =  DIGIT / "A" / "B" / "C" / "D" / "E" / "F"
HTAB           =  %x09
LF             =  %x0A
LWSP           =  *(WSP / CRLF WSP)
OCTET          =  %x00-FF
SP             =  %x20
VCHAR          =  %x21-7E
WSP            =  SP / HTAB
)";

std::string lowerCase(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {return std::tolower(c);});
    return s;
}

bool isRuleNameChar(const char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '-';
}

bool isWhitespace(const char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '\f' || c == '\v';
}

// The line without its comment (a ; outside a quoted string or prose value).
std::string removeComment(const std::string & line) {
    char closing = 0;
    for (size_t i = 0; i < line.size(); ++i) {
        const char c = line[i];
        if (closing) {
            if (c == closing) closing = 0;
        } else if (c == '"') {
            closing = '"';
        } else if (c == '<') {
            closing = '>';
        } else if (c == ';') {
            return line.substr(0, i);
        }
    }
    return line;
}

// The text of one rule definition: its name, = or =/, and the elements (the
// rest of the first line and the lines continuing it).
struct RuleText {
    unsigned line;
    std::string name;
    bool incremental;
    std::string elements;
};

struct Failure {
    size_t pos;
    std::string message;
};

}

class GrammarParser {
public:
    GrammarParser(Grammar & g) : mGrammar(g) {}
    void parse(const std::string & text);
private:
    std::vector<RuleText> splitRules(const std::string & text);
    Name * reference(const std::string & spelling);
    // The elements of one rule, from mText.
    RE * parseAlternation();
    RE * parseConcatenation();
    RE * parseRepetition();
    RE * parseElement();
    RE * parseCharVal(bool caseSensitive);
    RE * parseNumVal();
    codepoint_t parseNumber(unsigned base);
    [[noreturn]] void fail(const std::string & message) {throw Failure{mPos, message};}
    bool more() const {return mPos < mText->size();}
    char peek() const {return more() ? (*mText)[mPos] : 0;}
    void skipWhitespace() {while (more() && isWhitespace(peek())) ++mPos;}
    CC * makeTerminal(codepoint_t lo, codepoint_t hi);
    RE * makeLiteral(const std::vector<codepoint_t> & values);

    Grammar & mGrammar;
    std::vector<ParseError> mErrors;
    const std::string * mText = nullptr;
    size_t mPos = 0;
};

std::vector<RuleText> GrammarParser::splitRules(const std::string & text) {
    std::vector<RuleText> rules;
    std::istringstream in(text);
    std::string line;
    unsigned lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        line = removeComment(line);
        size_t i = 0;
        while (i < line.size() && isWhitespace(line[i])) ++i;
        if (i == line.size()) {
            if (!rules.empty()) rules.back().elements += '\n';
            continue;
        }
        //  A rule name, then = or =/, begins a rule.
        size_t j = i;
        if (std::isalpha(static_cast<unsigned char>(line[j]))) {
            while (j < line.size() && isRuleNameChar(line[j])) ++j;
            size_t k = j;
            while (k < line.size() && isWhitespace(line[k])) ++k;
            if (k < line.size() && line[k] == '=') {
                const bool incremental = (k + 1 < line.size() && line[k + 1] == '/');
                rules.push_back(RuleText{lineNo, line.substr(i, j - i), incremental,
                                         line.substr(k + (incremental ? 2 : 1))});
                continue;
            }
        }
        if (rules.empty()) {
            mErrors.push_back(ParseError{lineNo, "text before the first rule: " + line.substr(i)});
        } else {
            rules.back().elements += '\n' + line;
        }
    }
    return rules;
}

Name * GrammarParser::reference(const std::string & spelling) {
    const std::string key = lowerCase(spelling);
    const auto f = mGrammar.mIndex.find(key);
    if (f != mGrammar.mIndex.end()) return f->second->name;
    const auto i = mGrammar.mImports.find(key);
    if (i != mGrammar.mImports.end()) {
        mGrammar.mImported.emplace(i->second.rule->name, i->second);
        return i->second.rule->name;
    }
    if (mGrammar.mCore) {
        if (const Rule * core = mGrammar.mCore->lookup(key)) return core->name;
    }
    const auto u = mGrammar.mUndefined.find(key);
    if (u != mGrammar.mUndefined.end()) return u->second;
    Name * const n = makeName(mGrammar.mID, spelling, nullptr);
    n->setGrammarRule();
    mGrammar.mUndefined.emplace(key, n);
    return n;
}

CC * GrammarParser::makeTerminal(const codepoint_t lo, const codepoint_t hi) {
    if (mGrammar.mAlphabet == TerminalAlphabet::Octets) return makeByte(lo, hi);
    return makeCC(lo, hi);
}

RE * GrammarParser::makeLiteral(const std::vector<codepoint_t> & values) {
    if (values.size() == 1) return makeTerminal(values[0], values[0]);
    if (mGrammar.mAlphabet == TerminalAlphabet::Octets) {
        std::vector<RE *> items;
        for (const codepoint_t v : values) items.push_back(makeByte(v));
        return Seq::Create(items.begin(), items.end());
    }
    return makeString(std::u32string(values.begin(), values.end()));
}

RE * GrammarParser::parseAlternation() {
    std::vector<RE *> alternatives;
    alternatives.push_back(parseConcatenation());
    for (;;) {
        skipWhitespace();
        if (peek() != '/') break;
        ++mPos;
        alternatives.push_back(parseConcatenation());
    }
    if (alternatives.size() == 1) return alternatives.front();
    return Alt::Create(alternatives.begin(), alternatives.end());
}

RE * GrammarParser::parseConcatenation() {
    std::vector<RE *> items;
    for (;;) {
        skipWhitespace();
        const char c = peek();
        if (c == 0 || c == '/' || c == ')' || c == ']') break;
        items.push_back(parseRepetition());
    }
    if (items.empty()) fail("an element is missing");
    if (items.size() == 1) return items.front();
    return Seq::Create(items.begin(), items.end());
}

RE * GrammarParser::parseRepetition() {
    const size_t start = mPos;
    auto digits = [this](int & value) {
        const size_t begin = mPos;
        long n = 0;
        while (std::isdigit(static_cast<unsigned char>(peek()))) {
            n = n * 10 + (peek() - '0');
            if (n > 1000000) fail("repetition count too large");
            ++mPos;
        }
        value = static_cast<int>(n);
        return mPos > begin;
    };
    int lb = 1, ub = 1;
    int n = 0;
    const bool hasLB = digits(n);
    if (peek() == '*') {
        ++mPos;
        lb = hasLB ? n : 0;
        int m = 0;
        ub = digits(m) ? m : Rep::UNBOUNDED_REP;
        if (ub != Rep::UNBOUNDED_REP && ub < lb) {
            mPos = start;
            fail("repetition " + std::to_string(lb) + "*" + std::to_string(ub) + ": the minimum exceeds the maximum");
        }
    } else if (hasLB) {
        lb = ub = n;
    }
    if (isWhitespace(peek()) && mPos > start) fail("whitespace between a repetition count and its element");
    RE * const e = parseElement();
    if (lb == 1 && ub == 1) return e;
    return Rep::Create(e, lb, ub);
}

RE * GrammarParser::parseElement() {
    const char c = peek();
    if (std::isalpha(static_cast<unsigned char>(c))) {
        const size_t begin = mPos;
        while (more() && isRuleNameChar(peek())) ++mPos;
        return reference(mText->substr(begin, mPos - begin));
    }
    switch (c) {
    case '(': {
        ++mPos;
        RE * const r = parseAlternation();
        skipWhitespace();
        if (peek() != ')') fail("missing )");
        ++mPos;
        return r;
    }
    case '[': {
        ++mPos;
        RE * const r = parseAlternation();
        skipWhitespace();
        if (peek() != ']') fail("missing ]");
        ++mPos;
        return Rep::Create(r, 0, 1);
    }
    case '"':
        return parseCharVal(false);
    case '%': {
        const char k = (mPos + 1 < mText->size()) ? std::tolower(static_cast<unsigned char>((*mText)[mPos + 1])) : 0;
        const char q = (mPos + 2 < mText->size()) ? (*mText)[mPos + 2] : 0;
        if ((k == 's' || k == 'i') && q == '"') {
            mPos += 2;
            return parseCharVal(k == 's');
        }
        return parseNumVal();
    }
    case '<': {
        const size_t begin = mPos;
        const size_t end = mText->find('>', begin);
        if (end == std::string::npos) fail("prose value without >");
        mPos = end + 1;
        Name * const prose = makeName("abnf-prose", mText->substr(begin, mPos - begin), nullptr);
        mGrammar.mProse.push_back(prose);
        return prose;
    }
    case 0:
        fail("an element is missing");
    default:
        fail(std::string("unexpected character ") + c);
    }
}

RE * GrammarParser::parseCharVal(const bool caseSensitive) {
    ++mPos;     // the opening quote
    std::vector<codepoint_t> values;
    for (;;) {
        if (!more() || peek() == '\n') fail("quoted string without its closing quote");
        const char c = peek();
        ++mPos;
        if (c == '"') break;
        if (static_cast<unsigned char>(c) < 0x20 || static_cast<unsigned char>(c) > 0x7E) {
            fail("a quoted string has only the characters %x20-7E");
        }
        values.push_back(static_cast<unsigned char>(c));
    }
    if (values.empty()) return Seq::Create();
    const bool letters = std::any_of(values.begin(), values.end(), [](codepoint_t v) {return std::isalpha(v);});
    if (caseSensitive || !letters) return makeLiteral(values);
    const cc::Alphabet * const a = (mGrammar.mAlphabet == TerminalAlphabet::Octets)
        ? static_cast<const cc::Alphabet *>(&cc::Byte) : static_cast<const cc::Alphabet *>(&cc::Unicode);
    std::vector<RE *> items;
    for (const codepoint_t v : values) {
        if (std::isalpha(v)) {
            const codepoint_t upper = std::toupper(v), lower = std::tolower(v);
            items.push_back(makeCC({{upper, upper}, {lower, lower}}, a));
        } else {
            items.push_back(makeTerminal(v, v));
        }
    }
    if (items.size() == 1) return items.front();
    return Seq::Create(items.begin(), items.end());
}

codepoint_t GrammarParser::parseNumber(const unsigned base) {
    const size_t begin = mPos;
    uint64_t v = 0;
    for (;;) {
        const int c = std::tolower(static_cast<unsigned char>(peek()));
        unsigned d;
        if (c >= '0' && c <= '9') d = c - '0';
        else if (c >= 'a' && c <= 'f') d = c - 'a' + 10;
        else break;
        if (d >= base) break;
        v = v * base + d;
        if (v > 0x10FFFF) fail("value too large");
        ++mPos;
    }
    if (mPos == begin) fail("a number is missing");
    const codepoint_t max = (mGrammar.mAlphabet == TerminalAlphabet::Octets) ? 0xFF : 0x10FFFF;
    if (v > max) {
        mPos = begin;
        fail("value above the grammar's alphabet (octets)");
    }
    return static_cast<codepoint_t>(v);
}

RE * GrammarParser::parseNumVal() {
    ++mPos;     // %
    unsigned base;
    switch (std::tolower(static_cast<unsigned char>(peek()))) {
        case 'b': base = 2; break;
        case 'd': base = 10; break;
        case 'x': base = 16; break;
        default: fail("% must be followed by b, d, x, s\" or i\"");
    }
    ++mPos;
    const codepoint_t first = parseNumber(base);
    if (peek() == '-') {
        ++mPos;
        const size_t at = mPos;
        const codepoint_t last = parseNumber(base);
        if (last < first) {
            mPos = at;
            fail("range with its end before its start");
        }
        return makeTerminal(first, last);
    }
    std::vector<codepoint_t> values{first};
    while (peek() == '.') {
        ++mPos;
        values.push_back(parseNumber(base));
    }
    return makeLiteral(values);
}

void GrammarParser::parse(const std::string & text) {
    std::vector<RuleText> texts = splitRules(text);
    //  The Names of the rules defined, with the spelling of their first definition.
    for (const RuleText & t : texts) {
        const std::string key = lowerCase(t.name);
        if (mGrammar.mIndex.count(key)) continue;
        auto rule = std::make_unique<Rule>();
        rule->spelling = t.name;
        rule->line = t.line;
        rule->name = makeName(mGrammar.mID, t.name, nullptr);
        rule->name->setGrammarRule();
        mGrammar.mIndex.emplace(key, rule.get());
        mGrammar.mRules.push_back(std::move(rule));
    }
    std::map<Rule *, std::vector<RE *>> alternatives;
    std::map<Rule *, unsigned> defined;     // rule -> line of its = definition
    for (const RuleText & t : texts) {
        Rule * const rule = mGrammar.mIndex.at(lowerCase(t.name));
        if (!t.incremental) {
            const auto f = defined.find(rule);
            if (f != defined.end()) {
                mErrors.push_back(ParseError{t.line, "rule " + t.name + " defined again (first on line " +
                                             std::to_string(f->second) + "); use =/ to add alternatives"});
                continue;
            }
            defined.emplace(rule, t.line);
        }
        mText = &t.elements;
        mPos = 0;
        try {
            RE * const r = parseAlternation();
            skipWhitespace();
            if (more()) fail(std::string("unexpected character ") + peek());
            //  The alternatives of =/ are added to those of the rule, before or after it.
            std::vector<RE *> & alts = alternatives[rule];
            auto add = [&alts](RE * a) {
                if (const Alt * alt = llvm::dyn_cast<Alt>(a)) alts.insert(alts.end(), alt->begin(), alt->end());
                else alts.push_back(a);
            };
            if (t.incremental) {
                add(r);
            } else {
                std::vector<RE *> incremental(std::move(alts));
                alts.clear();
                add(r);
                alts.insert(alts.end(), incremental.begin(), incremental.end());
            }
        } catch (const Failure & f) {
            const unsigned line = t.line + std::count(t.elements.begin(), t.elements.begin() + std::min(f.pos, t.elements.size()), '\n');
            mErrors.push_back(ParseError{line, t.name + ": " + f.message});
        }
    }
    if (!mErrors.empty()) {
        std::stable_sort(mErrors.begin(), mErrors.end(), [](const ParseError & a, const ParseError & b) {return a.line < b.line;});
        throw ParseErrors(std::move(mErrors));
    }
    for (auto & rule : mGrammar.mRules) {
        std::vector<RE *> & alts = alternatives[rule.get()];
        rule->body = (alts.size() == 1) ? alts.front() : Alt::Create(alts.begin(), alts.end());
        //  An imported rule that the grammar defines by a prose value alone
        //  (port = <port, see [URI], Section 3.2.3>, RFC 9110) is the rule
        //  imported; one that it defines in ABNF is an error.
        const auto i = mGrammar.mImports.find(lowerCase(rule->spelling));
        if (i == mGrammar.mImports.end()) continue;
        const Name * const prose = llvm::dyn_cast<Name>(rule->body);
        if (prose == nullptr || prose->getNamespace() != "abnf-prose") {
            mErrors.push_back(ParseError{rule->line, "rule " + rule->spelling + " is imported (from " +
                                         i->second.grammar->id() + "), but defined here other than by a prose value"});
            continue;
        }
        rule->body = i->second.rule->name;
        mGrammar.mImported.emplace(i->second.rule->name, i->second);
    }
    if (!mErrors.empty()) throw ParseErrors(std::move(mErrors));
}

std::unique_ptr<Grammar> Grammar::build(const std::string & id, const std::string & text, const TerminalAlphabet alphabet,
                                        const Grammar * core, const std::map<std::string, Import> & imports) {
    std::unique_ptr<Grammar> g(new Grammar(id, alphabet));
    g->mCore = core;
    g->mImports = imports;
    GrammarParser(*g).parse(text);
    g->analyze();
    return g;
}

std::unique_ptr<Grammar> Grammar::parse(const std::string & id, const std::string & text, const TerminalAlphabet alphabet,
                                        const std::map<std::string, Import> & imports) {
    return build(id, text, alphabet, &coreRules(alphabet), imports);
}

const Grammar & Grammar::coreRules(const TerminalAlphabet alphabet) {
    //  (One instance per alphabet; their Names share the namespace RFC5234.)
    static const std::unique_ptr<Grammar> codepoints = build(CoreID, CoreRulesText, TerminalAlphabet::Codepoints, nullptr, {});
    static const std::unique_ptr<Grammar> octets = build(CoreID, CoreRulesText, TerminalAlphabet::Octets, nullptr, {});
    return alphabet == TerminalAlphabet::Octets ? *octets : *codepoints;
}

}
}
