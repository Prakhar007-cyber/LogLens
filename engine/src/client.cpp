#include "loglens/client.h"

#include "loglens/codec.h"

namespace loglens {

using protocol::MsgType;

Client::Client(const std::string& host, std::uint16_t port) : sock_(net::Socket::connect(host, port)) {}

std::pair<MsgType, std::string> Client::call(MsgType type, std::string_view payload) {
    sock_.write_all(protocol::encode_frame(type, payload));
    char header[5];
    if (!sock_.read_exact(header, sizeof(header))) throw net::NetError("server closed connection");
    const auto len = codec::load_le<std::uint32_t>(header);
    if (len == 0 || len > protocol::kMaxFrameBytes) throw net::NetError("bad response frame");
    std::string body(len - 1, '\0');
    if (len > 1 && !sock_.read_exact(body.data(), body.size())) throw net::NetError("truncated response");
    const auto rtype = static_cast<MsgType>(static_cast<std::uint8_t>(header[4]));
    if (rtype == MsgType::Error) {
        const auto j = nlohmann::json::parse(body, nullptr, false);
        if (j.is_object()) throw ServerError(j.value("code", "error"), j.value("error", body));
        throw ServerError("error", body);
    }
    return {rtype, std::move(body)};
}

IngestAck Client::ingest(const std::vector<LogEntry>& entries) {
    auto [t, body] = call(MsgType::Ingest, protocol::encode_ingest(entries));
    IngestAck ack;
    if (t != MsgType::IngestOk || !protocol::decode_ingest_ok(body, ack)) throw net::NetError("bad ingest reply");
    return ack;
}

nlohmann::json Client::query(const SearchRequest& req) {
    auto [t, body] = call(MsgType::Query, protocol::search_request_to_json(req).dump());
    if (t != MsgType::QueryOk) throw net::NetError("bad query reply");
    return nlohmann::json::parse(body);
}

nlohmann::json Client::stats() {
    auto [t, body] = call(MsgType::Stats, {});
    if (t != MsgType::StatsOk) throw net::NetError("bad stats reply");
    return nlohmann::json::parse(body);
}

void Client::ping() {
    auto [t, body] = call(MsgType::Ping, {});
    if (t != MsgType::Pong) throw net::NetError("bad ping reply");
}

}  // namespace loglens
