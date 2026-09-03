#pragma once

// Wire protocol: length-prefixed frames over TCP.
//
//   +-------------+-----------+----------------------+
//   | length: u32 | type: u8  | payload              |
//   +-------------+-----------+----------------------+
//   length = 1 + payload size (little-endian), at most kMaxFrameBytes.
//
// Requests and responses strictly alternate on a connection (no
// multiplexing), so a client pipelines by opening more connections.
//
// INGEST payload is binary (u32 count + entries, same encoding as the WAL)
// because it is the hot path; QUERY/STATS use JSON because they are small,
// human-debuggable, and the gateway is JavaScript. Response type is the
// request type | 0x80, or ERROR with a JSON body {"error", "code"}.

#include "loglens/engine.h"
#include "loglens/log_entry.h"
#include "loglens/search.h"

#include <nlohmann/json.hpp>

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace loglens::protocol {

enum class MsgType : std::uint8_t {
    Ingest = 0x01,
    Query = 0x02,
    Stats = 0x03,
    Ping = 0x04,
    IngestOk = 0x81,
    QueryOk = 0x82,
    StatsOk = 0x83,
    Pong = 0x84,
    Error = 0xFF,
};

inline constexpr std::uint32_t kMaxFrameBytes = 32u << 20;
inline constexpr std::uint32_t kMaxBatchEntries = 100'000;

std::string encode_frame(MsgType type, std::string_view payload);

std::string encode_ingest(const std::vector<LogEntry>& entries);
bool decode_ingest(std::string_view payload, std::vector<LogEntry>& out);
std::string encode_ingest_ok(const IngestAck& ack);
bool decode_ingest_ok(std::string_view payload, IngestAck& out);

// Throws nlohmann::json::exception / std::invalid_argument on bad input.
SearchRequest search_request_from_json(const nlohmann::json& j);
nlohmann::json search_request_to_json(const SearchRequest& r);
nlohmann::json search_result_to_json(const SearchResult& r);
nlohmann::json stats_to_json(const EngineStats& s);
nlohmann::json entry_to_json(DocId id, const LogEntry& e);

}  // namespace loglens::protocol
