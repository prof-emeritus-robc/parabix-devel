/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <string>
#include <vector>
#include <ucd/core/unicode_set.h>
#include <allocator/threadsafe_slaballocator.h>

namespace cc {
    
enum class ByteNumbering {LittleEndian, BigEndian};

inline std::string numberingSuffix(ByteNumbering numbering) {
    return (numbering == ByteNumbering::LittleEndian) ? "-LE" : "-BE";
}

//
// An Alphabet is the universe of characters used to form strings in 
// a given language, together with a mapping of those characters to 
// numerical character codes.
//

class Alphabet : public SlabAllocatedObject {
public:
    USE_SLAB_ALLOCATED_OBJECT_MEMORY_OPERATORS
    const std::string & getName() const { return mAlphabetName;}
    virtual const unsigned getSize() const = 0;
    enum class ClassTypeId : unsigned {UnicodeMappableAlphabet, CodeUnitAlphabet, MultiplexedAlphabet, ClusterAlphabet};
    inline ClassTypeId getClassTypeId() const {
        return mClassTypeId;
    }
    virtual ~Alphabet() {}
protected:
    Alphabet(const std::string name, const std::string code, ClassTypeId k)
    : mAlphabetName(name), mCode(code), mClassTypeId(k) {

    }
private:
    const std::string mAlphabetName;
    const std::string mCode;
    const ClassTypeId mClassTypeId;
};

class UnicodeMappableAlphabet final : public Alphabet {
public:
    //  Alphabets may be formed by some subset of Unicode characters, together
    //  with a mapping to and from Unicode.  The mapping is defined in terms of unicodeCommon:
    //  the number of character codes (if any) such that all character codes in the range
    //  0..unicodeCommon - 1 map to the same numeric value as the corresponding Unicode
    //  codepoint, together with a vector defining the Unicode codepoints for consecutive
    //  character codes (if any) above unicodeCommon - 1.
    
    UnicodeMappableAlphabet(const std::string alphabetName,
                            const std::string code,
                            unsigned unicodeCommon,
                            std::vector <UCD::codepoint_t> aboveCommon);

    static inline bool classof(const Alphabet * a) {
        return a->getClassTypeId() == ClassTypeId::UnicodeMappableAlphabet;
    }
    static inline bool classof(const void *) {return false;}
    //  The Unicode codepoint of the nth character (the character whose alphabet code is n).
    UCD::codepoint_t toUnicode(const unsigned n) const;
    
    //  The ordinal position of the character whose Unicode codepoint value is ucp.

    const unsigned getCommon() const {return mUnicodeCommon;}
    const unsigned getSize() const override {return mUnicodeCommon + mAboveCommon.size();}

protected:
    const UCD::codepoint_t mUnicodeCommon;
    const std::vector<UCD::codepoint_t> mAboveCommon;
};

class CodeUnitAlphabet final : public Alphabet {
public:
    CodeUnitAlphabet(const std::string name, const std::string code, uint8_t codeUnitBits);
    static inline bool classof(const Alphabet * a) {
        return a->getClassTypeId() == ClassTypeId::CodeUnitAlphabet;
    }
    static inline bool classof(const void *) {return false;}
    uint8_t getCodeUnitBitWidth() const { return mCodeUnitBits;}
    const unsigned getSize() const override {return 1<<mCodeUnitBits;}

private:
    const uint8_t mCodeUnitBits;
};

//  Some important alphabets are predefined.

const extern UnicodeMappableAlphabet Unicode; // Unicode("Unicode", "U", UCD::UNICODE_MAX, {})

const extern UnicodeMappableAlphabet ASCII;  // ASCII("ASCII", "A", 0x7F, {});

const extern CodeUnitAlphabet Byte; // Byte("Byte", "x8", 8);
    
const extern CodeUnitAlphabet UTF8; // UTF8("UTF8", "u8", 8);

const extern CodeUnitAlphabet UTF16; // UTF16("UTF16", "u16", 16);

//  Unicode codepoints as the units of grapheme clusters: the code unit alphabet of
//  text with one position for each codepoint and an index stream that marks clusters.
//  A cluster is one or more of them, without limit, so that the length of any
//  character class in ClusterUnits is 1 to unbounded (re::getLengthRange).
const extern UnicodeMappableAlphabet ClusterUnits; // ClusterUnits("ClusterUnits", "cu", UCD::UNICODE_MAX, {})

//  The indexed modes of the regular expression engine: lengths are in characters, each of
//  one or more code units, whose ends an index stream marks.  In the others, a code
//  unit is a character.  (For what depends on the encoding itself, as the values of the
//  code units of UTF-8 or their number in a character, test for UTF8.)
inline bool isIndexed(const Alphabet * lengthAlphabet, const Alphabet * codeUnitAlphabet) {
    return lengthAlphabet != codeUnitAlphabet;
}
    
}

