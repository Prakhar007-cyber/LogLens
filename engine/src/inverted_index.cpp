#include "loglens/inverted_index.h"

#include <algorithm>
#include <mutex>

namespace loglens {
namespace {

// Per-key overhead estimate for unordered_map node + PostingList header.
constexpr std::size_t kKeyOverhead = sizeof(PostingList) + 48;

}  // namespace

InvertedIndex::InvertedIndex(DocId first_id, TokenizerOptions tok)
    : first_id_(first_id), tokenizer_(tok) {}

DocId InvertedIndex::add(LogEntry entry) {
    std::unique_lock lock(mu_);
    return add_locked(std::move(entry));
}

DocId InvertedIndex::add_batch(std::vector<LogEntry> entries) {
    std::unique_lock lock(mu_);
    const DocId first = first_id_ + docs_.size();
    docs_.reserve(docs_.size() + entries.size());
    ts_.reserve(ts_.size() + entries.size());
    for (auto& e : entries) add_locked(std::move(e));
    return first;
}

DocId InvertedIndex::add_locked(LogEntry&& entry) {
    const DocId id = first_id_ + docs_.size();

    scratch_.clear();
    tokenizer_.tokenize(entry.message, scratch_);
    // A document contributes at most one posting per term; dedupe locally
    // so posting lists stay strictly increasing.
    std::sort(scratch_.begin(), scratch_.end());
    scratch_.erase(std::unique(scratch_.begin(), scratch_.end()), scratch_.end());

    for (auto& t : scratch_) {
        auto [it, inserted] = terms_.try_emplace(std::move(t));
        if (inserted) approx_bytes_ += it->first.size() + kKeyOverhead;
        it->second.push_back(id);
    }
    postings_ += scratch_.size();
    approx_bytes_ += scratch_.size() * sizeof(DocId);

    levels_[static_cast<std::size_t>(entry.level)].push_back(id);
    auto add_field = [&](std::unordered_map<std::string, PostingList>& map, const std::string& key) {
        if (key.empty()) return;
        auto [it, inserted] = map.try_emplace(key);
        if (inserted) approx_bytes_ += key.size() + kKeyOverhead;
        it->second.push_back(id);
        approx_bytes_ += sizeof(DocId);
    };
    add_field(services_, entry.service);
    add_field(projects_, entry.project);

    min_ts_ = std::min(min_ts_, entry.timestamp_ms);
    max_ts_ = std::max(max_ts_, entry.timestamp_ms);
    approx_bytes_ += sizeof(LogEntry) + sizeof(std::int64_t) + sizeof(DocId) +
                     entry.message.size() + entry.service.size() + entry.project.size();
    ts_.push_back(entry.timestamp_ms);
    docs_.push_back(std::move(entry));
    return id;
}

PostingList InvertedIndex::clip(const PostingList& list, DocId limit) const {
    if (limit == kNoLimit || list.empty() || list.back() < limit) return list;
    return PostingList(list.begin(), std::lower_bound(list.begin(), list.end(), limit));
}

PostingList InvertedIndex::term(std::string_view raw, DocId limit) const {
    const std::string t = tokenizer_.normalize(raw);
    if (t.empty()) return {};
    std::shared_lock lock(mu_);
    auto it = terms_.find(t);
    return it == terms_.end() ? PostingList{} : clip(it->second, limit);
}

PostingList InvertedIndex::level(Level lvl, DocId limit) const {
    std::shared_lock lock(mu_);
    return clip(levels_[static_cast<std::size_t>(lvl)], limit);
}

PostingList InvertedIndex::service(std::string_view svc, DocId limit) const {
    std::shared_lock lock(mu_);
    auto it = services_.find(std::string(svc));
    return it == services_.end() ? PostingList{} : clip(it->second, limit);
}

PostingList InvertedIndex::project(std::string_view proj, DocId limit) const {
    std::shared_lock lock(mu_);
    auto it = projects_.find(std::string(proj));
    return it == projects_.end() ? PostingList{} : clip(it->second, limit);
}

PostingList InvertedIndex::all(DocId limit) const {
    std::shared_lock lock(mu_);
    const DocId end = std::min<DocId>(first_id_ + docs_.size(), limit);
    PostingList out(end > first_id_ ? static_cast<std::size_t>(end - first_id_) : 0);
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = first_id_ + i;
    return out;
}

std::optional<LogEntry> InvertedIndex::get(DocId id) const {
    std::shared_lock lock(mu_);
    if (id < first_id_ || id - first_id_ >= docs_.size()) return std::nullopt;
    return docs_[static_cast<std::size_t>(id - first_id_)];
}

std::vector<LogEntry> InvertedIndex::get_many(PostingSpan ids) const {
    std::shared_lock lock(mu_);
    std::vector<LogEntry> out;
    out.reserve(ids.size());
    for (DocId id : ids) {
        if (id >= first_id_ && id - first_id_ < docs_.size()) {
            out.push_back(docs_[static_cast<std::size_t>(id - first_id_)]);
        }
    }
    return out;
}

void InvertedIndex::timestamps(PostingSpan ids, std::vector<std::int64_t>& out) const {
    std::shared_lock lock(mu_);
    out.clear();
    out.reserve(ids.size());
    for (DocId id : ids) out.push_back(ts_[static_cast<std::size_t>(id - first_id_)]);
}

IndexStats InvertedIndex::stats() const {
    std::shared_lock lock(mu_);
    return IndexStats{docs_.size(), terms_.size(), postings_, approx_bytes_};
}

DocId InvertedIndex::next_id() const {
    std::shared_lock lock(mu_);
    return first_id_ + docs_.size();
}

std::int64_t InvertedIndex::min_ts() const {
    std::shared_lock lock(mu_);
    return min_ts_;
}

std::int64_t InvertedIndex::max_ts() const {
    std::shared_lock lock(mu_);
    return max_ts_;
}

IndexExport InvertedIndex::export_sorted() const {
    std::shared_lock lock(mu_);
    IndexExport ex;
    ex.base_id = first_id_;
    ex.docs = docs_;
    ex.terms.insert(terms_.begin(), terms_.end());
    ex.levels = levels_;
    ex.services.insert(services_.begin(), services_.end());
    ex.projects.insert(projects_.begin(), projects_.end());
    return ex;
}

}  // namespace loglens
