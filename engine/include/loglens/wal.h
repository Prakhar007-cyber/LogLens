#pragma once

// Write-ahead log.
//
// Every ingested batch is appended to the WAL (and, by default, fsynced)
// BEFORE it is acknowledged or indexed, so an acknowledged log line survives
// a crash. On startup the WAL is replayed into a fresh memtable.
//
// On-disk record framing:
//
//   +-----------+-----------+------------------------+
//   | len : u32 | crc : u32 | payload : len bytes    |
//   +-----------+-----------+------------------------+
//
// crc = CRC-32C(payload). A crash can leave a partially written record at
// the tail of the file ("torn write"). Readers stop at the first record
// whose length runs past EOF or whose CRC does not match, and recovery
// truncates the file there. Everything before that point was written
// completely and in order, so it is safe to replay.

#include "loglens/codec.h"
#include "loglens/io.h"
#include "loglens/log_entry.h"

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <span>
#include <string>
#include <vector>

namespace loglens {

enum class FsyncPolicy {
    Always,    // fsync every group commit before acking (durable, default)
    Interval,  // fsync at most every N ms (acked data can be lost on power loss)
    Never,     // leave it to the OS (benchmarks / tests only)
};

inline constexpr std::size_t kWalHeaderBytes = 8;
inline constexpr std::uint32_t kMaxWalRecordBytes = 64u * 1024 * 1024;

class WalWriter {
public:
    explicit WalWriter(const std::filesystem::path& path);

    // Frames each payload and writes all of them with one write() call.
    void append(std::span<const std::string> payloads);
    void append(const std::string& payload) { append(std::span<const std::string>(&payload, 1)); }
    void sync();

    std::uint64_t bytes() const noexcept { return bytes_; }
    const std::filesystem::path& path() const noexcept { return file_.path(); }

private:
    File file_;
    std::uint64_t bytes_ = 0;
    std::string buf_;
};

struct WalReadResult {
    std::vector<std::string> records;
    std::uint64_t valid_bytes = 0;  // offset just past the last good record
    std::uint64_t file_bytes = 0;
    bool clean() const noexcept { return valid_bytes == file_bytes; }
};

WalReadResult read_wal(const std::filesystem::path& path);

// Batch payload: u64 first_id, u32 count, then per entry
//   i64 ts, u8 level, u16 project_len, project, u16 service_len, service,
//   u32 message_len, message
std::string encode_batch(DocId first_id, std::span<const LogEntry> entries);
// Returns false on malformed input (never reads out of bounds).
bool decode_batch(std::string_view payload, DocId& first_id, std::vector<LogEntry>& out);

// Shared entry encoding (also used by segment doc blocks and the protocol).
void encode_entry(std::string& out, const LogEntry& e);
bool decode_entry(codec::Reader& r, LogEntry& out);

}  // namespace loglens
