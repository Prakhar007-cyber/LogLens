// loglens-loadgen: drives a running engine over TCP and reports ingest
// throughput and acknowledgement latency.
//
//   loglens-loadgen --host 127.0.0.1 --port 7070 --connections 4 --batch 1000 --lines 1000000
#include "loggen.h"

#include "loglens/client.h"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdio>
#include <iostream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

int main(int argc, char** argv) {
    std::string host = "127.0.0.1", project = "loadgen";
    std::uint16_t port = 7070;
    std::size_t connections = 4, batch = 1000, lines = 1'000'000;
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string a = argv[i], v = argv[i + 1];
        if (a == "--host") host = v;
        else if (a == "--port") port = static_cast<std::uint16_t>(std::stoi(v));
        else if (a == "--connections") connections = std::stoull(v);
        else if (a == "--batch") batch = std::stoull(v);
        else if (a == "--lines") lines = std::stoull(v);
        else if (a == "--project") project = v;
        else {
            std::cerr << "unknown option " << a << "\n";
            return 2;
        }
    }

    const std::size_t batches_total = (lines + batch - 1) / batch;
    std::atomic<std::size_t> next_batch{0};
    std::atomic<std::uint64_t> sent_lines{0}, sent_bytes{0};
    std::mutex lat_mu;
    std::vector<double> latencies;  // per batch ack, ms

    // Pre-generate per-connection batches outside the timed region so we
    // measure the engine, not the generator.
    std::vector<std::vector<std::vector<loglens::LogEntry>>> work(connections);
    for (std::size_t b = 0; b < batches_total; ++b) {
        loglens::tools::LogGenerator g(b + 1, 1'767'225'600'000 + static_cast<std::int64_t>(b) * 2000);
        std::vector<loglens::LogEntry> v;
        const std::size_t n = std::min(batch, lines - b * batch);
        for (std::size_t i = 0; i < n; ++i) v.push_back(g.next(project));
        work[b % connections].push_back(std::move(v));
    }

    std::vector<std::thread> threads;
    const auto t0 = std::chrono::steady_clock::now();
    for (std::size_t c = 0; c < connections; ++c) {
        threads.emplace_back([&, c] {
            loglens::Client client(host, port);
            std::vector<double> local;
            for (const auto& v : work[c]) {
                const auto s = std::chrono::steady_clock::now();
                client.ingest(v);
                local.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s).count());
                sent_lines += v.size();
                for (const auto& e : v) sent_bytes += e.message.size() + e.service.size() + 30;
            }
            std::lock_guard lock(lat_mu);
            latencies.insert(latencies.end(), local.begin(), local.end());
        });
    }
    for (auto& t : threads) t.join();
    const double secs = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
    (void)next_batch;

    std::sort(latencies.begin(), latencies.end());
    auto pct = [&](double p) {
        if (latencies.empty()) return 0.0;
        return latencies[std::min(latencies.size() - 1, static_cast<std::size_t>(p * static_cast<double>(latencies.size())))];
    };
    std::printf("lines=%llu connections=%zu batch=%zu seconds=%.3f\n",
                static_cast<unsigned long long>(sent_lines.load()), connections, batch, secs);
    std::printf("throughput_lines_per_sec=%.0f  approx_MB_per_sec=%.1f\n",
                static_cast<double>(sent_lines.load()) / secs,
                static_cast<double>(sent_bytes.load()) / secs / 1e6);
    std::printf("batch_ack_ms p50=%.2f p99=%.2f max=%.2f\n", pct(0.50), pct(0.99),
                latencies.empty() ? 0.0 : latencies.back());
    return 0;
}
