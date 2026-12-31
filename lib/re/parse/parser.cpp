/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/parse/parser.h>
#include <re/adt/set_with_strings.h>
#include <ucd/data/string_properties.h>
#include <re/abnf/abnf_registry.h>

#include <climits>
#include <sstream>
#include <string>
#include <algorithm>
#include <iostream>
#include <llvm/Support/Casting.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/raw_ostream.h>
#include <re/parse/parser_helper.h>
#include <re/parse/PXRE_parser.h>
#include <re/parse/ERE_parser.h>
#include <re/parse/BRE_parser.h>
#include <re/parse/GLOB_parser.h>
#include <re/parse/Prosite_parser.h>
#include <re/parse/fixed_string_parser.h>
#include <re/adt/adt.h>
#include <re/adt/re_utility.h>
#include <re/toolchain/toolchain.h>
#include <ucd/core/unicode_set.h>
#include <ucd/data/RadicalSets.h>
#include <ucd/data/PropertyObjects.h>

using namespace llvm;

namespace re {


RE * RE_Parser::parse(const std::string & regular_expression, ModeFlagSet initialFlags, RE_Syntax syntax, bool ByteMode) {

    std::unique_ptr<RE_Parser> parser = nullptr;
    switch (syntax) {
        case RE_Syntax::PXRE:
            parser = std::make_unique<PXRE_Parser>(regular_expression);
            break;
        case RE_Syntax::ERE:
            parser = std::make_unique<ERE_Parser>(regular_expression);
            break;
        case RE_Syntax::BRE:
            parser = std::make_unique<BRE_Parser>(regular_expression);
            break;
        case RE_Syntax::FileGLOB:
            parser = std::make_unique<FileGLOB_Parser>(regular_expression);
            break;
        case RE_Syntax::GrepGLOB:
            parser = std::make_unique<FileGLOB_Parser>(regular_expression, GLOB_kind::Grep);
            break;
        case RE_Syntax::GitGLOB:
            parser = std::make_unique<FileGLOB_Parser>(regular_expression, GLOB_kind::GIT);
            break;
        case RE_Syntax ::PROSITE:
            parser = std::make_unique<RE_Parser_PROSITE>(regular_expression);
            break;
        default:
            parser = std::make_unique<FixedStringParser>(regular_expression);
            break;
    }
    parser->fByteMode = ByteMode;
    parser->fModeFlagSet = initialFlags;
    // (-i applies to search patterns, not to the file name patterns of
    // --include/--exclude and .gitignore files.)
    parser->fIgnoreCase = re::IgnoreCaseFlag && (syntax != RE_Syntax::GrepGLOB) && (syntax != RE_Syntax::GitGLOB);
    if (parser->fIgnoreCase) {
        // parse_RE wraps the result in a case-insensitive group; the mode flag
        // must agree so that (?-i) and (?-i:...) register as changes.
        parser->fModeFlagSet |= CASE_INSENSITIVE_MODE_FLAG;
    }
    parser->mGroupsOpen = 0;
    parser->fNested = false;
    parser->mCaptureGroupCount = 0;
    RE * re = parser->parse_RE();
    if (re == nullptr) {
        parser->ParseFailure("An unexpected parsing error occurred!");
    }
    if (((syntax == RE_Syntax::PXRE) || (syntax == RE_Syntax::ERE)) && parser->mCursor.more()) {
        // parse_seq stops at a quantifier with nothing before it to repeat
        // (at the start of the expression or of an alternative).  In PXRE
        // the quantifier characters, { included, never stand for themselves
        // unescaped (doc/pxre.md §3.1); in ERE, where POSIX leaves such a
        // quantifier undefined, it is an error too (§2).  (BRE takes it as
        // the character, in BRE_Parser::parse_seq.)
        const char c = *parser->mCursor;
        parser->ParseFailure(std::string("Quantifier ") + c + " has nothing to repeat; write \\" + c + " for the character " + c + ".");
    }
    return re;
}

RE * RE_Parser::parse_atomic_group() {
    mAtomicDepth++;
    RE * const r = parse_alt();
    mAtomicDepth--;
    return makeGroup(Group::Mode::Atomic, r);
}

RE * RE_Parser::createAlt(const std::vector<RE *> & alt) const {
    if (mAtomicDepth > 0) return Alt::CreateOrdered(alt.begin(), alt.end());
    return Alt::Create(alt.begin(), alt.end());
}

RE * RE_Parser::parse_branch_reset_group() {
    const unsigned base = mCaptureGroupCount;
    unsigned greatest = base;
    mBranchResetDepth++;
    std::vector<RE *> alt;
    do {
        mCaptureGroupCount = base;
        alt.push_back(parse_seq());
        greatest = std::max(greatest, mCaptureGroupCount);
    }
    while (accept('|'));
    mBranchResetDepth--;
    mCaptureGroupCount = greatest;
    return createAlt(alt);
}

RE * RE_Parser::parse_RE() {
    RE * top_level_result = parse_alt();
    if (fIgnoreCase) {
        top_level_result =
            Group::Create(Group::Mode::CaseInsensitiveMode, top_level_result, Group::Sense::On);
    }
    return top_level_result;
}

RE * RE_Parser::parse_alt() {
    std::vector<RE *> alt;
    do {
        alt.push_back(parse_seq());
    }
    while (accept('|'));
    return createAlt(alt);
}
    
RE * RE_Parser::parse_seq() {
    std::vector<RE *> seq;
    if (!mCursor.more() || (*mCursor == '|') || ((mGroupsOpen > 0) && (*mCursor == ')'))) return Seq::Create();
    for (;;) {
        RE * re = parse_next_item();
        if (re == nullptr) {
            break;
        }
        re = extend_item(re);
        seq.push_back(re);
    }
    return createSeq(seq);
}

void RE_Parser::skip_ignorable() {
    if ((fModeFlagSet & IGNORE_SPACE_MODE_FLAG) == 0) return;
    while (mCursor.more()) {
        const char c = *mCursor;
        if ((c == ' ') || (c == '\t') || (c == '\n') || (c == '\r') || (c == '\f') || (c == '\v')) {
            ++mCursor;
        } else if (c == '#') {
            while (mCursor.more() && (*mCursor != '\n')) ++mCursor;
        } else {
            break;
        }
    }
}

RE * RE_Parser::parse_next_item(std::string break_chars) {
    skip_ignorable();
    if (mCursor.noMore() || atany(break_chars)) return nullptr;
    else if (((mGroupsOpen > 0) && at(')')) || (fNested && at('}'))) return nullptr;
    else if (accept('^')) return Start::Create();
    else if (accept('$')) return End::Create();
    else if (accept('.')) return Any::Create();
    else if (accept('(')) return parse_group();
    else if (accept('[')) return parse_extended_bracket_expression();
    else if (accept('\\')) return parse_escaped();
    else {
        auto cp = parse_literal_codepoint();
        auto radicalSet = UCD::getRadicalSet(cp);
        if (radicalSet == nullptr) return CC::Create(cp);
        return CC::Create(*radicalSet);
    }
}

RE * RE_Parser::parse_next_item() {
    return parse_next_item("*?+{|");
}

RE * RE_Parser::parse_mode_group(bool & closing_paren_parsed) {
    const ModeFlagSet savedModeFlagSet = fModeFlagSet;
    while (mCursor.more() && !atany(":)")) {
        bool negateMode = accept('-');
        ModeFlagType modeBit;
        switch (*mCursor) {
            case 'i': modeBit = CASE_INSENSITIVE_MODE_FLAG; break;
            case 'g': modeBit = GRAPHEME_CLUSTER_MODE; break;
            case 'K': modeBit = COMPATIBLE_EQUIVALENCE_MODE; break;
            case 'm': modeBit = MULTILINE_MODE_FLAG; break;
                //case 's': modeBit = DOTALL_MODE_FLAG; break;
            case 'x': modeBit = IGNORE_SPACE_MODE_FLAG; break;
            case 'd': modeBit = UNIX_LINES_MODE_FLAG; break;
            default: ParseFailure("Unsupported mode flag.");
        }
        ++mCursor;
        if (negateMode) {
            fModeFlagSet &= ~modeBit;
            negateMode = false;  // for next flag
        } else {
            fModeFlagSet |= modeBit;
        }
    }
    if (accept(':')) {
        RE * group_expr = parse_alt();
        auto changed = fModeFlagSet ^ savedModeFlagSet;
        if ((changed & CASE_INSENSITIVE_MODE_FLAG) != 0) {
            group_expr = Group::Create(Group::Mode::CaseInsensitiveMode, group_expr,
                                   (fModeFlagSet & CASE_INSENSITIVE_MODE_FLAG) == 0 ? Group::Sense::Off : Group::Sense::On);
        }
        if ((changed & GRAPHEME_CLUSTER_MODE) != 0) {
            group_expr = Group::Create(Group::Mode::GraphemeMode, group_expr,
                                   (fModeFlagSet & GRAPHEME_CLUSTER_MODE) == 0 ? Group::Sense::Off : Group::Sense::On);
        }
        if ((changed & COMPATIBLE_EQUIVALENCE_MODE) != 0) {
            group_expr = Group::Create(Group::Mode::CompatibilityMode, group_expr,
                                   (fModeFlagSet & COMPATIBLE_EQUIVALENCE_MODE) == 0 ? Group::Sense::Off : Group::Sense::On);
        }
        fModeFlagSet = savedModeFlagSet;
        closing_paren_parsed = false;
        return group_expr;
    } else {  // if *_cursor == ')'
        require(')');
        closing_paren_parsed = true;
        auto changed = fModeFlagSet ^ savedModeFlagSet;
        if ((changed & (CASE_INSENSITIVE_MODE_FLAG|GRAPHEME_CLUSTER_MODE|COMPATIBLE_EQUIVALENCE_MODE)) != 0) {
            RE * group_expr = parse_seq();
            if ((changed & CASE_INSENSITIVE_MODE_FLAG) != 0) {
                group_expr = Group::Create(Group::Mode::CaseInsensitiveMode, group_expr,
                                       (fModeFlagSet & CASE_INSENSITIVE_MODE_FLAG) == 0 ? Group::Sense::Off : Group::Sense::On);
            }
            if ((changed & GRAPHEME_CLUSTER_MODE) != 0) {
                group_expr = Group::Create(Group::Mode::GraphemeMode, group_expr,
                                       (fModeFlagSet & GRAPHEME_CLUSTER_MODE) == 0 ? Group::Sense::Off : Group::Sense::On);
            }
            if ((changed & COMPATIBLE_EQUIVALENCE_MODE) != 0) {
                group_expr = Group::Create(Group::Mode::CompatibilityMode, group_expr,
                                       (fModeFlagSet & COMPATIBLE_EQUIVALENCE_MODE) == 0 ? Group::Sense::Off : Group::Sense::On);
            }
            return group_expr;
        }
        else return Seq::Create();
    }

}

// Parse some kind of parenthesized group.  Input precondition: mCursor
// after the (
RE * RE_Parser::parse_group() {
    mGroupsOpen++;
    RE * group_expr = nullptr;
    if (accept('?')) {
        if (accept('#')) {
            while (mCursor.more() && !at(')')) ++mCursor;
            group_expr = Seq::Create();
        } else if (accept(':')) { // Non-capturing paren
            group_expr = parse_alt();
        } else if (accept('=')) { // positive look ahead
            group_expr = Assertion::Create(parse_lookaround_body(),
                                           Assertion::Kind::LookAhead,
                                           Assertion::Sense::Positive);
        } else if (accept('!')) { // negative look ahead
            group_expr = Assertion::Create(parse_lookaround_body(),
                                           Assertion::Kind::LookAhead,
                                           Assertion::Sense::Negative);
        } else if (accept("<=")) { // positive look behind
            group_expr = Assertion::Create(parse_lookaround_body(),
                                           Assertion::Kind::LookBehind,
                                           Assertion::Sense::Positive);
        } else if (accept("<!")) { // negative look behind
            group_expr = Assertion::Create(parse_lookaround_body(),
                                           Assertion::Kind::LookBehind,
                                           Assertion::Sense::Negative);
        } else if (accept('>')) {
            group_expr = parse_atomic_group();
        } else if (accept('|')) {
            group_expr = parse_branch_reset_group();
        } else if (accept('&')) {
            group_expr = parse_grammar_rule();
        } else if (atany("-dimsxgK")) { // mode switches
            bool closing_paren_parsed;
            group_expr = parse_mode_group(closing_paren_parsed);
            if (closing_paren_parsed) {
                mGroupsOpen--;
                return group_expr;
            }
        } else {
            ParseFailure("Illegal (? syntax.");
        }
    } else { // Capturing paren group.
        group_expr = parse_capture_body();
    }
    require(')');
    mGroupsOpen--;
    return group_expr;
}
    
RE * RE_Parser::parse_grammar_rule() {
    auto isIDChar = [](char c) {return std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.';};
    const auto begin = mCursor.pos();
    while (mCursor.more() && isIDChar(*mCursor)) ++mCursor;
    const std::string id(begin, mCursor.pos());
    if (id.empty() || !accept(':')) {
        ParseFailure("A grammar rule is written (?&ID:rule), e.g. (?&RFC3986:URI); (?&name) is not supported.");
    }
    const auto ruleBegin = mCursor.pos();
    while (mCursor.more() && (std::isalnum(static_cast<unsigned char>(*mCursor)) || *mCursor == '-')) ++mCursor;
    const std::string ruleName(ruleBegin, mCursor.pos());
    if (ruleName.empty()) ParseFailure("A grammar rule name is missing in (?&" + id + ":).");
    abnf::GrammarRegistry & registry = abnf::GrammarRegistry::global();
    const abnf::Grammar * grammar = nullptr;
    try {
        grammar = registry.grammar(id);
    } catch (const abnf::GrammarError & e) {
        ParseFailure(std::string("Grammar ") + e.what());
    }
    if (grammar == nullptr) {
        ParseFailure("Unknown grammar " + id + " in (?&" + id + ":" + ruleName + ")" +
                     (registry.directory().empty() ? std::string(" (no grammar directory)") : " (grammar directory " + registry.directory() + ")"));
    }
    const abnf::Rule * rule = grammar->lookup(ruleName);
    if (rule == nullptr) ParseFailure("No rule " + ruleName + " in the grammar " + grammar->id() + ".");
    if (rule->status == abnf::Rule::Status::Unavailable) {
        ParseFailure("The rule " + grammar->fullName(*rule) + " is unavailable: " + rule->reason + ".");
    }
    return rule->name;
}

RE * RE_Parser::parse_lookaround_body() {
    mLookaroundScopes.push_back(++mLookaroundCount);
    const unsigned atomicDepth = mAtomicDepth;
    mAtomicDepth = 0;
    RE * const asserted = parse_alt();
    mAtomicDepth = atomicDepth;
    mLookaroundScopes.pop_back();
    return asserted;
}

RE * RE_Parser::parse_capture_body() {
    // (Numbered by its opening parenthesis, as in PCRE and POSIX: before the
    // captures within it.)
    mCaptureGroupCount++;
    std::string captureName = "\\" + std::to_string(mCaptureGroupCount);
    RE * captured = parse_alt();
    Capture * capture  = Capture::Create(captureName, captured);
    mCaptureMap.emplace(captureName, std::make_pair(capture, 0));
    mCaptureScopes.emplace(captureName, mLookaroundScopes.back());
    if (mBranchResetDepth > 0) mBranchResetCaptures.insert(captureName);
    return capture;
}
    
Reference * RE_Parser::parse_back_reference() {
    mCursor++;
    std::string backref = std::string(mCursor.pos()-2, mCursor.pos());
    if (mBranchResetCaptures.count(backref)) {
        ParseFailure("Back reference " + backref + " to a capture of a branch reset group is not supported.");
    }
    auto f = mCaptureMap.find(backref);
    if (f != mCaptureMap.end()) {
        const unsigned scope = mCaptureScopes[backref];
        if (scope != mLookaroundScopes.back()) {
            const bool enclosing = std::find(mLookaroundScopes.begin(), mLookaroundScopes.end(), scope) != mLookaroundScopes.end();
            ParseFailure("Back reference " + backref + (enclosing ? " within a lookaround to a capture outside it is not supported."
                                                                  : " to a capture within a lookaround is not supported from outside it."));
        }
        Capture * captured = f->second.first;
        unsigned instanceCount = f->second.second;
        //llvm::errs() << "instanceCount:" << instanceCount << "\n";
        Reference * ref = Reference::Create(backref, captured, instanceCount);
        f->second = std::make_pair(captured, instanceCount+1);
        return ref;
    }
    else {
        ParseFailure("Back reference " + backref + " without prior capture group.");
    }
}

#define ENABLE_EXTENDED_QUANTIFIERS true
    
// Extend a RE item with one or more quantifiers
RE * RE_Parser::extend_item(RE * re) {
    int lb, ub;
    skip_ignorable();
    if (accept('*')) {lb = 0; ub = Rep::UNBOUNDED_REP;}
    else if (accept('?')) {lb = 0; ub = 1;}
    else if (accept('+')) {lb = 1; ub = Rep::UNBOUNDED_REP;}
    else if (accept('{')) std::tie(lb, ub) = parse_range_bound();
    else {
        // No quantifier found.
        return re;
    }
    if (ENABLE_EXTENDED_QUANTIFIERS && accept('?')) {
        // Non-greedy qualifier: no difference for Parabix RE matching, except
        // within an atomic group.
        re = Rep::Create(re, lb, ub, (mAtomicDepth > 0) ? Rep::Kind::Lazy : Rep::Kind::Standard);
    } else if (ENABLE_EXTENDED_QUANTIFIERS && accept('+')) {
        // Possessive qualifier
        re = Rep::Create(re, lb, ub, Rep::Kind::Possessive);
    } else {
        re = Rep::Create(re, lb, ub, (mAtomicDepth > 0) ? Rep::Kind::Greedy : Rep::Kind::Standard);
    }
    // The quantified expression may be extended with a further quantifier, e,g., [a-z]{6,7}{2,3}
    return extend_item(re);
}

std::pair<int, int> RE_Parser::parse_range_bound() {
    int lb, ub;
    if (accept(',')) {
        lb = 0;
        ub = parse_int();
    } else {
        lb = parse_int();
        if (accept('}')) return std::make_pair(lb, lb);
        else require(',');
        if (accept('}')) return std::make_pair(lb, Rep::UNBOUNDED_REP);
        ub = parse_int();
        if (ub < lb) ParseFailure("Upper bound less than lower bound");
    }
    require('}');
    return std::make_pair(lb, ub);
}

unsigned RE_Parser::parse_int() {
    uint64_t value = 0;
    if (!atany("0123456789")) ParseFailure("Expecting integer");
    do {
        value *= 10;
        value += static_cast<int>(get1()) - 48;
        //  (The bounds of a Rep are ints.)
        if (value > INT_MAX) ParseFailure("Repetition bound too large");
    } while (atany("0123456789"));
    return value;
}


const uint64_t setEscapeCharacters = bit3C('b') | bit3C('p') | bit3C('q') | bit3C('d') | bit3C('w') | bit3C('s') | bit3C('<') | bit3C('>') |
                                     bit3C('B') | bit3C('P') | bit3C('Q') | bit3C('D') | bit3C('W') | bit3C('S') | bit3C('N') | bit3C('X') |
                                     bit3C('A');

bool RE_Parser::isSetEscapeChar(char c) {
    return c >= 0x3C && c <= 0x7B && ((setEscapeCharacters >> (c - 0x3C)) & 1) == 1;
}
                                 
RE * RE_Parser::parse_escaped() {
    if (isSetEscapeChar(*mCursor)) {
        return parseEscapedSet();
    }
    else if (atany("123456789")) {
        return parse_back_reference();
    }
    else {
        return createCC(parse_escaped_codepoint());
    }
}
    
RE * RE_Parser::parseEscapedSet() {
    bool complemented = atany("BDSWQP");
    char escapeCh = get1();
    if (complemented) escapeCh = tolower(escapeCh);
    RE * re = nullptr;
    switch (escapeCh) {
        case 'b':
            if (accept('{')) {
                re = parsePropertyExpression(PropertyExpression::Kind::Boundary);
                require('}');
            } else {
                re = PropertyExpression::Create(PropertyExpression::Kind::Boundary, "word");
            }
            return complemented ? makeZerowidthComplement(re) : re;
        case 'd':
            re = PropertyExpression::Create(PropertyExpression::Kind::Codepoint, "digit");
            return complemented ? makeComplement(re) : re;
        case 's':
            re = PropertyExpression::Create(PropertyExpression::Kind::Codepoint, "whitespace");
            return complemented ? makeComplement(re) : re;
        case 'w':
            re = PropertyExpression::Create(PropertyExpression::Kind::Codepoint, "word");
            return complemented ? makeComplement(re) : re;
        case 'q':
            ParseFailure("\\q{...} (strings of a class) is allowed only within a bracket expression.");
        case 'p':
            require('{');
            re = parsePropertyExpression(PropertyExpression::Kind::Codepoint);
            require('}');
            return complemented ? classWithStrings(makeComplement(re)) : re;
        case 'X': {
            // \X is equivalent to ".+?\b{g}"; proceed the minimal number of characters (but at least one)
            // to get to the next extended grapheme cluster boundary.
            RE * GCB = PropertyExpression::Create(PropertyExpression::Kind::Boundary, "g");
            return Seq::Create({Any::Create(), Rep::Create(Seq::Create({makeZerowidthComplement(GCB), Any::Create()}), 0, Rep::UNBOUNDED_REP), GCB});
        }
        case 'N':
            re = parseNamePatternExpression();
            assert (re);
            return re;
        case 'A':
            return parse_permute();
        case 'R': {
            // \R, any line break, with CR LF as one and never split
            // (UTS #18 RL1.6, doc/pxre.md §6.6):
            //     \r\n | \r(?!\n) | [\n\v\f\x{85}\x{2028}\x{2029}]
            RE * const CR = makeCC(0x0D);
            RE * const LF = makeCC(0x0A);
            RE * const single = makeCC({{0x0A, 0x0C}, {0x85, 0x85}, {0x2028, 0x2029}}, &cc::Unicode);
            return makeAlt({makeSeq({CR, LF}), makeSeq({CR, makeNegativeLookAheadAssertion(LF)}), single});
        }
        case '<':
            return makeWordBegin();
        case '>':
            return makeWordEnd();
        default:
            ParseFailure("Internal error");
    }
}

codepoint_t RE_Parser::parse_literal_codepoint() {
    if (fByteMode) {
       return static_cast<uint8_t>(*mCursor++);
    }
    else return parse_utf8_codepoint();
}

codepoint_t RE_Parser::parse_utf8_codepoint() {
    // Must cast to unsigned char to avoid sign extension.
    const unsigned char pfx = static_cast<unsigned char>(*mCursor++);
    codepoint_t cp = pfx;
    if (pfx < 0x80) return cp;
    unsigned suffix_bytes = 0;
    if (pfx < 0xE0) {
        if (pfx < 0xC2) {  // bare suffix or illegal prefix 0xC0 or 0xC2
            InvalidUTF8Encoding();
        }
        suffix_bytes = 1;
        cp &= 0x1F;
    } else if (pfx < 0xF0) { // [0xE0, 0xEF]
        cp &= 0x0F;
        suffix_bytes = 2;
    } else { // [0xF0, 0xFF]
        cp &= 0x0F;
        suffix_bytes = 3;
    }
    while (suffix_bytes--) {
        if (mCursor.noMore()) {
            InvalidUTF8Encoding();
        }
        const char_t sfx = *mCursor++;
        if ((sfx & 0xC0) != 0x80) {
            InvalidUTF8Encoding();
        }
        cp = (cp << 6) | (sfx & 0x3F);
    }
    // It is an error if a 3-byte sequence is used to encode a codepoint < 0x800
    // or a 4-byte sequence is used to encode a codepoint < 0x10000.
    if ((pfx == 0xE0 && cp < 0x800) || (pfx == 0xF0 && cp < 0x10000)) {
        InvalidUTF8Encoding();
    }
    // It is an error if a 4-byte sequence is used to encode a codepoint
    // above the Unicode maximum.
    if (cp > UCD::UNICODE_MAX) {
        InvalidUTF8Encoding();
    }
    return cp;
}

std::string RE_Parser::canonicalize(const cursor_t begin, const cursor_t end) {
    std::locale loc;
    std::stringstream s;   
    for (auto i = begin; i != end; ++i) {
        switch (*i) {
            case '_': case ' ': case '-':
                break;
            default:
                s << std::tolower(*i, loc);
        }
    }
    return s.str();
}

RE * RE_Parser::parsePropertyExpression(PropertyExpression::Kind k) {
    const auto start = mCursor.pos();
    while (mCursor.more() && !atany("}:=!")) {
        get1();
    }
    const auto prop_end = mCursor.pos();
    std::string prop = canonicalize(start, prop_end);
    while (accept(' ') || accept('\t')) {/* skip whitespace, do nothing */}
    if (at('}') || at(":]")) {
        // A property of strings (\p{RGI_Emoji}): its class, the alternation of
        // its strings and of its single code points (doc/re-modes.md
        // §9).
        if ((k == PropertyExpression::Kind::Codepoint) && UCD::isStringProperty(prop)) {
            UCD::UnicodeSet chars;
            std::vector<std::u32string> list;
            UCD::getStringProperty(prop, chars, list);
            const std::set<std::u32string> strings(list.begin(), list.end());
            return makeStringsAlt(strings, chars.empty() ? nullptr : makeCC(chars, &cc::Unicode));
        }
        return PropertyExpression::Create(k, prop);
    }
    if ((k == PropertyExpression::Kind::Codepoint) && UCD::isStringProperty(prop)) {
        ParseFailure("\\p{" + std::string(start, prop_end) + "} is a property of strings, which takes no value.");
    }
    PropertyExpression::Operator op = PropertyExpression::Operator::Eq;
    if (accept("!=")) {
        op = PropertyExpression::Operator::NEq;
    } else {
        accept(':') || require('=');
    }
    while (accept(' ') || accept('\t')) {/* skip whitespace, do nothing */}
    auto val_start = mCursor.pos();
    if (accept('/')) {
        // property-value is another regex
        auto previous = val_start;
        auto current = mCursor.pos();
        while (true) {
            if (*current == '/' && *previous != '\\') {
                break;
            }
            if (!mCursor.more()) {
                ParseFailure("Malformed property expression");
            }
            previous = current;
            current = (++mCursor).pos();
        }
        ++mCursor;
        return PropertyExpression::Create(k, prop, op, std::string(val_start, current));
    }
    if (*val_start == '@') {
        // property-value is @property@ or @identity@
        auto previous = val_start;
        auto current = (++mCursor).pos();
        while (true) {
            if (*current == '@' && *previous != '\\') {
                break;
            }
            
            if (!mCursor.more()) {
                ParseFailure("Malformed property expression");
            }
            previous = current;
            current = (++mCursor).pos();
        }
        ++mCursor;
        return PropertyExpression::Create(k, prop, op, std::string(val_start, current));
    }
    if (accept('\\')) {
        // property-value is a property reference
        Reference * ref = parse_back_reference();
        PropertyExpression * propref = PropertyExpression::Create(k, prop, op, ref->getName());
        propref->setResolvedRE(ref);
        return propref;
    }
    else {
        // property-value is normal string
        while (mCursor.more()) {
            bool done = false;
            switch (*mCursor) {
                case '}': case ':':
                    done = true;
            }
            if (done) {
                break;
            }
            ++mCursor;
        }
        return PropertyExpression::Create(k, prop, op, std::string(val_start, mCursor.pos()));
    }
}

RE * RE_Parser::parse_permute() {
    auto alreadyNested = fNested;
    fNested = true;
    accept('{');
    std::vector<RE *> terms;
    do {
        terms.push_back(parse_interleavable());
    }
    while (accept('|'));
    require('}');
    fNested = alreadyNested;
    return Permute::Create(terms.begin(), terms.end());
}

RE * RE_Parser::parse_interleavable() {
    std::vector<RE *> factors;
    for (;;) {
        std::vector<RE *> seq;
        for (;;) {
            RE * re = parse_next_item("*?+{|<}");
            if (re == nullptr) {
                break;
            }
            re = extend_item(re);
            seq.push_back(re);
        }
        factors.push_back(createSeq(seq));
        if (!accept("<")) {
            break;
        }
    }
    if (factors.size() == 1) {
        return factors[0];
    }
    return Interleavable::Create(factors.begin(), factors.end());
}

RE * RE_Parser::parseNamePatternExpression(){
    // \N{name} (UTS #18 RL2.5, §2.5.1): the one code point with that name,
    // name alias, algorithmic name or code point label (other than
    // reserved-XXXX), looked up under loose matching (UAX44-LM2).  A name has
    // letters, digits, white space, hyphens and underscores (a code point label
    // may be enclosed in angle brackets), and must exist.
    require('{');
    std::string name;
    for (;;) {
        if (!mCursor.more()) ParseFailure("Unterminated \\N{...}");
        const char c = *mCursor;
        if (c == '}') break;
        const unsigned char u = static_cast<unsigned char>(c);
        if (!(((u < 0x80) && (std::isalnum(u) || std::isspace(u))) || (c == '-') || (c == '_') || (c == '<') || (c == '>'))) {
            ParseFailure("Invalid character in \\N{...}: a name has letters, digits, spaces, hyphens and underscores"
                         " (to match names by an expression, use \\p{name=/.../})");
        }
        name.push_back(c);
        ++mCursor;
    }
    ++mCursor;
    if (UCD::IsReservedCodePointLabel(name)) {
        ParseFailure("\\N{" + name + "}: reserved code point labels name no character");
    }
    UCD::UnicodeSet named = UCD::GetCodepointsNamed(name);
    if (named.empty()) {
        ParseFailure("Unknown character name in \\N{" + name + "}");
    }
    return makeCC(std::move(named));
}


// Parse a bracketted expression with possible && (intersection) or
// -- (set difference) operators.
// Initially, the opening bracket has been consumed.
RE * RE_Parser::parse_extended_bracket_expression () {
    bool negated = accept('^');
    RE * t1 = parse_bracketed_items();
    bool have_new_expr = true;
    while (have_new_expr) {
        if (accept("&&")) {
            RE * t2 = parse_bracketed_items();
            t1 = Intersect::Create(t1, t2);
        } else if (accept("--")) {
            RE * t2 = parse_bracketed_items();
            t1 = Diff::Create(t1, t2);
        }
        else have_new_expr = false;
    }
    require(']');
    return classWithStrings(negated ? makeComplement(t1) : t1);
}

// A class with strings (\q{...}, \p{RGI_Emoji}), as the alternation of its
// strings and of its single code points (doc/re-modes.md §9); in grapheme mode, left for resolveGraphemeMode, whose complement is
// among clusters.  Any other class as it is.
RE * RE_Parser::classWithStrings(RE * cls) {
    if (((fModeFlagSet & GRAPHEME_CLUSTER_MODE) == 0) && holdsSetStrings(cls)) {
        std::set<std::u32string> strings;
        RE * const chars = separateStrings(cls, strings);
        return makeStringsAlt(strings, chars);
    }
    return cls;
}

// After "\q" within a bracket expression: {lit|lit|...}, one or more literal
// strings (UTS #18 §2.2.1), as an alternation of their Seqs of CCs (Seq[] for
// the empty string).
RE * RE_Parser::parse_class_strings() {
    require('{');
    std::vector<RE *> strings;
    std::vector<RE *> chars;
    for (;;) {
        if (!mCursor.more()) ParseFailure("Unterminated \\q{...}");
        if (accept('}')) break;
        if (accept('|')) {
            strings.push_back(makeSeq(chars.begin(), chars.end()));
            chars.clear();
        } else if (accept('\\')) {
            if (at('N')) ParseFailure("\\N{...} is not supported within \\q{...}: use \\x{...}");
            chars.push_back(createCC(parse_escaped_codepoint()));
        } else {
            chars.push_back(createCC(parse_literal_codepoint()));
        }
    }
    strings.push_back(makeSeq(chars.begin(), chars.end()));
    return makeAlt(strings.begin(), strings.end());
}

// Parsing items within a bracket expression.
// Items represent individual characters or sets of characters.
// Ranges may be formed by individual character items separated by '-'.
RE * RE_Parser::parse_bracketed_items () {
    std::vector<RE *> items;
    do {
        if (accept('[')) {
            if (accept('=')) items.push_back(parse_equivalence_class());
            else if (accept('.')) items.push_back(range_extend(parse_collation_element()));
            else if (accept(':')) items.push_back(parse_Posix_class());
            else if (accept('|')) items.push_back(parse_permute_class());
            else items.push_back(parse_extended_bracket_expression());
        } else if (accept('\\')) {
            if (accept('q')) {
                items.push_back(parse_class_strings());
                continue;
            }
            if (at('R') && isSetEscapeChar('R')) {
                ParseFailure("\\R is not allowed in a bracket expression: it can match two characters (CR LF).");
            }
            if (at('N') || !isSetEscapeChar(*mCursor)) items.push_back(range_extend(parse_escaped_char_item()));
            else items.push_back(parseEscapedSet());
        } else {
            items.push_back(range_extend(CC::Create(parse_literal_codepoint())));
        }
    } while (mCursor.more() && !at(']') && !at("&&") && (!at("--") || at("--]")));
    return Alt::Create(items.begin(), items.end());
}

//  Given an individual character expression, check for and parse
//  a range extension if one exists, or return the individual expression.
RE * RE_Parser::range_extend(RE * char_expr1) {
    // A range extension is signalled by a hyphen '-', except for special cases:
    // (a) if the following character is "]" the hyphen is a literal set character.
    // (b) if the following character is "-" the hyphen is part of a set subtract
    // operator, unless it the set is immediately closed by "--]".
    if (!at('-') || at("-]") || (at("--") && !at("--]"))) return char_expr1;
    accept('-');
    RE * char_expr2 = nullptr;
    if (accept('\\')) char_expr2 = parse_escaped_char_item();
    else if (accept('[')) {
        if (accept('.')) char_expr2 = parse_collation_element();
        else ParseFailure("Error in range expression");
    } else {
        char_expr2 = CC::Create(parse_literal_codepoint());
    }
    return Range::Create(char_expr1, char_expr2);
}

RE * RE_Parser::parse_equivalence_class() {
    const auto start = mCursor.pos() - 2;
    while (mCursor.more() && !at('=')) {
        ++mCursor;
    }
    require("=]");
    std::string name = std::string(start, mCursor.pos());
    return createName(name);
}
RE * RE_Parser::parse_collation_element() {
    const auto start = mCursor.pos() - 2;
    while (mCursor.more() && !at('.')) {
        ++mCursor;
    }
    require(".]");
    std::string name = std::string(start, mCursor.pos());
    return createName(name);
}

RE * RE_Parser::parse_Posix_class() {
    bool negated = accept('^');
    RE * posixSet = parsePropertyExpression(PropertyExpression::Kind::Codepoint);
    require(":]");
    if (negated) return makeComplement(posixSet);
    else return posixSet;
}

RE * RE_Parser::parse_permute_class() {
    std::vector<RE *> elems;
    while (mCursor.more() && !at('|')) {
        auto cp = parse_literal_codepoint();
        elems.push_back(CC::Create(cp));
    }
    require("|]");
    return Permute::Create(elems.begin(), elems.end());
}

RE * RE_Parser::parse_escaped_char_item() {
    if (accept('N')) return parseNamePatternExpression();
    else return createCC(parse_escaped_codepoint());
}


// A backslash escape was found, and various special cases (back reference,
// quoting with \Q, \E, sets (\p, \P, \d, \D, \w, \W, \s, \S, \b, \B), grapheme
// cluster \X have been ruled out.
// It may be one of several possibilities or an error sequence.
// 1. Special control codes (\a, \e, \f, \n, \r, \t, \v)
// 2. General control codes c[@-_a-z?]
// 3. Restricted octal notation 0 - 0777
// 4. General octal notation o\{[0-7]+\}
// 5. General hex notation x\{[0-9A-Fa-f]+\}
// 6. An error for any unrecognized alphabetic escape
// 7. An escaped ASCII symbol, standing for itself

codepoint_t RE_Parser::parse_escaped_codepoint() {
    codepoint_t cp_value;
    if (accept('a')) return 0x07; // BEL
    else if (accept('e')) return 0x1B; // ESC
    else if (accept('f')) return 0x0C; // FF
    else if (accept('n')) return 0x0A; // LF
    else if (accept('r')) return 0x0D; // CR
    else if (accept('t')) return 0x09; // HT
    else if (accept('v')) return 0x0B; // VT
    else if (accept('c')) {// Control-escape based on next char
            // \c@, \cA, ... \c_, or \ca, ..., \cz
            if (((*mCursor >= '@') && (*mCursor <= '_')) || ((*mCursor >= 'a') && (*mCursor <= 'z'))) {
                cp_value = static_cast<codepoint_t>(*mCursor & 0x1F);
                mCursor++;
                return cp_value;
            }
            else if (accept('?')) return 0x7F;  // \c? ==> DEL
            else ParseFailure("Illegal \\c escape sequence");
    } else if (accept('0')) {
        return parse_octal_codepoint(0,3);
    } else if (accept('o')) {
        if (!accept('{')) ParseFailure("Malformed octal escape sequence");
        cp_value = parse_octal_codepoint(1, 7);
        require('}');
        return cp_value;
    } else if (accept('x')) {
        if (!accept('{')) return parse_hex_codepoint(1,2);  // ICU compatibility
        cp_value = parse_hex_codepoint(1, 6);
        require('}');
        return cp_value;
    } else if (accept('u')) {
        if (!accept('{')) return parse_hex_codepoint(4,4);  // ICU compatibility
        cp_value = parse_hex_codepoint(1, 6);
        require('}');
        return cp_value;
    } else if (accept('U')) {
        return parse_hex_codepoint(8,8);  // ICU compatibility
    } else {
        if (((*mCursor >= 'A') && (*mCursor <= 'Z')) || ((*mCursor >= 'a') && (*mCursor <= 'z'))){
            // In PXRE a backslash makes punctuation literal; before a letter
            // it must form an escape (doc/pxre.md §3.1), so that a PCRE escape
            // PXRE lacks (\z, \h, \R, \K, ...) is refused, not read as a
            // letter.  The other syntaxes take an unknown escaped letter as
            // the letter.
            if (mReSyntax == RE_Syntax::PXRE) {
                ParseFailure(std::string("Undefined escape sequence \\") + *mCursor + ": a backslash before a letter must form an escape.");
            }
            return parse_literal_codepoint();
        }
        else if (static_cast<unsigned char>(*mCursor) >= 0x80 && !fByteMode) {
            // A backslash before a radical character makes it stand for
            // itself rather than its radical set (doc/pxre.md §3.2).  Any
            // other non-ASCII character may not be escaped.
            Cursor start = mCursor;
            const codepoint_t cp = parse_utf8_codepoint();
            if (UCD::getRadicalSet(cp) == nullptr) {
                mCursor = start;
                ParseFailure("Illegal escape sequence");
            }
            return cp;
        }
        else if ((*mCursor < 0x20) || (*mCursor >= 0x7F))
            ParseFailure("Illegal escape sequence");
        else return static_cast<codepoint_t>(*mCursor++);
    }
}

codepoint_t RE_Parser::parse_octal_codepoint(int mindigits, int maxdigits) {
    codepoint_t value = 0;
    int count = 0;
    while (mCursor.more() && atany("01234567") && count < maxdigits) {
        const char t = get1();
        value = value * 8 | (t - '0');
        ++count;
    }
    if (count < mindigits) ParseFailure("Octal sequence has too few digits");
    if (value > UCD::UNICODE_MAX) ParseFailure("Octal value too large");
    return value;
}

codepoint_t RE_Parser::parse_hex_codepoint(int mindigits, int maxdigits) {
    codepoint_t value = 0;
    int count = 0;
    while (mCursor.more() && atany("0123456789abcdefABCDEF") && count < maxdigits) {
        const char t = get1();
        if (isdigit(t)) {
            value = (value * 16) | (t - '0');
        }
        else {
            value = ((value * 16) | ((t | 32) - 'a')) + 10;
        }
        ++count;
    }
    if (count < mindigits) ParseFailure("Hexadecimal sequence has too few digits");
    if (value > UCD::UNICODE_MAX) ParseFailure("Hexadecimal value too large");
    return value;
}

CC * RE_Parser::createCC(const codepoint_t cp) {
    return CC::Create(cp);
}

// The sequence of the items parsed, with each run of literal codepoints as a
// String; the String alone if the items are all literal codepoints.
RE * RE_Parser::createSeq(std::vector<RE *> & items) {
    packStrings(items);
    if ((items.size() == 1) && isa<String>(items[0])) return items[0];
    return Seq::Create(items.begin(), items.end());
}

Name * RE_Parser::createName(std::string value) {
    auto key = std::make_pair("", value);
    auto f = mNameMap.find(key);
    if (f != mNameMap.end()) {
        return f->second;
    }
    Name * const property = makeName(value);
    mNameMap.insert(std::make_pair(std::move(key), property));
    return property;
    }

Name * RE_Parser::createName(std::string prop, std::string value) {
    auto key = std::make_pair(prop, value);
    auto f = mNameMap.find(key);
    if (f != mNameMap.end()) {
        return f->second;
    }
    Name * const property = makeName(prop, value);
    mNameMap.insert(std::make_pair(std::move(key), property));
    return property;
}

RE_Parser::RE_Parser(const std::string & regular_expression)
: fByteMode(false)
, fModeFlagSet(MULTILINE_MODE_FLAG)
, fNested(false)
, mGroupsOpen(0)
, mCursor(regular_expression)
, mCaptureGroupCount(0)
, mReSyntax(RE_Syntax::PXRE) {

}

[[noreturn]] void RE_Parser::InvalidUTF8Encoding() {
    ParseFailure("Invalid UTF-8 encoding!");
}

[[noreturn]] void RE_Parser::Cursor::IncompleteRegularExpression() {
    ParseFailure("Incomplete regular expression!");
}

[[noreturn]] void RE_Parser::Cursor::ParseFailure(const std::string & errmsg) {
#if 0
    // TODO: this ought to check if the cursor position is on a UTF-8 character
    raw_fd_ostream out(STDERR_FILENO, false);
    out.changeColor(raw_string_ostream::WHITE);
    out.write(mStart.base(), mCursor - mStart);
    out.changeColor(raw_string_ostream::BLUE, true);
    out << *mCursor;
    out.changeColor(raw_string_ostream::WHITE);
    out.write(mCursor.base() + 1, mEnd - mCursor - 1);
    out << "\n\n";
#endif
    llvm::report_fatal_error(llvm::StringRef(errmsg));
}

}
