#include "loglens/log_entry.h"

#include <array>

namespace loglens {
namespace {

constexpr std::array<std::string_view, kLevelCount> kLevelNames = {
    "trace", "debug", "info", "warn", "error", "fatal"};

constexpr char to_lower(char c) noexcept {
    return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
}

bool iequals(std::string_view a, std::string_view b) noexcept {
    if (a.size() != b.size()) return false;
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (to_lower(a[i]) != to_lower(b[i])) return false;
    }
    return true;
}

}  // namespace

std::string_view to_string(Level level) noexcept {
    return kLevelNames[static_cast<std::size_t>(level)];
}

std::optional<Level> parse_level(std::string_view text) noexcept {
    for (std::size_t i = 0; i < kLevelNames.size(); ++i) {
        if (iequals(text, kLevelNames[i])) return static_cast<Level>(i);
    }
    if (iequals(text, "warning")) return Level::Warn;
    return std::nullopt;
}

}  // namespace loglens
