#include "loglens/io.h"

#include <cerrno>
#include <cstring>
#include <utility>

#ifdef _WIN32
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#else
#include <fcntl.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace loglens {
namespace {

[[noreturn]] void fail(const std::string& what, const std::filesystem::path& p) {
    throw IoError(what + " '" + p.string() + "': " + std::strerror(errno));
}

}  // namespace

File::File(const std::filesystem::path& path, Mode mode) : path_(path) {
#ifdef _WIN32
    int flags = _O_BINARY | _O_NOINHERIT;
    switch (mode) {
        case Mode::Read: flags |= _O_RDONLY; break;
        case Mode::Append: flags |= _O_RDWR | _O_CREAT | _O_APPEND; break;
        case Mode::Truncate: flags |= _O_RDWR | _O_CREAT | _O_TRUNC; break;
    }
    fd_ = _wopen(path.wstring().c_str(), flags, _S_IREAD | _S_IWRITE);
#else
    int flags = O_CLOEXEC;
    switch (mode) {
        case Mode::Read: flags |= O_RDONLY; break;
        case Mode::Append: flags |= O_RDWR | O_CREAT | O_APPEND; break;
        case Mode::Truncate: flags |= O_RDWR | O_CREAT | O_TRUNC; break;
    }
    fd_ = ::open(path.c_str(), flags, 0644);
#endif
    if (fd_ < 0) fail("open", path);
}

File::~File() { close(); }

File::File(File&& other) noexcept
    : fd_(std::exchange(other.fd_, -1)), path_(std::move(other.path_)) {}

File& File::operator=(File&& other) noexcept {
    if (this != &other) {
        close();
        fd_ = std::exchange(other.fd_, -1);
        path_ = std::move(other.path_);
    }
    return *this;
}

void File::write_all(std::string_view data) {
    const char* p = data.data();
    std::size_t left = data.size();
    while (left > 0) {
#ifdef _WIN32
        const unsigned chunk = left > (1u << 30) ? (1u << 30) : static_cast<unsigned>(left);
        const int n = ::_write(fd_, p, chunk);
#else
        const ssize_t n = ::write(fd_, p, left);
#endif
        if (n < 0) {
            if (errno == EINTR) continue;
            fail("write", path_);
        }
        p += n;
        left -= static_cast<std::size_t>(n);
    }
}

void File::sync() {
#ifdef _WIN32
    if (::_commit(fd_) != 0) fail("fsync", path_);
#elif defined(__APPLE__)
    if (::fsync(fd_) != 0) fail("fsync", path_);
#else
    if (::fdatasync(fd_) != 0) fail("fdatasync", path_);
#endif
}

std::size_t File::pread(std::uint64_t offset, char* buf, std::size_t n) const {
    std::size_t total = 0;
#ifdef _WIN32
    std::lock_guard lock(seek_mu_);
    if (::_lseeki64(fd_, static_cast<long long>(offset), SEEK_SET) < 0) fail("seek", path_);
    while (total < n) {
        const unsigned chunk =
            (n - total) > (1u << 30) ? (1u << 30) : static_cast<unsigned>(n - total);
        const int r = ::_read(fd_, buf + total, chunk);
        if (r < 0) fail("read", path_);
        if (r == 0) break;
        total += static_cast<std::size_t>(r);
    }
#else
    while (total < n) {
        const ssize_t r = ::pread(fd_, buf + total, n - total, static_cast<off_t>(offset + total));
        if (r < 0) {
            if (errno == EINTR) continue;
            fail("pread", path_);
        }
        if (r == 0) break;
        total += static_cast<std::size_t>(r);
    }
#endif
    return total;
}

std::string File::read_at(std::uint64_t offset, std::size_t n) const {
    std::string out(n, '\0');
    out.resize(pread(offset, out.data(), n));
    return out;
}

std::uint64_t File::size() const {
#ifdef _WIN32
    struct _stat64 st {};
    if (::_fstat64(fd_, &st) != 0) fail("stat", path_);
#else
    struct stat st {};
    if (::fstat(fd_, &st) != 0) fail("stat", path_);
#endif
    return static_cast<std::uint64_t>(st.st_size);
}

void File::truncate(std::uint64_t size) {
#ifdef _WIN32
    if (::_chsize_s(fd_, static_cast<long long>(size)) != 0) fail("truncate", path_);
#else
    if (::ftruncate(fd_, static_cast<off_t>(size)) != 0) fail("truncate", path_);
#endif
}

void File::close() {
    if (fd_ >= 0) {
#ifdef _WIN32
        ::_close(fd_);
#else
        ::close(fd_);
#endif
        fd_ = -1;
    }
}

std::string read_file(const std::filesystem::path& path) {
    File f(path, File::Mode::Read);
    return f.read_at(0, static_cast<std::size_t>(f.size()));
}

void sync_directory([[maybe_unused]] const std::filesystem::path& dir) {
#ifndef _WIN32
    const int fd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (fd < 0) fail("open dir", dir);
    ::fsync(fd);
    ::close(fd);
#endif
}

}  // namespace loglens
