#include "loglens/inverted_index.h"

#include <gtest/gtest.h>

#include <atomic>
#include <string>
#include <thread>

using loglens::DocId;
using loglens::InvertedIndex;
using loglens::Level;
using loglens::LogEntry;
using loglens::PostingList;

namespace {
LogEntry entry(std::int64_t ts, Level lvl, std::string svc, std::string msg) {
    return LogEntry{ts, lvl, "p1", std::move(svc), std::move(msg)};
}
}  // namespace

TEST(InvertedIndex, AssignsMonotonicIdsFromFirstId) {
    InvertedIndex idx(100);
    EXPECT_EQ(idx.add(entry(1, Level::Info, "api", "a")), 100u);
    EXPECT_EQ(idx.add(entry(2, Level::Info, "api", "b")), 101u);
    EXPECT_EQ(idx.add_batch({entry(3, Level::Info, "api", "c"), entry(4, Level::Info, "api", "d")}),
              102u);
    EXPECT_EQ(idx.next_id(), 104u);
    EXPECT_EQ(idx.all(), (PostingList{100, 101, 102, 103}));
}

TEST(InvertedIndex, TermLookupIsCaseInsensitiveAndDeduped) {
    InvertedIndex idx;
    idx.add(entry(1, Level::Error, "db", "Timeout timeout TIMEOUT connecting to db"));
    idx.add(entry(2, Level::Info, "api", "request ok"));
    idx.add(entry(3, Level::Warn, "api", "slow request, near timeout"));

    EXPECT_EQ(idx.term("timeout"), (PostingList{0, 2}));
    EXPECT_EQ(idx.term("TimeOut"), (PostingList{0, 2}));
    EXPECT_EQ(idx.term("request"), (PostingList{1, 2}));
    EXPECT_TRUE(idx.term("missing").empty());
    EXPECT_TRUE(idx.term("two words").empty());
}

TEST(InvertedIndex, FieldPostings) {
    InvertedIndex idx;
    idx.add(entry(1, Level::Error, "db", "x"));
    idx.add(entry(2, Level::Info, "api", "x"));
    idx.add(entry(3, Level::Error, "api", "x"));
    idx.add(entry(4, Level::Debug, "", "x"));

    EXPECT_EQ(idx.level(Level::Error), (PostingList{0, 2}));
    EXPECT_EQ(idx.level(Level::Info), (PostingList{1}));
    EXPECT_TRUE(idx.level(Level::Fatal).empty());
    EXPECT_EQ(idx.service("api"), (PostingList{1, 2}));
    EXPECT_EQ(idx.service("db"), (PostingList{0}));
    EXPECT_TRUE(idx.service("").empty());
    // service names are exact-match (they are identifiers, not text)
    EXPECT_TRUE(idx.service("API").empty());
}

TEST(InvertedIndex, CombiningPostingsAnswersBooleanQueries) {
    InvertedIndex idx;
    idx.add(entry(1, Level::Error, "db", "connection timeout"));
    idx.add(entry(2, Level::Error, "api", "upstream timeout"));
    idx.add(entry(3, Level::Info, "api", "timeout config loaded"));

    // timeout AND level:error AND NOT service:db
    auto r = loglens::postings::intersect(idx.term("timeout"), idx.level(Level::Error));
    r = loglens::postings::subtract(r, idx.service("db"));
    EXPECT_EQ(r, (PostingList{1}));
}

TEST(InvertedIndex, GetReturnsStoredEntries) {
    InvertedIndex idx(10);
    idx.add(entry(42, Level::Warn, "auth", "token expired"));
    auto e = idx.get(10);
    ASSERT_TRUE(e.has_value());
    EXPECT_EQ(e->timestamp_ms, 42);
    EXPECT_EQ(e->level, Level::Warn);
    EXPECT_EQ(e->service, "auth");
    EXPECT_EQ(e->message, "token expired");
    EXPECT_FALSE(idx.get(9).has_value());
    EXPECT_FALSE(idx.get(11).has_value());

    auto many = idx.get_many(PostingList{9, 10, 11});
    ASSERT_EQ(many.size(), 1u);
    EXPECT_EQ(many[0].message, "token expired");
}

TEST(InvertedIndex, StatsTrackGrowth) {
    InvertedIndex idx;
    EXPECT_EQ(idx.stats().documents, 0u);
    idx.add(entry(1, Level::Info, "a", "alpha beta beta"));
    idx.add(entry(2, Level::Info, "a", "beta gamma"));
    const auto s = idx.stats();
    EXPECT_EQ(s.documents, 2u);
    EXPECT_EQ(s.unique_terms, 3u);
    EXPECT_EQ(s.postings, 4u);  // alpha:1 beta:2 gamma:1
    EXPECT_GT(s.approx_bytes, 0u);
}

// Writers and readers run concurrently. Readers must always observe
// sorted, duplicate-free posting lists and ids below next_id(). Run under
// TSan in CI to catch data races.
TEST(InvertedIndex, ConcurrentReadersAndWriters) {
    InvertedIndex idx;
    constexpr int kWriters = 4;
    constexpr int kBatches = 200;
    constexpr int kBatchSize = 16;
    std::atomic<bool> done{false};
    std::atomic<int> violations{0};

    std::vector<std::thread> threads;
    for (int w = 0; w < kWriters; ++w) {
        threads.emplace_back([&, w] {
            for (int b = 0; b < kBatches; ++b) {
                std::vector<LogEntry> batch;
                for (int i = 0; i < kBatchSize; ++i) {
                    batch.push_back(entry(b, (i % 2) ? Level::Error : Level::Info,
                                          "svc" + std::to_string(w),
                                          "shared writer" + std::to_string(w) + " item"));
                }
                idx.add_batch(std::move(batch));
            }
        });
    }
    for (int r = 0; r < 4; ++r) {
        threads.emplace_back([&] {
            while (!done.load(std::memory_order_relaxed)) {
                for (const auto& list : {idx.term("shared"), idx.level(Level::Error)}) {
                    if (!loglens::postings::is_valid(list)) violations.fetch_add(1);
                }
                // Every id a reader sees must already be allocated.
                const auto list = idx.term("item");
                if (!list.empty() && list.back() >= idx.next_id()) violations.fetch_add(1);
            }
        });
    }
    for (int w = 0; w < kWriters; ++w) threads[static_cast<std::size_t>(w)].join();
    done = true;
    for (std::size_t i = kWriters; i < threads.size(); ++i) threads[i].join();

    EXPECT_EQ(violations.load(), 0);
    const std::size_t total = kWriters * kBatches * kBatchSize;
    EXPECT_EQ(idx.stats().documents, total);
    EXPECT_EQ(idx.term("shared").size(), total);
    EXPECT_EQ(idx.level(Level::Error).size(), total / 2);
    for (int w = 0; w < kWriters; ++w) {
        EXPECT_EQ(idx.service("svc" + std::to_string(w)).size(),
                  static_cast<std::size_t>(kBatches * kBatchSize));
    }
}
