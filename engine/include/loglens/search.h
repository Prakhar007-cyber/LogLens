#pragma once

#include "loglens/inverted_index.h"
#include "loglens/log_entry.h"
#include "loglens/posting_list.h"
#include "loglens/query.h"
#include "loglens/segment.h"
#include "loglens/thread_pool.h"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace loglens {

// Uniform read interface over the two kinds of index: the mutable memtable
// and immutable segments. The executor only sees this interface.
class SearchSource {
public:
    virtual ~SearchSource() = default;
    virtual DocId begin_id() const = 0;
    virtual DocId end_id() const = 0;  // exclusive
    virtual std::int64_t min_ts() const = 0;
    virtual std::int64_t max_ts() const = 0;
    virtual PostingList term(std::string_view normalized) const = 0;
    virtual PostingList level(Level level) const = 0;
    virtual PostingList service(std::string_view service) const = 0;
    virtual PostingList project(std::string_view project) const = 0;
    virtual PostingList all() const = 0;
    virtual void timestamps(PostingSpan ids, std::vector<std::int64_t>& out) const = 0;
    virtual std::optional<LogEntry> get(DocId id) const = 0;
};

// Pins a memtable at its current size: every lookup is clipped to ids that
// existed when the query started, so one query sees a consistent snapshot.
std::shared_ptr<SearchSource> memtable_source(std::shared_ptr<const InvertedIndex> index);
std::shared_ptr<SearchSource> segment_source(std::shared_ptr<const Segment> segment);

struct SearchRequest {
    std::string query;
    std::string project;               // empty = all projects (admin/benchmarks)
    std::optional<std::int64_t> from_ms;  // inclusive
    std::optional<std::int64_t> to_ms;    // exclusive
    std::size_t limit = 100;
    std::size_t histogram_buckets = 0;
    // Tail mode: only ids > after_id, returned oldest-first by id. Used by
    // the gateway's live tail to poll with a cursor.
    std::optional<DocId> after_id;
};

struct Hit {
    DocId id = 0;
    LogEntry entry;
};

struct HistogramBucket {
    std::int64_t start_ms = 0;
    std::uint64_t count = 0;
};

struct SearchResult {
    std::uint64_t total = 0;  // exact number of matches
    std::vector<Hit> hits;    // newest first (or by id ascending in tail mode)
    std::vector<HistogramBucket> histogram;
    std::int64_t bucket_ms = 0;
    DocId cursor = 0;  // highest id visible to this query; pass as after_id
    std::size_t sources_scanned = 0;
    std::size_t sources_pruned = 0;
    double took_ms = 0;
};

inline constexpr std::size_t kMaxLimit = 10'000;
inline constexpr std::size_t kMaxHistogramBuckets = 1'000;

// Evaluates a parsed query against one source; exposed for tests.
PostingList evaluate(const QueryNode& node, const SearchSource& source);

// Runs the request over all sources, in parallel when a pool is given.
SearchResult execute_search(const SearchRequest& req,
                            const std::vector<std::shared_ptr<SearchSource>>& sources,
                            ThreadPool* pool);

}  // namespace loglens
