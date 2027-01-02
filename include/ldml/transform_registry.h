/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>
#include <ucd/core/unicode_set.h>

//  Names of LDML transforms (UTS #35 Part 2).
//
//  A transform ID has the form Source-Target or Source-Target/Variant.  The
//  canonical name of a transform defined by a CLDR file is built from the
//  source, target and variant attributes of its <transform> element:
//  Source-Target[/Variant] for the forward direction, Target-Source[/Variant]
//  for the backward direction.  The direction attribute ("forward",
//  "backward" or "both") says which of these exist.  The alias and
//  backwardAlias attributes are space-separated lists of further names for
//  the forward and backward transforms.
//  A few further names come from ICU rather than CLDR: ICU's transform
//  index has them for CLDR-defined transforms (Tone-Digit for
//  Pinyin-NumericPinyin, Digit-Tone for its reverse), found by reading ICU
//  source.  They are registered as aliases of those transforms.
//
//  Built-in transforms (Any-NFD, Any-Lower, Any-Hex/Java, ...) are defined
//  algorithmically rather than by a file.
//
//  Lookup ignores case, and an ID without a source ("NFD", "Lower") means
//  the Any source ("Any-NFD", "Any-Lower"), as in ICU.  Also as in ICU, a
//  Unicode script name or code may stand for any other name or code of the
//  same script ("Hira-Latin" finds Hira-Latn).  A BCP 47 transform ID (an
//  alias such as und-Latn-t-und-ethi-m0-betamets) is also found with the
//  registered aliases of its field values (m0-beta-metsehaf for m0-betamets,
//  as CLDR's registry of the t extension gives them), and, as CLDR names a
//  test file, with a d0 or s0 field before -t- (d0-morse-t-am-Ethi for
//  am-Ethi-t-d0-morse).
//
//  A name that none of these finds may then be found by fallback (UTS #35
//  Part 2, Inheritance), as setNameFallback chooses: each of its source and
//  target, when a locale, is maximized by likely subtags and falls back
//  (ru_RU: ru_Cyrl_RU, ru_Cyrl, ru_RU, ru, then the script Cyrl and the
//  language's other scripts), and the variant is dropped last; a side may also
//  be the English name of a language (Russian for ru, CLDR's en.xml); each candidate
//  is looked up as above.  NameFallback::ICU follows ICU 79.1's order
//  instead.  See resolve.

namespace ldml {

enum class TransformDirection {Forward, Backward};

struct TransformEntry {
    std::string canonicalName;
    // The defining CLDR file; empty for a built-in transform.
    std::string file;
    TransformDirection direction = TransformDirection::Forward;
    // visibility="internal": used by other transforms, not for direct use.
    bool internal = false;
    std::vector<std::string> aliases;
    // The transform as applied within the filter of another, with these characters
    // (see withinFilterEntry).
    std::shared_ptr<const UCD::UnicodeSet> withinFilter;
    bool isBuiltIn() const {return file.empty();}
};

//  How a name that is not found as it is falls back (setNameFallback).
//  Off: not at all.  Spec: the laddered fallback of UTS #35 Part 2
//  (Inheritance): the variant outermost, then the target's chain, then the
//  source's.  ICU: the order of ICU 79.1 (TransliteratorRegistry::find): the
//  variant dropped at once, and each locale replaced by its script.
enum class NameFallback {Off, Spec, ICU};

struct TransformEntry;

//  The result of resolving a name (TransformRegistry::resolve).
struct NameResolution {
    const TransformEntry * entry = nullptr;   // nullptr: unknown
    bool fallback = false;                    // found by fallback, not as written
    std::string matched;                      // the candidate ID that found entry
    std::vector<std::string> candidates;      // the fallback candidates tried, in order
};

class TransformRegistry {
public:
    // Registers the built-in transforms.
    TransformRegistry();
    // Registers the transforms of every *.xml file in the directory.
    // Problems (unreadable files, files without a <transform> element,
    // names already registered for a different transform) are appended
    // to warnings.  Returns false if the directory cannot be read.
    bool loadDirectory(const std::string & dir, std::vector<std::string> & warnings);
    // Registers the transform(s) defined by one CLDR transform file.
    void loadFile(const std::string & path, std::vector<std::string> & warnings);
    // Returns nullptr for an unknown name.  The name is resolved as resolve does,
    // with fallback, so :: references in rules fall back too.
    const TransformEntry * lookup(const std::string & name) const;
    // An entry for a transform of a file as it is applied within the filter of
    // another, whose rules may be planned otherwise there (the texts of the rules
    // end with the runs of the filter, see MoveTextAnchors).  It is not among the
    // entries; its name, which tells the filter by a hash, is then looked up.
    const TransformEntry * withinFilterEntry(const TransformEntry & entry, const UCD::UnicodeSet & filter) const;
    // The name looked up as written (with the Any source implied, aliases,
    // BCP 47 field aliases and script names), then, if that fails, by the
    // fallback that setNameFallback chose.  Results are cached.
    NameResolution resolve(const std::string & name) const;
    // The fallback of names not found as written (default Spec).  To be set
    // before the first lookup.
    void setNameFallback(NameFallback mode);
    NameFallback nameFallback() const {return mFallback;}
    // Called once for each name first found by fallback (to note it on stderr).
    void setFallbackNotifier(std::function<void(const std::string & name, const NameResolution &)> f) {mNotifier = std::move(f);}
    const std::vector<TransformEntry> & entries() const {return mEntries;}
private:
    size_t addEntry(TransformEntry && e, std::vector<std::string> * warnings);
    void addName(size_t entry, const std::string & name, std::vector<std::string> * warnings);
    const TransformEntry * lookupExact(const std::string & name) const;
    NameResolution resolveUncached(const std::string & name) const;
    std::vector<TransformEntry> mEntries;
    mutable std::map<std::string, std::unique_ptr<TransformEntry>> mWithinFilter;   // by name
    std::map<std::string, size_t> mIndex;   // lower-cased name -> entry
    std::map<std::string, size_t> mScriptIndex;   // name with scripts as lower-cased codes -> entry
    std::map<std::string, std::string> mSideNames;   // lower-cased sources and targets -> as written
    NameFallback mFallback = NameFallback::Spec;
    std::function<void(const std::string &, const NameResolution &)> mNotifier;
    mutable std::unique_ptr<std::mutex> mCacheLock = std::make_unique<std::mutex>();
    mutable std::map<std::string, NameResolution> mCache;   // lower-cased name -> resolution
};

// The name of a fallback mode ("spec", "icu", "off"), and the mode of a name
// (false if it is none of these).
const char * nameFallbackName(NameFallback mode);
bool parseNameFallback(const std::string & name, NameFallback & mode);

// The default location of the CLDR transform files: $PARABIX_CLDR_DIR/common/transforms
// if that variable is set, else the CLDR data installed with the tool
// (<datadir>/parabix/cldr/common/transforms, found relative to the program as
// codegen::findInstalledFile finds it; in a build tree, a link to
// third_party/cldr of the source tree), else third_party/cldr/common/transforms
// of the source tree the tool was built from (if it is there), else
// $HOME/cldr/common/transforms.
std::string defaultTransformDirectory();

// The CLDR data of a transform directory (<cldr>/common/transforms): the CLDR
// release its UPSTREAM.md names (as "release-49-12-g267bae66b"), or "" if it
// has none (not the data imported by scripts/CLDR/import_cldr.sh).
std::string cldrRelease(const std::string & transformDirectory);

}
