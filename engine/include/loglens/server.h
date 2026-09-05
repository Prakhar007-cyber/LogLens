#pragma once

#include "loglens/engine.h"
#include "loglens/net.h"
#include "loglens/thread_pool.h"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_set>

namespace loglens {

struct ServerOptions {
    std::string host = "0.0.0.0";
    std::uint16_t port = 7070;          // 0 = pick a free port (tests)
    bool metrics_enabled = true;
    std::uint16_t metrics_port = 9464;  // plain HTTP: GET /metrics, GET /healthz
    std::size_t max_connections = 64;
};

// One acceptor thread; each connection is served by a pool thread doing
// blocking I/O. Ingest requests from all connections meet in the engine's
// sharded queue, where the WAL writer group-commits them.
class Server {
public:
    Server(Engine& engine, ServerOptions options);
    ~Server();
    Server(const Server&) = delete;
    Server& operator=(const Server&) = delete;

    void start();
    void stop();
    std::uint16_t port() const noexcept { return port_; }
    std::uint16_t metrics_port() const noexcept { return metrics_port_; }

private:
    void accept_loop();
    void metrics_loop();
    void serve(std::shared_ptr<net::Socket> sock);
    std::string handle(std::uint8_t type, std::string_view payload);

    Engine& engine_;
    ServerOptions opts_;
    net::Socket listener_, metrics_listener_;
    std::uint16_t port_ = 0, metrics_port_ = 0;
    std::unique_ptr<ThreadPool> pool_;
    std::thread acceptor_, metrics_thread_;
    std::atomic<bool> running_{false};
    std::atomic<std::size_t> active_{0};
    std::mutex conns_mu_;
    std::unordered_set<std::shared_ptr<net::Socket>> conns_;
};

}  // namespace loglens
