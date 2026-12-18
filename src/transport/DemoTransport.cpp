#include "transport/ITransport.hpp"
#include "core/FloatFormat.hpp"
#include "parser/IParser.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <vector>

namespace lazplot {

namespace {

constexpr double kTwoPi = 6.28318530717958647692;

// Deterministic fast xorshift32 noise in [-1, 1] for reproducible waveforms & CI screenshots
inline double deterministicNoise(uint64_t sampleIdx, size_t ch) noexcept {
    uint32_t x = static_cast<uint32_t>((sampleIdx + 1u) * 2654435761u ^ ((ch + 1u) * 2246822519u));
    x ^= x << 13;
    x ^= x >> 17;
    x ^= x << 5;
    return (static_cast<double>(x & 0xFFFFu) / 32767.5) - 1.0;
}

double computeDemoSample(uint64_t sampleIdx, size_t ch, uint32_t sampleRateHz, int waveform) noexcept {
    const double dt = (sampleRateHz > 0) ? (1.0 / static_cast<double>(sampleRateHz)) : 0.005;
    const double t = static_cast<double>(sampleIdx) * dt;
    const double freq = 1.0 + 0.35 * static_cast<double>(ch);
    const double phase = static_cast<double>(ch) * 0.65;
    const double amp = 5.0 - 0.25 * static_cast<double>(ch % 8);
    const double offset = (ch % 2 == 0) ? 0.0 : 1.5;

    switch (waveform) {
    case 1: { // Square
        double s = std::sin(kTwoPi * freq * t + phase);
        return offset + (s >= 0.0 ? amp : -amp);
    }
    case 2: { // Sawtooth
        double cyc = std::fmod(freq * t + phase / kTwoPi, 1.0);
        if (cyc < 0.0) cyc += 1.0;
        return offset + amp * (2.0 * cyc - 1.0);
    }
    case 3: { // Noisy PID step response
        double period = 4.0;
        double localT = std::fmod(t, period);
        double target = (localT < 2.0) ? (amp * 1.2) : (-amp * 0.6);
        double tau = 0.22 + 0.06 * static_cast<double>(ch % 4);
        double localStep = (localT < 2.0) ? localT : (localT - 2.0);
        double overshoot = std::exp(-localStep / tau) * std::cos(9.0 * localStep + phase);
        double val = target * (1.0 - overshoot);
        return val + 0.22 * deterministicNoise(sampleIdx, ch);
    }
    default: // 0 = Sine
        return offset + amp * std::sin(kTwoPi * freq * t + phase);
    }
}

void encodeOneDemoFrame(const DemoConfig &cfg,
                        uint64_t sampleIdx,
                        const std::vector<uint8_t> &frameHeader,
                        std::vector<uint8_t> &out) {
    const size_t chCnt = std::clamp<size_t>(cfg.channels, 1, kMaxChannels);

    if (cfg.outputFormat == ParserKind::Ascii) {
        char numBuf[64];
        for (size_t ch = 0; ch < chCnt; ++ch) {
            if (ch > 0) out.push_back(',');
            double v = computeDemoSample(sampleIdx, ch, cfg.sampleRateHz, cfg.waveform);
            size_t n = floatfmt::formatDoubleTo(v, numBuf, sizeof(numBuf), 4);
            out.insert(out.end(), numBuf, numBuf + n);
        }
        out.push_back('\r');
        out.push_back('\n');
        return;
    }

    const size_t elemSz = binaryValueSize(cfg.binaryType);
    const size_t payloadLen = chCnt * elemSz;
    std::vector<uint8_t> payload(payloadLen, 0);
    for (size_t ch = 0; ch < chCnt; ++ch) {
        double v = computeDemoSample(sampleIdx, ch, cfg.sampleRateHz, cfg.waveform);
        encodeBinaryScalar(v, cfg.binaryType, cfg.binaryBigEndian, payload.data() + ch * elemSz);
    }

    if (cfg.outputFormat == ParserKind::Binary) {
        out.insert(out.end(), payload.begin(), payload.end());
        return;
    }

    // Framed Binary
    out.insert(out.end(), frameHeader.begin(), frameHeader.end());
    size_t lenPos = out.size();
    size_t lenFieldBytes = 0;
    if (cfg.framedLengthMode == FrameLengthMode::UInt8Len) {
        out.push_back(static_cast<uint8_t>(std::min<size_t>(payloadLen, 255)));
        lenFieldBytes = 1;
    } else if (cfg.framedLengthMode == FrameLengthMode::UInt16LeLen) {
        uint16_t l16 = static_cast<uint16_t>(std::min<size_t>(payloadLen, 65535));
        out.push_back(static_cast<uint8_t>(l16 & 0xFFu));
        out.push_back(static_cast<uint8_t>((l16 >> 8) & 0xFFu));
        lenFieldBytes = 2;
    }

    size_t payloadPos = out.size();
    out.insert(out.end(), payload.begin(), payload.end());

    if (cfg.framedChecksum != FrameChecksumKind::None) {
        const uint8_t *csStart = (cfg.framedChecksumIncludesLen && lenFieldBytes > 0)
                                     ? (out.data() + lenPos)
                                     : (out.data() + payloadPos);
        const size_t csSpan = (cfg.framedChecksumIncludesLen && lenFieldBytes > 0)
                                  ? (lenFieldBytes + payloadLen)
                                  : payloadLen;
        out.push_back(computeFrameChecksum(cfg.framedChecksum, csStart, csSpan));
    }
}

void appendDemoHeaderLine(const DemoConfig &cfg, std::vector<uint8_t> &out) {
    if (cfg.outputFormat != ParserKind::Ascii || !cfg.emitHeaderLine) return;
    static constexpr const char *kDefaultNames[] = {
        "Voltage_V", "Current_A", "Temp_C", "RPM_k",
        "CH5", "CH6", "CH7", "CH8",
        "CH9", "CH10", "CH11", "CH12",
        "CH13", "CH14", "CH15", "CH16"
    };
    const size_t chCnt = std::clamp<size_t>(cfg.channels, 1, kMaxChannels);
    for (size_t ch = 0; ch < chCnt; ++ch) {
        if (ch > 0) out.push_back(',');
        const char *nm = kDefaultNames[ch];
        out.insert(out.end(), nm, nm + std::strlen(nm));
    }
    out.push_back('\r');
    out.push_back('\n');
}

class DemoTransport final : public ITransport {
public:
    explicit DemoTransport(const DemoConfig &cfg) : cfg_(cfg) {
        cfg_.channels = std::clamp<uint8_t>(cfg_.channels, 1, static_cast<uint8_t>(kMaxChannels));
        cfg_.sampleRateHz = std::clamp<uint32_t>(cfg_.sampleRateHz, 1, 100000);
        if (!parseHexBytes(cfg_.framedHeaderHex, frameHeader_)) {
            frameHeader_ = {0xAAu, 0x55u};
        } else if (frameHeader_.size() > 8) {
            frameHeader_.resize(8);
        }
    }

    bool open(std::string *) override {
        std::lock_guard<std::mutex> lk(mu_);
        open_ = true;
        sampleIndex_ = 0;
        pending_.clear();
        pendingOffset_ = 0;
        appendDemoHeaderLine(cfg_, pending_);
        startTime_ = std::chrono::steady_clock::now();
        return true;
    }

    void close() override {
        {
            std::lock_guard<std::mutex> lk(mu_);
            open_ = false;
        }
        cv_.notify_all();
    }

    bool isOpen() const noexcept override {
        std::lock_guard<std::mutex> lk(mu_);
        return open_;
    }

    int read(uint8_t *buf, size_t maxLen, int timeoutMs, std::string *) override {
        if (!buf || maxLen == 0) return 0;

        std::unique_lock<std::mutex> lk(mu_);
        if (!open_) return -1;

        auto servePending = [&]() -> int {
            if (pendingOffset_ >= pending_.size()) return 0;
            size_t avail = pending_.size() - pendingOffset_;
            size_t take = std::min(avail, maxLen);
            std::memcpy(buf, pending_.data() + pendingOffset_, take);
            pendingOffset_ += take;
            if (pendingOffset_ >= pending_.size()) {
                pending_.clear();
                pendingOffset_ = 0;
            }
            return static_cast<int>(take);
        };

        int ready = servePending();
        if (ready > 0) return ready;

        // Calculate how many frames should have been produced by now (sample 0 is due at t = 0)
        auto now = std::chrono::steady_clock::now();
        double elapsedSec = std::chrono::duration<double>(now - startTime_).count();
        uint64_t dueSamples = static_cast<uint64_t>(elapsedSec * static_cast<double>(cfg_.sampleRateHz)) + 1u;

        if (sampleIndex_ >= dueSamples) {
            double nextSec = static_cast<double>(sampleIndex_) / static_cast<double>(cfg_.sampleRateHz);
            auto targetTime = startTime_ + std::chrono::ceil<std::chrono::steady_clock::duration>(
                                               std::chrono::duration<double>(nextSec));
            auto maxWait = now + std::chrono::milliseconds(std::max(1, timeoutMs));
            auto wakeTime = (targetTime < maxWait) ? targetTime : maxWait;
            cv_.wait_until(lk, wakeTime, [&]() { return !open_; });
            if (!open_) return -1;

            now = std::chrono::steady_clock::now();
            elapsedSec = std::chrono::duration<double>(now - startTime_).count();
            dueSamples = static_cast<uint64_t>(elapsedSec * static_cast<double>(cfg_.sampleRateHz)) + 1u;
            if (sampleIndex_ >= dueSamples) return 0; // timeout
        }

        // Generate due samples in a bounded batch (max 512 frames per read call)
        uint64_t toGen = std::min<uint64_t>(dueSamples - sampleIndex_, 512u);
        for (uint64_t i = 0; i < toGen; ++i) {
            encodeOneDemoFrame(cfg_, sampleIndex_++, frameHeader_, pending_);
        }
        return servePending();
    }

    int write(const uint8_t *data, size_t len, std::string *) override {
        std::lock_guard<std::mutex> lk(mu_);
        if (!open_) return -1;
        if (!data || len == 0) return 0;
        // Echo loopback acknowledgement only as consumed bytes (keeps Demo cleanly usable for TX testing)
        return static_cast<int>(len);
    }

    std::string description() const override {
        return "Demo (" + std::to_string(cfg_.channels) + "ch @ " + std::to_string(cfg_.sampleRateHz) + " Hz)";
    }

private:
    DemoConfig cfg_;
    std::vector<uint8_t> frameHeader_;
    mutable std::mutex mu_;
    std::condition_variable cv_;
    bool open_ = false;
    uint64_t sampleIndex_ = 0;
    std::chrono::steady_clock::time_point startTime_{};
    std::vector<uint8_t> pending_;
    size_t pendingOffset_ = 0;
};

} // namespace

std::unique_ptr<ITransport> createDemoTransport(const DemoConfig &cfg) {
    return std::make_unique<DemoTransport>(cfg);
}

std::vector<uint8_t> generateDemoBurstBytes(const DemoConfig &cfg, size_t frameCount) {
    DemoConfig norm = cfg;
    norm.channels = std::clamp<uint8_t>(norm.channels, 1, static_cast<uint8_t>(kMaxChannels));
    norm.sampleRateHz = std::clamp<uint32_t>(norm.sampleRateHz, 1, 100000);
    std::vector<uint8_t> hdr;
    if (!parseHexBytes(norm.framedHeaderHex, hdr)) hdr = {0xAAu, 0x55u};
    else if (hdr.size() > 8) hdr.resize(8);

    std::vector<uint8_t> out;
    out.reserve(frameCount * 48);
    appendDemoHeaderLine(norm, out);
    for (size_t i = 0; i < frameCount; ++i) {
        encodeOneDemoFrame(norm, static_cast<uint64_t>(i), hdr, out);
    }
    return out;
}

} // namespace lazplot
