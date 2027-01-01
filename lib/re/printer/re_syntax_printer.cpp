/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/printer/re_syntax_printer.h>

#include <re/adt/adt.h>
#include <llvm/Support/Casting.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/ADT/Twine.h>
#include <llvm/Support/Format.h>
#include <llvm/Support/raw_ostream.h>
#include <cstring>

using namespace llvm;

namespace re {

namespace {

//  The context of an item, by binding strength: an alternative, an item of a
//  sequence, or the operand of a quantifier.
enum class Context {Alternative, SeqItem, Operand};

const char * const EmptySetText = "[^\\x{0}-\\x{10FFFF}]";

class SyntaxPrinter {
public:
    SyntaxPrinter(const SyntaxPrinterOptions & options) : mOptions(options), mOut(mText) {}
    std::string print(const RE * re) {
        print(re, Context::Alternative);
        return mOut.str();
    }
private:
    void print(const RE * re, Context context);
    void printGrouped(const RE * re, Context inner) {
        mOut << "(?:";
        print(re, inner);
        mOut << ')';
    }
    void printCodepoint(codepoint_t cp, bool inClass);
    void printCC(const CC * cc);
    void printQuantifier(int lb, int ub);
    const SyntaxPrinterOptions & mOptions;
    std::string mText;
    raw_string_ostream mOut;
};

void SyntaxPrinter::printCodepoint(const codepoint_t cp, const bool inClass) {
    const char * const special = inClass ? "\\]^-[&" : "\\^$.|?*+()[]{}";
    if ((cp > 0x20) && (cp < 0x7F)) {
        if (std::strchr(special, static_cast<char>(cp))) mOut << '\\';
        mOut << static_cast<char>(cp);
    } else {
        mOut << "\\x{" << format_hex_no_prefix(cp, 1, true) << '}';
    }
}

void SyntaxPrinter::printCC(const CC * cc) {
    if (cc->empty()) {
        mOut << EmptySetText;
        return;
    }
    if (cc->size() == 1 && lo_codepoint(cc->front()) == hi_codepoint(cc->front())) {
        printCodepoint(lo_codepoint(cc->front()), false);
        return;
    }
    mOut << '[';
    for (const interval_t & i : *cc) {
        const codepoint_t lo = lo_codepoint(i);
        const codepoint_t hi = hi_codepoint(i);
        printCodepoint(lo, true);
        if (hi == lo + 1) {
            printCodepoint(hi, true);
        } else if (hi > lo) {
            mOut << '-';
            printCodepoint(hi, true);
        }
    }
    mOut << ']';
}

void SyntaxPrinter::printQuantifier(const int lb, const int ub) {
    if (lb == 0 && ub == Rep::UNBOUNDED_REP) {
        mOut << '*';
    } else if (lb == 1 && ub == Rep::UNBOUNDED_REP) {
        mOut << '+';
    } else if (lb == 0 && ub == 1) {
        mOut << '?';
    } else if (lb == ub) {
        mOut << '{' << lb << '}';
    } else if (ub == Rep::UNBOUNDED_REP) {
        mOut << '{' << lb << ",}";
    } else {
        mOut << '{' << lb << ',' << ub << '}';
    }
}

void SyntaxPrinter::print(const RE * re, const Context context) {
    if (const Alt * alt = dyn_cast<Alt>(re)) {
        if (alt->empty()) {
            mOut << EmptySetText;
        } else if (alt->size() == 1) {
            print(alt->front(), context);
        } else if (context != Context::Alternative) {
            printGrouped(re, Context::Alternative);
        } else {
            bool first = true;
            for (const RE * a : *alt) {
                if (!first) mOut << '|';
                print(a, Context::Alternative);
                first = false;
            }
        }
    } else if (const Seq * seq = dyn_cast<Seq>(re)) {
        if (seq->empty()) {
            if (context == Context::Operand) mOut << "(?:)";
        } else if (seq->size() == 1) {
            print(seq->front(), context);
        } else if (context == Context::Operand) {
            printGrouped(re, Context::SeqItem);
        } else {
            for (const RE * item : *seq) {
                print(item, Context::SeqItem);
            }
        }
    } else if (const String * s = dyn_cast<String>(re)) {
        if (s->size() != 1 && context == Context::Operand) {
            mOut << "(?:";
            for (const char32_t c : *s) printCodepoint(c, false);
            mOut << ')';
        } else {
            for (const char32_t c : *s) printCodepoint(c, false);
        }
    } else if (const CC * cc = dyn_cast<CC>(re)) {
        printCC(cc);
    } else if (const Rep * rep = dyn_cast<Rep>(re)) {
        if (rep->getUB() == 0) {
            //  Only the empty string: the operand need not be printable (an
            //  ABNF prose rule repeated 0 times, for example).
            mOut << "(?:)";
            return;
        }
        print(rep->getRE(), Context::Operand);
        printQuantifier(rep->getLB(), rep->getUB());
        if (rep->getKind() == Rep::Kind::Possessive) mOut << '+';
        if (rep->getKind() == Rep::Kind::Lazy) mOut << '?';
    } else if (const Name * name = dyn_cast<Name>(re)) {
        if (name->isGrammarRule() && !mOptions.inlineGrammarRules) {
            mOut << "(?&" << name->getFullName() << ')';
        } else if (const RE * defn = name->getDefinition()) {
            print(defn, context);
        } else {
            report_fatal_error(Twine("printRegexSyntax: the name ") + name->getFullName() + " has no definition");
        }
    } else if (isa<Start>(re)) {
        mOut << '^';
    } else if (isa<End>(re)) {
        mOut << '$';
    } else if (isa<Any>(re)) {
        mOut << '.';
    } else if (const Group * g = dyn_cast<Group>(re)) {
        if (g->getMode() == Group::Mode::Atomic) {
            mOut << "(?>";
        } else if (g->getMode() == Group::Mode::CaseInsensitiveMode) {
            mOut << (g->getSense() == Group::Sense::On ? "(?i:" : "(?-i:");
        } else {
            report_fatal_error("printRegexSyntax: only case-insensitive and atomic groups are printed");
        }
        print(g->getRE(), Context::Alternative);
        mOut << ')';
    } else if (const Capture * c = dyn_cast<Capture>(re)) {
        mOut << '(';
        print(c->getCapturedRE(), Context::Alternative);
        mOut << ')';
    } else if (const Assertion * a = dyn_cast<Assertion>(re)) {
        mOut << (a->getKind() == Assertion::Kind::LookBehind ? "(?<" : "(?")
             << (a->getSense() == Assertion::Sense::Positive ? '=' : '!');
        print(a->getAsserted(), Context::Alternative);
        mOut << ')';
    } else {
        report_fatal_error("printRegexSyntax: an RE of this kind cannot be printed");
    }
}

}

std::string printRegexSyntax(const RE * re, const SyntaxPrinterOptions & options) {
    return SyntaxPrinter(options).print(re);
}

}
