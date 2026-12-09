/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <map>
#include <string>
#include <vector>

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
    bool isBuiltIn() const {return file.empty();}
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
    // Returns nullptr for an unknown name.
    const TransformEntry * lookup(const std::string & name) const;
    const std::vector<TransformEntry> & entries() const {return mEntries;}
private:
    size_t addEntry(TransformEntry && e, std::vector<std::string> * warnings);
    void addName(size_t entry, const std::string & name, std::vector<std::string> * warnings);
    std::vector<TransformEntry> mEntries;
    std::map<std::string, size_t> mIndex;   // lower-cased name -> entry
    std::map<std::string, size_t> mScriptIndex;   // name with scripts as lower-cased codes -> entry
};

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
