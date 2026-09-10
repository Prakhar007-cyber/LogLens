#include "loglens/inverted_index.h"
#include "loglens/query.h"
#include "loglens/search.h"
#include "loglens/segment.h"
#include "test_util.h"
#include "../tools/loggen.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <random>
#include <set>

using namespace loglens;
using loglens::test::make_entry;
using loglens::test::TempDir;

namespace {
std::string P(std::string_view q) { return parse_query(q)->to_string(); }
}  // namespace

TEST(QueryParser, TermsAndImplicitAnd) {
    EXPECT_EQ(P(""), "*");
    EXPECT_EQ(P("   "), "*");
    EXPECT_EQ(P("Timeout"), "timeout");
    EXPECT_EQ(P("upstream timeout"), "(AND upstream timeout)");
    EXPECT_EQ(P("upstream AND timeout"), "(AND upstream timeout)");
}

TEST(QueryParser, PrecedenceNotAndOr) {
    EXPECT_EQ(P("a OR b c"), "(OR a (AND b c))");
    EXPECT_EQ(P("a b OR c"), "(OR (AND a b) c)");
    EXPECT_EQ(P("NOT a b"), "(AND (NOT a) b)");
    EXPECT_EQ(P("-a b"), "(AND (NOT a) b)");
    EXPECT_EQ(P("(a OR b) c"), "(AND (OR a b) c)");
    EXPECT_EQ(P("NOT NOT a"), "(NOT (NOT a))");
    EXPECT_EQ(P("a OR b OR c"), "(OR a b c)");
}

TEST(QueryParser, LowercaseKeywordsAreTerms) {
    EXPECT_EQ(P("not and or"), "(AND not and or)");
}

TEST(QueryParser, Fields) {
    EXPECT_EQ(P("level:error"), "level=error");
    EXPECT_EQ(P("level:WARNING"), "level=warn");
    EXPECT_EQ(P("level:>=warn"), "level=warn|error|fatal");
    EXPECT_EQ(P("level:>error"), "level=fatal");
    EXPECT_EQ(P("level:<info"), "level=trace|debug");
    EXPECT_EQ(P("level:<=debug"), "level=trace|debug");
    EXPECT_EQ(P("service:user-svc"), "service=user-svc");
    EXPECT_EQ(P("service:Auth timeout"), "(AND service=Auth timeout)");  // services are case-sensitive ids
}

TEST(QueryParser, UnknownFieldsAndUrlsAreText) {
    EXPECT_EQ(P("host:db01"), "(AND host db01)");
    EXPECT_EQ(P("GET /api/users"), "(AND get (AND api users))");
    EXPECT_EQ(P("\"connection reset\""), "(AND connection reset)");
    EXPECT_EQ(P("10.0.0.1"), "10.0.0.1");
}

TEST(QueryParser, Errors) {
    EXPECT_THROW(parse_query("("), QueryError);
    EXPECT_THROW(parse_query("a )"), QueryError);
    EXPECT_THROW(parse_query("()"), QueryError);
    EXPECT_THROW(parse_query("a OR"), QueryError);
    EXPECT_THROW(parse_query("AND a"), QueryError);
    EXPECT_THROW(parse_query("NOT"), QueryError);
    EXPECT_THROW(parse_query("\"unterminated"), QueryError);
    EXPECT_THROW(parse_query("level:loud"), QueryError);
    EXPECT_THROW(parse_query("service:"), QueryError);
    EXPECT_THROW(parse_query("!!!"), QueryError);
    EXPECT_THROW(parse_query(std::string(5000, 'a')), QueryError);
    EXPECT_THROW(parse_query(std::string(200, '(') + "a" + std::string(200, ')')), QueryError);
    try {
        parse_query("a OR )");
        FAIL();
    } catch (const QueryError& e) {
        EXPECT_EQ(e.position, 5u);
    }
}

// ---------------------------------------------------------------------------
// Evaluation is checked against a brute-force oracle that interprets the AST
// directly on each document. Random queries over a random corpus, on both
// the memtable and a segment built from it.

namespace {

bool oracle(const QueryNode& n, const LogEntry& e) {
    using K = QueryNode::Kind;
    static const Tokenizer tok;
    switch (n.kind) {
        case K::All: return true;
        case K::Term: {
            const auto terms = tok.tokenize(e.message);
            return std::find(terms.begin(), terms.end(), n.value) != terms.end();
        }
        case K::Level: return std::find(n.levels.begin(), n.levels.end(), e.level) != n.levels.end();
        case K::Service: return e.service == n.value;
        case K::Not: return !oracle(*n.children[0], e);
        case K::And:
            return std::all_of(n.children.begin(), n.children.end(), [&](const auto& c) { return oracle(*c, e); });
        case K::Or:
            return std::any_of(n.children.begin(), n.children.end(), [&](const auto& c) { return oracle(*c, e); });
    }
    return false;
}

std::string random_query(std::mt19937_64& rng, int depth) {
    static const char* atoms[] = {"timeout", "upstream", "get", "post", "200", "500", "deadlock",
                                  "users", "orders", "cache", "level:error", "level:>=warn",
                                  "level:debug", "service:auth", "service:orders", "service:payments",
                                  "\"payment declined\"", "missing"};
    const auto pick = rng() % 10;
    if (depth > 2 || pick < 4) return atoms[rng() % std::size(atoms)];
    const auto a = random_query(rng, depth + 1);
    const auto b = random_query(rng, depth + 1);
    switch (pick) {
        case 4: return a + " " + b;
        case 5: return a + " OR " + b;
        case 6: return "NOT " + a;
        case 7: return "(" + a + " OR " + b + ") -" + random_query(rng, depth + 1);
        case 8: return a + " AND NOT (" + b + ")";
        default: return "(" + a + ")";
    }
}

}  // namespace

TEST(QueryEval, RandomQueriesMatchOracle) {
    TempDir dir;
    tools::LogGenerator g(99);
    std::vector<LogEntry> docs;
    for (int i = 0; i < 3000; ++i) docs.push_back(g.next());
    auto idx = std::make_shared<InvertedIndex>(500);
    idx->add_batch(docs);
    auto seg = Segment::write(dir.path() / "s.seg", idx->export_sorted());
    const auto mem_src = memtable_source(idx);
    const auto seg_src = segment_source(seg);

    std::mt19937_64 rng(5);
    for (int round = 0; round < 400; ++round) {
        const std::string q = random_query(rng, 0);
        const auto ast = parse_query(q);
        PostingList expected;
        for (std::size_t i = 0; i < docs.size(); ++i) {
            if (oracle(*ast, docs[i])) expected.push_back(500 + i);
        }
        ASSERT_EQ(evaluate(*ast, *mem_src), expected) << q;
        ASSERT_EQ(evaluate(*ast, *seg_src), expected) << q;
    }
}

TEST(Search, TopKNewestFirstWithTimeRangeAndProject) {
    auto idx = std::make_shared<InvertedIndex>(0);
    // ts deliberately not in id order: recency is by timestamp, not id.
    idx->add(make_entry(100, Level::Error, "api", "boom one", "a"));
    idx->add(make_entry(300, Level::Error, "api", "boom two", "a"));
    idx->add(make_entry(200, Level::Error, "api", "boom three", "a"));
    idx->add(make_entry(400, Level::Error, "api", "boom other tenant", "b"));
    idx->add(make_entry(250, Level::Info, "api", "boom info", "a"));
    std::vector<std::shared_ptr<SearchSource>> src = {memtable_source(idx)};

    SearchRequest r;
    r.query = "boom level:error";
    r.project = "a";
    r.limit = 2;
    auto res = execute_search(r, src, nullptr);
    EXPECT_EQ(res.total, 3u);
    ASSERT_EQ(res.hits.size(), 2u);
    EXPECT_EQ(res.hits[0].entry.message, "boom two");
    EXPECT_EQ(res.hits[1].entry.message, "boom three");

    r.from_ms = 150;
    r.to_ms = 300;  // exclusive
    res = execute_search(r, src, nullptr);
    EXPECT_EQ(res.total, 1u);
    EXPECT_EQ(res.hits.at(0).entry.message, "boom three");

    r = SearchRequest{};
    r.query = "boom";
    res = execute_search(r, src, nullptr);  // no project = all tenants
    EXPECT_EQ(res.total, 5u);
    EXPECT_EQ(res.hits.at(0).entry.project, "b");
}

TEST(Search, HistogramBuckets) {
    auto idx = std::make_shared<InvertedIndex>(0);
    for (int i = 0; i < 100; ++i) idx->add(make_entry(i * 10, Level::Info, "s", "tick"));
    std::vector<std::shared_ptr<SearchSource>> src = {memtable_source(idx)};
    SearchRequest r;
    r.query = "tick";
    r.from_ms = 0;
    r.to_ms = 1000;
    r.histogram_buckets = 4;
    r.limit = 0;
    const auto res = execute_search(r, src, nullptr);
    EXPECT_TRUE(res.hits.empty());
    EXPECT_EQ(res.bucket_ms, 250);
    ASSERT_EQ(res.histogram.size(), 4u);
    for (const auto& b : res.histogram) EXPECT_EQ(b.count, 25u);
    EXPECT_EQ(res.histogram[2].start_ms, 500);
}

TEST(Search, TailModeUsesCursor) {
    auto idx = std::make_shared<InvertedIndex>(0);
    for (int i = 0; i < 10; ++i) idx->add(make_entry(1000 - i, Level::Info, "s", "line " + std::to_string(i)));
    std::vector<std::shared_ptr<SearchSource>> src = {memtable_source(idx)};
    SearchRequest r;
    r.query = "line";
    r.after_id = 3;
    r.limit = 4;
    auto res = execute_search(r, src, nullptr);
    ASSERT_EQ(res.hits.size(), 4u);
    EXPECT_EQ(res.hits[0].id, 4u);  // oldest-first by id
    EXPECT_EQ(res.hits[3].id, 7u);
    EXPECT_EQ(res.cursor, 7u);
    r.after_id = res.cursor;
    res = execute_search(r, src, nullptr);
    ASSERT_EQ(res.hits.size(), 2u);
    EXPECT_EQ(res.cursor, 9u);
    r.after_id = res.cursor;
    res = execute_search(r, src, nullptr);
    EXPECT_TRUE(res.hits.empty());
    EXPECT_EQ(res.cursor, 9u);
}

TEST(Search, PrunesSourcesOutsideTimeRange) {
    auto a = std::make_shared<InvertedIndex>(0);
    a->add(make_entry(100, Level::Info, "s", "x"));
    auto b = std::make_shared<InvertedIndex>(1);
    b->add(make_entry(900, Level::Info, "s", "x"));
    std::vector<std::shared_ptr<SearchSource>> src = {memtable_source(a), memtable_source(b)};
    SearchRequest r;
    r.query = "x";
    r.from_ms = 500;
    const auto res = execute_search(r, src, nullptr);
    EXPECT_EQ(res.total, 1u);
    EXPECT_EQ(res.sources_pruned, 1u);
    EXPECT_EQ(res.sources_scanned, 1u);
}

TEST(Search, MemtableSnapshotIsStableWhileGrowing) {
    auto idx = std::make_shared<InvertedIndex>(0);
    idx->add(make_entry(1, Level::Info, "s", "keep"));
    auto src = memtable_source(idx);  // horizon fixed here
    idx->add(make_entry(2, Level::Info, "s", "drop"));
    const auto ast = parse_query("NOT keep");
    EXPECT_TRUE(evaluate(*ast, *src).empty());  // new doc invisible to this query
    EXPECT_EQ(src->all().size(), 1u);
}
