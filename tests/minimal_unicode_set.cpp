/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

//  Minimal cases of UnicodeSet bugs, each named for the commit of its fix
//  (QA/minimal/README.md).  An argument selects the cases containing it.

#include <ucd/core/unicode_set.h>
#include <cstdio>
#include <cstring>

using UCD::UnicodeSet;

int main(int argc, char ** argv) {
    int failures = 0;
    auto check = [&](const char * name, const bool ok) {
        if (argc > 1 && std::strstr(name, argv[1]) == nullptr) return;
        std::printf("%s %s\n", ok ? "ok  " : "FAIL", name);
        failures += !ok;
    };
    //  The same set in two representations.
    const UnicodeSet one(0x1F, 0x20);
    const UnicodeSet two = UnicodeSet(0x1F) + UnicodeSet(0x20);
    check("dd9ec57bb: == is set equality", one == two);
    check("f8858b009: < is proper subset (incomparable sets)", !(UnicodeSet(1) < UnicodeSet(2)) && !(UnicodeSet(2) < UnicodeSet(1)));
    //  A range ending in a quad of 32 that already holds a codepoint lost it.
    UnicodeSet s(0x27);
    s.insert_range(0x1F, 0x20);
    check("e2a95795a: insert_range keeps the last quad", s.contains(0x27) && s.contains(0x1F) && s.contains(0x20) && !s.contains(0x21));
    return failures != 0;
}
