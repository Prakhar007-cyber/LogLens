#include "loglens/segment.h"

#include "loglens/codec.h"
#include "loglens/wal.h"

#include <algorithm>
#include <cstdio>
#include <limits>

namespace loglens {
namespace {

constexpr std::string_view kMagic = "LLSEG001";
constexpr std::string_view kFooterMagic = "LLSEGEND";
constexpr std::uint32_t kVersion = 1;
// 5 section offsets + base + count + min_ts + max_ts (9 x 8) + crc + version (2 x 4) + magic (8)
constexpr std::size_t kFooterBytes = 9 * 8 + 2 * 4 + 8;
constexpr std::size_t kWriteBuffer = 1 << 20;

std::string key_of(char ns, std::string_view k) {
    std::string out;
    out.reserve(k.size() + 1);
    out.push_back(ns);
    out.append(k);
    return out;
}

void encode_postings(std::string& out, DocId base, PostingSpan list) {
    DocId prev = base;
    for (DocId id : list) {
        codec::put_varint(out, id - prev);
        prev = id;
    }
}

}  // namespace

// Streams a segment to disk: docs first, then keys in sorted order.
class SegmentWriter {
public:
    SegmentWriter(const std::filesystem::path& tmp, DocId base)
        : file_(tmp, File::Mode::Truncate), base_(base) {
        buf_.append(kMagic);
        pos_ = kMagic.size();
    }

    void add_doc(const LogEntry& e) {
        body_.clear();
        encode_entry(body_, e);
        offsets_.push_back(pos_);
        ts_.push_back(e.timestamp_ms);
        append_raw_record(body_);
    }

    // Copies an already encoded doc block (from another segment) verbatim.
    void add_doc_block(std::string_view block, std::span<const std::uint64_t> rel_offsets,
                       std::span<const std::int64_t> ts) {
        for (auto off : rel_offsets) offsets_.push_back(pos_ + off);
        ts_.insert(ts_.end(), ts.begin(), ts.end());
        write(block);
    }

    // Keys must arrive in strictly increasing order.
    void add_key(std::string_view key, PostingSpan list) {
        if (list.empty()) return;
        const auto off = postings_.size();
        encode_postings(postings_, base_, list);
        codec::put_varint(dict_, key.size());
        dict_.append(key);
        codec::put_varint(dict_, list.size());
        codec::put_varint(dict_, off);
        codec::put_varint(dict_, postings_.size() - off);
    }

    void finish() {
        const std::uint64_t offsets_off = pos_;
        std::string meta;
        meta.reserve(offsets_.size() * 16 + dict_.size() + postings_.size());
        for (auto o : offsets_) codec::put_u64(meta, o);
        const std::uint64_t ts_off = offsets_off + meta.size();
        std::int64_t min_ts = std::numeric_limits<std::int64_t>::max();
        std::int64_t max_ts = std::numeric_limits<std::int64_t>::min();
        for (auto t : ts_) {
            codec::put_i64(meta, t);
            min_ts = std::min(min_ts, t);
            max_ts = std::max(max_ts, t);
        }
        const std::uint64_t dict_off = offsets_off + meta.size();
        meta.append(dict_);
        const std::uint64_t postings_off = offsets_off + meta.size();
        meta.append(postings_);
        const std::uint64_t postings_end = offsets_off + meta.size();

        std::string footer;
        for (auto v : {offsets_off, ts_off, dict_off, postings_off, postings_end, base_,
                       static_cast<std::uint64_t>(offsets_.size())}) {
            codec::put_u64(footer, v);
        }
        codec::put_i64(footer, min_ts);
        codec::put_i64(footer, max_ts);
        codec::put_u32(footer, codec::crc32c(meta));
        codec::put_u32(footer, kVersion);
        footer.append(kFooterMagic);

        write(meta);
        write(footer);
        flush();
        file_.sync();
        file_.close();
    }

private:
    void append_raw_record(std::string_view body) {
        std::string rec;
        codec::put_u32(rec, codec::crc32c(body));
        write(rec);
        write(body);
    }
    void write(std::string_view data) {
        buf_.append(data);
        pos_ += data.size();
        if (buf_.size() >= kWriteBuffer) flush();
    }
    void flush() {
        file_.write_all(buf_);
        buf_.clear();
    }

    File file_;
    DocId base_;
    std::uint64_t pos_ = 0;
    std::string buf_, body_, dict_, postings_;
    std::vector<std::uint64_t> offsets_;
    std::vector<std::int64_t> ts_;
};

namespace {

std::shared_ptr<Segment> commit(const std::filesystem::path& tmp, const std::filesystem::path& path) {
    std::filesystem::rename(tmp, path);
    sync_directory(path.parent_path());
    return Segment::open(path);
}

}  // namespace

std::string Segment::file_name(DocId base_id, DocId end_id) {
    char buf[64];
    std::snprintf(buf, sizeof(buf), "seg-%020llu-%020llu.seg",
                  static_cast<unsigned long long>(base_id), static_cast<unsigned long long>(end_id));
    return buf;
}

std::shared_ptr<Segment> Segment::write(const std::filesystem::path& path, const IndexExport& data) {
    auto tmp = path;
    tmp += ".tmp";
    {
        SegmentWriter w(tmp, data.base_id);
        for (const auto& d : data.docs) w.add_doc(d);
        // Namespaces sort as 'l' < 'p' < 's' < 't'; emit in that order.
        for (std::size_t i = 0; i < kLevelCount; ++i) {
            w.add_key(key_of('l', std::string(1, static_cast<char>('0' + i))), data.levels[i]);
        }
        for (const auto& [k, v] : data.projects) w.add_key(key_of('p', k), v);
        for (const auto& [k, v] : data.services) w.add_key(key_of('s', k), v);
        for (const auto& [k, v] : data.terms) w.add_key(key_of('t', k), v);
        w.finish();
    }
    return commit(tmp, path);
}

std::shared_ptr<Segment> Segment::merge(const std::filesystem::path& path,
                                        std::span<const std::shared_ptr<Segment>> inputs) {
    if (inputs.empty()) throw IoError("merge: no inputs");
    for (std::size_t i = 1; i < inputs.size(); ++i) {
        if (inputs[i]->info_.base_id != inputs[i - 1]->info_.end_id()) {
            throw IoError("merge: inputs are not adjacent");
        }
    }
    const DocId base = inputs.front()->info_.base_id;
    auto tmp = path;
    tmp += ".tmp";
    {
        SegmentWriter w(tmp, base);
        // 1. Doc blocks are self-contained records: copy them byte-for-byte
        //    and shift the offset table. No decode/re-encode needed.
        constexpr std::size_t kChunk = 4u << 20;
        for (const auto& seg : inputs) {
            const std::uint64_t start = kMagic.size();
            std::vector<std::uint64_t> rel(seg->offsets_.size());
            for (std::size_t i = 0; i < rel.size(); ++i) rel[i] = seg->offsets_[i] - start;
            // offsets/ts first (they refer to the position before the block)
            w.add_doc_block({}, rel, seg->ts_);
            for (std::uint64_t off = start; off < seg->docs_end_; off += kChunk) {
                const auto n = static_cast<std::size_t>(std::min<std::uint64_t>(kChunk, seg->docs_end_ - off));
                w.add_doc_block(seg->file_.read_at(off, n), {}, {});
            }
        }
        // 2. K-way merge of the sorted dictionaries. Inputs cover increasing
        //    id ranges, so concatenating postings keeps them sorted.
        std::vector<std::size_t> cursor(inputs.size(), 0);
        PostingList merged;
        while (true) {
            std::string_view smallest;
            bool any = false;
            for (std::size_t i = 0; i < inputs.size(); ++i) {
                if (cursor[i] >= inputs[i]->dict_.size()) continue;
                auto k = inputs[i]->dict_[cursor[i]].key;
                if (!any || k < smallest) smallest = k;
                any = true;
            }
            if (!any) break;
            const std::string key(smallest);
            merged.clear();
            for (std::size_t i = 0; i < inputs.size(); ++i) {
                if (cursor[i] < inputs[i]->dict_.size() && inputs[i]->dict_[cursor[i]].key == key) {
                    auto part = inputs[i]->decode(inputs[i]->dict_[cursor[i]]);
                    merged.insert(merged.end(), part.begin(), part.end());
                    ++cursor[i];
                }
            }
            w.add_key(key, merged);
        }
        w.finish();
    }
    return commit(tmp, path);
}

std::shared_ptr<Segment> Segment::open(const std::filesystem::path& path) {
    std::shared_ptr<Segment> seg(new Segment());
    seg->file_ = File(path, File::Mode::Read);
    const std::uint64_t size = seg->file_.size();
    auto corrupt = [&](const char* why) {
        return CorruptSegment(std::string("corrupt segment '") + path.string() + "': " + why);
    };
    if (size < kMagic.size() + kFooterBytes) throw corrupt("too small");
    if (seg->file_.read_at(0, kMagic.size()) != kMagic) throw corrupt("bad magic");

    const std::string footer = seg->file_.read_at(size - kFooterBytes, kFooterBytes);
    codec::Reader fr(footer);
    std::uint64_t offsets_off = 0, ts_off = 0, dict_off = 0, postings_off = 0, postings_end = 0;
    std::uint32_t crc = 0, version = 0;
    auto& info = seg->info_;
    fr.get(offsets_off), fr.get(ts_off), fr.get(dict_off), fr.get(postings_off), fr.get(postings_end);
    fr.get(info.base_id), fr.get(info.count), fr.get(info.min_ts), fr.get(info.max_ts);
    fr.get(crc), fr.get(version);
    std::string_view magic;
    fr.get_bytes(kFooterMagic.size(), magic);
    if (magic != kFooterMagic) throw corrupt("bad footer magic");
    if (version != kVersion) throw corrupt("unsupported version");
    if (!(kMagic.size() <= offsets_off && offsets_off <= ts_off && ts_off <= dict_off &&
          dict_off <= postings_off && postings_off <= postings_end &&
          postings_end == size - kFooterBytes)) {
        throw corrupt("bad section offsets");
    }
    if (ts_off - offsets_off != info.count * 8 || dict_off - ts_off != info.count * 8) {
        throw corrupt("table sizes do not match doc count");
    }

    seg->meta_ = seg->file_.read_at(offsets_off, static_cast<std::size_t>(postings_end - offsets_off));
    if (codec::crc32c(seg->meta_) != crc) throw corrupt("metadata checksum mismatch");
    seg->docs_end_ = offsets_off;
    info.file_bytes = size;

    const std::string_view meta(seg->meta_);
    const auto count = static_cast<std::size_t>(info.count);
    seg->offsets_.resize(count);
    seg->ts_.resize(count);
    for (std::size_t i = 0; i < count; ++i) {
        seg->offsets_[i] = codec::load_le<std::uint64_t>(meta.data() + i * 8);
        seg->ts_[i] = codec::load_le<std::int64_t>(meta.data() + (ts_off - offsets_off) + i * 8);
        if (seg->offsets_[i] < kMagic.size() || seg->offsets_[i] >= offsets_off ||
            (i > 0 && seg->offsets_[i] <= seg->offsets_[i - 1])) {
            throw corrupt("bad doc offset");
        }
    }

    seg->postings_ = meta.substr(postings_off - offsets_off, postings_end - postings_off);
    codec::Reader dr(meta.substr(dict_off - offsets_off, postings_off - dict_off));
    std::string_view prev;
    while (!dr.empty()) {
        std::uint64_t klen = 0;
        DictEntry e{};
        if (!dr.get_varint(klen) || !dr.get_bytes(klen, e.key) || !dr.get_varint(e.count) ||
            !dr.get_varint(e.offset) || !dr.get_varint(e.length)) {
            throw corrupt("bad dictionary");
        }
        if (e.offset + e.length > seg->postings_.size() || e.count > info.count) {
            throw corrupt("postings out of range");
        }
        if (!seg->dict_.empty() && e.key <= prev) throw corrupt("dictionary not sorted");
        prev = e.key;
        seg->dict_.push_back(e);
    }
    info.keys = seg->dict_.size();
    return seg;
}

Segment::~Segment() {
    file_.close();
    if (obsolete_.load()) {
        std::error_code ec;
        std::filesystem::remove(file_.path(), ec);
    }
}

const Segment::DictEntry* Segment::find(std::string_view key) const {
    auto it = std::lower_bound(dict_.begin(), dict_.end(), key,
                               [](const DictEntry& e, std::string_view k) { return e.key < k; });
    return (it != dict_.end() && it->key == key) ? &*it : nullptr;
}

PostingList Segment::decode(const DictEntry& e) const {
    PostingList out;
    out.reserve(static_cast<std::size_t>(e.count));
    codec::Reader r(postings_.substr(e.offset, e.length));
    DocId cur = info_.base_id;
    for (std::uint64_t i = 0; i < e.count; ++i) {
        std::uint64_t delta = 0;
        if (!r.get_varint(delta)) throw CorruptSegment("corrupt postings in " + path().string());
        cur += delta;
        out.push_back(cur);
    }
    return out;
}

PostingList Segment::lookup(char ns, std::string_view key) const {
    const auto* e = find(key_of(ns, key));
    return e ? decode(*e) : PostingList{};
}

PostingList Segment::term(std::string_view t) const { return lookup('t', t); }
PostingList Segment::level(Level l) const {
    return lookup('l', std::string(1, static_cast<char>('0' + static_cast<int>(l))));
}
PostingList Segment::service(std::string_view s) const { return lookup('s', s); }
PostingList Segment::project(std::string_view p) const { return lookup('p', p); }

PostingList Segment::all() const {
    PostingList out(static_cast<std::size_t>(info_.count));
    for (std::size_t i = 0; i < out.size(); ++i) out[i] = info_.base_id + i;
    return out;
}

void Segment::timestamps(PostingSpan ids, std::vector<std::int64_t>& out) const {
    out.clear();
    out.reserve(ids.size());
    for (DocId id : ids) out.push_back(ts_[static_cast<std::size_t>(id - info_.base_id)]);
}

std::string Segment::raw_doc(std::size_t i) const {
    const std::uint64_t start = offsets_[i];
    const std::uint64_t end = (i + 1 < offsets_.size()) ? offsets_[i + 1] : docs_end_;
    return file_.read_at(start, static_cast<std::size_t>(end - start));
}

std::optional<LogEntry> Segment::get(DocId id) const {
    if (id < info_.base_id || id >= info_.end_id()) return std::nullopt;
    const std::string rec = raw_doc(static_cast<std::size_t>(id - info_.base_id));
    codec::Reader r(rec);
    std::uint32_t crc = 0;
    if (!r.get(crc) || codec::crc32c(std::string_view(rec).substr(4)) != crc) {
        throw CorruptSegment("doc checksum mismatch in " + path().string());
    }
    LogEntry e;
    if (!decode_entry(r, e)) throw CorruptSegment("bad doc record in " + path().string());
    return e;
}

}  // namespace loglens
