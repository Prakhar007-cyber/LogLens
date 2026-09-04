#pragma once

// Immutable on-disk segment.
//
// File layout (all integers little-endian):
//
//   [magic "LLSEG001"]
//   [doc block]      per doc: u32 crc32c(body) + body (see encode_entry)
//   [offset table]   u64 file offset of each doc record          } "meta"
//   [ts table]       i64 timestamp of each doc                    } region,
//   [dictionary]     sorted keys: varint klen, key, varint count, } loaded
//                    varint postings offset, varint postings len  } into RAM
//   [postings]       varint delta-encoded doc ids per key         } at open
//   [footer]         section offsets, id range, ts range,
//                    crc32c(meta region), version, magic "LLSEGEND"
//
// Dictionary keys carry a one-byte namespace so one sorted dictionary holds
// every index: 't'+term, 'l'+level, 's'+service, 'p'+project.
//
// What lives in RAM vs on disk: the dictionary, the compressed postings and
// the per-doc offset/timestamp tables (16 bytes/doc) are loaded at open so
// matching and time filtering never touch the disk. Only the final top-K
// documents are read from the doc block with positional reads.
//
// Segments cover a contiguous doc-id range [base_id, base_id + count).
// They are written to "<name>.tmp", fsynced and atomically renamed, so a
// crash never leaves a half-written segment under its real name.

#include "loglens/inverted_index.h"
#include "loglens/io.h"
#include "loglens/log_entry.h"
#include "loglens/posting_list.h"

#include <atomic>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace loglens {

class CorruptSegment : public IoError {
public:
    using IoError::IoError;
};

struct SegmentInfo {
    DocId base_id = 0;
    std::uint64_t count = 0;
    std::int64_t min_ts = 0;
    std::int64_t max_ts = 0;
    std::uint64_t file_bytes = 0;
    std::uint64_t keys = 0;
    DocId end_id() const noexcept { return base_id + count; }
};

class Segment {
public:
    static std::shared_ptr<Segment> open(const std::filesystem::path& path);
    // Writes atomically to `path` (via path.tmp + rename) and opens it.
    static std::shared_ptr<Segment> write(const std::filesystem::path& path, const IndexExport& data);
    // Inputs must be sorted by base_id and cover adjacent id ranges.
    static std::shared_ptr<Segment> merge(const std::filesystem::path& path,
                                          std::span<const std::shared_ptr<Segment>> inputs);
    static std::string file_name(DocId base_id, DocId end_id);

    ~Segment();
    Segment(const Segment&) = delete;
    Segment& operator=(const Segment&) = delete;

    // `term` must already be normalised by the tokenizer.
    PostingList term(std::string_view term) const;
    PostingList level(Level level) const;
    PostingList service(std::string_view service) const;
    PostingList project(std::string_view project) const;
    PostingList all() const;

    void timestamps(PostingSpan ids, std::vector<std::int64_t>& out) const;
    std::int64_t timestamp(DocId id) const { return ts_[static_cast<std::size_t>(id - info_.base_id)]; }
    std::optional<LogEntry> get(DocId id) const;

    const SegmentInfo& info() const noexcept { return info_; }
    const std::filesystem::path& path() const noexcept { return file_.path(); }
    // Removes the file once the last reader drops its reference. Used after
    // a merge: in-flight queries keep using the old segment safely.
    void mark_obsolete() noexcept { obsolete_.store(true); }

private:
    struct DictEntry {
        std::string_view key;
        std::uint64_t count;
        std::uint64_t offset;
        std::uint64_t length;
    };

    Segment() = default;
    const DictEntry* find(std::string_view key) const;
    PostingList decode(const DictEntry& e) const;
    PostingList lookup(char ns, std::string_view key) const;
    std::string raw_doc(std::size_t index) const;

    File file_;
    SegmentInfo info_;
    std::string meta_;  // owns the bytes that dict_ / postings_ point into
    std::vector<std::uint64_t> offsets_;
    std::vector<std::int64_t> ts_;
    std::vector<DictEntry> dict_;
    std::string_view postings_;
    std::uint64_t docs_end_ = 0;  // file offset where the doc block ends
    std::atomic<bool> obsolete_{false};

    friend class SegmentWriter;
};

}  // namespace loglens
