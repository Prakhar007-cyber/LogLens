#pragma once

#include "loglens/log_entry.h"
#include "loglens/posting_list.h"
#include "loglens/tokenizer.h"

#include <array>
#include <cstddef>
#include <optional>
#include <shared_mutex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace loglens {

struct IndexStats {
    std::size_t documents = 0;
    std::size_t unique_terms = 0;
    std::size_t postings = 0;         // total (term, doc) pairs
    std::size_t approx_bytes = 0;     // rough heap estimate, for flush decisions
};

// In-memory, mutable index ("memtable"). It is the write-side of the
// engine: new entries land here, and later milestones flush it into an
// immutable on-disk segment once it grows past a size threshold.
//
// Concurrency: one std::shared_mutex. Ingest takes it exclusively; queries
// take it shared, so many searches run in parallel and only block while a
// batch is being appended. Callers should batch writes (add_batch) to keep
// the exclusive section short. Results are returned by value so no
// reference outlives the lock.
class InvertedIndex {
public:
    explicit InvertedIndex(DocId first_id = 0, TokenizerOptions tok = {});

    InvertedIndex(const InvertedIndex&) = delete;
    InvertedIndex& operator=(const InvertedIndex&) = delete;

    DocId add(LogEntry entry);
    // Returns the id assigned to the first entry; the rest are consecutive.
    DocId add_batch(std::vector<LogEntry> entries);

    PostingList term(std::string_view term) const;      // term is normalised first
    PostingList level(Level level) const;
    PostingList service(std::string_view service) const;
    PostingList all() const;

    std::optional<LogEntry> get(DocId id) const;
    std::vector<LogEntry> get_many(PostingSpan ids) const;

    IndexStats stats() const;
    DocId first_id() const noexcept { return first_id_; }
    DocId next_id() const;

private:
    DocId add_locked(LogEntry&& entry);

    const DocId first_id_;
    Tokenizer tokenizer_;

    mutable std::shared_mutex mu_;
    std::vector<LogEntry> docs_;  // docs_[id - first_id_]
    std::unordered_map<std::string, PostingList> terms_;
    std::unordered_map<std::string, PostingList> services_;
    std::array<PostingList, kLevelCount> levels_{};
    std::size_t postings_ = 0;
    std::size_t approx_bytes_ = 0;
    std::vector<std::string> scratch_;  // reused token buffer, guarded by mu_
};

}  // namespace loglens
