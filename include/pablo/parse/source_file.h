/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#pragma once

#include <memory>
#include <string>
#include <vector>
#include <llvm/Support/MemoryBuffer.h>
#include <boost/utility/string_view.hpp>

namespace pablo {
namespace parse {

/**
 * Wraps around an llvm::MemoryBuffer (a mapping of the file) to provide read-only
 * access to a file with LF terminated line granularity.
 * 
 * Implements a lazy approach to determinting where lines start and end in the
 * file. This means that only lines which have been scanned through using the
 * `nextLine` method can be referenced back with the `line` method.
 */
class SourceFile {
public:

    /**
     * Creates a source file instance by opening a pablo source file installed
     * with Parabix, in the pablo directory of its data directory
     * (<prefix>/share/parabix/pablo, or <build>/share/parabix/pablo in the
     * build tree, where parabix_add_pablo_src copies it).
     *
     * @param path  The path to the source file relative to that directory. For
     *              example, path = "src.pablo" will get the file:
     *              '<prefix>/share/parabix/pablo/src.pablo'.
     * @return A pointer to the newly created source file or nullptr if unable
     *  to open the file.
     */
    static std::shared_ptr<SourceFile> Relative(std::string const & path);

    /**
     * Creates a source file instance by opening the file at an unmodified path.
     * The path supplied to the function will not be modified i.e., 'src.pablo'
     * will get the file named 'src.pablo' in the current working directory of
     * the application.
     * 
     * @param path  A path to a source file.
     * @return A pointer to the newly created source file or nullptr if unable
     *  to open the file.
     */
    static std::shared_ptr<SourceFile> Absolute(std::string const & path);

public:
    SourceFile() = delete;
    explicit SourceFile(std::string const & filename);
    ~SourceFile();

    /**
     * Scans through the next line in the source file and stores a string_view
     * for the line in {@param view} as well as internally so that the line can
     * be referenced later through the `line` method.
     * 
     * Returns true if there are more source lines in the file or false if all
     * lines have been scanned through.
     * 
     * @param view where to store the string_view for the consumed source line
     * @return false if at EOF, true otherwise
     */
    bool nextLine(boost::string_view & view);

    /**
     * Returns a string view reference for a given (1-indexed) line number. The
     * line number must be less than or equal to the number of lines already
     * iterated through in the file. This means that if this source file has
     * only been scanned up to line 20, line 21 and above cannot be referenced
     * through this method.
     * 
     * @param num a 1-indexed line number
     * @return a string_view reference for the line
     */
    boost::string_view const & line(size_t num) const;

    std::string const & getFilename() const { return mFilename; }
private:
    std::string                             mFilename;
    std::unique_ptr<llvm::MemoryBuffer>     mSource;
    std::vector<boost::string_view>         mLineRefs;
    const char *                            mCursor;
};

} // namespace pablo::parse
} // namespace pablo
