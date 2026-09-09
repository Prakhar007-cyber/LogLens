#include "loglens/codec.h"

#include <gtest/gtest.h>

#include <limits>

using namespace loglens::codec;

TEST(Codec, Crc32cKnownVector) {
    // Standard check value for CRC-32C.
    EXPECT_EQ(crc32c("123456789"), 0xE3069283u);
    EXPECT_EQ(crc32c(""), 0u);
}

TEST(Codec, FixedWidthRoundTrip) {
    std::string buf;
    put_u8(buf, 0xAB);
    put_u16(buf, 0xBEEF);
    put_u32(buf, 0xDEADBEEF);
    put_u64(buf, 0x0123456789ABCDEFull);
    put_i64(buf, -42);
    ASSERT_EQ(buf.size(), 1u + 2 + 4 + 8 + 8);
    EXPECT_EQ(static_cast<unsigned char>(buf[1]), 0xEF);  // little-endian

    Reader r(buf);
    std::uint8_t a{};
    std::uint16_t b{};
    std::uint32_t c{};
    std::uint64_t d{};
    std::int64_t e{};
    ASSERT_TRUE(r.get(a) && r.get(b) && r.get(c) && r.get(d) && r.get(e));
    EXPECT_EQ(a, 0xAB);
    EXPECT_EQ(b, 0xBEEF);
    EXPECT_EQ(c, 0xDEADBEEFu);
    EXPECT_EQ(d, 0x0123456789ABCDEFull);
    EXPECT_EQ(e, -42);
    EXPECT_TRUE(r.empty());
    EXPECT_FALSE(r.get(a));
}

TEST(Codec, VarintRoundTripAndSizes) {
    const std::uint64_t values[] = {0, 1, 127, 128, 300, 16383, 16384, std::numeric_limits<std::uint64_t>::max()};
    for (std::uint64_t v : values) {
        std::string buf;
        put_varint(buf, v);
        Reader r(buf);
        std::uint64_t out = 0;
        ASSERT_TRUE(r.get_varint(out));
        EXPECT_EQ(out, v);
        EXPECT_TRUE(r.empty());
    }
    std::string one;
    put_varint(one, 127);
    EXPECT_EQ(one.size(), 1u);
}

TEST(Codec, ReaderRejectsTruncatedInput) {
    std::string buf;
    put_varint(buf, 1u << 20);
    buf.pop_back();
    Reader r(buf);
    std::uint64_t v = 0;
    EXPECT_FALSE(r.get_varint(v));

    Reader r2(std::string_view("\x01\x02", 2));
    std::uint32_t x = 0;
    EXPECT_FALSE(r2.get(x));
    std::string_view bytes;
    EXPECT_FALSE(r2.get_bytes(3, bytes));
}
