#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <mutex>
#include <string>
#include <vector>

namespace lazplot {

constexpr size_t kMaxChannels = 16;
constexpr size_t kChannelCapacity = 65536; // 65,536 pts x 16 ch x 8 B + timestamps ~ 8.5 MB

struct SampleFrame {
    int64_t timestampMs = 0;
    uint8_t channelCount = 0;
    std::array<double, kMaxChannels> values{};
};

struct ChannelMeta {
    std::string name;
    bool enabled = true;
    uint8_t colorIndex = 0;
    double latest = 0.0;
    double minVal = 0.0;
    double maxVal = 0.0;
    double meanVal = 0.0;
    uint64_t sampleCount = 0;
    bool hasData = false;
};

struct PlotPoint {
    size_t sampleIndex = 0; // index into snapshot [0..sampleCount)
    double value = 0.0;
};

// Immutable copy-on-pause snapshot (~8.5 MB max) isolated from live IO writes.
// Stored linearly (index 0 = oldest, sampleCount-1 = newest) for fast O(1) pan/zoom/cursor.
struct ChannelSnapshot {
    size_t sampleCount = 0;
    size_t activeChannels = 0;
    uint64_t totalSamplesSeen = 0;
    std::vector<int64_t> timestamps;
    std::array<std::vector<double>, kMaxChannels> channels;
    std::array<ChannelMeta, kMaxChannels> meta;
};

// Peak-preserving Min-Max decimation over [startIdx, endIdx).
// When count <= 2 * maxColumns, emits raw points directly; otherwise emits at most 2 points
// (min and max in chronological order) per pixel column so transient spikes are 100% retained.
inline void decimateMinMax(const double *samples,
                           size_t totalSamples,
                           size_t startIdx,
                           size_t endIdx,
                           size_t pixelWidth,
                           std::vector<PlotPoint> &out) {
    out.clear();
    if (!samples || totalSamples == 0 || startIdx >= endIdx || endIdx > totalSamples || pixelWidth == 0) {
        return;
    }
    const size_t count = endIdx - startIdx;
    if (count <= pixelWidth * 2) {
        out.reserve(count);
        for (size_t i = startIdx; i < endIdx; ++i) {
            out.push_back({i, samples[i]});
        }
        return;
    }

    out.reserve(pixelWidth * 2);
    for (size_t col = 0; col < pixelWidth; ++col) {
        size_t bStart = startIdx + static_cast<size_t>((static_cast<uint64_t>(col) * count) / pixelWidth);
        size_t bEnd = startIdx + static_cast<size_t>((static_cast<uint64_t>(col + 1) * count) / pixelWidth);
        if (bEnd <= bStart) bEnd = bStart + 1;
        if (bEnd > endIdx) bEnd = endIdx;

        double minV = samples[bStart];
        double maxV = samples[bStart];
        size_t minIdx = bStart;
        size_t maxIdx = bStart;
        for (size_t i = bStart + 1; i < bEnd; ++i) {
            double v = samples[i];
            if (v < minV) {
                minV = v;
                minIdx = i;
            }
            if (v > maxV) {
                maxV = v;
                maxIdx = i;
            }
        }
        if (minIdx == maxIdx) {
            out.push_back({minIdx, minV});
        } else if (minIdx < maxIdx) {
            out.push_back({minIdx, minV});
            out.push_back({maxIdx, maxV});
        } else {
            out.push_back({maxIdx, maxV});
            out.push_back({minIdx, minV});
        }
    }
}

class ChannelStore {
public:
    explicit ChannelStore(size_t capacity = kChannelCapacity)
        : capacity_(capacity > 0 ? capacity : kChannelCapacity),
          timestamps_(capacity_, 0) {
        for (size_t ch = 0; ch < kMaxChannels; ++ch) {
            channels_[ch].assign(capacity_, 0.0);
            meta_[ch].name = "CH" + std::to_string(ch + 1);
            meta_[ch].enabled = true;
            meta_[ch].colorIndex = static_cast<uint8_t>(ch);
        }
    }

    void append(const SampleFrame &frame) {
        appendBatch(&frame, 1);
    }

    void appendBatch(const SampleFrame *frames, size_t count) {
        if (!frames || count == 0) return;
        std::lock_guard<std::mutex> lk(mu_);
        for (size_t i = 0; i < count; ++i) {
            const SampleFrame &f = frames[i];
            size_t chCnt = std::min<size_t>(f.channelCount, kMaxChannels);
            if (chCnt == 0) continue;
            if (chCnt > activeChannels_) activeChannels_ = chCnt;

            timestamps_[head_] = f.timestampMs;
            for (size_t ch = 0; ch < kMaxChannels; ++ch) {
                double v = (ch < chCnt && std::isfinite(f.values[ch])) ? f.values[ch] : 0.0;
                channels_[ch][head_] = v;
                if (ch < chCnt) {
                    auto &m = meta_[ch];
                    m.latest = v;
                    if (!m.hasData) {
                        m.minVal = v;
                        m.maxVal = v;
                        m.meanVal = v;
                        m.sampleCount = 1;
                        m.hasData = true;
                    } else {
                        if (v < m.minVal) m.minVal = v;
                        if (v > m.maxVal) m.maxVal = v;
                        ++m.sampleCount;
                        // Welford incremental mean avoids sum overflow over 24h runs
                        m.meanVal += (v - m.meanVal) / static_cast<double>(m.sampleCount);
                    }
                }
            }
            head_ = (head_ + 1) % capacity_;
            if (size_ < capacity_) ++size_;
            ++totalSamples_;
        }
    }

    void clear() {
        std::lock_guard<std::mutex> lk(mu_);
        head_ = 0;
        size_ = 0;
        activeChannels_ = 0;
        totalSamples_ = 0;
        for (size_t ch = 0; ch < kMaxChannels; ++ch) {
            meta_[ch].latest = 0.0;
            meta_[ch].minVal = 0.0;
            meta_[ch].maxVal = 0.0;
            meta_[ch].meanVal = 0.0;
            meta_[ch].sampleCount = 0;
            meta_[ch].hasData = false;
        }
    }

    void setChannelName(size_t ch, const std::string &name) {
        if (ch >= kMaxChannels || name.empty()) return;
        std::lock_guard<std::mutex> lk(mu_);
        meta_[ch].name = name;
    }

    void setChannelNames(const std::vector<std::string> &names) {
        std::lock_guard<std::mutex> lk(mu_);
        size_t n = std::min(names.size(), kMaxChannels);
        for (size_t i = 0; i < n; ++i) {
            if (!names[i].empty()) meta_[i].name = names[i];
        }
    }

    void setChannelEnabled(size_t ch, bool enabled) {
        if (ch >= kMaxChannels) return;
        std::lock_guard<std::mutex> lk(mu_);
        meta_[ch].enabled = enabled;
    }

    bool isChannelEnabled(size_t ch) const {
        if (ch >= kMaxChannels) return false;
        std::lock_guard<std::mutex> lk(mu_);
        return meta_[ch].enabled;
    }

    bool toggleChannelEnabled(size_t ch) {
        if (ch >= kMaxChannels) return false;
        std::lock_guard<std::mutex> lk(mu_);
        meta_[ch].enabled = !meta_[ch].enabled;
        return meta_[ch].enabled;
    }

    void setChannelColor(size_t ch, uint8_t colorIdx) {
        if (ch >= kMaxChannels) return;
        std::lock_guard<std::mutex> lk(mu_);
        meta_[ch].colorIndex = colorIdx;
    }

    std::array<ChannelMeta, kMaxChannels> channelMeta() const {
        std::lock_guard<std::mutex> lk(mu_);
        return meta_;
    }

    size_t activeChannels() const {
        std::lock_guard<std::mutex> lk(mu_);
        return activeChannels_;
    }

    size_t size() const {
        std::lock_guard<std::mutex> lk(mu_);
        return size_;
    }

    uint64_t totalSamples() const {
        std::lock_guard<std::mutex> lk(mu_);
        return totalSamples_;
    }

    size_t capacity() const noexcept { return capacity_; }

    // Full Copy-on-Pause / UI render snapshot (oldest -> newest linear order).
    void snapshot(ChannelSnapshot &out, size_t maxRecentSamples = 0) const {
        std::lock_guard<std::mutex> lk(mu_);
        size_t count = size_;
        if (maxRecentSamples > 0 && count > maxRecentSamples) {
            count = maxRecentSamples;
        }
        out.sampleCount = count;
        out.activeChannels = activeChannels_;
        out.totalSamplesSeen = totalSamples_;
        out.meta = meta_;

        out.timestamps.resize(count);
        for (size_t ch = 0; ch < kMaxChannels; ++ch) {
            if (ch < activeChannels_) {
                out.channels[ch].resize(count);
            } else {
                out.channels[ch].clear();
            }
        }
        if (count == 0) return;

        size_t oldest = (size_ < capacity_) ? 0 : head_;
        size_t start = (oldest + (size_ - count)) % capacity_;
        size_t firstPart = std::min(count, capacity_ - start);
        size_t secondPart = count - firstPart;

        std::copy_n(timestamps_.data() + start, firstPart, out.timestamps.data());
        if (secondPart > 0) {
            std::copy_n(timestamps_.data(), secondPart, out.timestamps.data() + firstPart);
        }

        for (size_t ch = 0; ch < activeChannels_; ++ch) {
            const double *src = channels_[ch].data();
            double *dst = out.channels[ch].data();
            std::copy_n(src + start, firstPart, dst);
            if (secondPart > 0) {
                std::copy_n(src, secondPart, dst + firstPart);
            }
        }
    }

private:
    size_t capacity_;
    mutable std::mutex mu_;
    std::vector<int64_t> timestamps_;
    std::array<std::vector<double>, kMaxChannels> channels_;
    std::array<ChannelMeta, kMaxChannels> meta_;
    size_t head_ = 0;
    size_t size_ = 0;
    size_t activeChannels_ = 0;
    uint64_t totalSamples_ = 0;
};

} // namespace lazplot
