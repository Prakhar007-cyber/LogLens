#pragma once

// Little-endian binary encoding helpers shared by the WAL, segment files and
// the network protocol. Everything is explicit little-endian so files and
// frames are portable across machines regardless of host byte order.

#include <cstdint>
#include <cstring>
#include <string>
#include <string_view>

namespace loglens::codec {

inline void put_u8(std::string& out, std::uint8_t v) { out.push_back(static_cast<char>(v)); }

template <typename T>
inline void put_le(std::string& out, T v) {
    static_assert(std::is_integral_v<T>);
    using U = std::make_unsigned_t<T>;
    auto u = static_cast<U>(v);
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        out.push_back(static_cast<char>(static_cast<std::uint8_t>(u & 0xFFu)));
        u = static_cast<U>(u >> 8);
    }
}
inline void put_u16(std::string& o, std::uint16_t v) { put_le(o, v); }
inline void put_u32(std::string& o, std::uint32_t v) { put_le(o, v); }
inline void put_u64(std::string& o, std::uint64_t v) { put_le(o, v); }
inline void put_i64(std::string& o, std::int64_t v) { put_le(o, v); }

template <typename T>
inline T load_le(const char* p) {
    using U = std::make_unsigned_t<T>;
    U u = 0;
    for (std::size_t i = sizeof(T); i-- > 0;) {
        u = static_cast<U>((u << 8) | static_cast<std::uint8_t>(p[i]));
    }
    return static_cast<T>(u);
}

template <typename T>
inline void store_le(char* p, T v) {
    using U = std::make_unsigned_t<T>;
    auto u = static_cast<U>(v);
    for (std::size_t i = 0; i < sizeof(T); ++i) {
        p[i] = static_cast<char>(static_cast<std::uint8_t>(u & 0xFFu));
        u = static_cast<U>(u >> 8);
    }
}

// LEB128 unsigned varint. Posting lists are stored as deltas between
// consecutive doc ids; deltas are small, so most take a single byte.
inline void put_varint(std::string& out, std::uint64_t v) {
    while (v >= 0x80) {
        out.push_back(static_cast<char>(static_cast<std::uint8_t>(v | 0x80)));
        v >>= 7;
    }
    out.push_back(static_cast<char>(static_cast<std::uint8_t>(v)));
}

// Bounds-checked sequential reader. Every getter returns false instead of
// reading past the end, so corrupt or truncated input can never cause an
// out-of-bounds read; callers turn `false` into a corruption error.
class Reader {
public:
    explicit Reader(std::string_view data) : data_(data) {}

    std::size_t remaining() const noexcept { return data_.size() - pos_; }
    std::size_t position() const noexcept { return pos_; }
    bool empty() const noexcept { return remaining() == 0; }

    template <typename T>
    bool get(T& out) {
        if (remaining() < sizeof(T)) return false;
        out = load_le<T>(data_.data() + pos_);
        pos_ += sizeof(T);
        return true;
    }

    bool get_bytes(std::size_t n, std::string_view& out) {
        if (remaining() < n) return false;
        out = data_.substr(pos_, n);
        pos_ += n;
        return true;
    }

    bool get_varint(std::uint64_t& out) {
        std::uint64_t result = 0;
        for (unsigned shift = 0; shift < 64; shift += 7) {
            if (pos_ >= data_.size()) return false;
            const auto byte = static_cast<std::uint8_t>(data_[pos_++]);
            result |= static_cast<std::uint64_t>(byte & 0x7Fu) << shift;
            if ((byte & 0x80u) == 0) {
                out = result;
                return true;
            }
        }
        return false;  // more than 10 bytes: malformed
    }

private:
    std::string_view data_;
    std::size_t pos_ = 0;
};

// CRC-32C (Castagnoli). Software table implementation: ~1 GB/s which is far
// above disk/network bandwidth here, and avoids depending on SSE4.2.
std::uint32_t crc32c(std::string_view data, std::uint32_t seed = 0) noexcept;

}  // namespace loglens::codec
