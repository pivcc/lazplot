#pragma once

#include "core/AppConfig.hpp"
#include "core/ChannelStore.hpp"

#include <cctype>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace lazplot {

constexpr size_t kMaxParserLineOrFrameBytes = 4096;

struct ParserStats {
    uint64_t validFrames = 0;
    uint64_t badFrames = 0;
    uint64_t checksumErrors = 0;
    uint64_t bytesConsumed = 0;
};

struct ParserCallbacks {
    std::function<void(const SampleFrame &)> onFrame;
    std::function<void(int64_t tsMs, const uint8_t *data, size_t len, bool isBinary)> onLogPacket;
    std::function<void(const std::vector<std::string> &)> onHeaderNames;
};

class IParser {
public:
    virtual ~IParser() = default;
    virtual void reset() = 0;
    virtual void feed(const uint8_t *data, size_t len, int64_t tsMs, const ParserCallbacks &cb) = 0;
    virtual ParserStats stats() const noexcept = 0;
};

// Utility: byte size of BinaryValueType
inline size_t binaryValueSize(BinaryValueType t) noexcept {
    switch (t) {
    case BinaryValueType::Int8:
    case BinaryValueType::UInt8: return 1;
    case BinaryValueType::Int16:
    case BinaryValueType::UInt16: return 2;
    case BinaryValueType::Int32:
    case BinaryValueType::UInt32:
    case BinaryValueType::Float32: return 4;
    case BinaryValueType::Float64: return 8;
    }
    return 4;
}

// Utility: parse hex string like "AA 55 01" or "AA55" or "0xAA, 0x55" into bytes.
inline bool parseHexBytes(std::string_view text, std::vector<uint8_t> &out) {
    out.clear();
    int hiNibble = -1;
    bool expectingAfterPrefix = false;
    for (size_t i = 0; i < text.size(); ++i) {
        unsigned char c = static_cast<unsigned char>(text[i]);
        if (c == ' ' || c == '\t' || c == ',' || c == ';' || c == ':' || c == '-' || c == '\r' || c == '\n') {
            if (hiNibble >= 0 || expectingAfterPrefix) return false;
            continue;
        }
        if (c == '0' && i + 1 < text.size() && (text[i + 1] == 'x' || text[i + 1] == 'X') && hiNibble < 0) {
            if (expectingAfterPrefix) return false; // reject "0x0xAA"
            expectingAfterPrefix = true;
            ++i;
            continue;
        }
        int v = -1;
        if (c >= '0' && c <= '9') v = c - '0';
        else if (c >= 'a' && c <= 'f') v = 10 + (c - 'a');
        else if (c >= 'A' && c <= 'F') v = 10 + (c - 'A');
        else return false;

        expectingAfterPrefix = false;
        if (hiNibble < 0) {
            hiNibble = v;
        } else {
            out.push_back(static_cast<uint8_t>((hiNibble << 4) | v));
            hiNibble = -1;
        }
    }
    return hiNibble < 0 && !expectingAfterPrefix && !out.empty();
}

// Utility: CRC8-MAXIM (Dallas/Maxim: poly 0x31, reflected 0x8C, init 0x00, xorout 0x00).
inline uint8_t crc8Maxim(const uint8_t *data, size_t len) noexcept {
    uint8_t crc = 0x00;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            if (crc & 0x01u) crc = static_cast<uint8_t>((crc >> 1) ^ 0x8Cu);
            else crc = static_cast<uint8_t>(crc >> 1);
        }
    }
    return crc;
}

inline uint8_t computeFrameChecksum(FrameChecksumKind kind, const uint8_t *data, size_t len) noexcept {
    switch (kind) {
    case FrameChecksumKind::None:
        return 0;
    case FrameChecksumKind::Sum8: {
        uint8_t s = 0;
        for (size_t i = 0; i < len; ++i) s = static_cast<uint8_t>(s + data[i]);
        return s;
    }
    case FrameChecksumKind::Xor8: {
        uint8_t x = 0;
        for (size_t i = 0; i < len; ++i) x ^= data[i];
        return x;
    }
    case FrameChecksumKind::Crc8Maxim:
        return crc8Maxim(data, len);
    }
    return 0;
}

// Decodes one binary scalar from bytes (endian-safe, strict-aliasing-safe via memcpy).
bool decodeBinaryScalar(const uint8_t *src, BinaryValueType type, bool bigEndian, double &outVal) noexcept;

// Encodes one binary scalar into dst (endian-safe). Used by DemoTransport & unit tests.
void encodeBinaryScalar(double val, BinaryValueType type, bool bigEndian, uint8_t *dst) noexcept;

std::unique_ptr<IParser> createAsciiParser(bool allowHeaderNames = true);
std::unique_ptr<IParser> createBinaryParser(BinaryValueType type, bool bigEndian, uint8_t channelCount);
std::unique_ptr<IParser> createFramedParser(const std::vector<uint8_t> &header,
                                            FrameLengthMode lengthMode,
                                            BinaryValueType type,
                                            bool bigEndian,
                                            uint8_t fixedChannelCount,
                                            FrameChecksumKind checksumKind,
                                            bool checksumIncludesLen = false);

std::unique_ptr<IParser> createParserFromConfig(const AppConfig &cfg);

} // namespace lazplot
