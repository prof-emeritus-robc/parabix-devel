/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 *
 */

#include <ucd/data/PropertyObjects.h>
#include <string>
#include <cctype>
#include <cstring>
#include <algorithm>
#include <util/utf_convert.h>
#include <sstream>
#include <llvm/Support/Casting.h>
#include <llvm/Support/raw_ostream.h>
#include <llvm/Support/ErrorHandling.h>
#include <ucd/core/unicode_set.h>
#include <ucd/data/PropertyObjectTable.h>
#include <llvm/ADT/STLExtras.h>
#include <llvm/ADT/Twine.h>
#include <util/aligned_allocator.h>
#include <re/adt/adt.h>

using namespace llvm;

namespace UCD {

std::string canonicalize_value_name(const std::string & prop_or_val) {
    std::locale loc;
    std::stringstream s;

    for (char c : prop_or_val) {
        if ((c != '_') && (c != ' ') && (c != '-')) {
            s << std::tolower(c, loc);
        }
    }
    return s.str();
}

const std::string & PropertyObject::GetPropertyValueGrepString() {
    report_fatal_error("Property Value Grep String unsupported.");
}

const UnicodeSet PropertyObject::GetCodepointSet(const std::string &) {
    report_fatal_error(Twine("Property ") + UCD::getPropertyFullName(the_property) + " unsupported.");
}

const UnicodeSet PropertyObject::GetCodepointSetMatchingPattern(re::RE * re, GrepLinesFunctionType grep) {
    report_fatal_error(Twine("GetCodepointSetMatchingPattern for ") + UCD::getPropertyFullName(the_property) + " unsupported.");
}

const std::u32string PropertyObject::GetU32StringValue(codepoint_t cp) const {
    return util::utf8ToUTF32(GetStringValue(cp));
}

const std::string PropertyObject::GetStringValue(codepoint_t cp) const {
    report_fatal_error("GetStringValue unsupported");
}

const UnicodeSet PropertyObject::GetPropertyIntersection(PropertyObject * p) {
    return UnicodeSet();
}

const UnicodeSet PropertyObject::GetReflexiveSet() const {
    return UnicodeSet();
}

const UnicodeSet PropertyObject::GetNullSet() const {
    return UnicodeSet();
}

const UnicodeSet EnumeratedPropertyObject::GetCodepointSet(const std::string & value_spec) {
    const int property_enum_val = GetPropertyValueEnumCode(value_spec);
    if (property_enum_val < 0) {
        report_fatal_error(Twine("Enumerated Property ") + UCD::getPropertyFullName(the_property) + ": unknown value: " + value_spec);
    }
    return GetCodepointSet(property_enum_val);
}

const UnicodeSet EnumeratedPropertyObject::GetCodepointSet(const int property_enum_val) const {
    assert (property_enum_val >= 0);
    UCD::UnicodeSet s;
    if ((getPropertyCode() == UCD::property_t::age) && (property_enum_val > 0)) {
        // Special logic for the age property:  \p{age=x.y} includes
        // all codepoints defined as of version x.y, i.e., whose age
        // property is numerically less than or equal to x.y.
        for (int a = 1; a <= property_enum_val; a++) {
            s.insert(*(property_value_sets[a]));
        }
        return s;
    }
    return *(property_value_sets[property_enum_val]);
}

const UnicodeSet EnumeratedPropertyObject::GetCodepointSetMatchingPattern(re::RE * re, GrepLinesFunctionType grep) {
    AlignedAllocator<char, 64> alloc;
    std::vector<std::string> accumulatedValues;

    const std::string & str = GetPropertyValueGrepString();

    const unsigned segmentSize = 8;
    const auto n = str.length();
    const auto w = 256 * segmentSize;
    const auto m = w - (n % w);

    char * aligned = alloc.allocate(n + m, 0);
    std::memcpy(aligned, str.data(), n);
    std::memset(aligned + n, 0, m);
    std::vector<uint64_t> matchedEnums = grep(re, aligned, n);
    alloc.deallocate(aligned, 0);
    // The grep string has one line per value in each of three lists (full names,
    // short names, aliases), all of the same length: every value, including the
    // values that group others (gc=L, N, LC, ...), which GetEnumCount leaves out.
    const unsigned valueCount = property_value_full_names.size();
    assert (property_value_enum_names.size() == valueCount);
    assert (property_value_aliases.empty() || property_value_aliases.size() == valueCount);
    UCD::UnicodeSet s;
    for (const auto v : matchedEnums) {
        const unsigned list = v / valueCount;
        const unsigned value = v % valueCount;
        if ((list > 2) || ((list == 2) && property_value_aliases.empty())) continue;
        // An empty line stands for a value without an alias: not a match.
        if ((list == 2) && property_value_aliases[value].empty()) continue;
        if ((list == 1) && property_value_enum_names[value].empty()) continue;
        s.insert(GetCodepointSet(value));
    }
    return s;
}

std::vector<UnicodeSet> & EnumeratedPropertyObject::GetEnumerationBasisSets() {
    // Return the previously computed vector of basis sets, if it exists.
    if (LLVM_UNLIKELY(enumeration_basis_sets.empty())) {
        // Otherwise compute and return.
        // Basis set i is the set of all codepoints whose numerical enumeration code e
        // has bit i set, i.e., (e >> i) & 1 == 1.
        unsigned basis_count = 1;
        while ((1UL << basis_count) < independent_enum_count) {
            basis_count++;
        }
        for (unsigned i = 0; i < basis_count; i++) {
            enumeration_basis_sets.push_back(UnicodeSet());
            for (unsigned e = 0; e < independent_enum_count; e++) {
                if (((e >> i) & 1UL) == 1UL) {
                    enumeration_basis_sets[i] = enumeration_basis_sets[i] + *property_value_sets[e];
                }
            }
        }
    }
    return enumeration_basis_sets;
}

unsigned EnumeratedPropertyObject::GetEnumerationValue(codepoint_t cp) {
    unsigned enum_value = 0;
    if (LLVM_UNLIKELY(enumeration_basis_sets.empty())) {
        GetEnumerationBasisSets();
    }
    unsigned basis_count = enumeration_basis_sets.size();
    for (unsigned i = 0; i < basis_count; i++) {
        if (enumeration_basis_sets[i].contains(cp)) {
            enum_value += 1 << i;
        }
    }
    return enum_value;
}

const std::string & EnumeratedPropertyObject::GetPropertyValueGrepString() {
    if (LLVM_LIKELY(mPropertyValueGrepString.empty())) {
        std::stringstream buffer;
        for (unsigned i = 0; i != property_value_full_names.size(); i++) {
            buffer << property_value_full_names[i] + "\n";
        }
        for (unsigned i = 0; i != property_value_enum_names.size(); i++) {
            buffer << property_value_enum_names[i] + "\n";
        }
        for (unsigned i = 0; i != property_value_aliases.size(); i++) {
            buffer << property_value_aliases[i] + "\n";
        }
        mPropertyValueGrepString = buffer.str();
    }
    return mPropertyValueGrepString;
}

int EnumeratedPropertyObject::GetPropertyValueEnumCode(const std::string & value_spec) {
    // The canonical full names are not stored in the precomputed alias map,
    // to save space in the executable.   Add them if the property is used.
    if (uninitialized) {
        for (unsigned i = 0; i != property_value_full_names.size(); i++) {
            enum_name_map.insert({canonicalize_value_name(property_value_full_names[i]), i});
        }
        for (unsigned i = 0; i != property_value_enum_names.size(); i++) {
            enum_name_map.insert({canonicalize_value_name(property_value_enum_names[i]), i});
        }
        for (unsigned i = 0; i != property_value_aliases.size(); i++) {
            enum_name_map.insert({canonicalize_value_name(property_value_aliases[i]), i});
        }
        uninitialized = false;
    }
    const auto valit = enum_name_map.find(canonicalize_value_name(value_spec));
    if (valit == enum_name_map.end())
        return -1;
    return valit->second;
}

EnumeratedPropertyObject * ExtensionPropertyObject::getValueObject() const {
    if (value_names) return value_names;
    return cast<EnumeratedPropertyObject>(getPropertyObject(base_property));
}

PropertyObject::iterator ExtensionPropertyObject::begin() const {
    return getValueObject()->begin();
}

PropertyObject::iterator ExtensionPropertyObject::end() const {
    return getValueObject()->end();
}

const UnicodeSet ExtensionPropertyObject::GetCodepointSet(const std::string & value_spec) {
    int property_enum_val = GetPropertyValueEnumCode(value_spec);
    if (property_enum_val == -1) {
        report_fatal_error(Twine("Extension Property ") + UCD::getPropertyFullName(the_property) +  ": unknown value: " + value_spec);
    }
    return GetCodepointSet(property_enum_val);
}

const UnicodeSet ExtensionPropertyObject::GetCodepointSetMatchingPattern(re::RE * re, GrepLinesFunctionType grep) {
    AlignedAllocator<char, 64> alloc;
    std::vector<std::string> accumulatedValues;

    UCD::EnumeratedPropertyObject * baseObj = getValueObject();

    const std::string & str = baseObj->GetPropertyValueGrepString();
    const unsigned segmentSize = 8;
    const auto n = str.length();
    const auto w = 256 * segmentSize;
    const auto m = w - (n % w);

    char * aligned = alloc.allocate(n + m, 0);
    std::memcpy(aligned, str.data(), n);
    std::memset(aligned + n, 0, m);
    std::vector<uint64_t> matchedEnums = grep(re, aligned, n);
    alloc.deallocate(aligned, 0);
    UCD::UnicodeSet a;
    int enumCount = baseObj->GetEnumCount();
    for (const auto v : matchedEnums) {
        a.insert(GetCodepointSet(v % enumCount));
    }
    return a;
}

const UnicodeSet & ExtensionPropertyObject::GetCodepointSet(const int property_enum_val) const {
    assert (property_enum_val >= 0);
    return *(property_value_sets[property_enum_val]);
}

int ExtensionPropertyObject::GetPropertyValueEnumCode(const std::string & value_spec) {
    return getValueObject()->GetPropertyValueEnumCode(value_spec);
}

const std::string & ExtensionPropertyObject::GetPropertyValueGrepString() {
    return getValueObject()->GetPropertyValueGrepString();
}

const UnicodeSet BinaryPropertyObject::GetCodepointSet(const std::string & value_spec) {
    return GetCodepointSet(GetPropertyValueEnumCode(value_spec));
}

int BinaryPropertyObject::GetPropertyValueEnumCode(const std::string & value_spec) {
    int property_enum_val = Binary_ns::Y;
    if (value_spec.length() != 0) {
        auto valit = Binary_ns::aliases_only_map.find(canonicalize_value_name(value_spec));
        if (valit == Binary_ns::aliases_only_map.end()) {
            report_fatal_error(Twine("Binary Property ") + UCD::getPropertyFullName(the_property) +  ": bad value: " + value_spec);
        }
        property_enum_val = valit->second;
    }
    return property_enum_val;
}

const UnicodeSet & BinaryPropertyObject::GetCodepointSet(const int property_enum_val) {
    if (property_enum_val == Binary_ns::Y) {
        return mY;
    }
    if (mN.get() == nullptr) {
        mN = std::make_unique<UnicodeSet>(~mY);
    }
    return *mN;
}

const UnicodeSet BinaryPropertyObject::GetPropertyIntersection(PropertyObject * p) {
    if (BinaryPropertyObject * b = dyn_cast<BinaryPropertyObject>(p)) {
        return mY & b->GetCodepointSet(UCD::Binary_ns::Y);
    } else return UnicodeSet();
}

const std::string & BinaryPropertyObject::GetPropertyValueGrepString() {
    if (mPropertyValueGrepString.empty()) {
        std::stringstream buffer;
        for (const auto & prop : Binary_ns::aliases_only_map) {
            buffer << std::get<0>(prop) + "\n";
        }
        mPropertyValueGrepString = buffer.str();
    }
    return mPropertyValueGrepString;
}

const unsigned firstCodepointLengthAndVal(const std::string & s, codepoint_t & cp) {
    size_t lgth = s.length();
    cp = 0;
    if (lgth == 0) return 0;
    unsigned char s0 = s[0];
    cp = static_cast<codepoint_t>(s0);
    if (s0 < 0x80) return 1;
    if (lgth == 1) return 0;  // invalid UTF-8
    cp = ((cp & 0x1F) << 6) | (s[1] & 0x3F);
    if ((s0 >= 0xC2) && (s0 <= 0xDF)) return 2;
    if (lgth == 2) return 0;  // invalid UTF-8
    cp = ((cp & 0x3FFF) << 6) | (s[2] & 0x3F);
    if ((s0 >= 0xE0) && (s0 <= 0xEF)) return 3;
    if (lgth == 3) return 0;  // invalid UTF-8
    cp = ((cp & 0x7FFF) << 6) | (s[3] & 0x3F);
    if ((s0 >= 0xF0) && (s0 <= 0xF4)) return 4;
    return 0;
}

const UnicodeSet NumericPropertyObject::GetCodepointSet(const std::string & value_spec) {
    if (value_spec == "NaN") {
        return mNaNCodepointSet;
    } else {
        UnicodeSet result_set;
        unsigned val_bytes = value_spec.length();
        const char * value_str = value_spec.c_str();
        const char * search_str = mStringBuffer;
        unsigned buffer_line = 0;
        while (buffer_line < mExplicitCps.size()) {
            const char * eol = strchr(search_str, '\n');
            unsigned len = eol - search_str;
            if ((len == val_bytes) && (memcmp(search_str, value_str, len) == 0)) {
                result_set.insert(mExplicitCps[buffer_line]);
            }
            buffer_line++;
            search_str = eol+1;
        }
        return result_set;
    }
}

const UnicodeSet NumericPropertyObject::GetCodepointSetMatchingPattern(re::RE * re, GrepLinesFunctionType grep) {
    UCD::UnicodeSet matched;
    std::vector<uint64_t> matchedLines = grep(re, mStringBuffer, mBufSize);
    for (const auto v : matchedLines) {
        matched.insert(mExplicitCps[v]);
    }
    return matched;
}

const UnicodeSet CodePointPropertyObject::GetCodepointSet(const std::string & value_spec) {
    unsigned val_bytes = value_spec.length();
    codepoint_t cp;
    unsigned cp_bytes = firstCodepointLengthAndVal(value_spec, cp);
    if (val_bytes != cp_bytes) {
        return UnicodeSet();  // empty set
    }
    UnicodeSet result_set;
    if (mSelfCodepointSet.contains(cp)) {
        result_set.insert(cp);
    }
    for (auto & p : mExplicitCodepointMap) {
        if (p.second == cp) {
            result_set.insert(p.first);
        }
    }
    return result_set;
}

const UnicodeSet CodePointPropertyObject::GetPropertyIntersection(PropertyObject * p) {
    UnicodeSet intersection;
    if (isa<CodePointPropertyObject>(p) || isa<StringPropertyObject>(p) || isa<StringOverridePropertyObject>(p)) {
        intersection = (mNullCodepointSet & p->GetNullSet()) + (mSelfCodepointSet & p->GetReflexiveSet());
        for (auto & mapping : mExplicitCodepointMap) {
            if (GetStringValue(mapping.first) == p->GetStringValue(mapping.first)) {
                intersection.insert(mapping.first);
            }
        }
        return intersection;
    } else return UnicodeSet();
}

const UnicodeSet CodePointPropertyObject::GetCodepointSetMatchingPattern(re::RE * re, GrepLinesFunctionType grep) {
    const re::CC * matchable = re::matchableCodepoints(re);
    UCD::UnicodeSet matched(*matchable & mSelfCodepointSet);
    for (auto & p : mExplicitCodepointMap) {
        if (matched.contains(p.second)) {
            matched.insert(p.first);
        }
    }
    return matched;
}

const UnicodeSet CodePointPropertyObject::GetNullSet() const {
    return mNullCodepointSet;
}

const UnicodeSet CodePointPropertyObject::GetReflexiveSet() const {
    return mSelfCodepointSet;
}

const codepoint_t CodePointPropertyObject::GetCodePointValue(codepoint_t cp) const {
    if (mSelfCodepointSet.contains(cp)) {
        return cp;
    }
    auto f = mExplicitCodepointMap.find(cp);
    if (f != mExplicitCodepointMap.end()) {
        return f->second;
    }
    llvm::report_fatal_error("codepoint property value not found");
}

const std::u32string CodePointPropertyObject::GetU32StringValue(codepoint_t cp) const {
    std::u32string s(1, GetCodePointValue(cp));
    return s;
}

const std::string CodePointPropertyObject::GetStringValue(codepoint_t cp) const {
    std::u32string s(1, GetCodePointValue(cp));
    return util::utf32ToUTF8(s);
}

std::vector<UCD::UnicodeSet> & CodePointPropertyObject::GetBitTransformSets() {
    // Return the previously computed vector of bit transformation sets, if it exists.
    if (bit_xform_sets.empty()) {
        bit_xform_sets = unicode::ComputeBitTranslationSets(mExplicitCodepointMap);
    }
    return bit_xform_sets;
}

void CodePointPropertyObject::compute_u8_movement() {
    u8_insertion_bixnum = unicode::ComputeUTF8_insertionBixNum(mExplicitCodepointMap);
    u8_deletion_bixnum = unicode::ComputeUTF8_deletionBixNum(mExplicitCodepointMap);
    u8_movement_initialized = true;
}

std::vector<UnicodeSet> & CodePointPropertyObject::GetUTF8insertionBixNum() {
    if (!u8_movement_initialized) {
        compute_u8_movement();
    }
    return u8_insertion_bixnum;
}

std::vector<UnicodeSet> & CodePointPropertyObject::GetUTF8deletionBixNum() {
    if (!u8_movement_initialized) {
        compute_u8_movement();
    }
    return u8_deletion_bixnum;
}

static UnicodeSet looselyNamed(const std::string & name, const bool names, const bool aliases);

const UnicodeSet StringPropertyObject::GetCodepointSet(const std::string & value_spec) {
    if (value_spec.empty()) {
        return mNullCodepointSet;
    } else if ((getPropertyCode() == na) || (getPropertyCode() == Name_Alias)) {
        // Names are compared under loose matching (UTS #18 RL2.5, UAX44-LM2).
        return looselyNamed(value_spec, getPropertyCode() == na, getPropertyCode() == Name_Alias);
    } else {
        UnicodeSet result_set;
        unsigned val_bytes = value_spec.length();
        codepoint_t cp;
        if (val_bytes == firstCodepointLengthAndVal(value_spec, cp)) {
            if (mSelfCodepointSet.contains(cp)) {
                result_set.insert(cp);
            }
        }
        const char * value_str = value_spec.c_str();
        const char * search_str = mStringBuffer;
        unsigned buffer_line = 0;
        while (buffer_line < mExplicitCps.size()) {
            const char * eol = strchr(search_str, '\n');
            unsigned len = eol - search_str;
            if ((len == val_bytes) && (memcmp(search_str, value_str, len) == 0)) {
                result_set.insert(mExplicitCps[buffer_line]);
            }
            buffer_line++;
            search_str = eol+1;
        }
        return result_set;
    }
}

const UnicodeSet StringPropertyObject::GetPropertyIntersection(PropertyObject * p) {
    UnicodeSet intersection;
    if (isa<CodePointPropertyObject>(p)) {
        return p->GetPropertyIntersection(this);
    }
    if (isa<StringPropertyObject>(p) || isa<StringOverridePropertyObject>(p)) {
        intersection = (mNullCodepointSet & p->GetNullSet()) + (mSelfCodepointSet & p->GetReflexiveSet());
        for (unsigned i = 0; i < mExplicitCps.size(); i++) {
            if (GetStringValue(mExplicitCps[i]) == p->GetStringValue(mExplicitCps[i])) {
                intersection.insert(mExplicitCps[i]);
            }
        }
        return intersection;
    } else return UnicodeSet();
}

const UnicodeSet StringPropertyObject::GetCodepointSetMatchingPattern(re::RE * re, GrepLinesFunctionType grep) {
    UCD::UnicodeSet matched(*re::matchableCodepoints(re) & mSelfCodepointSet);
    if (re::matchesEmptyString(re)) {
        matched.insert(mNullCodepointSet);
    }
    const unsigned bufSize = mStringOffsets[mExplicitCps.size()];
    std::vector<uint64_t> matchedLines = grep(re, mStringBuffer, bufSize);
    for (const auto v : matchedLines) {
        matched.insert(mExplicitCps[v]);
    }
    return matched;
}

const UnicodeSet StringPropertyObject::GetNullSet() const {
    return mNullCodepointSet;
}

const UnicodeSet StringPropertyObject::GetReflexiveSet() const {
    return mSelfCodepointSet;
}

const std::u32string StringPropertyObject::GetU32StringValue(codepoint_t cp) const {
    if (mNullCodepointSet.contains(cp)) return std::u32string();
    if (mSelfCodepointSet.contains(cp)) {
        std::u32string s(1, cp);
        return s;
    }
    return util::utf8ToUTF32(GetStringValue(cp));
}

const std::string StringPropertyObject::GetStringValue(codepoint_t cp) const {
    if (mNullCodepointSet.contains(cp)) return "";
    if (mSelfCodepointSet.contains(cp)) {
        std::u32string s(1, cp);
        return util::utf32ToUTF8(s);
    }
    // Otherwise, binary search through the explicit cps to find the index.
    // string index.
    unsigned lo = 0;
    unsigned hi = mExplicitCps.size()-1;
    while (lo < hi) {
        unsigned mid = (lo + hi)/2;
        if (cp <= mExplicitCps[mid]) hi = mid;
        else lo = mid + 1;
    }
    // Now lo == hi is the index of the desired string.
    unsigned offset = mStringOffsets[lo];
    unsigned lgth = mStringOffsets[lo+1] - offset - 1;
    return std::string(&mStringBuffer[offset], lgth);
}

const UnicodeSet StringOverridePropertyObject::GetCodepointSet(const std::string & value_spec) {
    // First step: get the codepoints from the base object and then remove any overridden ones.
    UnicodeSet result_set = getPropertyObject(mBaseProperty)->GetCodepointSet(value_spec) - mOverriddenSet;
    // Now search for additional entries.
    unsigned val_bytes = value_spec.length();
    const char * value_str = value_spec.c_str();
    const char * search_str = mStringBuffer;
    unsigned buffer_line = 0;
    while (buffer_line < mExplicitCps.size()) {
        const char * eol = strchr(search_str, '\n');
        unsigned len = eol - search_str;
        if ((len == val_bytes) && (memcmp(search_str, value_str, len) == 0)) {
            result_set.insert(mExplicitCps[buffer_line]);
        }
        buffer_line++;
        search_str = eol+1;
    }
    return result_set;
}

const UnicodeSet StringOverridePropertyObject::GetNullSet() const {
    return getPropertyObject(mBaseProperty)->GetNullSet() - mOverriddenSet;
}

const UnicodeSet StringOverridePropertyObject::GetReflexiveSet() const {
    return getPropertyObject(mBaseProperty)->GetReflexiveSet() - mOverriddenSet;
}

const std::u32string StringOverridePropertyObject::GetU32StringValue(codepoint_t cp) const {
    if (!mOverriddenSet.contains(cp)) return getPropertyObject(mBaseProperty)->GetU32StringValue(cp);
    return util::utf8ToUTF32(GetStringValue(cp));
}

const std::string StringOverridePropertyObject::GetStringValue(codepoint_t cp) const {
    if (!mOverriddenSet.contains(cp)) return getPropertyObject(mBaseProperty)->GetStringValue(cp);
    // Otherwise, binary search through the explicit cps to find the index.
    // string index.
    unsigned lo = 0;
    unsigned hi = mExplicitCps.size()-1;
    while (lo < hi) {
        unsigned mid = (lo + hi)/2;
        if (cp <= mExplicitCps[mid]) hi = mid;
        else lo = mid + 1;
    }
    // Now lo == hi is the index of the desired string.
    unsigned offset = mStringOffsets[lo];
    unsigned lgth = mStringOffsets[lo+1] - offset - 1;
    return std::string(&mStringBuffer[offset], lgth);
}

const UnicodeSet StringOverridePropertyObject::GetPropertyIntersection(PropertyObject * p) {
    UnicodeSet intersection = getPropertyObject(mBaseProperty)->GetPropertyIntersection(p) - mOverriddenSet;
    if (isa<CodePointPropertyObject>(p)) {
        return p->GetPropertyIntersection(this);
    }
    if (isa<StringPropertyObject>(p) || isa<StringOverridePropertyObject>(p)) {
        for (unsigned i = 0; i < mExplicitCps.size(); i++) {
            if (GetStringValue(mExplicitCps[i]) == p->GetStringValue(mExplicitCps[i])) {
                intersection.insert(mExplicitCps[i]);
            }
        }
        return intersection;
    } else return UnicodeSet();
}

const UnicodeSet StringOverridePropertyObject::GetCodepointSetMatchingPattern(re::RE * re, GrepLinesFunctionType grep) {
    PropertyObject * baseObj = getPropertyObject(mBaseProperty);
    UCD::UnicodeSet s = baseObj->GetCodepointSetMatchingPattern(re, grep) - mOverriddenSet;
    const unsigned bufSize = mStringOffsets[mExplicitCps.size()];
    std::vector<uint64_t> matchedLines = grep(re, mStringBuffer, bufSize);
    for (const auto v : matchedLines) {
        s.insert(mExplicitCps[v]);
    }
    return s;
}

unsigned StringOverridePropertyObject::MaxUnicodeInsertLength() {return mMaxLength;}

std::vector<UnicodeSet> & StringOverridePropertyObject::GetUnicodeInsertLengthBixNumSets() {
    // Return the previously computed vector of bit transformation sets, if it exists.
    if (mUnicodeInsertLengthBixNumSets.empty()) {
        for (unsigned i = 0; i < mExplicitCps.size(); i++) {
            codepoint_t cp = mExplicitCps[i];
            unsigned diff = GetU32StringValue(cp).size() - 1;
            unsigned bit = 0;
            while (diff > 0) {
                if ((diff & 1UL) == 1UL) {
                    while (mUnicodeInsertLengthBixNumSets.size() <= bit) {
                        mUnicodeInsertLengthBixNumSets.push_back(UnicodeSet());
                    }
                    mUnicodeInsertLengthBixNumSets[bit].insert(cp);
                }
                diff >>= 1;
                bit++;
            }
        }
    }
    return mUnicodeInsertLengthBixNumSets;
}

std::vector<UnicodeSet> & StringOverridePropertyObject::GetBitTransformSets(unsigned pos) {
    // Return the previously computed vector of bit transformation sets, if it exists.
    if (mBitXfrmSets.size() == 0) {
        mBitXfrmSets.resize(mMaxLength);
        std::vector<unicode::TranslationMap> xmaps(mMaxLength);
        for (unsigned i = 0; i < mExplicitCps.size(); i++) {
            codepoint_t cp = mExplicitCps[i];
            auto & s = GetU32StringValue(cp);
            for (unsigned j = 0; j < s.size(); j++) {
                xmaps[j].emplace(cp, static_cast<codepoint_t>(s[j]));
            };
        }
        mBitXfrmSets[0] = unicode::ComputeBitTranslationSets(xmaps[0], unicode::XlateMode::XorBit);
        for (unsigned j = 1; j < mMaxLength; j++) {
            mBitXfrmSets[j] = unicode::ComputeBitTranslationSets(xmaps[j], unicode::XlateMode::LiteralBit);
        }
        CodePointPropertyObject * baseObj = cast<CodePointPropertyObject>(getPropertyObject(mBaseProperty));
        unicode::BitTranslationSets baseSets = baseObj->GetBitTransformSets();
        for (unsigned i = mBitXfrmSets[0].size(); i < baseSets.size(); i++) {
            mBitXfrmSets[0].push_back(UnicodeSet());
        }
        for (unsigned i = 0; i < baseSets.size(); i++) {
            mBitXfrmSets[0][i] = mBitXfrmSets[0][i] + (baseSets[i] - mOverriddenSet);
        }
    }
    return mBitXfrmSets[pos];
}

re::RE * BoundaryPropertyObject::GetBoundaryExpression() {
    return mBoundaryExpression;
}

namespace G_ns {
    static BoundaryPropertyObject property_object{g};
}

PropertyObject * get_G_PropertyObject() {  return & G_ns::property_object; }

namespace W_ns {
    static BoundaryPropertyObject property_object{w};
}

PropertyObject * get_W_PropertyObject() {  return & W_ns::property_object; }

void BoundaryPropertyObject::SetBoundaryExpression(re::RE * e) {
    mBoundaryExpression = e;
}

const std::string & ObsoletePropertyObject::GetPropertyValueGrepString() {
    report_fatal_error(Twine("Property ") + UCD::getPropertyFullName(the_property) + " is obsolete.");
}

const UnicodeSet ObsoletePropertyObject::GetCodepointSet(const std::string &) {
    report_fatal_error(Twine("Property ") + UCD::getPropertyFullName(the_property) + " is obsolete.");
}


// The loose-matching key of a name (UAX44-LM2): upper case, without white
// space, underscores or medial hyphens (a hyphen between two letters or digits).
static std::string looseNameKey(const std::string & name, bool keepHyphens = false) {
    std::string key;
    const auto n = name.size();
    for (size_t i = 0; i < n; ++i) {
        const unsigned char c = name[i];
        if ((c == ' ') || (c == '_') || (c == '\t') || (c == '\n') || (c == '\r') || (c == '\f') || (c == '\v')) continue;
        if ((c == '-') && !keepHyphens && (i > 0) && (i + 1 < n)
            && std::isalnum(static_cast<unsigned char>(name[i - 1])) && std::isalnum(static_cast<unsigned char>(name[i + 1]))) continue;
        key.push_back(static_cast<char>(std::toupper(c)));
    }
    return key;
}

// The codepoint written in hex as in a name or a code point label: four to
// six upper-case hex digits, with no leading zero beyond the fourth digit
// ("0041", "4E00", "1F600"), within the codespace.
static bool canonicalHex(const std::string & hex, codepoint_t & cp) {
    if ((hex.size() < 4) || (hex.size() > 6) || (hex.find_first_not_of("0123456789ABCDEF") != std::string::npos)) return false;
    if ((hex.size() > 4) && (hex[0] == '0')) return false;
    cp = static_cast<codepoint_t>(std::stoul(hex, nullptr, 16));
    return cp <= UNICODE_MAX;
}

static bool isNoncharacter(const codepoint_t cp) {
    return ((cp >= 0xFDD0) && (cp <= 0xFDEF)) || ((cp & 0xFFFE) == 0xFFFE);
}

// The kinds of code point label (Unicode Standard §4.8, Table 4-11; UAX #44
// §4.8), for the code points that have no name.
enum class LabelKind {Control, Reserved, Noncharacter, PrivateUse, Surrogate};

// A name without the angle brackets that may enclose a code point label
// ("<control-0009>" as well as "control-0009").
static std::string withoutLabelBrackets(const std::string & name) {
    const auto first = name.find_first_not_of(" \t\n\r\f\v");
    const auto last = name.find_last_not_of(" \t\n\r\f\v");
    if ((first != std::string::npos) && (last > first) && (name[first] == '<') && (name[last] == '>')) {
        return name.substr(first + 1, last - first - 1);
    }
    return name;
}

// The code point labelled by key (a loose-matching key), if key is the loose
// key of a code point label: a tag (control, reserved, noncharacter,
// private-use, surrogate), a hyphen and the code point in hex, for a code point
// of the kind the tag names.
static bool codePointLabelled(const std::string & key, LabelKind & kind, codepoint_t & cp) {
    // The hyphens of the labels are medial, so they are not in the key.
    static const std::pair<const char *, LabelKind> tags[] = {
        {"CONTROL", LabelKind::Control}, {"RESERVED", LabelKind::Reserved},
        {"NONCHARACTER", LabelKind::Noncharacter}, {"PRIVATEUSE", LabelKind::PrivateUse},
        {"SURROGATE", LabelKind::Surrogate}};
    for (const auto & t : tags) {
        const std::string tag(t.first);
        if ((key.size() <= tag.size()) || (key.compare(0, tag.size(), tag) != 0)) continue;
        if (!canonicalHex(key.substr(tag.size()), cp)) return false;
        kind = t.second;
        switch (kind) {
            case LabelKind::Control:
                return getPropertyObject(gc)->GetCodepointSet("Cc").contains(cp);
            case LabelKind::PrivateUse:
                return getPropertyObject(gc)->GetCodepointSet("Co").contains(cp);
            case LabelKind::Surrogate:
                return (cp >= 0xD800) && (cp <= 0xDFFF);
            case LabelKind::Noncharacter:
                return isNoncharacter(cp);
            case LabelKind::Reserved:
                return getPropertyObject(gc)->GetCodepointSet("Cn").contains(cp) && !isNoncharacter(cp);
        }
    }
    return false;
}

static void addNamesMatching(property_t p, const std::string & key, UnicodeSet & result) {
    StringPropertyObject * obj = cast<StringPropertyObject>(getPropertyObject(p));
    const auto & cps = obj->GetExplicitCps();
    for (unsigned i = 0; i < cps.size(); ++i) {
        if (looseNameKey(obj->GetExplicitValue(i)) == key) result.insert(cps[i]);
    }
}

// The codepoints with a name (names: na and the algorithmic names) or a name
// alias (aliases: Name_Alias) loosely equal to name.
static UnicodeSet looselyNamed(const std::string & name, const bool names, const bool aliases) {
    UnicodeSet result;
    // U+1180 HANGUL JUNGSEONG O-E is told from U+116C HANGUL JUNGSEONG OE by its
    // medial hyphen, the one exception of UAX44-LM2.
    if (names && (looseNameKey(name, true) == "HANGULJUNGSEONGO-E")) {
        result.insert(0x1180);
        return result;
    }
    const std::string key = looseNameKey(name);
    if (key.empty()) return result;
    if (aliases) addNamesMatching(Name_Alias, key, result);
    if (!names) return result;
    if (key == "HANGULJUNGSEONGOE") {
        result.insert(0x116C);
        return result;
    }
    addNamesMatching(na, key, result);
    // Algorithmic names: a prefix and the codepoint in hex, for the assigned
    // codepoints without an explicit name.  (The hyphen between them is medial,
    // so it is not in the key.)
    struct HexNamed {const char * prefix; property_t prop; const char * value; codepoint_t lo; codepoint_t hi;};
    static const HexNamed hexNamed[] = {
        {"CJKCOMPATIBILITYIDEOGRAPH", sc, "Han", 0xF900, 0xFAFF},
        {"CJKCOMPATIBILITYIDEOGRAPH", sc, "Han", 0x2F800, 0x2FA1F},
        {"CJKUNIFIEDIDEOGRAPH", sc, "Han", 0, UNICODE_MAX},
        {"TANGUTIDEOGRAPH", sc, "Tangut", 0, UNICODE_MAX},
        {"KHITANSMALLSCRIPTCHARACTER", sc, "Khitan_Small_Script", 0, UNICODE_MAX},
        {"NUSHUCHARACTER", sc, "Nushu", 0, UNICODE_MAX},
        {"EGYPTIANHIEROGLYPH", sc, "Egyptian_Hieroglyphs", 0, UNICODE_MAX}};
    for (const auto & h : hexNamed) {
        const std::string prefix(h.prefix);
        if ((key.size() <= prefix.size()) || (key.compare(0, prefix.size(), prefix) != 0)) continue;
        codepoint_t cp;
        if (!canonicalHex(key.substr(prefix.size()), cp)) continue;
        if ((cp < h.lo) || (cp > h.hi)) continue;
        // In the compatibility blocks, the name is CJK COMPATIBILITY IDEOGRAPH-.
        if ((h.lo == 0) && (h.prop == sc) && (std::string(h.value) == "Han")
            && (((cp >= 0xF900) && (cp <= 0xFAFF)) || ((cp >= 0x2F800) && (cp <= 0x2FA1F)))) continue;
        if (!getPropertyObject(h.prop)->GetCodepointSet(h.value).contains(cp)) continue;
        if (getPropertyObject(gc)->GetCodepointSet("Cn").contains(cp)) continue;
        const auto & named = cast<StringPropertyObject>(getPropertyObject(na))->GetExplicitCps();
        if (std::binary_search(named.begin(), named.end(), cp)) continue;
        result.insert(cp);
    }
    // Hangul syllables: HANGUL SYLLABLE and the short names of the jamo.
    const std::string hangul("HANGULSYLLABLE");
    if ((key.size() > hangul.size()) && (key.compare(0, hangul.size(), hangul) == 0)) {
        PropertyObject * jsn = getPropertyObject(JSN);
        const std::string rest = key.substr(hangul.size());
        for (codepoint_t s = 0; s < 11172; ++s) {
            const codepoint_t L = 0x1100 + s / 588, V = 0x1161 + (s % 588) / 28, T = 0x11A7 + s % 28;
            std::string syl = jsn->GetStringValue(L) + jsn->GetStringValue(V);
            if (T != 0x11A7) syl += jsn->GetStringValue(T);
            if (syl == rest) result.insert(0xAC00 + s);
        }
    }
    return result;
}

UnicodeSet GetCodepointsNamed(const std::string & name) {
    UnicodeSet result = looselyNamed(name, true, true);
    if (!result.empty()) return result;
    // Code point labels, all but reserved-XXXX (UTS #18 RL2.5).
    LabelKind kind;
    codepoint_t cp;
    if (codePointLabelled(looseNameKey(withoutLabelBrackets(name)), kind, cp) && (kind != LabelKind::Reserved)) {
        result.insert(cp);
    }
    return result;
}

bool IsReservedCodePointLabel(const std::string & name) {
    LabelKind kind;
    codepoint_t cp;
    return codePointLabelled(looseNameKey(withoutLabelBrackets(name)), kind, cp) && (kind == LabelKind::Reserved);
}

}
