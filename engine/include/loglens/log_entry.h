#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <string_view>

namespace loglens {

// Document ids are assigned by the engine in strictly increasing order.
// Monotonic ids keep every posting list sorted for free (append-only),
// which makes intersections linear merges and makes "newest first" a
// reverse walk instead of a sort.
using DocId = std::uint64_t;

enum class Level : std::uint8_t { Trace = 0, Debug, Info, Warn, Error, Fatal };
inline constexpr std::size_t kLevelCount = 6;

std::string_view to_string(Level level) noexcept;
// Case-insensitive; accepts "warning" as an alias of "warn".
std::optional<Level> parse_level(std::string_view text) noexcept;

// `project` is the tenant: the gateway always scopes queries to one project,
// so it is indexed like a field and never tokenized.
struct LogEntry {
    std::int64_t timestamp_ms = 0;  // unix epoch, milliseconds
    Level level = Level::Info;
    std::string project;
    std::string service;
    std::string message;

    friend bool operator==(const LogEntry&, const LogEntry&) = default;
};

// Hard limits enforced at ingest (protocol + WAL encode them in u16/u32).
inline constexpr std::size_t kMaxFieldBytes = 256;          // project, service
inline constexpr std::size_t kMaxMessageBytes = 64 * 1024;  // one log line

}  // namespace loglens
