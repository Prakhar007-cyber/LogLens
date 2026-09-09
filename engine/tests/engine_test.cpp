#include "loglens/engine.h"
#include "loglens/io.h"
#include "test_util.h"
#include "../tools/loggen.h"

#include <gtest/gtest.h>

#include <atomic>
#include <thread>

using namespace loglens;
using loglens::test::make_entry;
using loglens::test::TempDir;
namespace fs = std::filesystem;

namespace {

EngineOptions opts_for(const fs::path& dir) {
    EngineOptions o;
    o.data_dir = dir;
    o.fsync = FsyncPolicy::Never;  // tests: speed; durability itself is tested via abandon()
    o.background_threads = false;
    o.query_threads = 2;
    return o;
}

std::vector<LogEntry> gen(std::size_t n, std::uint64_t seed, const std::string& project = "p1") {
    tools::LogGenerator g(seed);
    std::vector<LogEntry> v;
    for (std::size_t i = 0; i < n; ++i) v.push_back(g.next(project));
    return v;
}

std::uint64_t count(Engine& e, const std::string& q, const std::string& project = "") {
    SearchRequest r;
    r.query = q;
    r.project = project;
    r.limit = 0;
    return e.search(r).total;
}

std::size_t files_with(const fs::path& dir, std::string_view ext) {
    std::size_t n = 0;
    for (const auto& de : fs::directory_iterator(dir)) {
        if (de.path().extension() == ext) ++n;
    }
    return n;
}

}  // namespace

TEST(Engine, IngestAssignsIdsAndIsSearchable) {
    TempDir dir;
    Engine e(opts_for(dir.path()));
    const auto a = e.ingest({make_entry(1, Level::Info, "api", "hello world"),
                             make_entry(2, Level::Error, "api", "hello failure")});
    EXPECT_EQ(a.first_id, 0u);
    EXPECT_EQ(a.count, 2u);
    const auto b = e.ingest({make_entry(3, Level::Info, "db", "bye")});
    EXPECT_EQ(b.first_id, 2u);
    EXPECT_EQ(count(e, "hello"), 2u);
    EXPECT_EQ(count(e, "hello level:error"), 1u);
    EXPECT_EQ(count(e, ""), 3u);
    EXPECT_EQ(e.stats().documents, 3u);
}

TEST(Engine, ZeroTimestampGetsServerTime) {
    TempDir dir;
    Engine e(opts_for(dir.path()));
    e.ingest({make_entry(0, Level::Info, "api", "now")});
    SearchRequest r;
    r.query = "now";
    const auto res = e.search(r);
    ASSERT_EQ(res.hits.size(), 1u);
    EXPECT_GT(res.hits[0].entry.timestamp_ms, 1'700'000'000'000);
}

TEST(Engine, RejectsOversizedFields) {
    TempDir dir;
    Engine e(opts_for(dir.path()));
    EXPECT_THROW(e.ingest({make_entry(1, Level::Info, std::string(300, 's'), "x")}), std::invalid_argument);
    EXPECT_THROW(e.ingest({make_entry(1, Level::Info, "s", std::string(70'000, 'm'))}), std::invalid_argument);
    EXPECT_EQ(e.ingest({}).count, 0u);
}

TEST(Engine, RecoversFromWalAfterCrash) {
    TempDir dir;
    auto o = opts_for(dir.path());
    o.flush_on_close = false;
    const auto docs = gen(2000, 1);
    {
        Engine e(o);
        for (std::size_t i = 0; i < docs.size(); i += 100) {
            e.ingest(std::vector<LogEntry>(docs.begin() + static_cast<long>(i), docs.begin() + static_cast<long>(i + 100)));
        }
        EXPECT_EQ(files_with(dir.path(), ".seg"), 0u);
        e.abandon();  // kill -9 after the WAL write
    }
    Engine e(o);
    EXPECT_EQ(e.recovery().entries_replayed, 2000u);
    EXPECT_EQ(e.stats().documents, 2000u);
    EXPECT_EQ(e.stats().next_id, 2000u);
    EXPECT_EQ(count(e, "timeout"), [&] {
        std::uint64_t n = 0;
        Tokenizer t;
        for (const auto& d : docs) {
            auto terms = t.tokenize(d.message);
            n += std::find(terms.begin(), terms.end(), "timeout") != terms.end();
        }
        return n;
    }());
    // New writes continue after the recovered ids.
    EXPECT_EQ(e.ingest({make_entry(1, Level::Info, "s", "after")}).first_id, 2000u);
}

TEST(Engine, RecoveryRotatesMemtablesAndKeepsWalUntilAllFlushed) {
    TempDir dir;
    auto o = opts_for(dir.path());
    o.flush_on_close = false;
    o.memtable_bytes = 1u << 30;  // write everything into one WAL file
    {
        Engine e(o);
        for (int i = 0; i < 10; ++i) e.ingest(gen(300, 50 + static_cast<std::uint64_t>(i)));
        e.abandon();
    }
    o.memtable_bytes = 128 * 1024;  // now replay must split into several memtables
    {
        Engine e(o);
        EXPECT_EQ(e.recovery().entries_replayed, 3000u);
        EXPECT_GT(e.recovery().memtables_frozen, 2u);
        EXPECT_EQ(e.stats().documents, 3000u);
        EXPECT_EQ(e.stats().frozen_memtables, e.recovery().memtables_frozen);
        // Crash again before anything is flushed: the replayed WAL must
        // still be on disk.
        e.abandon();
    }
    {
        Engine e(o);
        EXPECT_EQ(e.recovery().entries_replayed, 3000u);
        e.flush();
        EXPECT_EQ(e.stats().frozen_memtables, 0u);
        EXPECT_EQ(e.stats().documents, 3000u);
        EXPECT_EQ(files_with(dir.path(), ".log"), 1u);  // replayed WAL deleted, fresh one remains
        e.abandon();
    }
    Engine e(o);
    EXPECT_EQ(e.recovery().entries_replayed, 0u);
    EXPECT_EQ(e.stats().documents, 3000u);
}

TEST(Engine, TornWalTailIsTruncatedOnRecovery) {
    TempDir dir;
    auto o = opts_for(dir.path());
    o.flush_on_close = false;
    {
        Engine e(o);
        e.ingest({make_entry(1, Level::Info, "s", "first batch")});
        e.ingest({make_entry(2, Level::Info, "s", "second batch")});
        e.abandon();
    }
    // Chop the last 5 bytes off the WAL: the second record is torn.
    fs::path wal;
    for (const auto& de : fs::directory_iterator(dir.path())) {
        if (de.path().extension() == ".log") wal = de.path();
    }
    const auto size = fs::file_size(wal);
    { File(wal, File::Mode::Append).truncate(size - 5); }

    Engine e(o);
    EXPECT_GT(e.recovery().torn_bytes_truncated, 0u);
    EXPECT_EQ(e.stats().documents, 1u);
    EXPECT_EQ(count(e, "first"), 1u);
    EXPECT_EQ(count(e, "second"), 0u);
    // The id of the lost (never acknowledged as durable) entry is reused.
    EXPECT_EQ(e.ingest({make_entry(3, Level::Info, "s", "third")}).first_id, 1u);
}

TEST(Engine, FlushWritesSegmentAndDeletesWal) {
    TempDir dir;
    auto o = opts_for(dir.path());
    {
        Engine e(o);
        e.ingest(gen(500, 2));
        e.flush();
        EXPECT_EQ(e.stats().segments, 1u);
        EXPECT_EQ(e.stats().memtable_docs, 0u);
        EXPECT_EQ(files_with(dir.path(), ".seg"), 1u);
        EXPECT_EQ(files_with(dir.path(), ".log"), 1u);  // only the fresh, empty WAL
        e.ingest(gen(100, 3));
        e.abandon();
    }
    Engine e(o);
    EXPECT_EQ(e.recovery().segments_loaded, 1u);
    EXPECT_EQ(e.recovery().entries_replayed, 100u);
    EXPECT_EQ(e.stats().documents, 600u);
}

TEST(Engine, AutomaticRotationAtMemtableThreshold) {
    TempDir dir;
    auto o = opts_for(dir.path());
    o.memtable_bytes = 64 * 1024;
    Engine e(o);
    for (int i = 0; i < 20; ++i) e.ingest(gen(200, 10 + static_cast<std::uint64_t>(i)));
    e.flush();
    EXPECT_GT(e.stats().segments, 3u);
    EXPECT_EQ(e.stats().documents, 4000u);
}

TEST(Engine, CompactionPreservesResults) {
    TempDir dir;
    auto o = opts_for(dir.path());
    o.merge_fan_in = 3;
    Engine e(o);
    for (int i = 0; i < 7; ++i) {
        e.ingest(gen(300, 100 + static_cast<std::uint64_t>(i), i % 2 ? "a" : "b"));
        e.flush();
    }
    ASSERT_EQ(e.stats().segments, 7u);
    const char* queries[] = {"timeout", "level:>=warn -retrying", "service:orders OR deadlock", "",
                             "get users 200"};
    std::vector<std::uint64_t> before;
    std::vector<std::string> newest_before;
    for (const char* q : queries) {
        before.push_back(count(e, q, "a"));
        SearchRequest r;
        r.query = q;
        r.limit = 5;
        newest_before.push_back(e.search(r).hits.at(0).entry.message);
    }
    e.compact(1);
    EXPECT_EQ(e.stats().segments, 1u);
    EXPECT_GE(e.stats().merges, 3u);
    for (std::size_t i = 0; i < std::size(queries); ++i) {
        EXPECT_EQ(count(e, queries[i], "a"), before[i]) << queries[i];
        SearchRequest r;
        r.query = queries[i];
        r.limit = 5;
        EXPECT_EQ(e.search(r).hits.at(0).entry.message, newest_before[i]);
    }
    // Old segment files are gone once no query holds them.
    EXPECT_EQ(files_with(dir.path(), ".seg"), 1u);
}

TEST(Engine, RecoveryDropsSegmentsCoveredByMergedOne) {
    TempDir dir;
    auto o = opts_for(dir.path());
    fs::path keep_a, keep_b;
    {
        Engine e(o);
        e.ingest(gen(100, 1));
        e.flush();
        e.ingest(gen(100, 2));
        e.flush();
        // Copy the two input segments aside, merge, then put them back to
        // emulate a crash between "rename merged" and "delete inputs".
        for (const auto& de : fs::directory_iterator(dir.path())) {
            if (de.path().extension() == ".seg") {
                fs::copy_file(de.path(), de.path().string() + ".bak");
            }
        }
        e.compact(1);
    }
    for (const auto& de : fs::directory_iterator(dir.path())) {
        const auto s = de.path().string();
        if (s.size() > 4 && s.substr(s.size() - 4) == ".bak") fs::rename(de.path(), s.substr(0, s.size() - 4));
    }
    ASSERT_EQ(files_with(dir.path(), ".seg"), 3u);
    Engine e(o);
    EXPECT_EQ(e.recovery().segments_loaded, 1u);
    EXPECT_EQ(e.recovery().segments_discarded, 2u);
    EXPECT_EQ(e.stats().documents, 200u);
}

TEST(Engine, CrashBetweenSegmentWriteAndWalDeleteDoesNotDuplicate) {
    TempDir dir;
    auto o = opts_for(dir.path());
    fs::path saved_wal;
    {
        Engine e(o);
        e.ingest(gen(300, 4));
        for (const auto& de : fs::directory_iterator(dir.path())) {
            if (de.path().extension() == ".log") {
                saved_wal = de.path();
                fs::copy_file(de.path(), dir.path() / "saved.bak");
            }
        }
        e.flush();  // writes segment, deletes WAL
        e.abandon();
    }
    fs::rename(dir.path() / "saved.bak", saved_wal);  // WAL "survived" the crash
    Engine e(o);
    EXPECT_EQ(e.recovery().entries_replayed, 0u);  // all ids already in the segment
    EXPECT_EQ(e.stats().documents, 300u);
}

TEST(Engine, ConcurrentIngestAndSearchWithBackgroundThreads) {
    TempDir dir;
    auto o = opts_for(dir.path());
    o.background_threads = true;
    o.memtable_bytes = 128 * 1024;
    o.max_segments = 3;
    o.fsync = FsyncPolicy::Interval;
    std::atomic<bool> done{false};
    std::atomic<int> errors{0};
    {
        Engine e(o);
        std::vector<std::thread> writers;
        for (int w = 0; w < 4; ++w) {
            writers.emplace_back([&, w] {
                for (int i = 0; i < 25; ++i) e.ingest(gen(100, static_cast<std::uint64_t>(w * 1000 + i)));
            });
        }
        std::thread reader([&] {
            std::uint64_t last = 0;
            while (!done) {
                const auto n = count(e, "");
                if (n < last) ++errors;  // document count must never go backwards
                last = n;
                SearchRequest r;
                r.query = "timeout OR deadlock";
                r.limit = 20;
                const auto res = e.search(r);
                for (std::size_t i = 1; i < res.hits.size(); ++i) {
                    if (res.hits[i].entry.timestamp_ms > res.hits[i - 1].entry.timestamp_ms) ++errors;
                }
            }
        });
        for (auto& t : writers) t.join();
        done = true;
        reader.join();
        e.flush();
        EXPECT_EQ(count(e, ""), 10'000u);
        EXPECT_GT(e.stats().group_commits, 0u);
    }
    EXPECT_EQ(errors.load(), 0);
    Engine reopened(opts_for(dir.path()));
    EXPECT_EQ(count(reopened, ""), 10'000u);
}

TEST(Engine, BadQueryCountsAsError) {
    TempDir dir;
    Engine e(opts_for(dir.path()));
    SearchRequest r;
    r.query = "(unclosed";
    EXPECT_THROW(e.search(r), QueryError);
    EXPECT_EQ(e.stats().query_errors, 1u);
    const auto m = e.prometheus_metrics();
    EXPECT_NE(m.find("loglens_query_errors_total 1"), std::string::npos);
    EXPECT_NE(m.find("loglens_query_duration_seconds_bucket{le=\"+Inf\"}"), std::string::npos);
}
