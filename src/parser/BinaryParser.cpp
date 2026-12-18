#include "parser/IParser.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <vector>

namespace lazplot {

namespace {

template <typename UInt>
inline UInt readUnsigned(const uint8_t *src, bool bigEndian) noexcept {
    UInt v = 0;
    if (bigEndian) {
        for (size_t i = 0; i < sizeof(UInt); ++i) {
            v = static_cast<UInt>((v << 8) | src[i]);
        }
    } else {
        for (size_t i = 0; i < sizeof(UInt); ++i) {
            v |= static_cast<UInt>(static_cast<UInt>(src[i]) << (i * 8));
        }
    }
    return v;
}

template <typename UInt>
inline void writeUnsigned(UInt v, bool bigEndian, uint8_t *dst) noexcept {
    if (bigEndian) {
        for (size_t i = 0; i < sizeof(UInt); ++i) {
            dst[sizeof(UInt) - 1 - i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
        }
    } else {
        for (size_t i = 0; i < sizeof(UInt); ++i) {
            dst[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
        }
    }
}

class BinaryParser final : public IParser {
public:
    BinaryParser(BinaryValueType type, bool bigEndian, uint8_t channelCount)
        : type_(type),
          bigEndian_(bigEndian),
          channelCount_(std::clamp<uint8_t>(channelCount, 1, static_cast<uint8_t>(kMaxChannels))),
          elemSize_(binaryValueSize(type)),
          frameBytes_(elemSize_ * channelCount_) {
        buf_.reserve(frameBytes_ * 4);
    }

    void reset() override {
        buf_.clear();
        stats_ = {};
    }

    void feed(const uint8_t *data, size_t len, int64_t tsMs, const ParserCallbacks &cb) override {
        if (!data || len == 0) return;
        stats_.bytesConsumed += len;
        buf_.insert(buf_.end(), data, data + len);

        size_t offset = 0;
        size_t logChunkStart = 0;
        while (buf_.size() - offset >= frameBytes_) {
            const uint8_t *ptr = buf_.data() + offset;

            SampleFrame frame{};
            frame.timestampMs = tsMs;
            frame.channelCount = channelCount_;
            bool ok = true;
            for (size_t ch = 0; ch < channelCount_; ++ch) {
                double v = 0.0;
                if (!decodeBinaryScalar(ptr + ch * elemSize_, type_, bigEndian_, v)) {
                    ok = false;
                    break;
                }
                frame.values[ch] = v;
            }
            if (ok) {
                ++stats_.validFrames;
                if (cb.onFrame) cb.onFrame(frame);
            } else {
                ++stats_.badFrames;
            }
            offset += frameBytes_;

            // Coalesce tiny frames (< 64 bytes) into frame-aligned chunks up to 64 bytes to prevent 1-byte log spam
            if (cb.onLogPacket && (offset - logChunkStart) >= 64) {
                cb.onLogPacket(tsMs, buf_.data() + logChunkStart, offset - logChunkStart, true);
                logChunkStart = offset;
            }
        }
        if (cb.onLogPacket && offset > logChunkStart) {
            cb.onLogPacket(tsMs, buf_.data() + logChunkStart, offset - logChunkStart, true);
        }

        if (offset > 0) {
            buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(offset));
        }
    }

    ParserStats stats() const noexcept override { return stats_; }

private:
    BinaryValueType type_;
    bool bigEndian_;
    uint8_t channelCount_;
    size_t elemSize_;
    size_t frameBytes_;
    std::vector<uint8_t> buf_;
    ParserStats stats_{};
};

} // namespace

bool decodeBinaryScalar(const uint8_t *src, BinaryValueType type, bool bigEndian, double &outVal) noexcept {
    if (!src) return false;
    switch (type) {
    case BinaryValueType::Int8: {
        int8_t v = static_cast<int8_t>(src[0]);
        outVal = static_cast<double>(v);
        return true;
    }
    case BinaryValueType::UInt8: {
        outVal = static_cast<double>(src[0]);
        return true;
    }
    case BinaryValueType::Int16: {
        uint16_t raw = readUnsigned<uint16_t>(src, bigEndian);
        int16_t v = 0;
        std::memcpy(&v, &raw, sizeof(v));
        outVal = static_cast<double>(v);
        return true;
    }
    case BinaryValueType::UInt16: {
        outVal = static_cast<double>(readUnsigned<uint16_t>(src, bigEndian));
        return true;
    }
    case BinaryValueType::Int32: {
        uint32_t raw = readUnsigned<uint32_t>(src, bigEndian);
        int32_t v = 0;
        std::memcpy(&v, &raw, sizeof(v));
        outVal = static_cast<double>(v);
        return true;
    }
    case BinaryValueType::UInt32: {
        outVal = static_cast<double>(readUnsigned<uint32_t>(src, bigEndian));
        return true;
    }
    case BinaryValueType::Float32: {
        uint32_t raw = readUnsigned<uint32_t>(src, bigEndian);
        float f = 0.0f;
        std::memcpy(&f, &raw, sizeof(f));
        if (!std::isfinite(f)) return false;
        outVal = static_cast<double>(f);
        return true;
    }
    case BinaryValueType::Float64: {
        uint64_t raw = readUnsigned<uint64_t>(src, bigEndian);
        double d = 0.0;
        std::memcpy(&d, &raw, sizeof(d));
        if (!std::isfinite(d)) return false;
        outVal = d;
        return true;
    }
    }
    return false;
}

void encodeBinaryScalar(double val, BinaryValueType type, bool bigEndian, uint8_t *dst) noexcept {
    if (!dst) return;
    switch (type) {
    case BinaryValueType::Int8: {
        if (!std::isfinite(val)) val = 0.0;
        int8_t v = static_cast<int8_t>(std::clamp(val, -128.0, 127.0));
        dst[0] = static_cast<uint8_t>(v);
        break;
    }
    case BinaryValueType::UInt8: {
        if (!std::isfinite(val)) val = 0.0;
        uint8_t v = static_cast<uint8_t>(std::clamp(val, 0.0, 255.0));
        dst[0] = v;
        break;
    }
    case BinaryValueType::Int16: {
        if (!std::isfinite(val)) val = 0.0;
        int16_t v = static_cast<int16_t>(std::clamp(val, -32768.0, 32767.0));
        uint16_t raw = 0;
        std::memcpy(&raw, &v, sizeof(raw));
        writeUnsigned<uint16_t>(raw, bigEndian, dst);
        break;
    }
    case BinaryValueType::UInt16: {
        if (!std::isfinite(val)) val = 0.0;
        uint16_t v = static_cast<uint16_t>(std::clamp(val, 0.0, 65535.0));
        writeUnsigned<uint16_t>(v, bigEndian, dst);
        break;
    }
    case BinaryValueType::Int32: {
        if (!std::isfinite(val)) val = 0.0;
        int32_t v = static_cast<int32_t>(std::clamp(val, -2147483648.0, 2147483647.0));
        uint32_t raw = 0;
        std::memcpy(&raw, &v, sizeof(raw));
        writeUnsigned<uint32_t>(raw, bigEndian, dst);
        break;
    }
    case BinaryValueType::UInt32: {
        if (!std::isfinite(val)) val = 0.0;
        uint32_t v = static_cast<uint32_t>(std::clamp(val, 0.0, 4294967295.0));
        writeUnsigned<uint32_t>(v, bigEndian, dst);
        break;
    }
    case BinaryValueType::Float32: {
        float f = static_cast<float>(val);
        uint32_t raw = 0;
        std::memcpy(&raw, &f, sizeof(raw));
        writeUnsigned<uint32_t>(raw, bigEndian, dst);
        break;
    }
    case BinaryValueType::Float64: {
        uint64_t raw = 0;
        std::memcpy(&raw, &val, sizeof(raw));
        writeUnsigned<uint64_t>(raw, bigEndian, dst);
        break;
    }
    }
}

std::unique_ptr<IParser> createBinaryParser(BinaryValueType type, bool bigEndian, uint8_t channelCount) {
    return std::make_unique<BinaryParser>(type, bigEndian, channelCount);
}

} // namespace lazplot
