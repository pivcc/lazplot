#include "parser/IParser.hpp"

#include <algorithm>
#include <cstring>
#include <vector>

namespace lazplot {

namespace {

class FramedParser final : public IParser {
public:
    FramedParser(std::vector<uint8_t> header,
                 FrameLengthMode lengthMode,
                 BinaryValueType type,
                 bool bigEndian,
                 uint8_t fixedChannelCount,
                 FrameChecksumKind checksumKind,
                 bool checksumIncludesLen)
        : header_(std::move(header)),
          lengthMode_(lengthMode),
          type_(type),
          bigEndian_(bigEndian),
          fixedChannels_(std::clamp<uint8_t>(fixedChannelCount, 1, static_cast<uint8_t>(kMaxChannels))),
          elemSize_(binaryValueSize(type)),
          checksumKind_(checksumKind),
          checksumIncludesLen_(checksumIncludesLen) {
        if (header_.empty()) {
            header_ = {0xAAu, 0x55u};
        } else if (header_.size() > 8) {
            header_.resize(8);
        }
        buf_.reserve(1024);
    }

    void reset() override {
        buf_.clear();
        stats_ = {};
    }

    void feed(const uint8_t *data, size_t len, int64_t tsMs, const ParserCallbacks &cb) override {
        if (!data || len == 0) return;
        stats_.bytesConsumed += len;
        buf_.insert(buf_.end(), data, data + len);

        const size_t hdrLen = header_.size();
        const size_t lenFieldBytes = (lengthMode_ == FrameLengthMode::Fixed)
                                         ? 0
                                         : (lengthMode_ == FrameLengthMode::UInt8Len ? 1 : 2);
        const size_t csumBytes = (checksumKind_ == FrameChecksumKind::None) ? 0 : 1;

        size_t pos = 0;
        while (pos < buf_.size()) {
            // 1. Search for sync header
            if (buf_.size() - pos < hdrLen) break;
            if (std::memcmp(buf_.data() + pos, header_.data(), hdrLen) != 0) {
                ++pos;
                continue;
            }

            // 2. Determine payload length
            if (buf_.size() - pos < hdrLen + lenFieldBytes) break;

            size_t payloadLen = 0;
            if (lengthMode_ == FrameLengthMode::Fixed) {
                payloadLen = fixedChannels_ * elemSize_;
            } else if (lengthMode_ == FrameLengthMode::UInt8Len) {
                payloadLen = buf_[pos + hdrLen];
            } else {
                uint16_t lo = buf_[pos + hdrLen];
                uint16_t hi = buf_[pos + hdrLen + 1];
                payloadLen = static_cast<size_t>(lo | (hi << 8));
            }

            // Reject invalid / malicious payload lengths and slide 1 byte to resync
            if (payloadLen == 0 || payloadLen > kMaxParserLineOrFrameBytes ||
                (payloadLen % elemSize_) != 0 || (payloadLen / elemSize_) > kMaxChannels) {
                ++stats_.badFrames;
                ++pos;
                continue;
            }

            const size_t totalFrameLen = hdrLen + lenFieldBytes + payloadLen + csumBytes;
            if (buf_.size() - pos < totalFrameLen) {
                break; // wait for more bytes
            }

            const uint8_t *frameStart = buf_.data() + pos;
            const uint8_t *lenPtr = frameStart + hdrLen;
            const uint8_t *payloadPtr = lenPtr + lenFieldBytes;

            // 3. Verify checksum if enabled
            if (csumBytes > 0) {
                const uint8_t *csumStart = (checksumIncludesLen_ && lenFieldBytes > 0) ? lenPtr : payloadPtr;
                const size_t csumSpan = (checksumIncludesLen_ && lenFieldBytes > 0) ? (lenFieldBytes + payloadLen) : payloadLen;
                uint8_t expected = computeFrameChecksum(checksumKind_, csumStart, csumSpan);
                uint8_t actual = payloadPtr[payloadLen];
                if (expected != actual) {
                    ++stats_.checksumErrors;
                    ++stats_.badFrames;
                    ++pos; // slide 1 byte so an embedded header inside payload is never skipped
                    continue;
                }
            }

            // 4. Decode scalar channels
            const size_t chCount = payloadLen / elemSize_;
            SampleFrame frame{};
            frame.timestampMs = tsMs;
            frame.channelCount = static_cast<uint8_t>(chCount);
            bool ok = true;
            for (size_t ch = 0; ch < chCount; ++ch) {
                double v = 0.0;
                if (!decodeBinaryScalar(payloadPtr + ch * elemSize_, type_, bigEndian_, v)) {
                    ok = false;
                    break;
                }
                frame.values[ch] = v;
            }

            if (cb.onLogPacket) {
                cb.onLogPacket(tsMs, frameStart, totalFrameLen, true);
            }

            if (ok) {
                ++stats_.validFrames;
                if (cb.onFrame) cb.onFrame(frame);
            } else {
                ++stats_.badFrames;
            }

            pos += totalFrameLen;
        }

        if (pos > 0) {
            buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(pos));
        }
        // Bound un-synced tail if huge garbage buffer somehow accumulated
        if (buf_.size() > kMaxParserLineOrFrameBytes * 4) {
            size_t drop = buf_.size() - kMaxParserLineOrFrameBytes;
            buf_.erase(buf_.begin(), buf_.begin() + static_cast<std::ptrdiff_t>(drop));
        }
    }

    ParserStats stats() const noexcept override { return stats_; }

private:
    std::vector<uint8_t> header_;
    FrameLengthMode lengthMode_;
    BinaryValueType type_;
    bool bigEndian_;
    uint8_t fixedChannels_;
    size_t elemSize_;
    FrameChecksumKind checksumKind_;
    bool checksumIncludesLen_;
    std::vector<uint8_t> buf_;
    ParserStats stats_{};
};

} // namespace

std::unique_ptr<IParser> createFramedParser(const std::vector<uint8_t> &header,
                                            FrameLengthMode lengthMode,
                                            BinaryValueType type,
                                            bool bigEndian,
                                            uint8_t fixedChannelCount,
                                            FrameChecksumKind checksumKind,
                                            bool checksumIncludesLen) {
    return std::make_unique<FramedParser>(header, lengthMode, type, bigEndian,
                                          fixedChannelCount, checksumKind, checksumIncludesLen);
}

std::unique_ptr<IParser> createParserFromConfig(const AppConfig &cfg) {
    switch (cfg.parser) {
    case ParserKind::Ascii:
        return createAsciiParser(cfg.asciiHeaderNames);
    case ParserKind::Binary:
        return createBinaryParser(cfg.binaryType, cfg.binaryBigEndian, cfg.binaryChannels);
    case ParserKind::Framed: {
        std::vector<uint8_t> hdr;
        if (!parseHexBytes(cfg.framedHeaderHex, hdr)) {
            hdr = {0xAAu, 0x55u};
        }
        return createFramedParser(hdr, cfg.framedLengthMode, cfg.binaryType, cfg.binaryBigEndian,
                                  cfg.binaryChannels, cfg.framedChecksum, cfg.framedChecksumIncludesLen);
    }
    }
    return createAsciiParser(true);
}

} // namespace lazplot
