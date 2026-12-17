/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <re/abnf/abnf_registry.h>

#include <toolchain/install_paths.h>
#include <algorithm>
#include <cctype>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <sstream>

namespace re {
namespace abnf {

namespace {

std::string upperCase(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {return std::toupper(c);});
    return s;
}

std::string lowerCase(std::string s) {
    std::transform(s.begin(), s.end(), s.begin(), [](unsigned char c) {return std::tolower(c);});
    return s;
}

bool readFile(const std::string & path, std::string & text) {
    std::ifstream in(path);
    if (!in) return false;
    std::stringstream s;
    s << in.rdbuf();
    text = s.str();
    return true;
}

struct Manifest {
    TerminalAlphabet alphabet = TerminalAlphabet::Codepoints;
    // grammar ID -> the rules imported from it
    std::vector<std::pair<std::string, std::vector<std::string>>> imports;
};

Manifest parseManifest(const std::string & id, const std::string & text) {
    Manifest m;
    std::istringstream in(text);
    std::string line;
    unsigned lineNo = 0;
    while (std::getline(in, line)) {
        ++lineNo;
        line = line.substr(0, line.find('#'));
        std::istringstream words(line);
        std::string directive;
        if (!(words >> directive)) continue;
        auto fail = [&](const std::string & message) {
            throw GrammarError(id + " manifest, line " + std::to_string(lineNo) + ": " + message);
        };
        if (directive == "alphabet") {
            std::string a;
            words >> a;
            if (a == "codepoints") m.alphabet = TerminalAlphabet::Codepoints;
            else if (a == "octets") m.alphabet = TerminalAlphabet::Octets;
            else fail("the alphabet is codepoints or octets");
        } else if (directive == "import") {
            std::string from, rule;
            if (!(words >> from)) fail("import without a grammar ID");
            std::vector<std::string> rules;
            while (words >> rule) rules.push_back(rule);
            if (rules.empty()) fail("import from " + from + " without rules");
            m.imports.emplace_back(upperCase(from), std::move(rules));
        } else {
            fail("unknown directive " + directive);
        }
    }
    return m;
}

}

GrammarRegistry::GrammarRegistry(std::string directory) : mDirectory(std::move(directory)) {}

GrammarRegistry & GrammarRegistry::global() {
    static GrammarRegistry registry(defaultGrammarDirectory());
    return registry;
}

void GrammarRegistry::addGrammar(const std::string & id, const std::string & abnf, const std::string & manifest) {
    std::lock_guard<std::recursive_mutex> lock(mMutex);
    mAdded[upperCase(id)] = Source{abnf, manifest};
}

bool GrammarRegistry::findSource(const std::string & id, Source & source) const {
    const auto f = mAdded.find(id);
    if (f != mAdded.end()) {
        source = f->second;
        return true;
    }
    if (mDirectory.empty()) return false;
    const std::string stem = mDirectory + "/" + lowerCase(id);
    if (!readFile(stem + ".abnf", source.abnf)) return false;
    source.manifest.clear();
    readFile(stem + ".manifest", source.manifest);
    return true;
}

const Grammar * GrammarRegistry::grammar(const std::string & name) {
    const std::string id = upperCase(name);
    std::lock_guard<std::recursive_mutex> lock(mMutex);
    const auto g = mGrammars.find(id);
    if (g != mGrammars.end()) return g->second.get();
    const auto e = mErrors.find(id);
    if (e != mErrors.end()) throw GrammarError(e->second);
    Source source;
    if (!findSource(id, source)) return nullptr;
    if (mLoading.count(id)) throw GrammarError(id + ": its imports lead back to it");
    mLoading.insert(id);
    try {
        const Manifest m = parseManifest(id, source.manifest);
        std::map<std::string, Import> imports;
        for (const auto & from : m.imports) {
            const Grammar * other = grammar(from.first);
            if (other == nullptr) throw GrammarError(id + ": imports from " + from.first + ", which is not available");
            if (other->alphabet() != m.alphabet) {
                throw GrammarError(id + ": imports from " + from.first + ", whose alphabet differs");
            }
            for (const std::string & item : from.second) {
                //  local=remote: the rule remote, by the name local.
                const size_t eq = item.find('=');
                const std::string local = item.substr(0, eq);
                const std::string rule = (eq == std::string::npos) ? item : item.substr(eq + 1);
                const Rule * r = other->lookup(rule);
                if (r == nullptr) throw GrammarError(id + ": imports " + rule + ", not a rule of " + from.first);
                imports[lowerCase(local)] = Import{other, r};
            }
        }
        std::unique_ptr<Grammar> loaded;
        try {
            loaded = Grammar::parse(id, source.abnf, m.alphabet, imports);
        } catch (const ParseErrors & pe) {
            std::string message = id + ":";
            for (const ParseError & err : pe.errors()) {
                message += " line " + std::to_string(err.line) + ": " + err.message + ";";
            }
            message.pop_back();
            throw GrammarError(message);
        }
        mLoading.erase(id);
        const Grammar * result = loaded.get();
        mGrammars.emplace(id, std::move(loaded));
        return result;
    } catch (const GrammarError & err) {
        mLoading.erase(id);
        mErrors.emplace(id, err.what());
        throw;
    }
}

std::vector<std::string> GrammarRegistry::ids() const {
    std::set<std::string> ids;
    for (const auto & a : mAdded) ids.insert(a.first);
    std::error_code ec;
    if (!mDirectory.empty() && std::filesystem::is_directory(mDirectory, ec)) {
        for (const auto & entry : std::filesystem::directory_iterator(mDirectory, ec)) {
            const std::string file = entry.path().filename().string();
            const size_t dot = file.find('.');
            if (dot != std::string::npos && file.substr(dot) == ".abnf") ids.insert(upperCase(file.substr(0, dot)));
        }
    }
    return std::vector<std::string>(ids.begin(), ids.end());
}

std::string defaultGrammarDirectory() {
    const char * dir = std::getenv("PARABIX_ABNF_DIR");
    if (dir && *dir) return dir;
    const std::string installed = codegen::findInstalledFile(codegen::InstallDir::Data, "abnf");
    if (!installed.empty()) return installed;
#ifdef PARABIX_SOURCE_ABNF_DIR
    std::error_code ec;
    if (std::filesystem::is_directory(PARABIX_SOURCE_ABNF_DIR, ec)) return PARABIX_SOURCE_ABNF_DIR;
#endif
    return "";
}

}
}
