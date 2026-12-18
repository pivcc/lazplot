#include "core/CsvRecorder.hpp"
#include "core/FloatFormat.hpp"
#include "core/PathUtil.hpp"

#include <algorithm>
#include <chrono>
#include <cstdio>

namespace lazplot {

CsvRecorder::~CsvRecorder() {
    stop();
}

std::string CsvRecorder::escapeCsvCell(const std::string &s) {
    bool needsQuote = false;
    for (char c : s) {
        if (c == ',' || c == '"' || c == '\r' || c == '\n') {
            needsQuote = true;
            break;
        }
    }
    if (!needsQuote) return s;
    std::string out;
    out.reserve(s.size() + 4);
    out.push_back('"');
    for (char c : s) {
        if (c == '"') out.push_back('"');
        out.push_back(c);
    }
    out.push_back('"');
    return out;
}

std::string CsvRecorder::buildHeaderLine(const std::vector<std::string> &names, size_t colCount) {
    size_t n = std::clamp<size_t>(colCount, 1, kMaxChannels);
    std::string hdr = "timestamp_ms";
    for (size_t i = 0; i < n; ++i) {
        std::string nm = (i < names.size() && !names[i].empty())
                             ? names[i]
                             : ("CH" + std::to_string(i + 1));
        hdr.push_back(',');
        hdr += escapeCsvCell(nm);
    }
    hdr.push_back('\n');
    return hdr;
}

bool CsvRecorder::start(const std::string &filePath, const std::vector<std::string> &channelNames, std::string *errOut) {
    stop();

    auto fsPath = pathutil::utf8ToPath(filePath);
    std::ofstream ofs(fsPath, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) {
        std::string msg = "Failed to open CSV file for writing: " + filePath;
        {
            std::lock_guard<std::mutex> lk(mu_);
            lastError_ = msg;
        }
        if (errOut) *errOut = msg;
        return false;
    }

    bool headerWritten = false;
    size_t fixedCols = 0;
    if (!channelNames.empty()) {
        fixedCols = std::min(channelNames.size(), kMaxChannels);
        std::string hdr = buildHeaderLine(channelNames, fixedCols);
        ofs.write(hdr.data(), static_cast<std::streamsize>(hdr.size()));
        ofs.flush();
        if (!ofs.good()) {
            std::string msg = "Failed to write CSV header: " + filePath;
            {
                std::lock_guard<std::mutex> lk(mu_);
                lastError_ = msg;
            }
            if (errOut) *errOut = msg;
            return false;
        }
        headerWritten = true;
    }

    {
        std::lock_guard<std::mutex> lk(mu_);
        filePath_ = filePath;
        headerNames_ = channelNames;
        lastError_.clear();
        pending_.clear();
        pending_.reserve(4096);
        stopRequested_ = false;
    }
    writtenRecords_.store(0, std::memory_order_relaxed);
    droppedRecords_.store(0, std::memory_order_relaxed);
    recording_.store(true, std::memory_order_release);

    try {
        thread_ = std::thread(&CsvRecorder::writerLoop, this, std::move(ofs), headerWritten, fixedCols);
    } catch (const std::exception &ex) {
        {
            std::lock_guard<std::mutex> lk(mu_);
            stopRequested_ = true;
            lastError_ = std::string("Failed to launch CSV writer thread: ") + ex.what();
        }
        recording_.store(false, std::memory_order_release);
        if (errOut) *errOut = lastError();
        return false;
    }
    return true;
}

void CsvRecorder::stop() {
    {
        std::lock_guard<std::mutex> lk(mu_);
        stopRequested_ = true;
    }
    recording_.store(false, std::memory_order_release);
    cv_.notify_all();
    if (thread_.joinable()) {
        thread_.join();
    }
}

void CsvRecorder::updateChannelNames(const std::vector<std::string> &names) {
    std::lock_guard<std::mutex> lk(mu_);
    headerNames_ = names;
}

void CsvRecorder::enqueueBatch(const SampleFrame *frames, size_t count) {
    if (!frames || count == 0 || !recording_.load(std::memory_order_acquire)) return;
    bool notify = false;
    {
        std::lock_guard<std::mutex> lk(mu_);
        if (stopRequested_) {
            return;
        }
        size_t avail = (pending_.size() < kMaxCsvQueueRecords) ? (kMaxCsvQueueRecords - pending_.size()) : 0;
        size_t take = std::min(count, avail);
        if (take > 0) {
            pending_.insert(pending_.end(), frames, frames + take);
            notify = true;
        }
        if (count > take) {
            droppedRecords_.fetch_add(count - take, std::memory_order_relaxed);
        }
    }
    if (notify) {
        cv_.notify_one();
    }
}

std::string CsvRecorder::filePath() const {
    std::lock_guard<std::mutex> lk(mu_);
    return filePath_;
}

std::string CsvRecorder::lastError() const {
    std::lock_guard<std::mutex> lk(mu_);
    return lastError_;
}

void CsvRecorder::writerLoop(std::ofstream ofs, bool headerWritten, size_t fixedColCount) {
    std::vector<SampleFrame> batch;
    batch.reserve(4096);
    std::string outBuf;
    outBuf.reserve(131072);

    constexpr size_t kFlushBytes = 64u * 1024u;
    auto lastFlush = std::chrono::steady_clock::now();
    size_t bytesSinceFlush = 0;
    char numBuf[64];

    while (true) {
        batch.clear();
        bool stopping = false;
        std::vector<std::string> currentNames;
        {
            std::unique_lock<std::mutex> lk(mu_);
            cv_.wait_for(lk, std::chrono::milliseconds(250), [&]() {
                return stopRequested_ || !pending_.empty();
            });
            stopping = stopRequested_;
            batch.swap(pending_);
            if (!headerWritten && !batch.empty()) {
                currentNames = headerNames_;
            }
        }

        if (!batch.empty()) {
            outBuf.clear();
            if (!headerWritten) {
                if (!currentNames.empty()) {
                    fixedColCount = std::min(currentNames.size(), kMaxChannels);
                } else {
                    fixedColCount = std::min<size_t>(batch.front().channelCount, kMaxChannels);
                }
                if (fixedColCount == 0) fixedColCount = 1;
                outBuf += buildHeaderLine(currentNames, fixedColCount);
                headerWritten = true;
            }

            for (const auto &f : batch) {
                int tn = std::snprintf(numBuf, sizeof(numBuf), "%lld", static_cast<long long>(f.timestampMs));
                if (tn > 0) outBuf.append(numBuf, static_cast<size_t>(tn));

                // Strict non-ragged column count matching the written CSV header
                const size_t availCh = std::min<size_t>(f.channelCount, kMaxChannels);
                for (size_t c = 0; c < fixedColCount; ++c) {
                    outBuf.push_back(',');
                    if (c < availCh) {
                        size_t vn = floatfmt::formatDoubleTo(f.values[c], numBuf, sizeof(numBuf), 6);
                        outBuf.append(numBuf, vn);
                    }
                }
                outBuf.push_back('\n');
            }

            ofs.write(outBuf.data(), static_cast<std::streamsize>(outBuf.size()));
            bytesSinceFlush += outBuf.size();
            if (!ofs.good()) {
                std::lock_guard<std::mutex> lk(mu_);
                lastError_ = "Disk write error while recording CSV";
                stopRequested_ = true;
                droppedRecords_.fetch_add(pending_.size() + batch.size(), std::memory_order_relaxed);
                pending_.clear();
                recording_.store(false, std::memory_order_release);
                break;
            }
            writtenRecords_.fetch_add(batch.size(), std::memory_order_relaxed);
        }

        auto now = std::chrono::steady_clock::now();
        bool timeToFlush = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastFlush).count() >= 1000;
        if (bytesSinceFlush >= kFlushBytes || (bytesSinceFlush > 0 && (timeToFlush || stopping))) {
            ofs.flush();
            if (!ofs.good()) {
                std::lock_guard<std::mutex> lk(mu_);
                lastError_ = "Disk flush error while recording CSV";
                stopRequested_ = true;
                droppedRecords_.fetch_add(pending_.size(), std::memory_order_relaxed);
                pending_.clear();
                recording_.store(false, std::memory_order_release);
                break;
            }
            bytesSinceFlush = 0;
            lastFlush = now;
        }

        if (stopping && batch.empty()) {
            break;
        }
    }

    ofs.flush();
    ofs.close();
    if (!ofs.good()) {
        std::lock_guard<std::mutex> lk(mu_);
        if (lastError_.empty()) {
            lastError_ = "Disk flush/close error while finalizing CSV";
        }
    }
    recording_.store(false, std::memory_order_release);
}

} // namespace lazplot
