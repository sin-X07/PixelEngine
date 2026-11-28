#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

// ============================================================================
// PixelNet ByteStream — 显式小端序安全字节流与量化/CRC32 工具
//
// 严格避免结构体内存直接 memcpy（兼容 MinGW/MSVC/Clang 及不同对齐规则）。
// 所有越界、截断、超限读取均置 ok_ = false 并安全返回默认值（不抛异常）。
// ============================================================================
namespace PixelNet {

class ByteWriter {
public:
    /// \param maxBytes 可选写入容量上限（字节）；0 表示不限。
    explicit ByteWriter(std::size_t maxBytes = 0);

    void WriteU8(std::uint8_t value);
    void WriteI8(std::int8_t value);
    void WriteU16(std::uint16_t value);
    void WriteI16(std::int16_t value);
    void WriteU32(std::uint32_t value);
    void WriteI32(std::int32_t value);
    void WriteU64(std::uint64_t value);
    void WriteI64(std::int64_t value);
    void WriteBool(bool value);
    void WriteFloat(float value);
    void WriteVarU32(std::uint32_t value);
    void WriteBytes(const void* data, std::size_t size);
    void WriteString(const std::string& text, std::uint16_t maxLen = 1024);

    const std::uint8_t* Data() const { return buffer_.data(); }
    std::size_t Size() const { return buffer_.size(); }
    const std::vector<std::uint8_t>& Buffer() const { return buffer_; }
    std::vector<std::uint8_t> TakeBuffer() { return std::move(buffer_); }
    bool Ok() const { return ok_; }

    void Clear();
    void Reserve(std::size_t bytes);

private:
    bool EnsureSpace(std::size_t additional);

    std::vector<std::uint8_t> buffer_;
    std::size_t maxBytes_ = 0;
    bool ok_ = true;
};

class ByteReader {
public:
    ByteReader(const std::uint8_t* data, std::size_t size);
    explicit ByteReader(const std::vector<std::uint8_t>& buffer);

    std::uint8_t  ReadU8();
    std::int8_t   ReadI8();
    std::uint16_t ReadU16();
    std::int16_t  ReadI16();
    std::uint32_t ReadU32();
    std::int32_t  ReadI32();
    std::uint64_t ReadU64();
    std::int64_t  ReadI64();
    bool          ReadBool();
    float         ReadFloat();
    std::uint32_t ReadVarU32();
    bool          ReadBytes(void* out, std::size_t size);
    std::string   ReadString(std::uint16_t maxLen = 1024);

    bool Skip(std::size_t bytes);

    std::size_t Position() const { return offset_; }
    std::size_t Size() const { return size_; }
    std::size_t Remaining() const { return offset_ <= size_ ? (size_ - offset_) : 0; }
    bool AtEnd() const { return offset_ >= size_; }
    bool Ok() const { return ok_; }

private:
    bool Require(std::size_t bytes);

    const std::uint8_t* data_ = nullptr;
    std::size_t size_ = 0;
    std::size_t offset_ = 0;
    bool ok_ = true;
};

/// 将任意弧度归一化到 [-pi, pi) 后量化为 uint16（精度约 0.0055°）。
std::uint16_t QuantizeAngleU16(float radians);
float         DequantizeAngleU16(std::uint16_t q);

/// 将数值钳制到 [minVal, maxVal] 并线性量化为 uint16。
std::uint16_t QuantizeRangeU16(float value, float minVal, float maxVal);
float         DequantizeRangeU16(std::uint16_t q, float minVal, float maxVal);

/// 计算标准 IEEE 802.3 CRC32（多项式 0xEDB88320u）。
std::uint32_t ComputeCrc32(const void* data, std::size_t size);

} // namespace PixelNet
