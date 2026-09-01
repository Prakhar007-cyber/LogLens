#pragma once

#include "loglens/inverted_index.h"
#include "loglens/search.h"
#include "loglens/segment.h"
#include "loglens/sharded_queue.h"
#include "loglens/thread_pool.h"
#include "loglens/wal.h"

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <filesystem>
#include <future>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace loglens {

struct EngineOptions {
    std::filesystem::path data_dir = "data";
    // Freeze + flush the memtable once its estimated heap size passes this.
    std::size_t memtable_bytes = 64u << 20;
    FsyncPolicy fsync = FsyncPolicy::Always;
    std::chrono::milliseconds fsync_interval{50};
    // Merge when more than this many segments exist; merge up to fan_in
    // adjacent segments at a time (choosing the smallest adjacent run).
    std::size_t max_segments = 8;
    std::size_t merge_fan_in = 4;
    std::size_t query_threads = 0;  // 0 = hardware_concurrency
    std::size_t ingest_shards = 8;
    std::size_t ingest_queue_capacity = 256;  // batches per shard
    bool background_threads = true;  // false: flush/merge only when called (tests)
    bool flush_on_close = true;
};

struct IngestAck {
    DocId first_id = 0;
    std::uint32_t count = 0;
};

struct RecoveryInfo {
    std::size_t segments_loaded = 0;
    std::size_t segments_discarded = 0;  // fully covered by a merged segment
    std::size_t wal_files = 0;
    std::size_t wal_records = 0;
    std::uint64_t entries_replayed = 0;
    std::uint64_t torn_bytes_truncated = 0;
    std::size_t memtables_frozen = 0;  // replay exceeded memtable_bytes this many times
    double millis = 0;
};

struct EngineStats {
    std::uint64_t documents = 0;
    std::uint64_t memtable_docs = 0;
    std::uint64_t memtable_bytes = 0;
    std::uint64_t frozen_memtables = 0;
    std::uint64_t segments = 0;
    std::uint64_t segment_bytes = 0;
    std::uint64_t wal_bytes = 0;
    std::uint64_t ingested_total = 0;
    std::uint64_t ingest_batches = 0;
    std::uint64_t group_commits = 0;
    std::uint64_t fsyncs = 0;
    std::uint64_t flushes = 0;
    std::uint64_t merges = 0;
    std::uint64_t queries = 0;
    std::uint64_t query_errors = 0;
    DocId next_id = 0;
    RecoveryInfo recovery;
};

class Engine {
public:
    explicit Engine(EngineOptions options);  // opens + recovers
    ~Engine();
    Engine(const Engine&) = delete;
    Engine& operator=(const Engine&) = delete;

    // Blocks until the batch is in the WAL (and fsynced under
    // FsyncPolicy::Always) and visible to queries.
    IngestAck ingest(std::vector<LogEntry> batch);
    std::future<IngestAck> ingest_async(std::vector<LogEntry> batch);

    SearchResult search(const SearchRequest& req);
    EngineStats stats() const;
    std::string prometheus_metrics() const;

    // Freezes the memtable and waits until every frozen memtable is a segment.
    void flush();
    // Merges until at most `max_segments` remain (all of them if 1).
    void compact(std::size_t max_segments = 1);
    // Stops threads WITHOUT flushing: simulates a crash after the WAL write.
    void abandon();
    void close();

    const RecoveryInfo& recovery() const noexcept { return recovery_; }

private:
    struct Frozen;
    struct Snapshot;
    struct Pending {
        std::vector<LogEntry> entries;
        std::promise<IngestAck> done;
    };

    void recover();
    void open_new_wal_locked();
    void writer_loop();
    void flusher_loop();
    void merger_loop();
    void rotate_locked();
    bool flush_one();
    bool merge_once(std::size_t max_segments);
    void publish_locked();
    std::shared_ptr<const Snapshot> snapshot() const;
    std::filesystem::path wal_path(std::uint64_t seq) const;
    void stop_threads();

    EngineOptions opts_;
    RecoveryInfo recovery_;

    // State guarded by state_mu_. Readers never take it for long: they copy
    // the published snapshot pointer and query lock-free from there.
    mutable std::mutex state_mu_;
    std::shared_ptr<InvertedIndex> active_;
    std::vector<std::filesystem::path> active_wals_;
    std::vector<std::shared_ptr<Frozen>> frozen_;
    std::vector<std::shared_ptr<Segment>> segments_;  // sorted by base_id
    std::uint64_t next_wal_seq_ = 1;
    std::shared_ptr<const Snapshot> published_;

    std::unique_ptr<WalWriter> wal_;  // owned by the writer thread after open
    std::chrono::steady_clock::time_point last_sync_{};

    ShardedQueue<std::shared_ptr<Pending>> queue_;
    std::unique_ptr<ThreadPool> query_pool_;

    std::mutex bg_mu_;
    std::condition_variable bg_cv_;
    std::condition_variable flushed_cv_;
    bool stopping_ = false;
    std::mutex writer_mu_;  // held by the WAL writer per commit and by rotations
    std::mutex flush_mu_;   // one flush at a time
    std::mutex merge_mu_;   // one merge at a time
    bool wal_dirty_ = false;
    std::atomic<std::size_t> frozen_count_{0};
    std::thread writer_, flusher_, merger_;
    bool closed_ = false;

    std::atomic<std::uint64_t> ingested_{0}, batches_{0}, commits_{0}, fsyncs_{0};
    std::atomic<std::uint64_t> flushes_{0}, merges_{0}, queries_{0}, query_errors_{0};
    std::atomic<std::uint64_t> wal_bytes_{0};
    // Query latency histogram (milliseconds) for /metrics.
    static constexpr double kLatencyBuckets[] = {0.5, 1, 2, 5, 10, 25, 50, 100, 250, 1000};
    static constexpr std::size_t kNumLatencyBuckets = sizeof(kLatencyBuckets) / sizeof(double);
    std::atomic<std::uint64_t> latency_counts_[kNumLatencyBuckets + 1]{};
    std::atomic<std::uint64_t> latency_sum_us_{0};
};

}  // namespace loglens
