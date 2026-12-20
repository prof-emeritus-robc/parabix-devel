/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <ucd/data/string_properties.h>

#include <cctype>

namespace UCD {

//  UAX #44-LM3: case, spaces, '_' and '-' ignored.
static std::string looseName(const std::string & name) {
    std::string s;
    for (const char c : name) {
        if ((c == '_') || (c == '-') || (c == ' ')) continue;
        s.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));
    }
    return s;
}

static void addProperty(const StringPropertyData & p, UnicodeSet & chars, std::vector<std::u32string> & strings) {
    for (size_t i = 0; i < p.rangeCount; i++) {
        chars = chars + UnicodeSet(p.ranges[i][0], p.ranges[i][1]);
    }
    const char32_t * c = p.strings;
    for (size_t i = 0; i < p.stringCount; i++) {
        std::u32string s;
        while (*c) s.push_back(*c++);
        c++;
        strings.push_back(std::move(s));
    }
}

bool isStringProperty(const std::string & name) {
    const std::string n = looseName(name);
    if (n == "rgiemoji") return true;
    for (size_t i = 0; i < StringPropertyCount; i++) {
        if (looseName(StringPropertyTable[i].name) == n) return true;
    }
    return false;
}

bool getStringProperty(const std::string & name, UnicodeSet & chars, std::vector<std::u32string> & strings) {
    const std::string n = looseName(name);
    chars = UnicodeSet();
    strings.clear();
    bool found = false;
    for (size_t i = 0; i < StringPropertyCount; i++) {
        // RGI_Emoji (UTS #51 ED-27): the union of all of them.
        if ((n == "rgiemoji") || (looseName(StringPropertyTable[i].name) == n)) {
            addProperty(StringPropertyTable[i], chars, strings);
            found = true;
        }
    }
    return found;
}

}
