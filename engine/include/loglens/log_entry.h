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

struct LogEntry {
    std::int64_t timestamp_ms = 0;  // unix epoch, milliseconds
    Level level = Level::Info;
    std::string service;
    std::string message;
};

}  // namespace loglens
