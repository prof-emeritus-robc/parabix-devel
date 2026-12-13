/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <vector>
#include <memory>
#include <pablo/parse/error.h>
#include <pablo/parse/lexer.h>

namespace pablo {
namespace parse {

/**
 * A simple byte-at-a-time, extraction based pablo lexer.
 *
 * Errors are manged by an external ErrorManager delegate. In the event of a
 * lexical error, use the external delegate to gain access to the generated
 * errors.
 */
class SimpleLexer final : public Lexer {
public:

    static std::unique_ptr<Lexer> Create(std::shared_ptr<ErrorManager> errorDelegate) {
        return std::make_unique<SimpleLexer>(std::move(errorDelegate));
    }

public:

    SimpleLexer() = delete;

    /**
     * Constructs this lexer instance with a shared reference to an error
     * manager. The reference is shared so that other components may utilize
     * the same error manager instance.
     *
     * @param errorDelegate A shared pointer to an ErrorManager instance.
     */
    explicit SimpleLexer(std::shared_ptr<ErrorManager> errorDelegate);

    /**
     * Converts an input stream of characters into a sequence of tokens. In the
     * event of a lexical error, std::nullopt is returned.
     *
     * Generated errors are stored and managed via the external ErrorManager.
     *
     * @param sourceFile A shared instance of the source file to tokenize.
     * @return A sequence of tokens or std::nullopt if a lexical error occurred.
     */
    std::optional<std::vector<Token *>> tokenize(std::shared_ptr<SourceFile> sourceFile) override;

private:

    Token * extractText();
    Token * extractIntLiteral();
    Token * extractSymbol();

    std::shared_ptr<ErrorManager>   mErrorManager;
    std::shared_ptr<SourceFile>     mCurrentSource;
    std::string_view              mCurrentLine;
    size_t                          mCurrentLineNum;
    size_t                          mCurrentColNum;
};

} // namespace pablo::parse
} // namespace pablo
