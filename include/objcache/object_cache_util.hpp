#pragma once

#include <filesystem>
#include <boost/config.hpp>
#include <boost/lexical_cast.hpp>
#include <cassert>
#include <cerrno>
#include <chrono>
#include <system_error>
#include <unistd.h>
#include <stdlib.h>
#include <string>
#include <sys/file.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <fstream>

#define OBJECT_FILE_EXTENSION ".o"
#define KERNEL_FILE_EXTENSION ".kernel"
#define CACHE_JANITOR_FILE_NAME "cachejanitord"

#define DAEMON_FILE "cachejanitor.pid"

#define CACHE_ENTRY_MAX_HOURS (7 * 24)
#define SECONDS_PER_HOUR (60 * 60)
#define CACHE_ENTRY_EXPIRY_PERIOD (CACHE_ENTRY_MAX_HOURS * SECONDS_PER_HOUR)

#ifdef BOOST_ATTRIBUTE_UNUSED
#define UNUSED BOOST_ATTRIBUTE_UNUSED
#else
#define UNUSED
#endif

using namespace boost;
using namespace std::chrono;
namespace fs = std::filesystem;
using ios = std::ios;

inline time_t currentTime() {
    return system_clock::to_time_t(system_clock::now());
}

// The modification time of a file, as a time_t (std::filesystem's
// last_write_time gives a file_time_type, whose clock C++17 leaves open).
// Throws fs::filesystem_error when the file cannot be read.
inline time_t lastWriteTime(const fs::path & p) {
    struct stat st;
    if (::stat(p.c_str(), &st) != 0) {
        throw fs::filesystem_error("lastWriteTime", p, std::error_code(errno, std::generic_category()));
    }
    return st.st_mtime;
}

// Sets the modification time of a file, leaving its access time (as
// boost::filesystem::last_write_time did).
inline void setLastWriteTime(const char * p, const time_t t, std::error_code & ec) noexcept {
    struct timespec times[2];
    times[0].tv_sec = 0;
    times[0].tv_nsec = UTIME_OMIT;
    times[1].tv_sec = t;
    times[1].tv_nsec = 0;
    if (::utimensat(AT_FDCWD, p, times, 0) != 0) {
        ec = std::error_code(errno, std::generic_category());
    } else {
        ec.clear();
    }
}

struct FileLock {

    FileLock(const fs::path & cachePath, const bool allowFileCreation = true) noexcept
    : mFd(open(fs::path{cachePath / DAEMON_FILE}.c_str(),
               (allowFileCreation ? O_CREAT : O_TRUNC) | O_WRONLY | O_NONBLOCK,
               S_IRUSR | S_IWUSR | S_IRGRP | S_IWGRP | S_IROTH | S_IWOTH))
    , mLocked(lock(mFd)) {

    }

    bool locked() const {
        return mLocked;
    }

    void write_pid() const noexcept {
        lseek(mFd, 0, SEEK_SET);
        const auto pid = std::to_string(getpid());
        UNUSED auto written = write(mFd, pid.c_str(), pid.length());
        assert (written == static_cast<decltype(written)>(pid.length()));
    }

    ~FileLock() noexcept {
        if (locked()) {
            unlock(mFd);
            close(mFd);
        }
    }

private:

    static bool lock(const int fd) noexcept {
        if (fd == -1) return false;
        struct flock lock = {};
        lock.l_type = F_WRLCK;
        #if SEEK_SET != 0
        lock.l_whence = SEEK_SET;
        #endif
        return fcntl(fd, F_SETLK, &lock) == 0;
    }

    static bool unlock(const int fd) noexcept {
        if (fd == -1) return false;
        struct flock lock = {};
        lock.l_type = F_UNLCK;
        #if SEEK_SET != 0
        lock.l_whence = SEEK_SET;
        #endif
        return fcntl(fd, F_SETLK, &lock) == 0;
    }

private:
    const int mFd;
    const bool mLocked;
};

