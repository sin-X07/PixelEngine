#include "ByteStream.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <limits>

namespace PixelNet {

static_assert(sizeof(float) == 4, "PixelNet expects 32-bit IEEE 754 float");

namespace {

constexpr double kTwoPi = 6.28318530717958647692;
constexpr double kPi    = 3.14159265358979323846;

} // namespace

// ============================================================================
// ByteWriter
// ============================================================================

ByteWriter::ByteWriter(std::size_t maxBytes) : maxBytes_(maxBytes) {}

bool ByteWriter::EnsureSpace(std::size_t additional) {
    if (!ok_) return false;
    if (maxBytes_ > 0) {
        if (additional > maxBytes_ || buffer_.size() > maxBytes_ - additional) {
            ok_ = false;
            return false;
        }
    }
    return true;
}

void ByteWriter::Clear() {
    buffer_.clear();
    ok_ = true;
}

void ByteWriter::Reserve(std::size_t bytes) {
    if (maxBytes_ > 0 && bytes > maxBytes_) {
        bytes = maxBytes_;
    }
    buffer_.reserve(bytes);
}

void ByteWriter::WriteU8(std::uint8_t value) {
    if (!EnsureSpace(1)) return;
    buffer_.push_back(value);
}

void ByteWriter::WriteI8(std::int8_t value) {
    WriteU8(static_cast<std::uint8_t>(value));
}

void ByteWriter::WriteU16(std::uint16_t value) {
    if (!EnsureSpace(2)) return;
    buffer_.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    buffer_.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
}

void ByteWriter::WriteI16(std::int16_t value) {
    WriteU16(static_cast<std::uint16_t>(value));
}

void ByteWriter::WriteU32(std::uint32_t value) {
    if (!EnsureSpace(4)) return;
    buffer_.push_back(static_cast<std::uint8_t>(value & 0xFFu));
    buffer_.push_back(static_cast<std::uint8_t>((value >> 8) & 0xFFu));
    buffer_.push_back(static_cast<std::uint8_t>((value >> 16) & 0xFFu));
    buffer_.push_back(static_cast<std::uint8_t>((value >> 24) & 0xFFu));
}

void ByteWriter::WriteI32(std::int32_t value) {
    WriteU32(static_cast<std::uint32_t>(value));
}

void ByteWriter::WriteU64(std::uint64_t value) {
    if (!EnsureSpace(8)) return;
    for (int shift = 0; shift < 64; shift += 8) {
        buffer_.push_back(static_cast<std::uint8_t>((value >> shift) & 0xFFu));
    }
}

void ByteWriter::WriteI64(std::int64_t value) {
    WriteU64(static_cast<std::uint64_t>(value));
}

void ByteWriter::WriteBool(bool value) {
    WriteU8(value ? 1u : 0u);
}

void ByteWriter::WriteFloat(float value) {
    std::uint32_t bits = 0;
    std::memcpy(&bits, &value, sizeof(bits));
    WriteU32(bits);
}

void ByteWriter::WriteVarU32(std::uint32_t value) {
    std::uint8_t tmp[5]{};
    std::size_t count = 0;
    do {
        std::uint8_t byte = static_cast<std::uint8_t>(value & 0x7Fu);
        value >>= 7;
        if (value != 0) byte |= 0x80u;
        tmp[count++] = byte;
    } while (value != 0);

    if (!EnsureSpace(count)) return;
    buffer_.insert(buffer_.end(), tmp, tmp + count);
}

void ByteWriter::WriteBytes(const void* data, std::size_t size) {
    if (size == 0) return;
    if (!data) {
        ok_ = false;
        return;
    }
    if (!EnsureSpace(size)) return;
    const auto* ptr = static_cast<const std::uint8_t*>(data);
    buffer_.insert(buffer_.end(), ptr, ptr + size);
}

void ByteWriter::WriteString(const std::string& text, std::uint16_t maxLen) {
    if (text.size() > maxLen || text.size() > std::numeric_limits<std::uint16_t>::max()) {
        ok_ = false;
        return;
    }
    const std::uint16_t len = static_cast<std::uint16_t>(text.size());
    if (!EnsureSpace(2u + len)) return;
    WriteU16(len);
    if (len > 0) {
        WriteBytes(text.data(), len);
    }
}

// ============================================================================
// ByteReader
// ============================================================================

ByteReader::ByteReader(const std::uint8_t* data, std::size_t size)
    : data_(data), size_(size) {
    if (size_ > 0 && !data_) {
        ok_ = false;
        size_ = 0;
    }
}

ByteReader::ByteReader(const std::vector<std::uint8_t>& buffer)
    : data_(buffer.data()), size_(buffer.size()) {}

bool ByteReader::Require(std::size_t bytes) {
    if (!ok_) return false;
    if (bytes > size_ - offset_) {
        ok_ = false;
        return false;
    }
    return true;
}

bool ByteReader::Skip(std::size_t bytes) {
    if (!Require(bytes)) return false;
    offset_ += bytes;
    return true;
}

std::uint8_t ByteReader::ReadU8() {
    if (!Require(1)) return 0;
    return data_[offset_++];
}

std::int8_t ByteReader::ReadI8() {
    return static_cast<std::int8_t>(ReadU8());
}

std::uint16_t ByteReader::ReadU16() {
    if (!Require(2)) return 0;
    const std::uint16_t v = static_cast<std::uint16_t>(data_[offset_]) |
                            (static_cast<std::uint16_t>(data_[offset_ + 1]) << 8);
    offset_ += 2;
    return v;
}

std::int16_t ByteReader::ReadI16() {
    return static_cast<std::int16_t>(ReadU16());
}

std::uint32_t ByteReader::ReadU32() {
    if (!Require(4)) return 0;
    const std::uint32_t v =
        static_cast<std::uint32_t>(data_[offset_]) |
        (static_cast<std::uint32_t>(data_[offset_ + 1]) << 8) |
        (static_cast<std::uint32_t>(data_[offset_ + 2]) << 16) |
        (static_cast<std::uint32_t>(data_[offset_ + 3]) << 24);
    offset_ += 4;
    return v;
}

std::int32_t ByteReader::ReadI32() {
    return static_cast<std::int32_t>(ReadU32());
}

std::uint64_t ByteReader::ReadU64() {
    if (!Require(8)) return 0;
    std::uint64_t v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<std::uint64_t>(data_[offset_ + static_cast<std::size_t>(i)]) << (i * 8);
    }
    offset_ += 8;
    return v;
}

std::int64_t ByteReader::ReadI64() {
    return static_cast<std::int64_t>(ReadU64());
}

bool ByteReader::ReadBool() {
    const std::uint8_t raw = ReadU8();
    if (!ok_) return false;
    if (raw > 1u) {
        ok_ = false;
        return false;
    }
    return raw != 0u;
}

float ByteReader::ReadFloat() {
    const std::uint32_t bits = ReadU32();
    if (!ok_) return 0.0f;
    float value = 0.0f;
    std::memcpy(&value, &bits, sizeof(value));
    return value;
}

std::uint32_t ByteReader::ReadVarU32() {
    std::uint32_t result = 0;
    int shift = 0;
    for (int i = 0; i < 5; ++i) {
        if (!Require(1)) return 0;
        const std::uint8_t byte = data_[offset_++];
        if (i == 4 && (byte & 0xF0u) != 0u) {
            ok_ = false;
            return 0;
        }
        result |= static_cast<std::uint32_t>(byte & 0x7Fu) << shift;
        if ((byte & 0x80u) == 0u) {
            return result;
        }
        shift += 7;
    }
    ok_ = false;
    return 0;
}

bool ByteReader::ReadBytes(void* out, std::size_t size) {
    if (size == 0) return ok_;
    if (!Require(size)) return false;
    if (!out) {
        ok_ = false;
        return false;
    }
    std::memcpy(out, data_ + offset_, size);
    offset_ += size;
    return true;
}

std::string ByteReader::ReadString(std::uint16_t maxLen) {
    const std::uint16_t len = ReadU16();
    if (!ok_) return {};
    if (len > maxLen) {
        ok_ = false;
        return {};
    }
    if (!Require(len)) return {};
    std::string out(reinterpret_cast<const char*>(data_ + offset_), len);
    offset_ += len;
    return out;
}

// ============================================================================
// 量化与校验工具
// ============================================================================

std::uint16_t QuantizeAngleU16(float radians) {
    if (!std::isfinite(radians)) return 0;
    double wrapped = std::fmod(static_cast<double>(radians) + kPi, kTwoPi);
    if (wrapped < 0.0) wrapped += kTwoPi;
    const double norm = std::clamp(wrapped / kTwoPi, 0.0, 1.0);
    const long scaled = std::lround(norm * 65536.0);
    return static_cast<std::uint16_t>(scaled & 0xFFFF);
}

float DequantizeAngleU16(std::uint16_t q) {
    const double norm = static_cast<double>(q) / 65536.0;
    return static_cast<float>(norm * kTwoPi - kPi);
}

std::uint16_t QuantizeRangeU16(float value, float minVal, float maxVal) {
    if (!(maxVal > minVal) || !std::isfinite(value)) return 0;
    const double norm = std::clamp(
        (static_cast<double>(value) - static_cast<double>(minVal)) /
            (static_cast<double>(maxVal) - static_cast<double>(minVal)),
        0.0, 1.0);
    return static_cast<std::uint16_t>(std::lround(norm * 65535.0));
}

float DequantizeRangeU16(std::uint16_t q, float minVal, float maxVal) {
    if (!(maxVal > minVal)) return minVal;
    const double norm = static_cast<double>(q) / 65535.0;
    return static_cast<float>(static_cast<double>(minVal) +
                              norm * (static_cast<double>(maxVal) - static_cast<double>(minVal)));
}

std::uint32_t ComputeCrc32(const void* data, std::size_t size) {
    if (!data || size == 0) return 0u;
    static const std::array<std::uint32_t, 256> table = []() {
        std::array<std::uint32_t, 256> t{};
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int bit = 0; bit < 8; ++bit) {
                c = (c & 1u) ? (0xEDB88320u ^ (c >> 1)) : (c >> 1);
            }
            t[i] = c;
        }
        return t;
    }();
    const auto* bytes = static_cast<const std::uint8_t*>(data);
    std::uint32_t crc = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < size; ++i) {
        crc = table[(crc ^ bytes[i]) & 0xFFu] ^ (crc >> 8);
    }
    return ~crc;
}

} // namespace PixelNet
