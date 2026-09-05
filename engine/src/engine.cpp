#include "loglens/engine.h"

#include <algorithm>
#include <cstdio>
#include <functional>
#include <iostream>
#include <sstream>
#include <stdexcept>

namespace loglens {

namespace fs = std::filesystem;

struct Engine::Frozen {
    std::shared_ptr<InvertedIndex> index;
    std::vector<fs::path> wals;  // deleted once `index` is safely a segment
};

struct Engine::Snapshot {
    std::shared_ptr<InvertedIndex> active;
    std::vector<std::shared_ptr<InvertedIndex>> frozen;
    std::vector<std::shared_ptr<Segment>> segments;
};

namespace {

bool starts_with(const std::string& s, std::string_view p) { return s.rfind(p, 0) == 0; }
bool ends_with(const std::string& s, std::string_view p) {
    return s.size() >= p.size() && s.compare(s.size() - p.size(), p.size(), p) == 0;
}

std::int64_t now_ms() {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void validate(const std::vector<LogEntry>& batch) {
    for (const auto& e : batch) {
        if (e.project.size() > kMaxFieldBytes || e.service.size() > kMaxFieldBytes) {
            throw std::invalid_argument("project/service longer than 256 bytes");
        }
        if (e.message.size() > kMaxMessageBytes) throw std::invalid_argument("message longer than 64 KiB");
        if (static_cast<std::size_t>(e.level) >= kLevelCount) throw std::invalid_argument("bad level");
    }
}

}  // namespace

Engine::Engine(EngineOptions options)
    : opts_(std::move(options)),
      queue_(opts_.ingest_shards, opts_.ingest_queue_capacity) {
    fs::create_directories(opts_.data_dir);
    const std::size_t qt = opts_.query_threads ? opts_.query_threads
                                               : std::max(1u, std::thread::hardware_concurrency());
    query_pool_ = std::make_unique<ThreadPool>(qt);

    recover();
    {
        std::lock_guard lock(state_mu_);
        open_new_wal_locked();
        if (active_->stats().approx_bytes >= opts_.memtable_bytes) rotate_locked();
        publish_locked();
    }
    writer_ = std::thread([this] { writer_loop(); });
    if (opts_.background_threads) {
        flusher_ = std::thread([this] { flusher_loop(); });
        merger_ = std::thread([this] { merger_loop(); });
    }
}

Engine::~Engine() {
    try {
        close();
    } catch (const std::exception& e) {
        std::cerr << "loglens: error during close: " << e.what() << "\n";
    }
}

fs::path Engine::wal_path(std::uint64_t seq) const {
    char buf[48];
    std::snprintf(buf, sizeof(buf), "wal-%020llu.log", static_cast<unsigned long long>(seq));
    return opts_.data_dir / buf;
}

// ---------------------------------------------------------------- recovery

void Engine::recover() {
    const auto started = std::chrono::steady_clock::now();
    std::vector<std::shared_ptr<Segment>> found;
    std::vector<std::pair<std::uint64_t, fs::path>> wals;

    for (const auto& de : fs::directory_iterator(opts_.data_dir)) {
        if (!de.is_regular_file()) continue;
        const std::string name = de.path().filename().string();
        if (ends_with(name, ".tmp")) {
            fs::remove(de.path());  // half-written segment from a crash mid-flush/merge
        } else if (starts_with(name, "seg-") && ends_with(name, ".seg")) {
            found.push_back(Segment::open(de.path()));
        } else if (starts_with(name, "wal-") && ends_with(name, ".log")) {
            wals.emplace_back(std::stoull(name.substr(4, 20)), de.path());
        }
    }

    // A crash between "rename merged segment" and "delete inputs" leaves
    // segments whose id range is covered by the merged one. Keep the
    // widest, drop covered ones. Partial overlap or gaps mean real corruption.
    std::sort(found.begin(), found.end(), [](const auto& a, const auto& b) {
        if (a->info().base_id != b->info().base_id) return a->info().base_id < b->info().base_id;
        return a->info().count > b->info().count;
    });
    DocId covered = found.empty() ? 0 : found.front()->info().base_id;
    for (auto& seg : found) {
        const auto& in = seg->info();
        if (in.end_id() <= covered && !segments_.empty()) {
            seg->mark_obsolete();
            ++recovery_.segments_discarded;
            continue;
        }
        if (in.base_id != covered) {
            throw CorruptSegment("segment " + seg->path().string() + " overlaps or leaves a gap");
        }
        segments_.push_back(seg);
        covered = in.end_id();
    }
    recovery_.segments_loaded = segments_.size();

    // Replay the WAL into a fresh memtable starting right after the last
    // segment. Records already covered by segments are skipped, so a crash
    // between "segment written" and "WAL deleted" is harmless.
    //
    // Replay respects the same memtable size limit as live ingest: one huge
    // memtable indexes ~2.5x slower (its hash maps outgrow the CPU caches).
    // Full memtables are frozen and flushed by the background flusher after
    // startup. All replayed WAL files stay attached to the LAST memtable, so
    // they are only deleted once every replayed entry is in a segment.
    active_ = std::make_shared<InvertedIndex>(covered);
    std::vector<fs::path> replayed_files;
    std::sort(wals.begin(), wals.end());
    for (const auto& [seq, path] : wals) {
        next_wal_seq_ = std::max(next_wal_seq_, seq + 1);
        replayed_files.push_back(path);
        ++recovery_.wal_files;
        auto res = read_wal(path);
        if (!res.clean()) {
            recovery_.torn_bytes_truncated += res.file_bytes - res.valid_bytes;
            File f(path, File::Mode::Append);
            f.truncate(res.valid_bytes);
            f.sync();
        }
        for (const auto& rec : res.records) {
            DocId first = 0;
            std::vector<LogEntry> entries;
            if (!decode_batch(rec, first, entries)) {
                std::cerr << "loglens: undecodable WAL record in " << path << ", stopping replay of file\n";
                break;
            }
            ++recovery_.wal_records;
            const DocId next = active_->next_id();
            if (first + entries.size() <= next) continue;  // already durable in a segment
            if (first > next) {
                std::cerr << "loglens: WAL gap at id " << next << " in " << path << "\n";
                break;
            }
            entries.erase(entries.begin(), entries.begin() + static_cast<std::ptrdiff_t>(next - first));
            recovery_.entries_replayed += entries.size();
            active_->add_batch(std::move(entries));
            if (active_->stats().approx_bytes >= opts_.memtable_bytes) {
                auto f = std::make_shared<Frozen>();
                f->index = active_;
                frozen_.push_back(f);
                active_ = std::make_shared<InvertedIndex>(f->index->next_id());
            }
        }
    }
    if (active_->next_id() == active_->first_id() && !frozen_.empty()) {
        frozen_.back()->wals = std::move(replayed_files);
    } else {
        active_wals_ = std::move(replayed_files);
    }
    frozen_count_.store(frozen_.size());
    recovery_.memtables_frozen = frozen_.size();
    recovery_.millis = std::chrono::duration<double, std::milli>(
                           std::chrono::steady_clock::now() - started).count();
}

void Engine::open_new_wal_locked() {
    if (wal_) wal_->sync();  // make the old file durable before it stops receiving writes
    const auto path = wal_path(next_wal_seq_++);
    wal_ = std::make_unique<WalWriter>(path);
    active_wals_.push_back(path);
    sync_directory(opts_.data_dir);
}

void Engine::publish_locked() {
    auto s = std::make_shared<Snapshot>();
    s->active = active_;
    for (const auto& f : frozen_) s->frozen.push_back(f->index);
    s->segments = segments_;
    published_ = std::move(s);
}

std::shared_ptr<const Engine::Snapshot> Engine::snapshot() const {
    std::lock_guard lock(state_mu_);
    return published_;
}

// ------------------------------------------------------------------ ingest

std::future<IngestAck> Engine::ingest_async(std::vector<LogEntry> batch) {
    validate(batch);
    const std::int64_t now = now_ms();
    for (auto& e : batch) {
        if (e.timestamp_ms == 0) e.timestamp_ms = now;
    }
    auto p = std::make_shared<Pending>();
    p->entries = std::move(batch);
    auto fut = p->done.get_future();
    if (p->entries.empty()) {
        p->done.set_value(IngestAck{0, 0});
        return fut;
    }
    const auto hint = std::hash<std::thread::id>{}(std::this_thread::get_id());
    if (!queue_.push(p, hint)) throw std::runtime_error("engine is closed");
    return fut;
}

IngestAck Engine::ingest(std::vector<LogEntry> batch) { return ingest_async(std::move(batch)).get(); }

void Engine::writer_loop() {
    std::vector<std::shared_ptr<Pending>> work;
    std::vector<std::string> payloads;
    std::vector<IngestAck> acks;
    while (true) {
        work.clear();
        queue_.drain(work, std::chrono::milliseconds(20));
        std::unique_lock wlock(writer_mu_);
        if (work.empty()) {
            if (wal_dirty_ && opts_.fsync == FsyncPolicy::Interval) {
                wal_->sync();
                ++fsyncs_;
                wal_dirty_ = false;
            }
            if (queue_.closed()) break;
            continue;
        }

        // Group commit: every batch that queued up while we were busy is
        // written with one write() and made durable with one fsync.
        payloads.clear();
        acks.clear();
        DocId next = active_->next_id();
        for (const auto& p : work) {
            payloads.push_back(encode_batch(next, p->entries));
            acks.push_back({next, static_cast<std::uint32_t>(p->entries.size())});
            next += p->entries.size();
        }
        try {
            const auto before = wal_->bytes();
            wal_->append(payloads);
            wal_bytes_ += wal_->bytes() - before;
            const auto now = std::chrono::steady_clock::now();
            if (opts_.fsync == FsyncPolicy::Always ||
                (opts_.fsync == FsyncPolicy::Interval && now - last_sync_ >= opts_.fsync_interval)) {
                wal_->sync();
                ++fsyncs_;
                last_sync_ = now;
                wal_dirty_ = false;
            } else {
                wal_dirty_ = true;
            }
        } catch (...) {
            // Nothing was indexed, so failing the whole group is consistent.
            for (auto& p : work) p->done.set_exception(std::current_exception());
            continue;
        }

        std::uint64_t n = 0;
        for (std::size_t i = 0; i < work.size(); ++i) {
            n += work[i]->entries.size();
            active_->add_batch(std::move(work[i]->entries));
        }
        ingested_ += n;
        batches_ += work.size();
        ++commits_;
        for (std::size_t i = 0; i < work.size(); ++i) work[i]->done.set_value(acks[i]);

        if (active_->stats().approx_bytes >= opts_.memtable_bytes) {
            std::lock_guard lock(state_mu_);
            rotate_locked();
        }
    }
}

// Caller holds writer_mu_ and state_mu_.
void Engine::rotate_locked() {
    if (active_->next_id() == active_->first_id()) return;
    auto f = std::make_shared<Frozen>();
    f->index = active_;
    f->wals = std::move(active_wals_);
    active_wals_.clear();
    frozen_.push_back(f);
    frozen_count_.store(frozen_.size());
    active_ = std::make_shared<InvertedIndex>(f->index->next_id());
    open_new_wal_locked();
    publish_locked();
    {
        std::lock_guard lock(bg_mu_);
    }
    bg_cv_.notify_all();
}

// ------------------------------------------------------------ flush/merge

bool Engine::flush_one() {
    std::lock_guard flock(flush_mu_);
    std::shared_ptr<Frozen> f;
    {
        std::lock_guard lock(state_mu_);
        if (frozen_.empty()) return false;
        f = frozen_.front();
    }
    const IndexExport ex = f->index->export_sorted();
    const DocId end = ex.base_id + ex.docs.size();
    auto seg = Segment::write(opts_.data_dir / Segment::file_name(ex.base_id, end), ex);
    {
        std::lock_guard lock(state_mu_);
        frozen_.erase(frozen_.begin());
        frozen_count_.store(frozen_.size());
        segments_.push_back(seg);
        publish_locked();
    }
    // Only now is the WAL redundant: the segment is fsynced and renamed.
    for (const auto& w : f->wals) {
        std::error_code ec;
        fs::remove(w, ec);
    }
    ++flushes_;
    flushed_cv_.notify_all();
    {
        std::lock_guard lock(bg_mu_);
    }
    bg_cv_.notify_all();
    return true;
}

bool Engine::merge_once(std::size_t max_segments) {
    std::lock_guard mlock(merge_mu_);
    std::vector<std::shared_ptr<Segment>> segs;
    {
        std::lock_guard lock(state_mu_);
        segs = segments_;
    }
    if (max_segments == 0) max_segments = 1;
    if (segs.size() <= max_segments) return false;

    // Merge the adjacent run with the smallest total size: cheap merges
    // first keeps write amplification low (size-tiered flavour).
    const std::size_t fan = std::clamp<std::size_t>(opts_.merge_fan_in, 2, segs.size());
    std::size_t best = 0;
    std::uint64_t best_bytes = UINT64_MAX;
    for (std::size_t i = 0; i + fan <= segs.size(); ++i) {
        std::uint64_t b = 0;
        for (std::size_t j = i; j < i + fan; ++j) b += segs[j]->info().file_bytes;
        if (b < best_bytes) {
            best_bytes = b;
            best = i;
        }
    }
    const std::vector<std::shared_ptr<Segment>> inputs(segs.begin() + static_cast<std::ptrdiff_t>(best),
                                                       segs.begin() + static_cast<std::ptrdiff_t>(best + fan));
    const DocId base = inputs.front()->info().base_id;
    const DocId end = inputs.back()->info().end_id();
    auto merged = Segment::merge(opts_.data_dir / Segment::file_name(base, end), inputs);
    {
        std::lock_guard lock(state_mu_);
        // Only the merger removes segments, so the run is still contiguous.
        const auto pos = std::find(segments_.begin(), segments_.end(), inputs.front()) - segments_.begin();
        segments_.erase(segments_.begin() + pos, segments_.begin() + pos + static_cast<std::ptrdiff_t>(fan));
        segments_.insert(segments_.begin() + pos, merged);
        publish_locked();
    }
    // Files are deleted when the last in-flight query releases them.
    for (const auto& s : inputs) s->mark_obsolete();
    ++merges_;
    return true;
}

void Engine::flusher_loop() {
    while (true) {
        {
            std::unique_lock lock(bg_mu_);
            // Lock order is always state_mu_ -> bg_mu_, so the predicate must
            // not touch state_mu_; it reads an atomic mirror instead.
            bg_cv_.wait_for(lock, std::chrono::seconds(1),
                            [this] { return stopping_ || frozen_count_.load() > 0; });
            if (stopping_) return;
        }
        try {
            while (flush_one()) {
            }
        } catch (const std::exception& e) {
            std::cerr << "loglens: flush failed: " << e.what() << " (will retry)\n";
        }
    }
}

void Engine::merger_loop() {
    while (true) {
        {
            std::unique_lock lock(bg_mu_);
            bg_cv_.wait_for(lock, std::chrono::seconds(1));
            if (stopping_) return;
        }
        try {
            while (merge_once(opts_.max_segments)) {
                std::lock_guard lock(bg_mu_);
                if (stopping_) return;
            }
        } catch (const std::exception& e) {
            std::cerr << "loglens: merge failed: " << e.what() << "\n";
        }
    }
}

void Engine::flush() {
    {
        std::lock_guard w(writer_mu_);
        std::lock_guard s(state_mu_);
        rotate_locked();
    }
    if (opts_.background_threads && !closed_) {
        std::unique_lock lock(state_mu_);
        flushed_cv_.wait(lock, [this] { return frozen_.empty(); });
    } else {
        while (flush_one()) {
        }
    }
}

void Engine::compact(std::size_t max_segments) {
    while (merge_once(max_segments)) {
    }
}

void Engine::stop_threads() {
    queue_.close();
    if (writer_.joinable()) writer_.join();
    {
        std::lock_guard lock(bg_mu_);
        stopping_ = true;
    }
    bg_cv_.notify_all();
    if (flusher_.joinable()) flusher_.join();
    if (merger_.joinable()) merger_.join();
}

void Engine::close() {
    if (closed_) return;
    stop_threads();
    closed_ = true;
    if (opts_.flush_on_close) {
        {
            std::lock_guard s(state_mu_);
            rotate_locked();
        }
        while (flush_one()) {
        }
    } else if (wal_) {
        wal_->sync();
    }
    wal_.reset();
}

void Engine::abandon() {
    if (closed_) return;
    stop_threads();
    closed_ = true;
    wal_.reset();  // whatever reached write() is in the OS page cache / disk
}

// ------------------------------------------------------------------ query

SearchResult Engine::search(const SearchRequest& req) {
    ++queries_;
    const auto snap = snapshot();
    std::vector<std::shared_ptr<SearchSource>> sources;
    sources.reserve(snap->segments.size() + snap->frozen.size() + 1);
    for (const auto& s : snap->segments) sources.push_back(segment_source(s));
    for (const auto& f : snap->frozen) sources.push_back(memtable_source(f));
    sources.push_back(memtable_source(snap->active));
    SearchResult r;
    try {
        r = execute_search(req, sources, query_pool_.get());
    } catch (...) {
        ++query_errors_;
        throw;
    }
    std::size_t b = 0;
    while (b < kNumLatencyBuckets && r.took_ms > kLatencyBuckets[b]) ++b;
    ++latency_counts_[b];
    latency_sum_us_ += static_cast<std::uint64_t>(r.took_ms * 1000.0);
    return r;
}

EngineStats Engine::stats() const {
    EngineStats s;
    const auto snap = snapshot();
    for (const auto& seg : snap->segments) {
        s.segment_bytes += seg->info().file_bytes;
        s.documents += seg->info().count;
    }
    for (const auto& f : snap->frozen) s.documents += f->stats().documents;
    const auto as = snap->active->stats();
    s.documents += as.documents;
    s.memtable_docs = as.documents;
    s.memtable_bytes = as.approx_bytes;
    s.frozen_memtables = snap->frozen.size();
    s.segments = snap->segments.size();
    s.next_id = snap->active->next_id();
    {
        std::lock_guard lock(state_mu_);
        for (const auto& p : active_wals_) {
            std::error_code ec;
            const auto sz = fs::file_size(p, ec);
            if (!ec) s.wal_bytes += sz;
        }
        for (const auto& f : frozen_) {
            for (const auto& p : f->wals) {
                std::error_code ec;
                const auto sz = fs::file_size(p, ec);
                if (!ec) s.wal_bytes += sz;
            }
        }
    }
    s.ingested_total = ingested_;
    s.ingest_batches = batches_;
    s.group_commits = commits_;
    s.fsyncs = fsyncs_;
    s.flushes = flushes_;
    s.merges = merges_;
    s.queries = queries_;
    s.query_errors = query_errors_;
    s.recovery = recovery_;
    return s;
}

std::string Engine::prometheus_metrics() const {
    const auto s = stats();
    std::ostringstream o;
    auto metric = [&](const char* name, const char* type, const char* help, auto value) {
        o << "# HELP " << name << ' ' << help << "\n# TYPE " << name << ' ' << type << '\n'
          << name << ' ' << value << '\n';
    };
    metric("loglens_documents", "gauge", "Documents stored (segments + memtables).", s.documents);
    metric("loglens_segments", "gauge", "Immutable on-disk segments.", s.segments);
    metric("loglens_segment_bytes", "gauge", "Total size of segment files.", s.segment_bytes);
    metric("loglens_memtable_docs", "gauge", "Documents in the active memtable.", s.memtable_docs);
    metric("loglens_memtable_bytes", "gauge", "Estimated active memtable heap size.", s.memtable_bytes);
    metric("loglens_frozen_memtables", "gauge", "Memtables waiting to be flushed.", s.frozen_memtables);
    metric("loglens_wal_bytes", "gauge", "Bytes in WAL files not yet flushed.", s.wal_bytes);
    metric("loglens_ingested_lines_total", "counter", "Log lines ingested.", s.ingested_total);
    metric("loglens_ingest_batches_total", "counter", "Ingest batches received.", s.ingest_batches);
    metric("loglens_group_commits_total", "counter", "WAL group commits.", s.group_commits);
    metric("loglens_wal_fsyncs_total", "counter", "WAL fsync calls.", s.fsyncs);
    metric("loglens_flushes_total", "counter", "Memtable flushes to segments.", s.flushes);
    metric("loglens_merges_total", "counter", "Segment merges.", s.merges);
    metric("loglens_queries_total", "counter", "Queries executed.", s.queries);
    metric("loglens_query_errors_total", "counter", "Queries rejected (parse errors).", s.query_errors);
    metric("loglens_recovery_seconds", "gauge", "Time spent recovering at startup.", s.recovery.millis / 1000.0);

    o << "# HELP loglens_query_duration_seconds Query execution latency.\n"
      << "# TYPE loglens_query_duration_seconds histogram\n";
    std::uint64_t cumulative = 0;
    for (std::size_t i = 0; i < kNumLatencyBuckets; ++i) {
        cumulative += latency_counts_[i];
        o << "loglens_query_duration_seconds_bucket{le=\"" << kLatencyBuckets[i] / 1000.0 << "\"} "
          << cumulative << '\n';
    }
    cumulative += latency_counts_[kNumLatencyBuckets];
    o << "loglens_query_duration_seconds_bucket{le=\"+Inf\"} " << cumulative << '\n'
      << "loglens_query_duration_seconds_sum " << static_cast<double>(latency_sum_us_) / 1e6 << '\n'
      << "loglens_query_duration_seconds_count " << cumulative << '\n';
    return o.str();
}

}  // namespace loglens
