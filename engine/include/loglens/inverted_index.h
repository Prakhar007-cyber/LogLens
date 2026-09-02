#pragma once

#include "loglens/log_entry.h"
#include "loglens/posting_list.h"
#include "loglens/shared_mutex.h"
#include "loglens/tokenizer.h"

#include <array>
#include <cstddef>
#include <limits>
#include <map>
#include <optional>
#include <mutex>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace loglens {

struct IndexStats {
    std::size_t documents = 0;
    std::size_t unique_terms = 0;
    std::size_t postings = 0;      // total (term, doc) pairs
    std::size_t approx_bytes = 0;  // rough heap estimate, drives flush decisions
};

// Everything needed to write an immutable segment, in sorted order.
struct IndexExport {
    DocId base_id = 0;
    std::vector<LogEntry> docs;
    std::map<std::string, PostingList> terms;
    std::array<PostingList, kLevelCount> levels{};
    std::map<std::string, PostingList> services;
    std::map<std::string, PostingList> projects;
};

// In-memory, mutable index ("memtable"). New entries land here; once it
// grows past a size threshold the engine freezes it and flushes it into an
// immutable on-disk segment.
//
// Concurrency: one readers-writer lock (SharedMutex). Ingest takes it exclusively; queries
// take it shared, so many searches run in parallel and only block while a
// batch is appended. Writers should batch (add_batch) to keep the exclusive
// section short. Results are returned by value so nothing outlives the lock.
class InvertedIndex {
public:
    explicit InvertedIndex(DocId first_id = 0, TokenizerOptions tok = {});

    InvertedIndex(const InvertedIndex&) = delete;
    InvertedIndex& operator=(const InvertedIndex&) = delete;

    DocId add(LogEntry entry);
    // Returns the id assigned to the first entry; the rest are consecutive.
    DocId add_batch(std::vector<LogEntry> entries);

    // Lookups. `term` is normalised with the tokenizer first. `limit`
    // truncates results to ids < limit so one query sees a consistent prefix
    // of a memtable that is still growing.
    static constexpr DocId kNoLimit = std::numeric_limits<DocId>::max();
    PostingList term(std::string_view term, DocId limit = kNoLimit) const;
    PostingList level(Level level, DocId limit = kNoLimit) const;
    PostingList service(std::string_view service, DocId limit = kNoLimit) const;
    PostingList project(std::string_view project, DocId limit = kNoLimit) const;
    PostingList all(DocId limit = kNoLimit) const;

    std::optional<LogEntry> get(DocId id) const;
    std::vector<LogEntry> get_many(PostingSpan ids) const;
    // Timestamps for ids (all must exist), one lock acquisition.
    void timestamps(PostingSpan ids, std::vector<std::int64_t>& out) const;

    IndexStats stats() const;
    DocId first_id() const noexcept { return first_id_; }
    DocId next_id() const;
    std::int64_t min_ts() const;
    std::int64_t max_ts() const;

    IndexExport export_sorted() const;

private:
    DocId add_locked(LogEntry&& entry);
    PostingList clip(const PostingList& list, DocId limit) const;

    const DocId first_id_;
    Tokenizer tokenizer_;

    mutable SharedMutex mu_;
    std::vector<LogEntry> docs_;       // docs_[id - first_id_]
    std::vector<std::int64_t> ts_;     // dense copy of timestamps for filters
    std::unordered_map<std::string, PostingList> terms_;
    std::unordered_map<std::string, PostingList> services_;
    std::unordered_map<std::string, PostingList> projects_;
    std::array<PostingList, kLevelCount> levels_{};
    std::size_t postings_ = 0;
    std::size_t approx_bytes_ = 0;
    std::int64_t min_ts_ = std::numeric_limits<std::int64_t>::max();
    std::int64_t max_ts_ = std::numeric_limits<std::int64_t>::min();
    std::vector<std::string> scratch_;  // reused token buffer, guarded by mu_
};

}  // namespace loglens
