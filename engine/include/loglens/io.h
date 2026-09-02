#pragma once

// Minimal file abstraction over POSIX fds / Windows CRT handles. We need
// exactly four things the standard library does not give us portably:
// fsync, positional reads, truncation and an fd we control.

#include <cstdint>
#include <filesystem>
#include <mutex>
#include <stdexcept>
#include <string>
#include <string_view>

namespace loglens {

class IoError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

class File {
public:
    enum class Mode { Read, Append, Truncate };

    File() = default;
    File(const std::filesystem::path& path, Mode mode);
    ~File();
    File(File&& other) noexcept;
    File& operator=(File&& other) noexcept;
    File(const File&) = delete;
    File& operator=(const File&) = delete;

    bool is_open() const noexcept { return fd_ >= 0; }
    const std::filesystem::path& path() const noexcept { return path_; }

    void write_all(std::string_view data);
    void sync();  // fsync / _commit: data is on stable storage when this returns
    // Reads up to n bytes at offset; returns bytes read (short only at EOF).
    std::size_t pread(std::uint64_t offset, char* buf, std::size_t n) const;
    std::string read_at(std::uint64_t offset, std::size_t n) const;
    std::uint64_t size() const;
    void truncate(std::uint64_t size);
    void close();

private:
    int fd_ = -1;
    std::filesystem::path path_;
#ifdef _WIN32
    mutable std::mutex seek_mu_;  // Windows CRT has no pread; seek+read must be atomic
#endif
};

std::string read_file(const std::filesystem::path& path);
// Makes a rename durable on POSIX by fsyncing the parent directory.
// No-op on Windows, where NTFS journals metadata itself.
void sync_directory(const std::filesystem::path& dir);

}  // namespace loglens
