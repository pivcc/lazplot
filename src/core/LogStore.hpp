#pragma once

#include <algorithm>
#include <cctype>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

namespace lazplot {

constexpr size_t kDefaultLogSlabBytes = 32u * 1024u * 1024u; // 32 MB flat byte circular slab
constexpr size_t kDefaultLogMaxEntries = 500000u;            // 500k x 24 B = 12 MB metadata
constexpr size_t kMaxLogPayloadBytes = 4096u;

enum class LogDirection : uint8_t {
    Rx = 0,
    Tx = 1,
    Info = 2,
    Error = 3,
};

enum class LogDisplayMode : uint8_t {
    Ascii = 0,
    Hex = 1,
    Mixed = 2,
};

enum LogFlags : uint8_t {
    kLogFlagNone = 0,
    kLogFlagBinary = 1 << 0,
    kLogFlagTruncated = 1 << 1,
};

struct LogMeta {
    uint64_t seq = 0;    // 1-based monotonically increasing sequence number
    int64_t tsMs = 0;    // timestamp in milliseconds
    uint32_t offset = 0; // start offset in circular byte slab
    uint16_t len = 0;    // payload byte length (<= kMaxLogPayloadBytes)
    uint8_t dir = 0;     // LogDirection
    uint8_t flags = 0;   // LogFlags
};
static_assert(sizeof(LogMeta) == 24, "LogMeta must remain 24 bytes for hard memory cap");

struct LogEntryView {
    uint64_t seq = 0;
    int64_t tsMs = 0;
    LogDirection dir = LogDirection::Rx;
    uint8_t flags = 0;
    std::vector<uint8_t> payload;
};

// Hard-capped O(1) packet log store (zero per-line heap allocation in slab/meta).
// Supports 500k entries, newest-first lookup, monotonic sequence filtering, and
// lazy ASCII / HEX / Mixed formatting for virtual OwnerData ListView rendering.
class LogStore {
public:
    explicit LogStore(size_t slabBytes = kDefaultLogSlabBytes,
                      size_t maxEntries = kDefaultLogMaxEntries)
        : slabCap_(std::clamp<size_t>(slabBytes, kMaxLogPayloadBytes, static_cast<size_t>(UINT32_MAX))),
          metaCap_(maxEntries > 0 ? maxEntries : 1),
          slab_(slabCap_, 0),
          meta_(metaCap_) {}

    uint64_t append(int64_t tsMs, LogDirection dir, const uint8_t *data, size_t len, uint8_t flags = kLogFlagNone) {
        if (!data) len = 0;
        if (len > kMaxLogPayloadBytes) {
            len = kMaxLogPayloadBytes;
            flags |= kLogFlagTruncated;
        }

        std::lock_guard<std::mutex> lk(mu_);

        // Evict oldest entries until both metadata slot and slab space are available.
        while (metaCount_ >= metaCap_ || (metaCount_ > 0 && slabUsed_ + len > slabCap_)) {
            evictOldestLocked();
        }

        const uint32_t writeOff = static_cast<uint32_t>(slabWritePos_);
        if (len > 0) {
            size_t first = std::min(len, slabCap_ - slabWritePos_);
            std::memcpy(slab_.data() + slabWritePos_, data, first);
            if (len > first) {
                std::memcpy(slab_.data(), data + first, len - first);
            }
            slabWritePos_ = (slabWritePos_ + len) % slabCap_;
            slabUsed_ += len;
        }

        const uint64_t seq = ++nextSeq_;
        LogMeta &slot = meta_[metaHead_];
        slot.seq = seq;
        slot.tsMs = tsMs;
        slot.offset = writeOff;
        slot.len = static_cast<uint16_t>(len);
        slot.dir = static_cast<uint8_t>(dir);
        slot.flags = flags;

        metaHead_ = (metaHead_ + 1) % metaCap_;
        ++metaCount_;
        if (metaCount_ == 1) {
            oldestLiveSeq_ = seq;
        }

        if (!filterLower_.empty()) {
            if (matchesFilterLocked(slot, filterLower_)) {
                filteredSeqs_.push_back(seq);
            }
            pruneFilteredLocked();
        }

        return seq;
    }

    uint64_t appendText(int64_t tsMs, LogDirection dir, std::string_view text, uint8_t flags = kLogFlagNone) {
        return append(tsMs, dir, reinterpret_cast<const uint8_t *>(text.data()), text.size(), flags);
    }

    void clear() {
        std::lock_guard<std::mutex> lk(mu_);
        metaHead_ = 0;
        metaTail_ = 0;
        metaCount_ = 0;
        slabWritePos_ = 0;
        slabUsed_ = 0;
        oldestLiveSeq_ = nextSeq_ + 1;
        ++filterGen_;
        filteredSeqs_.clear();
    }

    void setFilter(std::string filterText) {
        std::string lower;
        lower.reserve(filterText.size());
        for (unsigned char c : filterText) {
            lower.push_back(asciiLower(c));
        }

        uint64_t myGen = 0;
        uint64_t scanEndSeq = 0;
        uint64_t scanStartSeq = 0;
        {
            std::lock_guard<std::mutex> lk(mu_);
            if (lower == filterLower_) return;
            filterLower_ = lower;
            filteredSeqs_.clear();
            myGen = ++filterGen_;
            if (filterLower_.empty() || metaCount_ == 0) return;
            scanStartSeq = oldestLiveSeq_;
            scanEndSeq = nextSeq_;
        }

        // Chunked scan releasing mu_ every 4096 entries so IO append() is never starved on 500k logs.
        constexpr uint64_t kChunk = 4096;
        std::vector<uint64_t> matched;
        matched.reserve(256);

        uint64_t cursor = scanStartSeq;
        while (cursor <= scanEndSeq) {
            uint64_t chunkEnd = std::min(scanEndSeq, cursor + kChunk - 1);
            {
                std::lock_guard<std::mutex> lk(mu_);
                if (filterGen_ != myGen) return; // superseded by a newer setFilter() or clear()
                if (cursor < oldestLiveSeq_) cursor = oldestLiveSeq_;
                for (uint64_t seq = cursor; seq <= chunkEnd; ++seq) {
                    const LogMeta *m = findBySeqLocked(seq);
                    if (m && matchesFilterLocked(*m, lower)) {
                        matched.push_back(seq);
                    }
                }
            }
            cursor = std::max(cursor, chunkEnd + 1);
        }

        // Merge chunked historical matches ahead of any newer seqs appended during scan
        std::lock_guard<std::mutex> lk(mu_);
        if (filterGen_ != myGen) return;
        if (!matched.empty()) {
            // Preserve newer entries appended with seq > scanEndSeq while keeping strict ascending order
            std::deque<uint64_t> merged;
            for (uint64_t seq : matched) {
                if (seq >= oldestLiveSeq_) merged.push_back(seq);
            }
            for (uint64_t seq : filteredSeqs_) {
                if (seq > scanEndSeq && seq >= oldestLiveSeq_) merged.push_back(seq);
            }
            filteredSeqs_.swap(merged);
        }
        pruneFilteredLocked();
    }

    std::string filter() const {
        std::lock_guard<std::mutex> lk(mu_);
        return filterLower_;
    }

    uint64_t latestSeq() const {
        std::lock_guard<std::mutex> lk(mu_);
        return nextSeq_;
    }

    uint64_t oldestLiveSeq() const {
        std::lock_guard<std::mutex> lk(mu_);
        return metaCount_ > 0 ? oldestLiveSeq_ : 0;
    }

    size_t totalCount() const {
        std::lock_guard<std::mutex> lk(mu_);
        return metaCount_;
    }

    // Count of visible rows (optionally capped at maxSeq when user pauses log auto-follow).
    size_t visibleCount(uint64_t maxSeq = 0) const {
        std::lock_guard<std::mutex> lk(mu_);
        if (filterLower_.empty()) {
            if (metaCount_ == 0) return 0;
            if (maxSeq == 0 || maxSeq >= nextSeq_) return metaCount_;
            if (maxSeq < oldestLiveSeq_) return 0;
            return static_cast<size_t>(maxSeq - oldestLiveSeq_ + 1);
        }
        if (filteredSeqs_.empty()) return 0;
        if (maxSeq == 0 || maxSeq >= filteredSeqs_.back()) return filteredSeqs_.size();
        auto it = std::upper_bound(filteredSeqs_.begin(), filteredSeqs_.end(), maxSeq);
        return static_cast<size_t>(it - filteredSeqs_.begin());
    }

    // Newest-first row retrieval (row 0 = newest visible entry).
    bool getNewestFirst(size_t rowIndex, LogEntryView &out, uint64_t maxSeq = 0) const {
        std::lock_guard<std::mutex> lk(mu_);
        uint64_t targetSeq = 0;
        if (filterLower_.empty()) {
            if (metaCount_ == 0) return false;
            uint64_t topSeq = (maxSeq == 0 || maxSeq >= nextSeq_) ? nextSeq_ : maxSeq;
            if (topSeq < oldestLiveSeq_) return false;
            uint64_t avail = topSeq - oldestLiveSeq_ + 1;
            if (rowIndex >= avail) return false;
            targetSeq = topSeq - rowIndex;
        } else {
            size_t vis = filteredSeqs_.size();
            if (vis == 0) return false;
            if (maxSeq > 0 && maxSeq < filteredSeqs_.back()) {
                auto it = std::upper_bound(filteredSeqs_.begin(), filteredSeqs_.end(), maxSeq);
                vis = static_cast<size_t>(it - filteredSeqs_.begin());
            }
            if (rowIndex >= vis) return false;
            targetSeq = filteredSeqs_[vis - 1 - rowIndex];
        }

        const LogMeta *m = findBySeqLocked(targetSeq);
        if (!m) return false;
        out.seq = m->seq;
        out.tsMs = m->tsMs;
        out.dir = static_cast<LogDirection>(m->dir);
        out.flags = m->flags;
        readPayloadLocked(*m, out.payload);
        return true;
    }

    // Exports all currently visible rows (oldest -> newest) for file saving.
    void copyAllOldestFirst(std::vector<LogEntryView> &out, uint64_t maxSeq = 0) const {
        std::lock_guard<std::mutex> lk(mu_);
        out.clear();
        if (filterLower_.empty()) {
            for (size_t i = 0; i < metaCount_; ++i) {
                const LogMeta &m = meta_[(metaTail_ + i) % metaCap_];
                if (maxSeq > 0 && m.seq > maxSeq) break;
                LogEntryView v;
                v.seq = m.seq;
                v.tsMs = m.tsMs;
                v.dir = static_cast<LogDirection>(m.dir);
                v.flags = m.flags;
                readPayloadLocked(m, v.payload);
                out.push_back(std::move(v));
            }
        } else {
            for (uint64_t seq : filteredSeqs_) {
                if (maxSeq > 0 && seq > maxSeq) break;
                const LogMeta *m = findBySeqLocked(seq);
                if (!m) continue;
                LogEntryView v;
                v.seq = m->seq;
                v.tsMs = m->tsMs;
                v.dir = static_cast<LogDirection>(m->dir);
                v.flags = m->flags;
                readPayloadLocked(*m, v.payload);
                out.push_back(std::move(v));
            }
        }
    }

    static const char *directionLabel(LogDirection d) noexcept {
        switch (d) {
        case LogDirection::Rx: return "RX";
        case LogDirection::Tx: return "TX";
        case LogDirection::Info: return "INFO";
        case LogDirection::Error: return "ERR";
        }
        return "?";
    }

    // Lazy payload formatter called only for visible virtual ListView rows.
    static std::string formatPayload(const uint8_t *data, size_t len, LogDisplayMode mode) {
        static constexpr char kHex[] = "0123456789ABCDEF";
        if (!data || len == 0) return {};
        std::string out;
        if (mode == LogDisplayMode::Hex) {
            out.reserve(len * 3);
            for (size_t i = 0; i < len; ++i) {
                if (i > 0) out.push_back(' ');
                out.push_back(kHex[(data[i] >> 4) & 0x0F]);
                out.push_back(kHex[data[i] & 0x0F]);
            }
            return out;
        }
        if (mode == LogDisplayMode::Ascii) {
            out.reserve(len);
            for (size_t i = 0; i < len; ++i) {
                uint8_t b = data[i];
                if (b >= 0x20 && b <= 0x7E) {
                    out.push_back(static_cast<char>(b));
                } else if (b == '\t') {
                    out.push_back(' ');
                } else if (b != '\r' && b != '\n') {
                    out.push_back('.');
                }
            }
            return out;
        }
        // Mixed: printable ASCII kept, non-printable rendered as \xHH
        out.reserve(len * 2);
        for (size_t i = 0; i < len; ++i) {
            uint8_t b = data[i];
            if (b >= 0x20 && b <= 0x7E) {
                out.push_back(static_cast<char>(b));
            } else {
                out.push_back('\\');
                out.push_back('x');
                out.push_back(kHex[(b >> 4) & 0x0F]);
                out.push_back(kHex[b & 0x0F]);
            }
        }
        return out;
    }

private:
    void evictOldestLocked() noexcept {
        if (metaCount_ == 0) return;
        const LogMeta &old = meta_[metaTail_];
        slabUsed_ = (slabUsed_ >= old.len) ? (slabUsed_ - old.len) : 0;
        metaTail_ = (metaTail_ + 1) % metaCap_;
        --metaCount_;
        if (metaCount_ > 0) {
            oldestLiveSeq_ = meta_[metaTail_].seq;
        } else {
            oldestLiveSeq_ = nextSeq_ + 1;
        }
    }

    void pruneFilteredLocked() noexcept {
        while (!filteredSeqs_.empty() && filteredSeqs_.front() < oldestLiveSeq_) {
            filteredSeqs_.pop_front();
        }
    }

    const LogMeta *findBySeqLocked(uint64_t seq) const noexcept {
        if (metaCount_ == 0 || seq < oldestLiveSeq_ || seq > nextSeq_) return nullptr;
        uint64_t delta = seq - oldestLiveSeq_;
        if (delta >= metaCount_) return nullptr;
        const LogMeta &m = meta_[(metaTail_ + static_cast<size_t>(delta)) % metaCap_];
        return (m.seq == seq) ? &m : nullptr;
    }

    void readPayloadLocked(const LogMeta &m, std::vector<uint8_t> &out) const {
        out.resize(m.len);
        if (m.len == 0) return;
        size_t first = std::min<size_t>(m.len, slabCap_ - m.offset);
        std::memcpy(out.data(), slab_.data() + m.offset, first);
        if (m.len > first) {
            std::memcpy(out.data() + first, slab_.data(), m.len - first);
        }
    }

    static char asciiLower(unsigned char c) noexcept {
        return (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : static_cast<char>(c);
    }

    static bool containsSubstr(const char *hay, size_t hayLen, const std::string &needle) noexcept {
        if (needle.empty()) return true;
        if (hayLen < needle.size()) return false;
        const size_t nLen = needle.size();
        const char first = needle[0];
        for (size_t i = 0; i + nLen <= hayLen; ++i) {
            if (hay[i] == first && std::memcmp(hay + i, needle.data(), nLen) == 0) {
                return true;
            }
        }
        return false;
    }

    // Zero-heap-allocation filter match using stack buffers and locale-independent ASCII lowering.
    bool matchesFilterLocked(const LogMeta &m, const std::string &needleLower) const noexcept {
        if (needleLower.empty()) return true;

        // 1. Direction label
        const char *dirLbl = directionLabel(static_cast<LogDirection>(m.dir));
        char dirLow[8];
        size_t dirLen = 0;
        for (; dirLbl[dirLen] && dirLen < sizeof(dirLow); ++dirLen) {
            dirLow[dirLen] = asciiLower(static_cast<unsigned char>(dirLbl[dirLen]));
        }
        if (containsSubstr(dirLow, dirLen, needleLower)) return true;

        if (m.len == 0) return false;
        const size_t len = std::min<size_t>(m.len, kMaxLogPayloadBytes);
        uint8_t raw[kMaxLogPayloadBytes];
        size_t first = std::min(len, slabCap_ - m.offset);
        std::memcpy(raw, slab_.data() + m.offset, first);
        if (len > first) {
            std::memcpy(raw + first, slab_.data(), len - first);
        }

        // 2. ASCII view
        char ascii[kMaxLogPayloadBytes];
        for (size_t i = 0; i < len; ++i) {
            uint8_t b = raw[i];
            ascii[i] = (b >= 0x20 && b <= 0x7E) ? asciiLower(b) : ' ';
        }
        if (containsSubstr(ascii, len, needleLower)) return true;

        // 3. Space-separated lowercase HEX view (stack buffer, zero heap allocation)
        static constexpr char kHexLow[] = "0123456789abcdef";
        char hex[kMaxLogPayloadBytes * 3];
        size_t hexLen = 0;
        for (size_t i = 0; i < len; ++i) {
            if (i > 0) hex[hexLen++] = ' ';
            hex[hexLen++] = kHexLow[(raw[i] >> 4) & 0x0F];
            hex[hexLen++] = kHexLow[raw[i] & 0x0F];
        }
        return containsSubstr(hex, hexLen, needleLower);
    }

    size_t slabCap_;
    size_t metaCap_;
    mutable std::mutex mu_;
    std::vector<uint8_t> slab_;
    std::vector<LogMeta> meta_;
    size_t metaHead_ = 0;
    size_t metaTail_ = 0;
    size_t metaCount_ = 0;
    size_t slabWritePos_ = 0;
    size_t slabUsed_ = 0;
    uint64_t nextSeq_ = 0;
    uint64_t oldestLiveSeq_ = 1;
    uint64_t filterGen_ = 0;
    std::string filterLower_;
    std::deque<uint64_t> filteredSeqs_;
};

} // namespace lazplot
