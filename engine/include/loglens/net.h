#pragma once

// Thin RAII wrapper over BSD sockets / Winsock. Blocking I/O only: each
// connection is served by one pool thread, which is simple and plenty for
// a handful of long-lived gateway connections.

#include <cstdint>
#include <stdexcept>
#include <string>
#include <string_view>

namespace loglens::net {

class NetError : public std::runtime_error {
public:
    using std::runtime_error::runtime_error;
};

#ifdef _WIN32
using socket_t = std::uintptr_t;
#else
using socket_t = int;
#endif

void init();  // WSAStartup on Windows, ignore SIGPIPE on POSIX; idempotent

class Socket {
public:
    Socket() = default;
    explicit Socket(socket_t s) : s_(s) {}
    ~Socket() { close(); }
    Socket(Socket&& o) noexcept : s_(o.release()) {}
    Socket& operator=(Socket&& o) noexcept {
        if (this != &o) {
            close();
            s_ = o.release();
        }
        return *this;
    }
    Socket(const Socket&) = delete;
    Socket& operator=(const Socket&) = delete;

    static Socket listen(const std::string& host, std::uint16_t port, int backlog = 128);
    static Socket connect(const std::string& host, std::uint16_t port);

    Socket accept() const;  // throws NetError when the listener is closed
    std::uint16_t local_port() const;

    // Returns false on clean EOF before any byte was read.
    bool read_exact(char* buf, std::size_t n) const;
    std::size_t read_some(char* buf, std::size_t n) const;  // 0 on EOF
    void write_all(std::string_view data) const;
    void set_nodelay() const;
    void shutdown() const noexcept;  // wakes a thread blocked in read/accept
    void close() noexcept;
    bool valid() const noexcept;
    socket_t release() noexcept;

private:
    socket_t s_ = invalid();
    static socket_t invalid() noexcept;
};

}  // namespace loglens::net
