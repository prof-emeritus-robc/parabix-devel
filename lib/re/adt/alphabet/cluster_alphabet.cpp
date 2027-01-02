/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/alphabet/cluster_alphabet.h>

#include <map>
#include <mutex>
#include <llvm/ADT/StringExtras.h>
#include <llvm/Support/ErrorHandling.h>
#include <llvm/Support/SHA1.h>
#include <llvm/Support/raw_ostream.h>

namespace cc {

static void writeSet(llvm::raw_ostream & out, const ClusterAlphabet::StringSet & strings) {
    char separator = '{';
    for (const std::u32string & s : strings) {
        for (const char32_t c : s) {
            out << separator;
            out.write_hex(c);
            separator = '.';
        }
        separator = ' ';
    }
    out << '}';
}

ClusterAlphabet::ClusterAlphabet(const std::string & name, const std::vector<StringSet> & stringSets)
: Alphabet(name, name, ClassTypeId::ClusterAlphabet)
, mStringSets(stringSets) {}

const ClusterAlphabet * ClusterAlphabet::get(const std::vector<StringSet> & stringSets) {
    if (stringSets.size() > MaxStringSets) {
        llvm::report_fatal_error("ClusterAlphabet: too many sets of strings");
    }
    std::string mapping;
    llvm::raw_string_ostream out(mapping);
    StringSet all;
    for (const StringSet & strings : stringSets) {
        if (strings.empty()) llvm::report_fatal_error("ClusterAlphabet: an empty set of strings");
        for (const std::u32string & s : strings) {
            if (s.size() < 2) llvm::report_fatal_error("ClusterAlphabet: a string of fewer than two code points");
            if (!all.insert(s).second) llvm::report_fatal_error("ClusterAlphabet: a string in two sets");
        }
        writeSet(out, strings);
    }
    out.flush();
    // One alphabet for each mapping, for the rest of the run.  (Its name has a digest of the
    // mapping, as the names of kernels outlive the run, in the object cache.)
    static std::mutex mutex;
    static std::map<std::string, const ClusterAlphabet *> alphabets;
    const std::lock_guard<std::mutex> lock(mutex);
    const ClusterAlphabet * & a = alphabets[mapping];
    if (a == nullptr) {
        std::string name = "Clusters";
        if (!mapping.empty()) {
            llvm::SHA1 digest;
            digest.update(mapping);
            name += "_" + llvm::toHex(digest.final(), /* LowerCase = */ true);
        }
        a = new ClusterAlphabet(name, stringSets);
    }
    return a;
}

UCD::codepoint_t ClusterAlphabet::codeOf(const std::u32string & cluster) const {
    if (cluster.size() == 1) return static_cast<UCD::codepoint_t>(cluster[0]);
    for (unsigned i = 0; i < mStringSets.size(); i++) {
        if (mStringSets[i].count(cluster)) return OtherClusters + 1 + i;
    }
    return OtherClusters;
}

std::string ClusterAlphabet::describe() const {
    std::string s;
    llvm::raw_string_ostream out(s);
    out << "d800 others";
    for (unsigned i = 0; i < mStringSets.size(); i++) {
        out << ", ";
        out.write_hex(OtherClusters + 1 + i);
        out << ' ';
        if (mStringSets[i].size() <= 16) {
            writeSet(out, mStringSets[i]);
        } else {
            out << '{' << mStringSets[i].size() << " strings}";
        }
    }
    return out.str();
}

}
