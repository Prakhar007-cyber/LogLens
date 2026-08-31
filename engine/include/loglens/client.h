#pragma once

#include "loglens/engine.h"
#include "loglens/net.h"
#include "loglens/protocol.h"

#include <string>
#include <vector>

namespace loglens {

class ServerError : public std::runtime_error {
public:
    ServerError(std::string error_code, const std::string& msg)
        : std::runtime_error(msg), code(std::move(error_code)) {}
    std::string code;
};

// Synchronous client for one connection (used by tools and tests).
class Client {
public:
    Client(const std::string& host, std::uint16_t port);

    IngestAck ingest(const std::vector<LogEntry>& entries);
    nlohmann::json query(const SearchRequest& req);
    nlohmann::json stats();
    void ping();
    // Low level: send a frame and return (type, payload).
    std::pair<protocol::MsgType, std::string> call(protocol::MsgType type, std::string_view payload);

private:
    net::Socket sock_;
};

}  // namespace loglens
