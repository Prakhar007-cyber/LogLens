#include "loglens/protocol.h"

#include "loglens/codec.h"
#include "loglens/wal.h"

#include <stdexcept>

namespace loglens::protocol {

using nlohmann::json;

std::string encode_frame(MsgType type, std::string_view payload) {
    std::string out;
    out.reserve(5 + payload.size());
    codec::put_u32(out, static_cast<std::uint32_t>(payload.size() + 1));
    codec::put_u8(out, static_cast<std::uint8_t>(type));
    out.append(payload);
    return out;
}

std::string encode_ingest(const std::vector<LogEntry>& entries) {
    std::string out;
    codec::put_u32(out, static_cast<std::uint32_t>(entries.size()));
    for (const auto& e : entries) encode_entry(out, e);
    return out;
}

bool decode_ingest(std::string_view payload, std::vector<LogEntry>& out) {
    codec::Reader r(payload);
    std::uint32_t count = 0;
    if (!r.get(count) || count > kMaxBatchEntries || count > r.remaining() / 17) return false;
    out.reserve(count);
    for (std::uint32_t i = 0; i < count; ++i) {
        LogEntry e;
        if (!decode_entry(r, e)) return false;
        out.push_back(std::move(e));
    }
    return r.empty();
}

std::string encode_ingest_ok(const IngestAck& ack) {
    std::string out;
    codec::put_u64(out, ack.first_id);
    codec::put_u32(out, ack.count);
    return out;
}

bool decode_ingest_ok(std::string_view payload, IngestAck& out) {
    codec::Reader r(payload);
    return r.get(out.first_id) && r.get(out.count) && r.empty();
}

SearchRequest search_request_from_json(const json& j) {
    if (!j.is_object()) throw std::invalid_argument("query request must be a JSON object");
    SearchRequest r;
    r.query = j.value("q", std::string{});
    r.project = j.value("project", std::string{});
    if (j.contains("from") && !j["from"].is_null()) r.from_ms = j["from"].get<std::int64_t>();
    if (j.contains("to") && !j["to"].is_null()) r.to_ms = j["to"].get<std::int64_t>();
    if (j.contains("after_id") && !j["after_id"].is_null()) r.after_id = j["after_id"].get<DocId>();
    const auto limit = j.value("limit", std::int64_t{100});
    const auto buckets = j.value("buckets", std::int64_t{0});
    if (limit < 0 || buckets < 0) throw std::invalid_argument("limit/buckets must be >= 0");
    r.limit = static_cast<std::size_t>(limit);
    r.histogram_buckets = static_cast<std::size_t>(buckets);
    return r;
}

json search_request_to_json(const SearchRequest& r) {
    json j{{"q", r.query}, {"project", r.project}, {"limit", r.limit}, {"buckets", r.histogram_buckets}};
    if (r.from_ms) j["from"] = *r.from_ms;
    if (r.to_ms) j["to"] = *r.to_ms;
    if (r.after_id) j["after_id"] = *r.after_id;
    return j;
}

json entry_to_json(DocId id, const LogEntry& e) {
    return json{{"id", id},
                {"ts", e.timestamp_ms},
                {"level", std::string(to_string(e.level))},
                {"project", e.project},
                {"service", e.service},
                {"message", e.message}};
}

json search_result_to_json(const SearchResult& r) {
    json hits = json::array();
    for (const auto& h : r.hits) hits.push_back(entry_to_json(h.id, h.entry));
    json hist = json::array();
    for (const auto& b : r.histogram) hist.push_back(json{{"start", b.start_ms}, {"count", b.count}});
    return json{{"total", r.total},
                {"hits", std::move(hits)},
                {"histogram", std::move(hist)},
                {"bucket_ms", r.bucket_ms},
                {"cursor", r.cursor},
                {"took_ms", r.took_ms},
                {"sources_scanned", r.sources_scanned},
                {"sources_pruned", r.sources_pruned}};
}

json stats_to_json(const EngineStats& s) {
    return json{{"documents", s.documents},
                {"memtable_docs", s.memtable_docs},
                {"memtable_bytes", s.memtable_bytes},
                {"frozen_memtables", s.frozen_memtables},
                {"segments", s.segments},
                {"segment_bytes", s.segment_bytes},
                {"wal_bytes", s.wal_bytes},
                {"ingested_total", s.ingested_total},
                {"ingest_batches", s.ingest_batches},
                {"group_commits", s.group_commits},
                {"fsyncs", s.fsyncs},
                {"flushes", s.flushes},
                {"merges", s.merges},
                {"queries", s.queries},
                {"query_errors", s.query_errors},
                {"next_id", s.next_id},
                {"recovery",
                 {{"segments_loaded", s.recovery.segments_loaded},
                  {"segments_discarded", s.recovery.segments_discarded},
                  {"wal_files", s.recovery.wal_files},
                  {"wal_records", s.recovery.wal_records},
                  {"entries_replayed", s.recovery.entries_replayed},
                  {"torn_bytes_truncated", s.recovery.torn_bytes_truncated},
                  {"memtables_frozen", s.recovery.memtables_frozen},
                  {"millis", s.recovery.millis}}}};
}

}  // namespace loglens::protocol
