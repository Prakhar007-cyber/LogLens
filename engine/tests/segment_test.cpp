#include "loglens/inverted_index.h"
#include "loglens/io.h"
#include "loglens/segment.h"
#include "test_util.h"
#include "../tools/loggen.h"

#include <gtest/gtest.h>

using namespace loglens;
using loglens::test::make_entry;
using loglens::test::TempDir;

namespace {

std::unique_ptr<InvertedIndex> build(DocId base, std::size_t n, std::uint64_t seed) {
    auto idx = std::make_unique<InvertedIndex>(base);
    tools::LogGenerator g(seed);
    std::vector<LogEntry> v;
    for (std::size_t i = 0; i < n; ++i) v.push_back(g.next(i % 3 ? "alpha" : "beta"));
    idx->add_batch(std::move(v));
    return idx;
}

const char* kTerms[] = {"timeout", "upstream", "deadlock", "get", "post", "200", "500",
                        "users", "missing-term", "cache", "hit", "10.0"};
const char* kServices[] = {"auth", "orders", "payments", "nope"};

void expect_same(const InvertedIndex& idx, const Segment& seg) {
    for (const char* t : kTerms) EXPECT_EQ(seg.term(t), idx.term(t)) << t;
    for (const char* s : kServices) EXPECT_EQ(seg.service(s), idx.service(s)) << s;
    for (std::size_t l = 0; l < kLevelCount; ++l) {
        EXPECT_EQ(seg.level(static_cast<Level>(l)), idx.level(static_cast<Level>(l)));
    }
    EXPECT_EQ(seg.project("alpha"), idx.project("alpha"));
    EXPECT_EQ(seg.project("beta"), idx.project("beta"));
    EXPECT_EQ(seg.all(), idx.all());
}

}  // namespace

TEST(Segment, WriteOpenMatchesMemtable) {
    TempDir dir;
    auto idx = build(1000, 3000, 1);
    auto seg = Segment::write(dir.path() / Segment::file_name(1000, 4000), idx->export_sorted());
    EXPECT_EQ(seg->info().base_id, 1000u);
    EXPECT_EQ(seg->info().count, 3000u);
    EXPECT_EQ(seg->info().min_ts, idx->min_ts());
    EXPECT_EQ(seg->info().max_ts, idx->max_ts());
    expect_same(*idx, *seg);

    // Reopen from disk: same answers, and documents round-trip exactly.
    auto reopened = Segment::open(seg->path());
    expect_same(*idx, *reopened);
    for (DocId id : {DocId{1000}, DocId{1001}, DocId{2500}, DocId{3999}}) {
        EXPECT_EQ(reopened->get(id), idx->get(id));
        EXPECT_EQ(reopened->timestamp(id), idx->get(id)->timestamp_ms);
    }
    EXPECT_FALSE(reopened->get(999).has_value());
    EXPECT_FALSE(reopened->get(4000).has_value());
    EXPECT_FALSE(std::filesystem::exists(seg->path().string() + ".tmp"));
}

TEST(Segment, PostingsAreCompressed) {
    TempDir dir;
    auto idx = build(0, 20000, 2);
    auto seg = Segment::write(dir.path() / "s.seg", idx->export_sorted());
    // A dense term ("get" appears in ~20% of docs) should cost ~1 byte/posting
    // thanks to delta + varint encoding, versus 8 bytes raw.
    const auto list = seg->term("get");
    ASSERT_GT(list.size(), 2000u);
    const auto stats = idx->stats();
    EXPECT_LT(seg->info().file_bytes, stats.approx_bytes);
}

TEST(Segment, MergeEqualsSingleBuild) {
    TempDir dir;
    // Three adjacent memtables vs one memtable holding everything.
    tools::LogGenerator g(7);
    std::vector<LogEntry> all;
    for (int i = 0; i < 4500; ++i) all.push_back(g.next(i % 2 ? "alpha" : "beta"));
    InvertedIndex whole(10);
    whole.add_batch(all);

    std::vector<std::shared_ptr<Segment>> parts;
    for (int p = 0; p < 3; ++p) {
        InvertedIndex part(10 + static_cast<DocId>(p) * 1500);
        part.add_batch(std::vector<LogEntry>(all.begin() + p * 1500, all.begin() + (p + 1) * 1500));
        parts.push_back(Segment::write(dir.path() / ("p" + std::to_string(p) + ".seg"), part.export_sorted()));
    }
    auto merged = Segment::merge(dir.path() / "merged.seg", parts);
    EXPECT_EQ(merged->info().base_id, 10u);
    EXPECT_EQ(merged->info().count, 4500u);
    expect_same(whole, *merged);
    for (DocId id = 10; id < 4510; id += 97) EXPECT_EQ(merged->get(id), whole.get(id));
}

TEST(Segment, MergeRejectsNonAdjacentInputs) {
    TempDir dir;
    auto a = build(0, 10, 1);
    auto b = build(20, 10, 2);
    std::vector<std::shared_ptr<Segment>> in = {Segment::write(dir.path() / "a.seg", a->export_sorted()),
                                                Segment::write(dir.path() / "b.seg", b->export_sorted())};
    EXPECT_THROW(Segment::merge(dir.path() / "m.seg", in), IoError);
}

TEST(Segment, DetectsCorruption) {
    TempDir dir;
    auto idx = build(0, 500, 3);
    const auto path = dir.path() / "s.seg";
    Segment::write(path, idx->export_sorted());
    const std::string good = read_file(path);

    // Flip a byte in the metadata region (just before the footer).
    std::string meta_bad = good;
    meta_bad[good.size() - 100] ^= 0x01;
    File(path, File::Mode::Truncate).write_all(meta_bad);
    EXPECT_THROW(Segment::open(path), CorruptSegment);

    // Truncated file.
    File(path, File::Mode::Truncate).write_all(std::string_view(good).substr(0, good.size() / 2));
    EXPECT_THROW(Segment::open(path), CorruptSegment);

    // Corrupt a document body: open succeeds (meta is fine) but get() fails.
    std::string doc_bad = good;
    doc_bad[40] ^= 0x01;
    File(path, File::Mode::Truncate).write_all(doc_bad);
    auto seg = Segment::open(path);
    EXPECT_THROW(seg->get(0), CorruptSegment);
}

TEST(Segment, ObsoleteFileDeletedWhenLastReferenceDrops) {
    TempDir dir;
    auto idx = build(0, 10, 4);
    auto seg = Segment::write(dir.path() / "s.seg", idx->export_sorted());
    const auto path = seg->path();
    auto reader = seg;  // an in-flight query
    seg->mark_obsolete();
    seg.reset();
    EXPECT_TRUE(std::filesystem::exists(path));
    EXPECT_FALSE(reader->term("get").empty());
    reader.reset();
    EXPECT_FALSE(std::filesystem::exists(path));
}

TEST(Segment, EmptyFieldsAndSingleDoc) {
    TempDir dir;
    InvertedIndex idx(5);
    idx.add(make_entry(9, Level::Debug, "", "only", ""));
    auto seg = Segment::write(dir.path() / "s.seg", idx.export_sorted());
    EXPECT_EQ(seg->term("only"), (PostingList{5}));
    EXPECT_TRUE(seg->service("").empty());
    EXPECT_EQ(seg->level(Level::Debug), (PostingList{5}));
    EXPECT_EQ(seg->get(5)->message, "only");
}
