/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <memory>
#include <vector>
#include <optional>
#include <pablo/parse/source_file.h>
#include <pablo/parse/error.h>
namespace pablo { namespace parse { class Token; } }

namespace pablo {
namespace parse {

/**
 * Base class for pablo lexer classes.
 */
class Lexer {
public:

    virtual ~Lexer() = default;

    /**
     * Converts an input stream of characters into a sequence of tokens. In the
     * event of a lexical error, std::nullopt is returned.
     * 
     * @param sourceFile A shared instance of the source file to tokenize.
     * @return A sequence of tokens or std::nullopt if a lexical error occurred.
     */
    virtual std::optional<std::vector<Token *>> tokenize(std::shared_ptr<SourceFile> sourceFile) = 0;

};

} // namespace pablo::parse
} // namespace pablo
