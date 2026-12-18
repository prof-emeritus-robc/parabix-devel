/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <re/abnf/abnf_grammar.h>
#include <map>
#include <memory>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

//  The grammars available to regular expressions as (?&ID:rule)
//  (doc/abnf-grammars.md §1, §2.3).
//
//  A grammar directory holds rfcNNNN.abnf (the ABNF, imported from the RFC by
//  scripts/ABNF/import_abnf.py), with the ID RFCNNNN (the file name up to its
//  first dot, in upper case), and optionally rfcNNNN.manifest, saying what the
//  RFC states in prose:
//      alphabet codepoints|octets      the terminal values (default codepoints)
//      import RFCmmmm rule ...         rules used from another grammar, by
//                                      the same names, or local=rule: the
//                                      rule by the name local (uri-host=host)
//  An imported rule may be defined in the grammar by a prose value alone (the
//  reference of RFC 9110: port = <port, see [URI], Section 3.2.3>): it is then
//  the rule imported.
//  (# begins a comment).  Grammars are loaded when first asked for, with the
//  grammars they import from.  IDs and rule names are case-insensitive.

namespace re {
namespace abnf {

// A grammar that cannot be loaded: parse errors, manifest errors, imports.
class GrammarError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class GrammarRegistry {
public:
    explicit GrammarRegistry(std::string directory);
    // The registry of defaultGrammarDirectory(), shared by the process.
    static GrammarRegistry & global();
    // A grammar given by its text (for tests), in place of any file of the ID.
    void addGrammar(const std::string & id, const std::string & abnf, const std::string & manifest = "");
    // The grammar of the ID, or nullptr if there is none.  Throws GrammarError.
    const Grammar * grammar(const std::string & id);
    // The IDs of the grammars of the directory and of those added.
    std::vector<std::string> ids() const;
    const std::string & directory() const {return mDirectory;}
private:
    struct Source {
        std::string abnf;
        std::string manifest;
    };
    bool findSource(const std::string & id, Source & source) const;
    const std::string mDirectory;
    std::recursive_mutex mMutex;
    std::map<std::string, Source> mAdded;
    std::map<std::string, std::unique_ptr<Grammar>> mGrammars;
    std::map<std::string, std::string> mErrors;
    std::set<std::string> mLoading;
};

// The grammar directory: $PARABIX_ABNF_DIR if set, else the grammars installed
// with the tools (<datadir>/parabix/abnf, found as codegen::findInstalledFile
// finds it; in a build tree, a link to third_party/ietf-abnf of the source
// tree), else third_party/ietf-abnf of the source tree the tool was built
// from (if it is there); empty if none.
std::string defaultGrammarDirectory();

}
}
