#include "loglens/server.h"

#include "loglens/codec.h"
#include "loglens/protocol.h"

#include <iostream>

namespace loglens {

using nlohmann::json;
using protocol::MsgType;

namespace {

std::string error_frame(std::string_view code, const std::string& message) {
    return protocol::encode_frame(MsgType::Error, json{{"code", code}, {"error", message}}.dump());
}

}  // namespace

Server::Server(Engine& engine, ServerOptions options) : engine_(engine), opts_(std::move(options)) {}

Server::~Server() { stop(); }

void Server::start() {
    listener_ = net::Socket::listen(opts_.host, opts_.port);
    port_ = listener_.local_port();
    if (opts_.metrics_enabled) {
        metrics_listener_ = net::Socket::listen(opts_.host, opts_.metrics_port);
        metrics_port_ = metrics_listener_.local_port();
    }
    pool_ = std::make_unique<ThreadPool>(opts_.max_connections);
    running_ = true;
    acceptor_ = std::thread([this] { accept_loop(); });
    if (opts_.metrics_enabled) metrics_thread_ = std::thread([this] { metrics_loop(); });
}

void Server::stop() {
    if (!running_.exchange(false)) return;
    // Wake each blocked accept() by connecting to ourselves, join the
    // thread, and only then close the listener: closing a handle another
    // thread is using is a race (Windows reuses socket handle values).
    auto wake = [](std::uint16_t port) {
        try {
            net::Socket::connect("127.0.0.1", port);
        } catch (const net::NetError&) {
        }
    };
    wake(port_);
    if (acceptor_.joinable()) acceptor_.join();
    if (opts_.metrics_enabled) wake(metrics_port_);
    if (metrics_thread_.joinable()) metrics_thread_.join();
    listener_.close();
    metrics_listener_.close();
    {
        std::lock_guard lock(conns_mu_);
        for (const auto& c : conns_) c->shutdown();
    }
    pool_.reset();  // joins workers
}

void Server::accept_loop() {
    while (running_) {
        net::Socket s;
        try {
            s = listener_.accept();
        } catch (const net::NetError&) {
            if (!running_) return;
            continue;
        }
        if (!running_) return;  // the wake-up connection from stop()
        if (active_.load() >= opts_.max_connections) {
            try {
                s.write_all(error_frame("busy", "too many connections"));
            } catch (...) {
            }
            continue;
        }
        auto sp = std::make_shared<net::Socket>(std::move(s));
        {
            std::lock_guard lock(conns_mu_);
            conns_.insert(sp);
        }
        ++active_;
        pool_->submit([this, sp] {
            serve(sp);
            --active_;
            std::lock_guard lock(conns_mu_);
            conns_.erase(sp);
        });
    }
}

void Server::serve(std::shared_ptr<net::Socket> sock) {
    std::string payload;
    try {
        while (running_) {
            char header[5];
            if (!sock->read_exact(header, sizeof(header))) return;  // client closed
            const auto len = codec::load_le<std::uint32_t>(header);
            const auto type = static_cast<std::uint8_t>(header[4]);
            if (len == 0 || len > protocol::kMaxFrameBytes) {
                sock->write_all(error_frame("bad_frame", "frame length out of range"));
                return;  // cannot resync the stream; drop the connection
            }
            payload.resize(len - 1);
            if (len > 1 && !sock->read_exact(payload.data(), payload.size())) return;
            sock->write_all(handle(type, payload));
        }
    } catch (const net::NetError&) {
        // peer went away mid-frame; nothing to report
    } catch (const std::exception& e) {
        std::cerr << "loglens: connection error: " << e.what() << "\n";
    }
}

std::string Server::handle(std::uint8_t type, std::string_view payload) {
    try {
        switch (static_cast<MsgType>(type)) {
            case MsgType::Ping:
                return protocol::encode_frame(MsgType::Pong, {});
            case MsgType::Ingest: {
                std::vector<LogEntry> entries;
                if (!protocol::decode_ingest(payload, entries)) {
                    return error_frame("bad_request", "malformed ingest batch");
                }
                const auto ack = engine_.ingest(std::move(entries));
                return protocol::encode_frame(MsgType::IngestOk, protocol::encode_ingest_ok(ack));
            }
            case MsgType::Query: {
                const auto req = protocol::search_request_from_json(json::parse(payload));
                const auto res = engine_.search(req);
                return protocol::encode_frame(MsgType::QueryOk, protocol::search_result_to_json(res).dump());
            }
            case MsgType::Stats:
                return protocol::encode_frame(MsgType::StatsOk, protocol::stats_to_json(engine_.stats()).dump());
            default:
                return error_frame("bad_request", "unknown message type " + std::to_string(type));
        }
    } catch (const QueryError& e) {
        return protocol::encode_frame(
            MsgType::Error, json{{"code", "bad_query"}, {"error", e.what()}, {"position", e.position}}.dump());
    } catch (const json::exception& e) {
        return error_frame("bad_request", std::string("invalid JSON: ") + e.what());
    } catch (const std::invalid_argument& e) {
        return error_frame("bad_request", e.what());
    } catch (const std::exception& e) {
        return error_frame("internal", e.what());
    }
}

void Server::metrics_loop() {
    while (running_) {
        net::Socket s;
        try {
            s = metrics_listener_.accept();
        } catch (const net::NetError&) {
            if (!running_) return;
            continue;
        }
        if (!running_) return;
        try {
            std::string req;
            char buf[1024];
            while (req.find("\r\n\r\n") == std::string::npos && req.size() < 8192) {
                const auto n = s.read_some(buf, sizeof(buf));
                if (n == 0) break;
                req.append(buf, n);
            }
            std::string status = "200 OK", body, ctype = "text/plain; version=0.0.4";
            if (req.rfind("GET /metrics", 0) == 0) {
                body = engine_.prometheus_metrics();
            } else if (req.rfind("GET /healthz", 0) == 0) {
                body = "ok\n";
            } else {
                status = "404 Not Found";
                body = "not found\n";
            }
            s.write_all("HTTP/1.1 " + status + "\r\nContent-Type: " + ctype +
                        "\r\nContent-Length: " + std::to_string(body.size()) +
                        "\r\nConnection: close\r\n\r\n" + body);
        } catch (const std::exception&) {
        }
    }
}

}  // namespace loglens
