#pragma once

/// @file ByteIo.hpp
/// Big-endian readers and writers for the wire formats (media packets and signalling messages).

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <span>
#include <string>
#include <string_view>
#include <vector>

namespace cyrtc::detail {

inline void putU16(std::uint8_t *out, std::uint16_t value) noexcept {
    out[0] = static_cast<std::uint8_t>(value >> 8);
    out[1] = static_cast<std::uint8_t>(value);
}

inline void putU32(std::uint8_t *out, std::uint32_t value) noexcept {
    out[0] = static_cast<std::uint8_t>(value >> 24);
    out[1] = static_cast<std::uint8_t>(value >> 16);
    out[2] = static_cast<std::uint8_t>(value >> 8);
    out[3] = static_cast<std::uint8_t>(value);
}

[[nodiscard]] inline std::uint16_t getU16(const std::uint8_t *in) noexcept {
    return static_cast<std::uint16_t>((static_cast<unsigned>(in[0]) << 8) | static_cast<unsigned>(in[1]));
}

[[nodiscard]] inline std::uint32_t getU32(const std::uint8_t *in) noexcept {
    return (static_cast<std::uint32_t>(in[0]) << 24) | (static_cast<std::uint32_t>(in[1]) << 16) |
           (static_cast<std::uint32_t>(in[2]) << 8) | static_cast<std::uint32_t>(in[3]);
}

/// Appends big-endian fields to a growing buffer.
class ByteWriter {
public:
    explicit ByteWriter(std::vector<std::uint8_t> &buffer) noexcept : buffer_(buffer) {}

    void u8(std::uint8_t value) { buffer_.push_back(value); }
    void u16(std::uint16_t value) {
        u8(static_cast<std::uint8_t>(value >> 8));
        u8(static_cast<std::uint8_t>(value));
    }
    void u32(std::uint32_t value) {
        u8(static_cast<std::uint8_t>(value >> 24));
        u8(static_cast<std::uint8_t>(value >> 16));
        u8(static_cast<std::uint8_t>(value >> 8));
        u8(static_cast<std::uint8_t>(value));
    }
    /// A string of at most 255 bytes, prefixed with its length. Longer strings are truncated.
    void string8(std::string_view text) {
        const std::size_t length = text.size() > 255 ? 255 : text.size();
        u8(static_cast<std::uint8_t>(length));
        // These short fields need no zero-initialized gap. Appending directly also avoids GCC 13's
        // false positive for vector::resize followed by memcpy at -O3 -Wstringop-overflow.
        for (std::size_t i = 0; i < length; ++i)
            u8(static_cast<std::uint8_t>(text[i]));
    }

private:
    std::vector<std::uint8_t> &buffer_;
};

/// Reads big-endian fields from a span. A read past the end sets a sticky failure flag and returns
/// zero, so a parser checks ok() once at the end instead of after every field.
class ByteReader {
public:
    explicit ByteReader(std::span<const std::uint8_t> data) noexcept : data_(data) {}

    [[nodiscard]] bool ok() const noexcept { return ok_; }
    [[nodiscard]] std::size_t remaining() const noexcept { return data_.size() - offset_; }

    std::uint8_t u8() noexcept {
        if (!take(1)) {
            return 0;
        }
        return data_[offset_ - 1];
    }
    std::uint16_t u16() noexcept {
        if (!take(2)) {
            return 0;
        }
        return getU16(data_.data() + offset_ - 2);
    }
    std::uint32_t u32() noexcept {
        if (!take(4)) {
            return 0;
        }
        return getU32(data_.data() + offset_ - 4);
    }
    std::string string8() {
        const std::size_t length = u8();
        if (!take(length)) {
            return {};
        }
        return std::string(reinterpret_cast<const char *>(data_.data() + offset_ - length), length);
    }

private:
    bool take(std::size_t count) noexcept {
        if (!ok_ || remaining() < count) {
            ok_ = false;
            return false;
        }
        offset_ += count;
        return true;
    }

    std::span<const std::uint8_t> data_;
    std::size_t offset_{0};
    bool ok_{true};
};

} // namespace cyrtc::detail
