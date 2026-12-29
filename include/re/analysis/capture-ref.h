#pragma once
#include <vector>
#include <map>
#include <set>
#include <string>

namespace re {
class RE; class Capture; class Reference; class Name;


// Mapping from capture names to all references to the capture.
using RefMap = std::map<std::string, std::vector<std::string>>;

// Mapping from references to twixt expressions between
// the defining capture and the reference.
using TwixtMap = std::map<std::string, RE *>;

// Only references at a determinate place after their captures are in the
// TwixtMap: not one whose capture is in an alternative or an optional or
// repeated part that does not have the reference too, nor one repeated after
// its capture whose distance is not that of its first repetition, as in
// (a)y(?:xx\1)+.  (That distance serves where the text at it, in later
// repetitions, is matched by a reference to the same capture: (a)(?:x\1)+.)
struct ReferenceInfo {
    RefMap captureRefs;
    TwixtMap twixtREs;
};

ReferenceInfo buildReferenceInfo(RE * re);

}
