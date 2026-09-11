#pragma once

#include "loglens/log_entry.h"

#include <atomic>
#include <chrono>
#include <filesystem>
#include <string>

namespace loglens::test {

// Fresh directory under the system temp dir, removed on destruction.
class TempDir {
public:
    TempDir() {
        static std::atomic<int> counter{0};
        const auto stamp = std::chrono::steady_clock::now().time_since_epoch().count();
        path_ = std::filesystem::temp_directory_path() /
                ("loglens-test-" + std::to_string(stamp) + "-" + std::to_string(counter++));
        std::filesystem::create_directories(path_);
    }
    ~TempDir() {
        std::error_code ec;
        std::filesystem::remove_all(path_, ec);
    }
    TempDir(const TempDir&) = delete;
    TempDir& operator=(const TempDir&) = delete;
    const std::filesystem::path& path() const { return path_; }

private:
    std::filesystem::path path_;
};

inline LogEntry make_entry(std::int64_t ts, Level lvl, std::string svc, std::string msg,
                           std::string project = "p1") {
    return LogEntry{ts, lvl, std::move(project), std::move(svc), std::move(msg)};
}

}  // namespace loglens::test
