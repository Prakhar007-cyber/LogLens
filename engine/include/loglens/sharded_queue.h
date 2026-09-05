#pragma once

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace loglens {

// Many-producer / single-consumer bounded queue, split into shards.
//
// Each producer hashes to one shard, so producers on different connections
// rarely contend on the same mutex. The single consumer (the WAL writer)
// drains *every* shard in one pass, which is what enables group commit: all
// batches that arrived while the previous fsync was running are written and
// fsynced together.
//
// Bounded capacity gives backpressure: when the writer falls behind (slow
// disk), producers block instead of growing memory without limit.
// A lock-free MPSC ring was considered; with batches of ~1000 lines per
// push the lock is taken ~1000x less often than per-line queues, so the
// simpler sharded design is not the bottleneck (fsync is).
template <typename T>
class ShardedQueue {
public:
    ShardedQueue(std::size_t shards, std::size_t capacity_per_shard)
        : capacity_(capacity_per_shard == 0 ? 1 : capacity_per_shard) {
        if (shards == 0) shards = 1;
        for (std::size_t i = 0; i < shards; ++i) shards_.push_back(std::make_unique<Shard>());
    }

    // Blocks while the chosen shard is full. Returns false once closed.
    bool push(T item, std::size_t hint) {
        auto& s = *shards_[hint % shards_.size()];
        {
            std::unique_lock lock(s.mu);
            s.not_full.wait(lock, [&] { return closed_.load() || s.items.size() < capacity_; });
            if (closed_.load()) return false;
            s.items.push_back(std::move(item));
            // Count while still holding the shard lock: the consumer cannot
            // take this item before it is counted. Lock order: shard -> consumer.
            std::lock_guard clock(consumer_mu_);
            ++pending_;
        }
        consumer_cv_.notify_one();
        return true;
    }

    // Waits up to `wait` for at least one item, then moves everything that
    // is queued (across all shards) into `out`. Returns number of items.
    std::size_t drain(std::vector<T>& out, std::chrono::milliseconds wait) {
        {
            std::unique_lock lock(consumer_mu_);
            consumer_cv_.wait_for(lock, wait, [&] { return pending_ > 0 || closed_.load(); });
        }
        std::size_t taken = 0;
        for (auto& sp : shards_) {
            auto& s = *sp;
            std::deque<T> local;
            {
                std::lock_guard lock(s.mu);
                local.swap(s.items);
            }
            if (local.empty()) continue;
            s.not_full.notify_all();
            taken += local.size();
            for (auto& item : local) out.push_back(std::move(item));
        }
        if (taken > 0) {
            std::lock_guard lock(consumer_mu_);
            pending_ -= taken;
        }
        return taken;
    }

    void close() {
        closed_.store(true);
        for (auto& sp : shards_) {
            std::lock_guard lock(sp->mu);
            sp->not_full.notify_all();
        }
        std::lock_guard lock(consumer_mu_);
        consumer_cv_.notify_all();
    }

    bool closed() const noexcept { return closed_.load(); }

private:
    struct Shard {
        std::mutex mu;
        std::condition_variable not_full;
        std::deque<T> items;
    };

    const std::size_t capacity_;
    std::vector<std::unique_ptr<Shard>> shards_;
    std::atomic<bool> closed_{false};
    std::mutex consumer_mu_;
    std::condition_variable consumer_cv_;
    std::size_t pending_ = 0;
};

}  // namespace loglens
