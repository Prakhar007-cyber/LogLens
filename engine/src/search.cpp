#include "loglens/search.h"

#include <algorithm>
#include <chrono>
#include <exception>
#include <future>
#include <limits>

namespace loglens {
namespace {

class MemtableSource final : public SearchSource {
public:
    explicit MemtableSource(std::shared_ptr<const InvertedIndex> idx)
        : idx_(std::move(idx)), horizon_(idx_->next_id()),
          min_ts_(idx_->min_ts()), max_ts_(idx_->max_ts()) {}

    DocId begin_id() const override { return idx_->first_id(); }
    DocId end_id() const override { return horizon_; }
    std::int64_t min_ts() const override { return min_ts_; }
    std::int64_t max_ts() const override { return max_ts_; }
    PostingList term(std::string_view t) const override { return idx_->term(t, horizon_); }
    PostingList level(Level l) const override { return idx_->level(l, horizon_); }
    PostingList service(std::string_view s) const override { return idx_->service(s, horizon_); }
    PostingList project(std::string_view p) const override { return idx_->project(p, horizon_); }
    PostingList all() const override { return idx_->all(horizon_); }
    void timestamps(PostingSpan ids, std::vector<std::int64_t>& out) const override {
        idx_->timestamps(ids, out);
    }
    std::optional<LogEntry> get(DocId id) const override { return idx_->get(id); }

private:
    std::shared_ptr<const InvertedIndex> idx_;
    DocId horizon_;
    // Read after horizon_: they may include a few newer docs, which only
    // makes pruning slightly conservative, never wrong.
    std::int64_t min_ts_, max_ts_;
};

class SegmentSource final : public SearchSource {
public:
    explicit SegmentSource(std::shared_ptr<const Segment> s) : seg_(std::move(s)) {}
    DocId begin_id() const override { return seg_->info().base_id; }
    DocId end_id() const override { return seg_->info().end_id(); }
    std::int64_t min_ts() const override { return seg_->info().min_ts; }
    std::int64_t max_ts() const override { return seg_->info().max_ts; }
    PostingList term(std::string_view t) const override { return seg_->term(t); }
    PostingList level(Level l) const override { return seg_->level(l); }
    PostingList service(std::string_view s) const override { return seg_->service(s); }
    PostingList project(std::string_view p) const override { return seg_->project(p); }
    PostingList all() const override { return seg_->all(); }
    void timestamps(PostingSpan ids, std::vector<std::int64_t>& out) const override {
        seg_->timestamps(ids, out);
    }
    std::optional<LogEntry> get(DocId id) const override { return seg_->get(id); }

private:
    std::shared_ptr<const Segment> seg_;
};

struct Candidate {
    std::int64_t ts;
    DocId id;
    std::size_t source;
};

// Newest first; ties broken by id so results are deterministic.
bool newer(const Candidate& a, const Candidate& b) {
    return a.ts != b.ts ? a.ts > b.ts : a.id > b.id;
}

struct PartialResult {
    std::uint64_t total = 0;
    std::vector<Candidate> top;
    std::vector<std::uint64_t> buckets;
    bool pruned = false;
};

}  // namespace

std::shared_ptr<SearchSource> memtable_source(std::shared_ptr<const InvertedIndex> index) {
    return std::make_shared<MemtableSource>(std::move(index));
}
std::shared_ptr<SearchSource> segment_source(std::shared_ptr<const Segment> segment) {
    return std::make_shared<SegmentSource>(std::move(segment));
}

PostingList evaluate(const QueryNode& node, const SearchSource& src) {
    using K = QueryNode::Kind;
    switch (node.kind) {
        case K::All: return src.all();
        case K::Term: return src.term(node.value);
        case K::Service: return src.service(node.value);
        case K::Level: {
            PostingList out;
            for (Level l : node.levels) out = postings::unite(out, src.level(l));
            return out;
        }
        case K::Not: return postings::subtract(src.all(), evaluate(*node.children.front(), src));
        case K::Or: {
            PostingList out;
            for (const auto& c : node.children) out = postings::unite(out, evaluate(*c, src));
            return out;
        }
        case K::And: {
            // Evaluate positive children, intersect smallest-first so the
            // working set shrinks as fast as possible, then subtract the
            // NOT children instead of materialising their complements.
            std::vector<PostingList> pos;
            std::vector<const QueryNode*> neg;
            for (const auto& c : node.children) {
                if (c->kind == K::Not) neg.push_back(c->children.front().get());
                else pos.push_back(evaluate(*c, src));
            }
            PostingList acc;
            if (pos.empty()) {
                acc = src.all();
            } else {
                std::sort(pos.begin(), pos.end(),
                          [](const PostingList& a, const PostingList& b) { return a.size() < b.size(); });
                acc = std::move(pos.front());
                for (std::size_t i = 1; i < pos.size() && !acc.empty(); ++i) {
                    acc = postings::intersect(acc, pos[i]);
                }
            }
            for (const auto* n : neg) {
                if (acc.empty()) break;
                acc = postings::subtract(acc, evaluate(*n, src));
            }
            return acc;
        }
    }
    return {};
}

SearchResult execute_search(const SearchRequest& req,
                            const std::vector<std::shared_ptr<SearchSource>>& sources,
                            ThreadPool* pool) {
    const auto started = std::chrono::steady_clock::now();
    const auto ast = parse_query(req.query);  // throws QueryError before any work
    const std::size_t limit = std::min(req.limit, kMaxLimit);
    const bool tail = req.after_id.has_value();
    const std::int64_t from = req.from_ms.value_or(std::numeric_limits<std::int64_t>::min());
    const std::int64_t to = req.to_ms.value_or(std::numeric_limits<std::int64_t>::max());

    SearchResult result;
    for (const auto& s : sources) result.cursor = std::max(result.cursor, s->end_id());
    result.cursor = result.cursor > 0 ? result.cursor - 1 : 0;

    // Histogram range: explicit [from, to) or the span of all sources.
    std::size_t nb = std::min(req.histogram_buckets, kMaxHistogramBuckets);
    std::int64_t h_from = from, h_to = to;
    if (nb > 0 && (!req.from_ms || !req.to_ms)) {
        std::int64_t lo = std::numeric_limits<std::int64_t>::max();
        std::int64_t hi = std::numeric_limits<std::int64_t>::min();
        for (const auto& s : sources) {
            if (s->end_id() == s->begin_id()) continue;
            lo = std::min(lo, s->min_ts());
            hi = std::max(hi, s->max_ts());
        }
        if (lo > hi) nb = 0;
        if (!req.from_ms) h_from = lo;
        if (!req.to_ms) h_to = hi + 1;
    }
    if (nb > 0 && h_to <= h_from) nb = 0;
    std::int64_t width = 0;
    if (nb > 0) {
        const auto span = static_cast<std::uint64_t>(h_to) - static_cast<std::uint64_t>(h_from);
        width = static_cast<std::int64_t>(std::max<std::uint64_t>(1, (span + nb - 1) / nb));
        result.bucket_ms = width;
    }

    auto run_one = [&](std::size_t si) {
        PartialResult part;
        part.buckets.assign(nb, 0);
        const SearchSource& src = *sources[si];
        const bool empty = src.end_id() == src.begin_id();
        // Prune whole sources by id range (tail) or timestamp range.
        if (empty || (tail && src.end_id() <= *req.after_id + 1) || src.max_ts() < from ||
            src.min_ts() >= to) {
            part.pruned = true;
            return part;
        }
        PostingList ids = evaluate(*ast, src);
        if (!req.project.empty() && !ids.empty()) ids = postings::intersect(ids, src.project(req.project));
        if (tail && !ids.empty()) {
            ids.erase(ids.begin(), std::upper_bound(ids.begin(), ids.end(), *req.after_id));
        }
        if (ids.empty()) return part;

        std::vector<std::int64_t> ts;
        src.timestamps(ids, ts);
        // Keep top `limit` newest with a bounded heap: O(n log k).
        auto heap_cmp = [](const Candidate& a, const Candidate& b) { return newer(a, b); };
        for (std::size_t i = 0; i < ids.size(); ++i) {
            const std::int64_t t = ts[i];
            if (t < from || t >= to) continue;
            ++part.total;
            if (nb > 0 && t >= h_from && t < h_to) {
                const auto b = static_cast<std::size_t>(
                    (static_cast<std::uint64_t>(t) - static_cast<std::uint64_t>(h_from)) /
                    static_cast<std::uint64_t>(width));
                ++part.buckets[std::min(b, nb - 1)];
            }
            if (limit == 0) continue;
            if (tail) {
                if (part.top.size() < limit) part.top.push_back({t, ids[i], si});
                continue;
            }
            Candidate c{t, ids[i], si};
            if (part.top.size() < limit) {
                part.top.push_back(c);
                std::push_heap(part.top.begin(), part.top.end(), heap_cmp);
            } else if (newer(c, part.top.front())) {
                std::pop_heap(part.top.begin(), part.top.end(), heap_cmp);
                part.top.back() = c;
                std::push_heap(part.top.begin(), part.top.end(), heap_cmp);
            }
        }
        return part;
    };

    std::vector<PartialResult> parts(sources.size());
    if (pool && sources.size() > 1) {
        std::vector<std::future<PartialResult>> futs;
        futs.reserve(sources.size());
        for (std::size_t i = 0; i < sources.size(); ++i) futs.push_back(pool->submit([&, i] { return run_one(i); }));
        // Wait for every task before rethrowing: tasks reference this frame.
        std::exception_ptr first_error;
        for (std::size_t i = 0; i < futs.size(); ++i) {
            try {
                parts[i] = futs[i].get();
            } catch (...) {
                if (!first_error) first_error = std::current_exception();
            }
        }
        if (first_error) std::rethrow_exception(first_error);
    } else {
        for (std::size_t i = 0; i < sources.size(); ++i) parts[i] = run_one(i);
    }

    std::vector<Candidate> all;
    if (nb > 0) {
        result.histogram.resize(nb);
        for (std::size_t b = 0; b < nb; ++b) {
            result.histogram[b].start_ms = h_from + static_cast<std::int64_t>(b) * width;
        }
    }
    for (auto& p : parts) {
        if (p.pruned) ++result.sources_pruned;
        else ++result.sources_scanned;
        result.total += p.total;
        for (std::size_t b = 0; b < nb; ++b) result.histogram[b].count += p.buckets[b];
        all.insert(all.end(), p.top.begin(), p.top.end());
    }
    if (tail) {
        std::sort(all.begin(), all.end(), [](const Candidate& a, const Candidate& b) { return a.id < b.id; });
    } else {
        std::sort(all.begin(), all.end(), newer);
    }
    if (all.size() > limit) all.resize(limit);

    result.hits.reserve(all.size());
    for (const auto& c : all) {
        if (auto e = sources[c.source]->get(c.id)) result.hits.push_back({c.id, std::move(*e)});
    }
    if (tail && !result.hits.empty() && all.size() == limit) {
        // More may be pending; resume right after the last delivered hit.
        result.cursor = result.hits.back().id;
    }
    result.took_ms =
        std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - started).count();
    return result;
}

}  // namespace loglens
