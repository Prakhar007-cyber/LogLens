#include "loglens/io.h"
#include "loglens/wal.h"
#include "test_util.h"

#include <gtest/gtest.h>

using namespace loglens;
using loglens::test::make_entry;
using loglens::test::TempDir;

TEST(Wal, BatchEncodingRoundTrip) {
    std::vector<LogEntry> in = {make_entry(1, Level::Info, "api", "hello world"),
                                make_entry(-5, Level::Fatal, "", "", ""),
                                make_entry(3, Level::Warn, "db", std::string(1000, 'x'), "proj")};
    const auto payload = encode_batch(77, in);
    DocId first = 0;
    std::vector<LogEntry> out;
    ASSERT_TRUE(decode_batch(payload, first, out));
    EXPECT_EQ(first, 77u);
    EXPECT_EQ(out, in);
}

TEST(Wal, DecodeRejectsGarbageWithoutCrashing) {
    std::vector<LogEntry> in = {make_entry(1, Level::Info, "api", "hello")};
    const auto payload = encode_batch(1, in);
    for (std::size_t cut = 0; cut < payload.size(); ++cut) {
        DocId first = 0;
        std::vector<LogEntry> out;
        EXPECT_FALSE(decode_batch(payload.substr(0, cut), first, out)) << "cut=" << cut;
    }
    std::string bad = payload;
    bad[12 + 8] = 9;  // level byte out of range
    DocId first = 0;
    std::vector<LogEntry> out;
    EXPECT_FALSE(decode_batch(bad, first, out));
}

TEST(Wal, AppendAndReadBack) {
    TempDir dir;
    const auto path = dir.path() / "wal-1.log";
    {
        WalWriter w(path);
        w.append("one");
        std::vector<std::string> many = {"two", "three", std::string(5000, 'z')};
        w.append(many);
        w.sync();
        EXPECT_EQ(w.bytes(), 4 * kWalHeaderBytes + 3 + 3 + 5 + 5000);
    }
    const auto res = read_wal(path);
    EXPECT_TRUE(res.clean());
    ASSERT_EQ(res.records.size(), 4u);
    EXPECT_EQ(res.records[0], "one");
    EXPECT_EQ(res.records[2], "three");
    EXPECT_EQ(res.records[3].size(), 5000u);
}

TEST(Wal, ReopenAppendsAfterExistingData) {
    TempDir dir;
    const auto path = dir.path() / "wal.log";
    { WalWriter(path).append("a"); }
    { WalWriter(path).append("b"); }
    const auto res = read_wal(path);
    ASSERT_EQ(res.records.size(), 2u);
    EXPECT_EQ(res.records[1], "b");
}

// Simulates a crash in the middle of write(): every prefix of the file must
// yield exactly the records that were fully written, and nothing else.
TEST(Wal, TornTailAtEveryByteOffset) {
    TempDir dir;
    const auto path = dir.path() / "wal.log";
    {
        WalWriter w(path);
        w.append("first-record");
        w.append("second-record");
    }
    const std::string full = read_file(path);
    const std::size_t first_len = kWalHeaderBytes + 12;
    for (std::size_t n = 0; n <= full.size(); ++n) {
        const auto p = dir.path() / ("torn-" + std::to_string(n) + ".log");
        File(p, File::Mode::Truncate).write_all(std::string_view(full).substr(0, n));
        const auto res = read_wal(p);
        const std::size_t expected = n == full.size() ? 2 : (n >= first_len ? 1 : 0);
        EXPECT_EQ(res.records.size(), expected) << "prefix " << n;
        EXPECT_EQ(res.valid_bytes, expected == 2 ? full.size() : expected == 1 ? first_len : 0);
    }
}

TEST(Wal, CorruptedRecordStopsReplay) {
    TempDir dir;
    const auto path = dir.path() / "wal.log";
    {
        WalWriter w(path);
        w.append("aaaa");
        w.append("bbbb");
        w.append("cccc");
    }
    std::string data = read_file(path);
    data[kWalHeaderBytes * 2 + 4 + 1] ^= 0x40;  // flip a bit inside "bbbb"
    File(path, File::Mode::Truncate).write_all(data);
    const auto res = read_wal(path);
    ASSERT_EQ(res.records.size(), 1u);  // never replays past corruption
    EXPECT_EQ(res.records[0], "aaaa");
    EXPECT_FALSE(res.clean());
}
