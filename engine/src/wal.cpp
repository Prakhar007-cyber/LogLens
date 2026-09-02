#include "loglens/wal.h"

#include "loglens/codec.h"

namespace loglens {

WalWriter::WalWriter(const std::filesystem::path& path)
    : file_(path, File::Mode::Append), bytes_(file_.size()) {}

void WalWriter::append(std::span<const std::string> payloads) {
    buf_.clear();
    for (const auto& p : payloads) {
        if (p.size() > kMaxWalRecordBytes) throw IoError("WAL record too large");
        codec::put_u32(buf_, static_cast<std::uint32_t>(p.size()));
        codec::put_u32(buf_, codec::crc32c(p));
        buf_.append(p);
    }
    file_.write_all(buf_);
    bytes_ += buf_.size();
}

void WalWriter::sync() { file_.sync(); }

WalReadResult read_wal(const std::filesystem::path& path) {
    WalReadResult result;
    const std::string data = read_file(path);
    result.file_bytes = data.size();
    codec::Reader r(data);
    while (r.remaining() >= kWalHeaderBytes) {
        std::uint32_t len = 0, crc = 0;
        r.get(len);
        r.get(crc);
        std::string_view payload;
        if (len > kMaxWalRecordBytes || !r.get_bytes(len, payload)) break;  // torn tail
        if (codec::crc32c(payload) != crc) break;                            // corrupt
        result.records.emplace_back(payload);
        result.valid_bytes = r.position();
    }
    return result;
}

void encode_entry(std::string& out, const LogEntry& e) {
    codec::put_i64(out, e.timestamp_ms);
    codec::put_u8(out, static_cast<std::uint8_t>(e.level));
    codec::put_u16(out, static_cast<std::uint16_t>(e.project.size()));
    out.append(e.project);
    codec::put_u16(out, static_cast<std::uint16_t>(e.service.size()));
    out.append(e.service);
    codec::put_u32(out, static_cast<std::uint32_t>(e.message.size()));
    out.append(e.message);
}

bool decode_entry(codec::Reader& r, LogEntry& e) {
    std::uint8_t level = 0;
    std::uint16_t plen = 0, slen = 0;
    std::uint32_t mlen = 0;
    std::string_view proj, svc, msg;
    if (!r.get(e.timestamp_ms) || !r.get(level) || level >= kLevelCount) return false;
    if (!r.get(plen) || plen > kMaxFieldBytes || !r.get_bytes(plen, proj)) return false;
    if (!r.get(slen) || slen > kMaxFieldBytes || !r.get_bytes(slen, svc)) return false;
    if (!r.get(mlen) || mlen > kMaxMessageBytes || !r.get_bytes(mlen, msg)) return false;
    e.level = static_cast<Level>(level);
    e.project.assign(proj);
    e.service.assign(svc);
    e.message.assign(msg);
    return true;
}

std::string encode_batch(DocId first_id, std::span<const LogEntry> entries) {
    std::string out;
    std::size_t total = 12;
    for (const auto& e : entries) total += 17 + e.project.size() + e.service.size() + e.message.size();
    out.reserve(total);
    codec::put_u64(out, first_id);
    codec::put_u32(out, static_cast<std::uint32_t>(entries.size()));
    for (const auto& e : entries) encode_entry(out, e);
    return out;
}

bool decode_batch(std::string_view payload, DocId& first_id, std::vector<LogEntry>& out) {
    codec::Reader r(payload);
    std::uint32_t count = 0;
    if (!r.get(first_id) || !r.get(count)) return false;
    // Each entry is at least 17 bytes; reject absurd counts before reserving.
    if (count > r.remaining() / 17) return false;
    out.reserve(out.size() + count);
    for (std::uint32_t i = 0; i < count; ++i) {
        LogEntry e;
        if (!decode_entry(r, e)) return false;
        out.push_back(std::move(e));
    }
    return r.empty();
}

}  // namespace loglens
