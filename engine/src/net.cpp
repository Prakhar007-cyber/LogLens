#include "loglens/net.h"

#include <cstring>
#include <mutex>

#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <csignal>
#include <netdb.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

namespace loglens::net {
namespace {

#ifdef _WIN32
constexpr socket_t kInvalid = static_cast<socket_t>(INVALID_SOCKET);
std::string last_error() { return "WSA error " + std::to_string(WSAGetLastError()); }
SOCKET raw(socket_t s) { return static_cast<SOCKET>(s); }
#else
constexpr socket_t kInvalid = -1;
std::string last_error() { return std::strerror(errno); }
int raw(socket_t s) { return s; }
#endif

// bind/connect take an int length on Winsock and a socklen_t on POSIX.
#ifdef _WIN32
int addr_len(std::size_t n) { return static_cast<int>(n); }
#else
socklen_t addr_len(socklen_t n) { return n; }
#endif

}  // namespace

socket_t Socket::invalid() noexcept { return kInvalid; }

void init() {
    static std::once_flag once;
    std::call_once(once, [] {
#ifdef _WIN32
        WSADATA d;
        if (WSAStartup(MAKEWORD(2, 2), &d) != 0) throw NetError("WSAStartup failed");
#else
        std::signal(SIGPIPE, SIG_IGN);  // broken pipes become EPIPE errors instead of killing us
#endif
    });
}

Socket Socket::listen(const std::string& host, std::uint16_t port, int backlog) {
    init();
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    hints.ai_flags = AI_PASSIVE;
    addrinfo* res = nullptr;
    const std::string p = std::to_string(port);
    if (getaddrinfo(host.empty() ? nullptr : host.c_str(), p.c_str(), &hints, &res) != 0 || !res) {
        throw NetError("cannot resolve listen address " + host);
    }
    Socket s(static_cast<socket_t>(::socket(res->ai_family, res->ai_socktype, res->ai_protocol)));
    if (!s.valid()) {
        freeaddrinfo(res);
        throw NetError("socket: " + last_error());
    }
    int one = 1;
    ::setsockopt(raw(s.s_), SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof(one));
    const int rc = ::bind(raw(s.s_), res->ai_addr, addr_len(res->ai_addrlen));
    freeaddrinfo(res);
    if (rc != 0) throw NetError("bind port " + p + ": " + last_error());
    if (::listen(raw(s.s_), backlog) != 0) throw NetError("listen: " + last_error());
    return s;
}

Socket Socket::connect(const std::string& host, std::uint16_t port) {
    init();
    addrinfo hints{};
    hints.ai_family = AF_UNSPEC;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string p = std::to_string(port);
    if (getaddrinfo(host.c_str(), p.c_str(), &hints, &res) != 0 || !res) {
        throw NetError("cannot resolve " + host);
    }
    std::string err = "no addresses";
    for (addrinfo* a = res; a; a = a->ai_next) {
        Socket s(static_cast<socket_t>(::socket(a->ai_family, a->ai_socktype, a->ai_protocol)));
        if (!s.valid()) continue;
        if (::connect(raw(s.s_), a->ai_addr, addr_len(a->ai_addrlen)) == 0) {
            freeaddrinfo(res);
            s.set_nodelay();
            return s;
        }
        err = last_error();
    }
    freeaddrinfo(res);
    throw NetError("connect " + host + ":" + p + ": " + err);
}

Socket Socket::accept() const {
    const auto c = ::accept(raw(s_), nullptr, nullptr);
    Socket s(static_cast<socket_t>(c));
    if (!s.valid()) throw NetError("accept: " + last_error());
    s.set_nodelay();
    return s;
}

std::uint16_t Socket::local_port() const {
    sockaddr_in addr{};
    socklen_t len = sizeof(addr);
    if (::getsockname(raw(s_), reinterpret_cast<sockaddr*>(&addr), &len) != 0) {
        throw NetError("getsockname: " + last_error());
    }
    return ntohs(addr.sin_port);
}

std::size_t Socket::read_some(char* buf, std::size_t n) const {
    while (true) {
#ifdef _WIN32
        const int r = ::recv(raw(s_), buf, static_cast<int>(n > (1u << 30) ? (1u << 30) : n), 0);
#else
        const ssize_t r = ::recv(raw(s_), buf, n, 0);
        if (r < 0 && errno == EINTR) continue;
#endif
        if (r < 0) throw NetError("recv: " + last_error());
        return static_cast<std::size_t>(r);
    }
}

bool Socket::read_exact(char* buf, std::size_t n) const {
    std::size_t got = 0;
    while (got < n) {
        const std::size_t r = read_some(buf + got, n - got);
        if (r == 0) {
            if (got == 0) return false;
            throw NetError("connection closed mid-frame");
        }
        got += r;
    }
    return true;
}

void Socket::write_all(std::string_view data) const {
    std::size_t sent = 0;
    while (sent < data.size()) {
        const std::size_t left = data.size() - sent;
#ifdef _WIN32
        const int r = ::send(raw(s_), data.data() + sent, static_cast<int>(left > (1u << 30) ? (1u << 30) : left), 0);
#elif defined(MSG_NOSIGNAL)
        const ssize_t r = ::send(raw(s_), data.data() + sent, left, MSG_NOSIGNAL);
        if (r < 0 && errno == EINTR) continue;
#else
        const ssize_t r = ::send(raw(s_), data.data() + sent, left, 0);
        if (r < 0 && errno == EINTR) continue;
#endif
        if (r < 0) throw NetError("send: " + last_error());
        sent += static_cast<std::size_t>(r);
    }
}

void Socket::set_nodelay() const {
    int one = 1;
    ::setsockopt(raw(s_), IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&one), sizeof(one));
}

void Socket::shutdown() const noexcept {
    if (!valid()) return;
#ifdef _WIN32
    ::shutdown(raw(s_), SD_BOTH);
#else
    ::shutdown(raw(s_), SHUT_RDWR);
#endif
}

void Socket::close() noexcept {
    if (!valid()) return;
#ifdef _WIN32
    ::closesocket(raw(s_));
#else
    ::close(raw(s_));
#endif
    s_ = kInvalid;
}

bool Socket::valid() const noexcept { return s_ != kInvalid; }

socket_t Socket::release() noexcept {
    const socket_t s = s_;
    s_ = kInvalid;
    return s;
}

}  // namespace loglens::net
