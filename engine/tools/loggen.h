#pragma once

// Deterministic synthetic log generator shared by the load generator, the
// benchmark tool and tests. Vocabulary frequencies are skewed (a few very
// common words, a long tail, plus high-cardinality request ids and IPs) so
// posting-list sizes look like real logs rather than uniform noise.

#include "loglens/log_entry.h"

#include <array>
#include <cmath>
#include <cstdint>
#include <random>
#include <string>

namespace loglens::tools {

class LogGenerator {
public:
    explicit LogGenerator(std::uint64_t seed, std::int64_t start_ms = 1'767'225'600'000,  // 2026-01-01
                          std::int64_t step_ms = 2)
        : rng_(seed), ts_(start_ms), step_(step_ms) {}

    LogEntry next(const std::string& project = "default") {
        LogEntry e;
        ts_ += static_cast<std::int64_t>(rng_() % static_cast<std::uint64_t>(2 * step_ + 1));
        e.timestamp_ms = ts_;
        e.project = project;
        const auto r = rng_() % 1000;
        e.level = r < 150 ? Level::Debug : r < 850 ? Level::Info : r < 950 ? Level::Warn
                : r < 995 ? Level::Error : Level::Fatal;
        e.service = kServices[skewed(kServices.size())];
        e.message = message(e.level);
        return e;
    }

private:
    std::size_t skewed(std::size_t n) {
        // Roughly Zipfian: index i chosen with probability ~ 1/(i+1).
        std::uniform_real_distribution<double> u(0.0, 1.0);
        const double x = u(rng_);
        auto i = static_cast<std::size_t>(std::pow(static_cast<double>(n) + 1.0, x)) - 1;
        return i < n ? i : n - 1;
    }

    std::string message(Level lvl) {
        std::string m;
        m.reserve(160);
        const auto& tmpl = (lvl >= Level::Warn) ? kProblems[skewed(kProblems.size())]
                                                : kEvents[skewed(kEvents.size())];
        m += tmpl;
        m += " method=";
        m += kMethods[rng_() % kMethods.size()];
        m += " path=/api/v1/";
        m += kResources[skewed(kResources.size())];
        m += "/";
        m += std::to_string(rng_() % 5000);
        m += " status=";
        m += (lvl >= Level::Error) ? "500" : (lvl == Level::Warn ? "429" : "200");
        m += " latency_ms=";
        m += std::to_string(1 + skewed(2000));
        m += " req_id=";
        m += hex(rng_());
        m += " client=10.";
        m += std::to_string(rng_() % 4) + "." + std::to_string(rng_() % 256) + "." +
             std::to_string(rng_() % 256);
        m += " user=u";
        m += std::to_string(skewed(50'000));
        return m;
    }

    static std::string hex(std::uint64_t v) {
        static constexpr char d[] = "0123456789abcdef";
        std::string s(12, '0');
        for (auto& c : s) {
            c = d[v & 0xF];
            v >>= 4;
        }
        return s;
    }

    static constexpr std::array<const char*, 12> kServices = {
        "api-gateway", "auth", "orders", "payments", "inventory", "search",
        "notifications", "users", "cart", "shipping", "recommendations", "billing"};
    static constexpr std::array<const char*, 10> kEvents = {
        "request completed", "cache hit", "user login succeeded", "order created",
        "payment authorized", "item added to cart", "session refreshed", "query executed",
        "email queued", "background job finished"};
    static constexpr std::array<const char*, 10> kProblems = {
        "upstream timeout", "connection reset by peer", "rate limit exceeded",
        "database deadlock detected", "payment declined", "token expired",
        "disk usage above threshold", "retrying failed request", "circuit breaker open",
        "out of memory killed worker"};
    static constexpr std::array<const char*, 5> kMethods = {"GET", "POST", "PUT", "DELETE", "PATCH"};
    static constexpr std::array<const char*, 8> kResources = {
        "users", "orders", "products", "carts", "payments", "sessions", "search", "invoices"};

    std::mt19937_64 rng_;
    std::int64_t ts_;
    std::int64_t step_;
};

}  // namespace loglens::tools
