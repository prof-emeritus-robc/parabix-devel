
/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */
#pragma once

#include "../../tools/icgrep/grep_interface.h" // TODO: consider moving grep_interface to this library
#include <string>
#include <vector>
#include <sstream>
#include <atomic>
#include <memory>
#include <set>
#include <thread>
#include <filesystem>
#include <re/parse/GLOB_parser.h>
#include <kernel/core/callback.h>
#include <kernel/util/linebreak_kernel.h>
#include <kernel/re/regexp_engine.h>
#include <re/analysis/capture-ref.h>
#include <grep/grep_kernel.h>
#include <re/transforms/to_utf8.h>

namespace re { class CC; class Name; class RE; }
namespace llvm { namespace cl { class OptionCategory; } }
namespace kernel { class PipelineBuilder; }
namespace kernel { class StreamSet; }
class BaseDriver;

namespace grep {

extern unsigned ByteCClimit;

enum class GrepRecordBreakKind {Null, LF, Unicode};

// (RegionOverflow: kernel::RegionOverflowSignal)
enum GrepSignal : unsigned {BinaryFile, RegionOverflow};

class GrepCallBackObject : public kernel::SignallingObject {
public:
    GrepCallBackObject() : SignallingObject(), mBinaryFile(false) {}
    virtual ~GrepCallBackObject() {}
    virtual void handle_signal(unsigned signal);
    bool binaryFileSignalled() {return mBinaryFile;}
    // The text has a region too long for region reversal: the results are to
    // be discarded (see GrepEngine::searchAllFiles).
    bool regionOverflowSignalled() const {return mRegionOverflow;}
private:
    bool mBinaryFile;
    std::atomic<bool> mRegionOverflow{false};   // (read while the pipeline runs)
};

class MatchAccumulator : public GrepCallBackObject {
public:
    MatchAccumulator() {}
    virtual ~MatchAccumulator() {}
    virtual void accumulate_match(const size_t lineNum, char * line_start, char * line_end) = 0;
    virtual void finalize_match(char * buffer_end) {}  // default: no op
    virtual size_t getFileCount() {return 1;}  // default: return 1 for single file
    virtual size_t getFileStartPos(size_t fileNo) {return 0;}
    virtual void setBatchLineNumber(size_t fileNo, size_t batchLine) {}  // default: no op
};

extern "C" void accumulate_match_wrapper(MatchAccumulator * accum_addr, const size_t lineNum, char * line_start, char * line_end);

extern "C" void finalize_match_wrapper(MatchAccumulator * accum_addr, char * buffer_end);

extern "C" size_t get_file_count_wrapper(MatchAccumulator * accum_addr);

extern "C" size_t get_file_start_pos_wrapper(MatchAccumulator * accum_addr, size_t fileNo);

extern "C" void set_batch_line_number_wrapper(MatchAccumulator *accum_addr, size_t fileNo, size_t batchLine);

class EmitMatch;

class GrepEngine {
    // Deferred: to be searched with whole-text reversal, once every other group
    // was searched with region reversal (see searchAllFiles).
    enum class FileStatus {Pending, Deferred, GrepComplete, PrintComplete};
    typedef uint64_t (*GrepFunctionType)(uint32_t useMMap, uint32_t fileDescriptor, GrepCallBackObject &, size_t maxCount);
    typedef uint64_t (*GrepBatchFunctionType)(const char * buffer, size_t length, EmitMatch &, size_t maxCount);
    // With whole-text reversal (see ReversalStages): the forward pass, and the
    // main pipelines, which read the text from memory, and the starts of the
    // lookaheads found by the backward pass.
    typedef void (*StashFunctionType)(const char * buffer, size_t length, GrepCallBackObject &, kernel::StashBuffer & stash,
                                      kernel::StashBuffer & windows);
    typedef uint64_t (*StagedGrepFunctionType)(const char * buffer, size_t length, GrepCallBackObject &, size_t maxCount,
                                               const uint8_t * lookaheads, size_t positions,
                                               const uint8_t * windows, size_t windowPositions);
    typedef uint64_t (*StagedBatchFunctionType)(const char * buffer, size_t length, EmitMatch &, size_t maxCount,
                                                const uint8_t * lookaheads, size_t positions,
                                               const uint8_t * windows, size_t windowPositions);
public:

    enum class EngineKind {QuietMode, MatchOnly, CountOnly, CountAll, EmitMatches};

    GrepEngine(BaseDriver & driver);

    virtual ~GrepEngine() = 0;

    void setPreferMMap(bool b = true) {mPreferMMap = b;}

    void setColoring(bool b = true)  {mColoring = b;}
    void showFileNames(bool b = true) {mShowFileNames = b;}
    void setStdinLabel(std::string lbl) {mStdinLabel = lbl;}
    void showLineNumbers(bool b = true) {mShowLineNumbers = b;}
    void showByteOffsets(bool b = true) {mShowByteOffsets = b;}
    void setContextLines(unsigned before, unsigned after) {mBeforeContext = before; mAfterContext = after;}
    void setInitialTab(bool b = true) {mInitialTab = b;}

    void setMaxCount(int m) {mMaxCount = m;}
    void setInvertMatches(bool b = true) {mInvertMatches = b;}
    //  -o: only the matched text, one line per maximal span covered by
    //  nonempty matches (the union of the matches, as colored by --colors).
    void setOnlyMatching(bool b = true) {mOnlyMatching = b;}

    void suppressFileMessages(bool b = true) {mSuppressFileMessages = b;}
    void setBinaryFilesOption(argv::BinaryFilesMode mode) {mBinaryFilesMode = mode;}
    void setRecordBreak(GrepRecordBreakKind b);
    // Print each matching line with its matches replaced (see
    // re::parseReplacement): EmitMatchesEngine only.
    void setReplacement(re::RE * replacement) {mReplacement = replacement;}
    void initFileResult(const std::vector<std::filesystem::path> & filenames);
    bool haveFileBatch();
    void initRE(re::RE * re);
    virtual void grepCodeGen();
    bool searchAllFiles();
    // Whether an input file could not be read (reported unless suppressed).
    bool fileErrorFound() const {return mFileErrorFound;}
    void DoGrepThreadMethod();
    // Prints the messages of a group of files, then its results.
    void printFileGroup(unsigned i);
    virtual void showResult(uint64_t grepResult, const std::string & fileName, std::ostringstream & strm);

protected:
    bool matchesToEOLrequired();
    // Whether the results depend only on which lines have a match (-c, -l, -L, -q,
    // and the lines written, unless colored or by -o).
    bool needsOnlyMatchedLines() const;
    // Initial grep set-up.
    // Implement any required checking/processing of null characters, determine the
    // basis streams, line break stream and the U8 index stream (if required).
    void grepPrologue(kernel::PipelineBuilder & P, kernel::StreamSet * SourceStream);
    // The regular expression engine on the source made by grepPrologue.
    RE_context sourceContext() const {return RE_context{&cc::UTF8, mSource, mMatchStarts, mLineBreakStream};}
    // Its hints; and, in a pipeline with the results of whole-text reversal,
    // these (see reversalCodeGen).
    void setSourceHints(RE_PipelineBuilder & RE_PB);
    // Whole-text reversal, if the RE needs it: compiles the passes before the
    // search, before the main pipeline is built.  With --reversal=auto, region
    // reversal is tried first, if all of the inputs can be read again.
    void reversalCodeGen();
    bool inputsRereadable() const;
    void searchFileGroups();
    // The size of the largest file group (of its files that have a size).
    uint64_t largestTextBytes() const;
    // Runs them on a text: the results, the positions to read of them, and
    // the mask by which they are spread (if ReversalStages::filtered).
    void runReversalStages(const char * buffer, size_t length, kernel::ReversalResults & results) const;
    kernel::StreamSet * initialMatches(RE_PipelineBuilder & RE_PB, kernel::StreamSet * Source);
    kernel::StreamSet * matchedLines(kernel::PipelineBuilder & P, kernel::StreamSet * matches, kernel::StreamSet * linebreaks);
    kernel::StreamSet * applyMatchLimit(kernel::PipelineBuilder & P, kernel::StreamSet * matched, bool zeroAfterN = false);
    kernel::StreamSet * grepPipeline(kernel::PipelineBuilder & P, kernel::StreamSet * Source);
    // The pipeline after its source, counting the matches (countResult).
    void countPipeline(kernel::PipelineBuilder & P, kernel::StreamSet * ByteStream);
    // Searches a group of files: the results go to strm, and the messages
    // (files that cannot be read, binary files) to msgs, for the standard
    // error.
    virtual uint64_t doGrep(const std::vector<std::string> & fileNames, std::ostringstream & strm, std::ostringstream & msgs);
    // Whether an empty file can produce output (a count, or a file name for -L).
    // If not, empty files are skipped without being opened.
    virtual bool reportsEmptyFiles() const {return false;}
    int32_t openFile(const std::string & fileName, std::ostringstream & msgstrm);
    void applyColorization(kernel::PipelineBuilder & E,
                                              kernel::StreamSet * SourceCoords,
                                              kernel::StreamSet * MatchSpans,
                                              kernel::StreamSet * Basis);
    // The name to show for a file: the --label of standard input ("-").
    std::string fileLabel(const std::string & fileName) const;
    std::string linePrefix(std::string fileName);

protected:

    EngineKind mEngineKind;
    bool mSuppressFileMessages;
    argv::BinaryFilesMode mBinaryFilesMode;
    bool mPreferMMap;
    bool mColoring;
    bool mShowFileNames;
    std::string mStdinLabel;
    bool mShowLineNumbers;
    bool mShowByteOffsets = false;
    unsigned mBeforeContext;
    unsigned mAfterContext;
    bool mOutputPrinted = false;    // (printFileGroup: whether an output was printed)
    bool mInitialTab;
    bool mInvertMatches;
    int mMaxCount;
    bool mOnlyMatching = false;
    //  -o with nothing to print (-v, or a zero-width RE): the lines are
    //  searched (for the exit status), but nothing is written.
    bool mOnlyMatchingSilent = false;
    //  -o with --colors: the matched text colored (the lines are not colorized).
    bool mColorOnlyMatching = false;
    NullCharMode mNullMode;
    BaseDriver & mGrepDriver;
    GrepFunctionType mMainMethod;
    size_t mBatchSize;
    GrepBatchFunctionType mBatchMethod;
    std::unique_ptr<ReversalStages> mReversalStages;    // null: region reversal, or none
    bool mReadsReversalResults = false;                 // in the pipeline being built
    bool mMarksAnywhereInLine = false;  // (see RE_PipelineBuilder::matchRegionsPipeline)
    bool mRegionFirst = false;      // region reversal, with whole-text reversal if a region is too long
    std::atomic<bool> mWholeTextNeeded{false};          // (one was)
    StashFunctionType mStashMethod = nullptr;
    StagedGrepFunctionType mStagedMainMethod = nullptr;
    StagedBatchFunctionType mStagedBatchMethod = nullptr;

    std::atomic<unsigned> mNextFileToGrep;
    std::atomic<unsigned> mNextFileToPrint;
    std::vector<std::filesystem::path> mInputPaths;
    std::vector<std::vector<std::string>> mFileGroups;
    std::vector<std::ostringstream> mResultStrs;
    std::vector<std::ostringstream> mMessageStrs;
    // Set by the thread that searched the group, once its results and messages
    // are complete, and polled by the thread that prints them: atomic, so that
    // they are visible to it with the status.
    std::vector<std::atomic<FileStatus>> mFileStatus;
    std::atomic<bool> grepMatchFound;
    std::atomic<bool> mFileErrorFound{false};
    GrepRecordBreakKind mGrepRecordBreak;

    PreparedRE mPreparedRE;     // the RE as prepared by the regular expression engine
    re::RE * mReplacement = nullptr;
    PreparedSearchReplace mPreparedSR;  // with a replacement: the search and replace
    re:: RE * mRE;
    re::ReferenceInfo mRefInfo;
    std::string mFileSuffix;
    RE_Mode mMode;
    kernel::StreamSet * mSource;
    kernel::StreamSet * mMatchStarts;
    kernel::StreamSet * mLineBreakStream;
    kernel::StreamSet * mU8index;
    std::vector<std::string> mSpanNames;
    re::UTF8_Transformer mUTF8_Transformer;
    std::thread::id mEngineThread;
};


//
// The EmitMatches engine uses an EmitMatchesAccumulator object to concatenate together
// matched lines.

class EmitMatch : public MatchAccumulator {
    friend class EmitMatchesEngine;
public:
    EmitMatch(bool showFileNames, bool showLineNumbers, bool showContext, bool initialTab,
              GrepRecordBreakKind recordBreak = GrepRecordBreakKind::LF)
        : mShowFileNames(showFileNames),
        mShowLineNumbers(showLineNumbers),
        mContextGroups(showContext),
        mInitialTab(initialTab),
        mRecordBreak(recordBreak),
        mCurrentFile(0),
        mLastFile(0),
        mLineCount(0),
        mLineNum(0),
        mTerminated(true) {}
    void prepareBatch (const std::vector<std::string> & fileNames);
    void accumulate_match(const size_t lineNum, char * line_start, char * line_end) override;
    void finalize_match(char * buffer_end) override;
    void setContextLines(unsigned before, unsigned after) {mBeforeContext = before; mAfterContext = after;}
    void showByteOffsets(bool show) {mShowByteOffsets = show;}     // -b
    //  -o: the marks given are those of the spans (see EmitMatchesEngine::
    //  grepPipeline), or, silent, the matched lines are counted but not written.
    void setOnlyMatching(bool silent, bool color, size_t maxLines) {
        mOnlyMatching = true; mSilent = silent; mColorMatches = color; mMaxLines = maxLines;
    }
    void setFileLabel(std::string fileLabel);
    void setStringStream(std::ostringstream * s);
    size_t getFileCount() override;
    size_t getFileStartPos(size_t fileNo) override;
    void setBatchLineNumber(size_t fileNo, size_t batchLine) override;
protected:
    bool isTerminated(const char * line_start, const char * line_end) const;
    void terminateRecord();
    void emitLine(const size_t lineNum, char * line_start, char * line_end, const bool context);
    size_t byteOffset(const size_t lineNum);
    size_t nextRecordStart(size_t pos) const;
    void accumulate_span(const size_t lineNum, const bool last, char * line_start, char * line_end);
    bool mOnlyMatching = false;
    bool mSilent = false;
    bool mColorMatches = false;
    size_t mMaxLines = 0;           // -m with -o: the lines per file (0: no limit)
    size_t mFileLines = 0;          // the lines written of file mCountedFile
    unsigned mCountedFile = 0;
    bool mSpanOpen = false;         // a span started, at column mSpanColumn of its line
    size_t mSpanColumn = 0;
    bool mShowByteOffsets = false;
    size_t mBatchBytes = 0;     // (the length of the text in mBatchBuffer)
    size_t mScanPos = 0;        // (byteOffset: the start of line mScanLine)
    size_t mScanLine = 0;
    //  The context lines held until the next matched line (see accumulate_match).
    struct HeldLine {
        size_t lineNum;
        unsigned file;
        char * start;
        char * end;
    };
    std::vector<HeldLine> mHeld;
    unsigned mBeforeContext = 0;
    unsigned mAfterContext = 0;
    bool mMatchSeen = false;
    unsigned mLastMatchFile = 0;
    size_t mLastMatchLine = 0;
    bool mShowFileNames;
    bool mShowLineNumbers;
    bool mContextGroups;
    bool mInitialTab;
    GrepRecordBreakKind mRecordBreak;
    unsigned mCurrentFile;
    unsigned mLastFile;     // the file of the last line written
    size_t mLineCount;
    size_t mLineNum;
    bool mTerminated;
    // An EmitMatch object may be defined to work with a single buffer for a
    // batch of files concatenated together.  The following vectors hold information
    // for each file in the batch, namely, its name, its starting code unit
    // position in the batch and its starting line number within the batch.
    std::vector<std::string> mFileNames;
    std::vector<size_t> mFileStartPositions;
    std::vector<size_t> mFileStartLineNumbers;
    std::string mFileLabel;     // (empty without file names)
    std::ostringstream * mResultStr;
    char * mBatchBuffer;
};

class EmitMatchesEngine final : public GrepEngine {
public:
    EmitMatchesEngine(BaseDriver & driver);
    void grepPipeline(kernel::PipelineBuilder & P, kernel::StreamSet * ByteStream);
    void grepCodeGen() override;
    // The matching lines with their matches replaced (see setReplacement).
    void replacePipeline(kernel::PipelineBuilder & P, kernel::StreamSet * ByteStream);
private:
    uint64_t doGrep(const std::vector<std::string> & fileNames, std::ostringstream & strm, std::ostringstream & msgs) override;
    bool detectsBinaryByNull() const;
};

class CountOnlyEngine final : public GrepEngine {
public:
    CountOnlyEngine(BaseDriver & driver, bool CountAll = false);
private:
    bool reportsEmptyFiles() const override {return true;}
    void showResult(uint64_t grepResult, const std::string & fileName, std::ostringstream & strm) override;
};

class MatchOnlyEngine final : public GrepEngine {
public:
    MatchOnlyEngine(BaseDriver & driver, bool showFilesWithoutMatch, bool useNullSeparators);
private:
    bool reportsEmptyFiles() const override {return mRequiredCount == 0;}
    void showResult(uint64_t grepResult, const std::string & fileName, std::ostringstream & strm) override;
    unsigned mRequiredCount;
};

class QuietModeEngine final : public GrepEngine {
public:
    QuietModeEngine(BaseDriver & driver);
};







}

