/*
 *  Part of the Parabix Project, under the Open Software License 3.0.
 *  SPDX-License-Identifier: OSL-3.0
 */

#include <toolchain/toolio.h>

#include <toolchain/toolchain.h>
#include <llvm/Support/CommandLine.h>
#include <llvm/Support/raw_ostream.h>
#include <algorithm>
#include <cctype>
#include <atomic>
#include <condition_variable>
#include <deque>
#include <mutex>
#include <thread>
#include <cerrno>
#include <climits>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <ostream>
#include <streambuf>
#include <vector>
#include <fcntl.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <unistd.h>

using namespace llvm;

namespace toolio {

codegen::OptionCategory InputOutputOptions("Input and Output Options", "These options control the input and output of the tool.",
    codegen::OptionCategory::Tier::User, codegen::OptionCategory::InputOutputRank);

namespace {

bool MMapFlag = false;
bool InputOptionsRegistered = false;
bool ReadAheadFlag = true;
std::string OutputFileName;

// The data of an input read ahead by a thread: read() results queued, at
// most Limit bytes ahead of the reader (toolio_read).
struct ReadAhead {
    static constexpr size_t Limit = size_t{64} << 20;
    static constexpr size_t ReadSize = size_t{1} << 20;
    int fd;
    std::mutex lock;
    std::condition_variable changed;
    std::deque<std::vector<char>> chunks;
    size_t frontOffset = 0;         // of the first chunk, already read
    size_t buffered = 0;            // bytes queued
    bool done = false;              // the end of the input, or an error
    int error = 0;
};

// The input read ahead (one per process; never freed, as its thread may
// still be waiting for data at exit)
std::atomic<ReadAhead *> ActiveReadAhead{nullptr};

void readAheadThread(ReadAhead * const ra) {
    std::vector<char> buffer(ReadAhead::ReadSize);
    for (;;) {
        {
            std::unique_lock<std::mutex> guard(ra->lock);
            ra->changed.wait(guard, [ra] { return ra->buffered < ReadAhead::Limit; });
        }
        const ssize_t n = ::read(ra->fd, buffer.data(), buffer.size());
        if (n < 0 && errno == EINTR) {
            continue;
        }
        std::lock_guard<std::mutex> guard(ra->lock);
        if (n <= 0) {
            ra->error = (n < 0) ? errno : 0;
            ra->done = true;
            ra->changed.notify_all();
            return;
        }
        ra->chunks.emplace_back(buffer.begin(), buffer.begin() + n);
        ra->buffered += static_cast<size_t>(n);
        ra->changed.notify_all();
    }
}

// The first error of toolio_write (an errno value)
std::atomic<int> WriteError{0};

struct OutputState {
    bool opened = false;
    bool finished = false;
    int fd = -1;
    std::string shownName;      // for messages
    std::string target;         // the file replaced by the temporary file
    std::string temporary;      // written, renamed to target by finishOutput
    std::unique_ptr<raw_fd_ostream> stream;
};

OutputState & output() {
    static OutputState state;
    return state;
}

void report(const std::string & what, const int error) {
    errs() << programName() << ": " << what << ": " << std::strerror(error) << "\n";
}

// At exit without finishOutput: what out() buffered is written (an error is
// not reported, nor fatal as in raw_fd_ostream's destructor), but a temporary
// output file is removed rather than put in place.
void atExit() {
    OutputState & o = output();
    if (o.stream) {
        o.stream->flush();
        o.stream->clear_error();
        o.stream.reset();
    }
    if (!o.temporary.empty()) {
        ::unlink(o.temporary.c_str());
        o.temporary.clear();
    }
}

} // anonymous namespace

RegisterInputOptions::RegisterInputOptions() {
    static cl::opt<bool, true> MMapOption("mmap", cl::location(MMapFlag), cl::init(false),
        cl::desc("Map input files into memory, instead of reading them."), cl::cat(InputOutputOptions));
    static cl::opt<bool, true> ReadAheadOption("read-ahead", cl::location(ReadAheadFlag), cl::init(true),
        cl::desc("Read the input while compiling: a pipe or a terminal, by a thread; files, by asking the system to read them (default true)."), cl::cat(InputOutputOptions));
    InputOptionsRegistered = true;
}

RegisterOutputOptions::RegisterOutputOptions() {
    static cl::opt<std::string, true> OutputOption("output", cl::location(OutputFileName), cl::value_desc("file"),
        cl::desc("Write the output to file (- for the standard output)."), cl::cat(InputOutputOptions));
}

namespace {
Encoding DefaultEncoding = Encoding::UTF8;
std::vector<Encoding> AcceptedEncodings;
std::string OutputEncodingName;
std::string OutputEncodingDescription;
}

const char * encodingName(const Encoding e) {
    switch (e) {
    case Encoding::UTF8: return "UTF-8";
    case Encoding::UTF16: return "UTF-16";
    case Encoding::UTF16BE: return "UTF-16BE";
    case Encoding::UTF16LE: return "UTF-16LE";
    case Encoding::UTF32: return "UTF-32";
    case Encoding::UTF32BE: return "UTF-32BE";
    case Encoding::UTF32LE: return "UTF-32LE";
    }
    return "?";
}

unsigned encodingCodeUnitBits(const Encoding e) {
    switch (e) {
    case Encoding::UTF8: return 8;
    case Encoding::UTF16: case Encoding::UTF16BE: case Encoding::UTF16LE: return 16;
    default: return 32;
    }
}

bool encodingIsLittleEndian(const Encoding e) {
    return (e == Encoding::UTF16LE) || (e == Encoding::UTF32LE);
}

RegisterOutputEncodingOption::RegisterOutputEncodingOption(const Encoding defaultEncoding, std::initializer_list<Encoding> accepted) {
    DefaultEncoding = defaultEncoding;
    AcceptedEncodings.assign(accepted.begin(), accepted.end());
    OutputEncodingDescription = "Encoding of the output: ";
    for (size_t i = 0; i < AcceptedEncodings.size(); i++) {
        OutputEncodingDescription += (i ? ", " : "");
        OutputEncodingDescription += encodingName(AcceptedEncodings[i]);
    }
    OutputEncodingDescription += std::string(" (default ") + encodingName(defaultEncoding) + "; any case, '-' optional)";
    static cl::opt<std::string, true> OutputEncodingOption("output-encoding", cl::location(OutputEncodingName),
        cl::value_desc("encoding"), cl::desc(OutputEncodingDescription), cl::cat(InputOutputOptions));
    static cl::alias EncodingAlias("encoding", cl::desc("Alias for --output-encoding"), cl::aliasopt(OutputEncodingOption), cl::Hidden);
}

Encoding outputEncoding() {
    if (OutputEncodingName.empty()) return DefaultEncoding;
    std::string key;
    for (const char c : OutputEncodingName) {
        if (c != '-' && c != '_') key += static_cast<char>(toupper(static_cast<unsigned char>(c)));
    }
    for (const Encoding e : AcceptedEncodings) {
        std::string name;
        for (const char * c = encodingName(e); *c; c++) {
            if (*c != '-') name += *c;
        }
        if (name == key) return e;
    }
    std::string accepted;
    for (const Encoding e : AcceptedEncodings) {
        accepted += accepted.empty() ? "" : ", ";
        accepted += encodingName(e);
    }
    errs() << programName() << ": unsupported output encoding " << OutputEncodingName << " (supported: " << accepted << ")\n";
    exit(1);
}

const char * programName() {
    const char * const name = codegen::ProgramName;
    if (name == nullptr) {
        return "parabix";
    }
    const char * const slash = std::strrchr(name, '/');
    return slash ? slash + 1 : name;
}

bool mmapRequested() {
    return MMapFlag;
}

bool useMMapFor(const int fd) {
    struct stat st;
    return MMapFlag && ::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && ::lseek(fd, 0, SEEK_CUR) == 0;
}

void startReadAhead(const int fd) {
    if (!InputOptionsRegistered || !ReadAheadFlag || ActiveReadAhead.load() != nullptr) {
        return;
    }
    struct stat st;
    if (::fstat(fd, &st) != 0 || S_ISREG(st.st_mode) || S_ISDIR(st.st_mode)) {
        return;
    }
    ReadAhead * const ra = new ReadAhead;
    ra->fd = fd;
    ActiveReadAhead.store(ra);
    std::thread(readAheadThread, ra).detach();
}

void prefetchFiles(std::vector<std::string> names, const size_t limit) {
    if (!InputOptionsRegistered || !ReadAheadFlag || names.empty()) {
        return;
    }
    // A thread, so that opening many files does not delay the compilation
    std::thread([names = std::move(names), limit] {
        size_t remaining = limit;
        for (const std::string & name : names) {
            if (remaining == 0) {
                return;
            }
            const int fd = ::open(name.c_str(), O_RDONLY);
            if (fd < 0) {
                continue;
            }
            struct stat st;
            if (::fstat(fd, &st) == 0 && S_ISREG(st.st_mode) && st.st_size > 0) {
                const size_t n = std::min(remaining, static_cast<size_t>(st.st_size));
                remaining -= n;
                #if defined(__APPLE__)
                struct radvisory advice;
                advice.ra_offset = 0;
                advice.ra_count = static_cast<int>(std::min<size_t>(n, INT_MAX));
                ::fcntl(fd, F_RDADVISE, &advice);
                #elif defined(POSIX_FADV_WILLNEED)
                ::posix_fadvise(fd, 0, static_cast<off_t>(n), POSIX_FADV_WILLNEED);
                #endif
            }
            ::close(fd);
        }
    }).detach();
}

bool openInput(const std::string & name, Input & in) {
    in = Input{};
    if (name.empty() || name == "-") {
        in.name = "(standard input)";
        in.fd = STDIN_FILENO;
        in.isStdIn = true;
    } else {
        in.name = name;
        in.fd = ::open(name.c_str(), O_RDONLY | O_CLOEXEC);
        if (in.fd == -1) {
            report(name, errno);
            return false;
        }
    }
    struct stat st;
    if (::fstat(in.fd, &st) != 0) {
        report(in.name, errno);
        closeInput(in);
        return false;
    }
    if (S_ISDIR(st.st_mode)) {
        report(in.name, EISDIR);
        closeInput(in);
        return false;
    }
    in.isRegularFile = S_ISREG(st.st_mode);
    if (in.isRegularFile) {
        // A mapping starts at the beginning of the file, but the standard
        // input may have been read in part already: then it is read from
        // where it is.
        const off_t position = ::lseek(in.fd, 0, SEEK_CUR);
        in.start = (position > 0) ? position : 0;
        in.mappable = (position == 0);
    }
    in.useMMap = MMapFlag && in.mappable;
    if (!in.isRegularFile) {
        startReadAhead(in.fd);
    }
    return true;
}

bool openSeekableInput(const std::string & name, Input & in) {
    if (!openInput(name, in)) {
        return false;
    }
    if (in.isRegularFile) {
        return true;
    }
    // A temporary file, removed at once (it lasts while open)
    const char * const dir = std::getenv("TMPDIR");
    const std::string pattern = std::string((dir && *dir) ? dir : "/tmp") + "/parabix-input.XXXXXX";
    std::vector<char> temporary(pattern.begin(), pattern.end());
    temporary.push_back('\0');
    const int fd = ::mkstemp(temporary.data());
    if (fd == -1) {
        report("cannot create a temporary file for " + in.name, errno);
        closeInput(in);
        return false;
    }
    ::unlink(temporary.data());
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    std::vector<char> buffer(1 << 16);
    for (;;) {
        const ssize_t n = toolio_read(in.fd, buffer.data(), buffer.size());
        if (n == 0) {
            break;
        }
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            report(in.name, errno);
            ::close(fd);
            closeInput(in);
            return false;
        }
        for (ssize_t done = 0; done < n; ) {
            const ssize_t w = ::write(fd, buffer.data() + done, static_cast<size_t>(n - done));
            if (w < 0) {
                if (errno == EINTR) {
                    continue;
                }
                report("cannot copy " + in.name + " to a temporary file", errno);
                ::close(fd);
                closeInput(in);
                return false;
            }
            done += w;
        }
    }
    ::lseek(fd, 0, SEEK_SET);
    closeInput(in);
    in.fd = fd;
    in.isStdIn = false;
    in.isRegularFile = true;
    in.mappable = true;
    in.useMMap = MMapFlag;
    in.start = 0;
    in.spooled = true;
    return true;
}

int rewindInput(const Input & in) {
    if (::lseek(in.fd, static_cast<off_t>(in.start), SEEK_SET) == -1) {
        report(in.name, errno);
        return -1;
    }
    return in.fd;
}

void closeInput(Input & in) {
    if (!in.isStdIn && in.fd != -1) {
        ::close(in.fd);
    }
    in.fd = -1;
}

bool openOutput() {
    OutputState & o = output();
    if (o.opened) {
        return o.fd != -1;
    }
    o.opened = true;
    static const bool registered = (std::atexit(atExit) == 0);
    (void)registered;
    if (OutputFileName.empty() || OutputFileName == "-") {
        o.fd = STDOUT_FILENO;
        o.shownName = "write error";
        return true;
    }
    const std::string & name = OutputFileName;
    o.shownName = name;
    // The file that a symbolic link refers to is the one replaced.
    std::string target = name;
    char resolved[PATH_MAX];
    if (::realpath(name.c_str(), resolved)) {
        target = resolved;
    }
    struct stat st;
    const bool exists = (::stat(target.c_str(), &st) == 0);
    if (exists) {
        if (S_ISDIR(st.st_mode)) {
            report(name, EISDIR);
            return false;
        }
        if (::access(target.c_str(), W_OK) != 0) {
            report(name, errno);
            return false;
        }
        if (!S_ISREG(st.st_mode)) {
            // e.g., /dev/null or a FIFO: written in place
            o.fd = ::open(target.c_str(), O_WRONLY | O_CLOEXEC);
            if (o.fd == -1) {
                report(name, errno);
            }
            return o.fd != -1;
        }
    }
    // A temporary file in the same directory, renamed into place by
    // finishOutput: an output file is never left incomplete, and may also be
    // the input.
    const auto slash = target.rfind('/');
    const std::string dir = (slash == std::string::npos) ? std::string{} : target.substr(0, slash + 1);
    const std::string base = (slash == std::string::npos) ? target : target.substr(slash + 1);
    const std::string pattern = dir + "." + base + ".XXXXXX";
    std::vector<char> temporary(pattern.begin(), pattern.end());
    temporary.push_back('\0');
    const int fd = ::mkstemp(temporary.data());
    if (fd == -1) {
        report(name, errno);
        return false;
    }
    ::fcntl(fd, F_SETFD, FD_CLOEXEC);
    // The permissions of the file replaced, or those of a new file
    mode_t mode;
    if (exists) {
        mode = st.st_mode & 07777;
    } else {
        const mode_t mask = ::umask(0);
        ::umask(mask);
        mode = 0666 & ~mask;
    }
    ::fchmod(fd, mode);
    o.fd = fd;
    o.target = target;
    o.temporary = temporary.data();
    return true;
}

void setOutputFile(const std::string & name) {
    OutputFileName = name;
}

bool outputRequested() {
    return !OutputFileName.empty();
}

int outputFD() {
    OutputState & o = output();
    if (LLVM_UNLIKELY(o.finished)) {
        report_fatal_error("toolio::outputFD after finishOutput");
    }
    if (!openOutput()) {
        std::exit(EXIT_FAILURE);
    }
    return o.fd;
}

bool outputIsTerminal() {
    return ::isatty(outputFD()) == 1;
}

raw_ostream & out() {
    OutputState & o = output();
    if (!o.stream) {
        o.stream = std::make_unique<raw_fd_ostream>(outputFD(), /*shouldClose*/ false);
    }
    return *o.stream;
}

namespace {

// A std::streambuf writing to out() (which buffers).
class OutStreamBuf final : public std::streambuf {
protected:
    int_type overflow(int_type c) override {
        if (!traits_type::eq_int_type(c, traits_type::eof())) {
            out() << traits_type::to_char_type(c);
        }
        return traits_type::not_eof(c);
    }
    std::streamsize xsputn(const char * s, std::streamsize n) override {
        out().write(s, static_cast<size_t>(n));
        return n;
    }
    int sync() override {
        out().flush();
        return 0;
    }
};

} // anonymous namespace

std::ostream & stream() {
    static OutStreamBuf buffer;
    static std::ostream os(&buffer);
    return os;
}

bool finishOutput() {
    OutputState & o = output();
    if (!o.opened || o.finished) {
        return true;
    }
    o.finished = true;
    int error = WriteError.load();
    if (o.stream) {
        o.stream->flush();
        if (o.stream->has_error() && error == 0) {
            error = o.stream->error().value();
        }
        o.stream->clear_error();
        o.stream.reset();
    }
    if (!o.temporary.empty()) {
        if (::close(o.fd) != 0 && error == 0) {
            error = errno;
        }
        if (error == 0 && ::rename(o.temporary.c_str(), o.target.c_str()) != 0) {
            error = errno;
        }
        if (error != 0) {
            ::unlink(o.temporary.c_str());
        }
        o.temporary.clear();
    }
    if (error != 0) {
        report(o.shownName, error);
        return false;
    }
    return true;
}

bool useColor(const ColorMode mode, const int fd) {
    if (mode != ColorMode::Auto) {
        return mode == ColorMode::Always;
    }
    if (::isatty(fd) != 1) {
        return false;
    }
    // https://no-color.org: set and not empty
    const char * const noColor = std::getenv("NO_COLOR");
    if (noColor && *noColor) {
        return false;
    }
    const char * const term = std::getenv("TERM");
    return !(term && std::strcmp(term, "dumb") == 0);
}

}

extern "C" void toolio_write(const int fd, const void * const buf, size_t n) {
    // After an error, nothing more is written (finishOutput reports it).
    if (LLVM_UNLIKELY(toolio::WriteError.load() != 0)) {
        return;
    }
    const char * p = static_cast<const char *>(buf);
    while (n > 0) {
        const ssize_t written = ::write(fd, p, n);
        if (LLVM_UNLIKELY(written < 0)) {
            if (errno == EINTR) {
                continue;
            }
            int expected = 0;
            toolio::WriteError.compare_exchange_strong(expected, errno);
            return;
        }
        p += written;
        n -= static_cast<size_t>(written);
    }
}

extern "C" long toolio_read(const int fd, void * const buf, const size_t n) {
    toolio::ReadAhead * const ra = toolio::ActiveReadAhead.load();
    if (ra == nullptr || ra->fd != fd) {
        return ::read(fd, buf, n);
    }
    std::unique_lock<std::mutex> guard(ra->lock);
    ra->changed.wait(guard, [ra] { return ra->buffered > 0 || ra->done; });
    if (ra->buffered == 0) {
        if (ra->error != 0) {
            errno = ra->error;
            return -1;
        }
        return 0;
    }
    char * out = static_cast<char *>(buf);
    size_t copied = 0;
    while (copied < n && !ra->chunks.empty()) {
        std::vector<char> & front = ra->chunks.front();
        const size_t k = std::min(n - copied, front.size() - ra->frontOffset);
        std::memcpy(out + copied, front.data() + ra->frontOffset, k);
        copied += k;
        ra->frontOffset += k;
        if (ra->frontOffset == front.size()) {
            ra->chunks.pop_front();
            ra->frontOffset = 0;
        }
    }
    ra->buffered -= copied;
    ra->changed.notify_all();
    return static_cast<long>(copied);
}
