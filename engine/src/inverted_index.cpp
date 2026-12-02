#include "loglens/inverted_index.h"

#include <algorithm>
#include <mutex>

namespace loglens {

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
    for (auto& e : entries) add_locked(std::move(e));
    return first;
}

DocId InvertedIndex::add_locked(LogEntry&& entry) {
    const DocId id = first_id_ + docs_.size();

    scratch_.clear();
    tokenizer_.tokenize(entry.message, scratch_);
    // A document contributes at most one posting per term; dedupe locally
    // so the posting list stays strictly increasing.
    std::sort(scratch_.begin(), scratch_.end());
    scratch_.erase(std::unique(scratch_.begin(), scratch_.end()), scratch_.end());

    for (auto& t : scratch_) {
        auto [it, inserted] = terms_.try_emplace(std::move(t));
        if (inserted) approx_bytes_ += it->first.size() + sizeof(PostingList) + 32;
        it->second.push_back(id);
        approx_bytes_ += sizeof(DocId);
    }
    postings_ += scratch_.size();

    levels_[static_cast<std::size_t>(entry.level)].push_back(id);
    if (!entry.service.empty()) {
        auto [it, inserted] = services_.try_emplace(entry.service);
        if (inserted) approx_bytes_ += it->first.size() + sizeof(PostingList) + 32;
        it->second.push_back(id);
    }

    approx_bytes_ += sizeof(LogEntry) + entry.message.size() + entry.service.size() +
                     2 * sizeof(DocId);
    docs_.push_back(std::move(entry));
    return id;
}

PostingList InvertedIndex::term(std::string_view raw) const {
    const std::string t = tokenizer_.normalize(raw);
    if (t.empty()) return {};
    std::shared_lock lock(mu_);
    auto it = terms_.find(t);
    return it == terms_.end() ? PostingList{} : it->second;
}

PostingList InvertedIndex::level(Level lvl) const {
    std::shared_lock lock(mu_);
    return levels_[static_cast<std::size_t>(lvl)];
}

PostingList InvertedIndex::service(std::string_view svc) const {
    std::shared_lock lock(mu_);
    auto it = services_.find(std::string(svc));
    return it == services_.end() ? PostingList{} : it->second;
}

PostingList InvertedIndex::all() const {
    std::shared_lock lock(mu_);
    PostingList out(docs_.size());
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

IndexStats InvertedIndex::stats() const {
    std::shared_lock lock(mu_);
    return IndexStats{docs_.size(), terms_.size(), postings_, approx_bytes_};
}

DocId InvertedIndex::next_id() const {
    std::shared_lock lock(mu_);
    return first_id_ + docs_.size();
}

}  // namespace loglens
