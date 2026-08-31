// Microbenchmarks for the hot paths of Milestone 1. End-to-end numbers
// (ingest over TCP, query latency, recovery time) live in /bench.
#include "loglens/inverted_index.h"
#include "loglens/posting_list.h"
#include "loglens/tokenizer.h"

#include <benchmark/benchmark.h>

#include <random>

namespace {

using namespace loglens;

constexpr const char* kWords[] = {"request", "timeout", "user", "db.query", "cache", "miss",
                                  "retry",   "upstream", "200",  "500",      "auth",  "token",
                                  "expired", "slow",     "conn", "reset",    "ok",    "failed"};
constexpr std::size_t kWordCount = sizeof(kWords) / sizeof(kWords[0]);

std::vector<LogEntry> make_entries(std::size_t n, std::uint64_t seed) {
    std::mt19937_64 rng(seed);
    std::vector<LogEntry> out;
    out.reserve(n);
    for (std::size_t i = 0; i < n; ++i) {
        std::string msg;
        const std::size_t words = 8 + rng() % 8;
        for (std::size_t w = 0; w < words; ++w) {
            msg += kWords[rng() % kWordCount];
            msg += ' ';
        }
        msg += "req_id=" + std::to_string(rng() % 100000);
        out.push_back(LogEntry{static_cast<std::int64_t>(i), static_cast<Level>(rng() % kLevelCount), "p1",
                               "svc" + std::to_string(rng() % 8), std::move(msg)});
    }
    return out;
}

void BM_Tokenize(benchmark::State& state) {
    const Tokenizer tok;
    const std::string line =
        "2026-01-01T10:00:00Z ERROR user-svc request failed: upstream timeout after 3000ms "
        "req_id=8f2a1c host=10.0.3.17 path=/api/v1/users/42";
    std::vector<std::string> out;
    for (auto _ : state) {
        out.clear();
        tok.tokenize(line, out);
        benchmark::DoNotOptimize(out.data());
    }
    state.SetBytesProcessed(state.iterations() * static_cast<std::int64_t>(line.size()));
}
// Wall-clock timing: CPU-time clocks are coarse on Windows and skew results.
BENCHMARK(BM_Tokenize)->UseRealTime();

void BM_IndexAddBatch(benchmark::State& state) {
    const auto n = static_cast<std::size_t>(state.range(0));
    const auto entries = make_entries(n, 42);
    for (auto _ : state) {
        state.PauseTiming();  // exclude the input copy from the measurement
        auto batch = entries;
        InvertedIndex idx;
        state.ResumeTiming();
        idx.add_batch(std::move(batch));
        benchmark::DoNotOptimize(idx.next_id());
    }
    state.SetItemsProcessed(state.iterations() * static_cast<std::int64_t>(n));
}
BENCHMARK(BM_IndexAddBatch)->Arg(10'000)->Arg(100'000)->Unit(benchmark::kMillisecond)->UseRealTime();

void BM_Intersect(benchmark::State& state) {
    const auto small_n = static_cast<std::size_t>(state.range(0));
    constexpr std::size_t big_n = 1'000'000;
    PostingList big(big_n), small;
    for (std::size_t i = 0; i < big_n; ++i) big[i] = i * 2;
    std::mt19937_64 rng(7);
    for (std::size_t i = 0; i < small_n; ++i) small.push_back(rng() % (big_n * 2));
    std::sort(small.begin(), small.end());
    small.erase(std::unique(small.begin(), small.end()), small.end());
    for (auto _ : state) benchmark::DoNotOptimize(postings::intersect(small, big));
}
BENCHMARK(BM_Intersect)->Arg(100)->Arg(10'000)->Arg(500'000)->Unit(benchmark::kMicrosecond)->UseRealTime();

}  // namespace
