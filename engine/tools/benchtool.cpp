// loglens-benchtool: in-process end-to-end benchmarks used for the README.
//
//   loglens-benchtool --dir bench-data --lines 1000000 [--producers 4]
//                     [--batch 1000] [--fsync always|interval|never]
//
// Measures, on a fresh data directory:
//   1. ingest throughput (lines/sec until every batch is acknowledged)
//   2. on-disk index size per 1M lines after flush + full compaction
//   3. query latency p50/p99 for a fixed query mix (over segments)
//   4. crash recovery time: ingest with no flush, abandon (simulated kill),
//      reopen and time WAL replay
#include "loggen.h"

#include "loglens/engine.h"
#include "loglens/wal.h"

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <future>
#include <iostream>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

namespace {

double since_ms(Clock::time_point t) {
    return std::chrono::duration<double, std::milli>(Clock::now() - t).count();
}

std::vector<std::vector<loglens::LogEntry>> make_batches(std::size_t lines, std::size_t batch,
                                                         std::uint64_t& raw_bytes) {
    std::vector<std::vector<loglens::LogEntry>> out;
    loglens::tools::LogGenerator g(2026);
    raw_bytes = 0;
    for (std::size_t done = 0; done < lines;) {
        const std::size_t n = std::min(batch, lines - done);
        std::vector<loglens::LogEntry> v;
        v.reserve(n);
        for (std::size_t i = 0; i < n; ++i) {
            v.push_back(g.next("bench"));
            // "Raw" size = a typical text log line: ISO timestamp + level + service + message.
            raw_bytes += 24 + 6 + v.back().service.size() + v.back().message.size() + 3;
        }
        out.push_back(std::move(v));
        done += n;
    }
    return out;
}

double ingest_all(loglens::Engine& engine, const std::vector<std::vector<loglens::LogEntry>>& batches,
                  std::size_t producers) {
    const auto t0 = Clock::now();
    std::vector<std::thread> threads;
    for (std::size_t p = 0; p < producers; ++p) {
        threads.emplace_back([&, p] {
            // Keep a window of in-flight batches per producer, like several
            // gateway connections would.
            std::vector<std::future<loglens::IngestAck>> inflight;
            for (std::size_t i = p; i < batches.size(); i += producers) {
                inflight.push_back(engine.ingest_async(batches[i]));
                if (inflight.size() >= 4) {
                    inflight.front().get();
                    inflight.erase(inflight.begin());
                }
            }
            for (auto& f : inflight) f.get();
        });
    }
    for (auto& t : threads) t.join();
    return since_ms(t0);
}

double pct(std::vector<double> v, double p) {
    if (v.empty()) return 0;
    std::sort(v.begin(), v.end());
    return v[std::min(v.size() - 1, static_cast<std::size_t>(p * static_cast<double>(v.size())))];
}

}  // namespace

int main(int argc, char** argv) {
    fs::path dir = "bench-data";
    std::size_t lines = 1'000'000, producers = 4, batch = 1000, query_runs = 200;
    std::string fsync = "always";
    for (int i = 1; i + 1 < argc; i += 2) {
        const std::string a = argv[i], v = argv[i + 1];
        if (a == "--dir") dir = v;
        else if (a == "--lines") lines = std::stoull(v);
        else if (a == "--producers") producers = std::stoull(v);
        else if (a == "--batch") batch = std::stoull(v);
        else if (a == "--fsync") fsync = v;
        else if (a == "--query-runs") query_runs = std::stoull(v);
        else {
            std::cerr << "unknown option " << a << "\n";
            return 2;
        }
    }
    const auto policy = fsync == "never" ? loglens::FsyncPolicy::Never
                      : fsync == "interval" ? loglens::FsyncPolicy::Interval
                                            : loglens::FsyncPolicy::Always;

    std::uint64_t raw_bytes = 0;
    std::printf("generating %zu lines...\n", lines);
    const auto batches = make_batches(lines, batch, raw_bytes);

    // ---------------------------------------------------------- 1. ingest
    fs::remove_all(dir);
    loglens::EngineOptions opts;
    opts.data_dir = dir / "main";
    opts.fsync = policy;
    double ingest_ms = 0, drain_ms = 0, compact_ms = 0;
    std::uint64_t seg_bytes = 0, fsyncs = 0, commits = 0;
    {
        loglens::Engine engine(opts);
        ingest_ms = ingest_all(engine, batches, producers);
        auto t = Clock::now();
        engine.flush();
        drain_ms = since_ms(t);
        t = Clock::now();
        engine.compact(1);
        compact_ms = since_ms(t);
        const auto s = engine.stats();
        seg_bytes = s.segment_bytes;
        fsyncs = s.fsyncs;
        commits = s.group_commits;

        // ------------------------------------------------------ 3. queries
        const std::int64_t t0 = batches.front().front().timestamp_ms;
        const std::int64_t t1 = batches.back().back().timestamp_ms;
        struct Q {
            const char* name;
            loglens::SearchRequest req;
        };
        auto mk = [&](const char* q, std::size_t limit = 100) {
            loglens::SearchRequest r;
            r.query = q;
            r.project = "bench";
            r.limit = limit;
            return r;
        };
        std::vector<Q> qs = {
            {"common term (timeout)", mk("timeout")},
            {"less common term (deadlock)", mk("deadlock")},
            {"AND (upstream timeout service:payments)", mk("upstream timeout service:payments")},
            {"OR (deadlock OR declined)", mk("deadlock OR declined")},
            {"NOT (level:>=warn -retrying)", mk("level:>=warn -retrying")},
            {"field filter (level:error)", mk("level:error")},
            {"match all, newest 100", mk("")},
        };
        auto ranged = mk("status=500");
        ranged.query = "500";
        ranged.from_ms = t0 + (t1 - t0) / 2;
        ranged.to_ms = ranged.from_ms.value() + (t1 - t0) / 10;
        qs.push_back({"time range 10% (500)", ranged});
        auto hist = mk("level:error", 50);
        hist.from_ms = t0;
        hist.to_ms = t1 + 1;
        hist.histogram_buckets = 60;
        qs.push_back({"histogram 60 buckets (level:error)", hist});

        std::printf("\n| Query | hits | p50 ms | p99 ms |\n|---|---:|---:|---:|\n");
        std::vector<double> all;
        for (const auto& q : qs) {
            std::vector<double> lat;
            std::uint64_t total = 0;
            for (std::size_t i = 0; i < query_runs; ++i) {
                const auto t2 = Clock::now();
                total = engine.search(q.req).total;
                lat.push_back(since_ms(t2));
            }
            all.insert(all.end(), lat.begin(), lat.end());
            std::printf("| %s | %llu | %.2f | %.2f |\n", q.name, static_cast<unsigned long long>(total),
                        pct(lat, 0.50), pct(lat, 0.99));
        }
        std::printf("| **all queries** | | %.2f | %.2f |\n", pct(all, 0.50), pct(all, 0.99));
    }

    // ------------------------------------------------------- 4. recovery
    loglens::EngineOptions ropts;
    ropts.data_dir = dir / "recovery";
    ropts.fsync = policy;
    // Worst case: the flusher never ran, so every line is only in the WAL
    // (normally the WAL holds at most ~one memtable of unflushed data).
    ropts.background_threads = false;
    ropts.flush_on_close = false;
    std::uint64_t wal_bytes = 0;
    {
        loglens::Engine engine(ropts);
        ingest_all(engine, batches, producers);
        wal_bytes = engine.stats().wal_bytes;
        engine.abandon();  // simulated crash: no flush, threads stopped
    }
    double reopen_ms = 0, replay_ms = 0;
    std::uint64_t replayed = 0;
    {
        const auto t = Clock::now();
        loglens::Engine engine(ropts);
        reopen_ms = since_ms(t);
        replay_ms = engine.recovery().millis;
        replayed = engine.recovery().entries_replayed;
        engine.abandon();
    }
    double seg_open_ms = 0;
    {
        loglens::EngineOptions o = opts;
        const auto t = Clock::now();
        loglens::Engine engine(o);
        seg_open_ms = since_ms(t);
    }

    const double secs = ingest_ms / 1000.0;
    std::printf("\n| Metric | Value |\n|---|---:|\n");
    std::printf("| lines | %zu |\n", lines);
    std::printf("| producers x batch | %zu x %zu |\n", producers, batch);
    std::printf("| fsync policy | %s |\n", fsync.c_str());
    std::printf("| ingest throughput | %.0f lines/s (%.1f MB/s raw) |\n",
                static_cast<double>(lines) / secs, static_cast<double>(raw_bytes) / 1e6 / secs);
    std::printf("| group commits / fsyncs | %llu / %llu |\n", static_cast<unsigned long long>(commits),
                static_cast<unsigned long long>(fsyncs));
    std::printf("| flush remaining memtables | %.0f ms |\n", drain_ms);
    std::printf("| full compaction to 1 segment | %.0f ms |\n", compact_ms);
    std::printf("| raw text size | %.1f MB |\n", static_cast<double>(raw_bytes) / 1e6);
    std::printf("| segment size (1 segment) | %.1f MB |\n", static_cast<double>(seg_bytes) / 1e6);
    std::printf("| segment bytes per 1M lines | %.1f MB |\n",
                static_cast<double>(seg_bytes) / 1e6 * 1e6 / static_cast<double>(lines));
    std::printf("| WAL size before crash | %.1f MB |\n", static_cast<double>(wal_bytes) / 1e6);
    std::printf("| crash recovery: WAL replay of %llu lines | %.0f ms |\n",
                static_cast<unsigned long long>(replayed), replay_ms);
    std::printf("| crash recovery: total open | %.0f ms |\n", reopen_ms);
    std::printf("| clean open (segments only) | %.0f ms |\n", seg_open_ms);
    fs::remove_all(dir);
    return 0;
}
