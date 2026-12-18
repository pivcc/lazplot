#pragma once

#include "core/ChannelStore.hpp"

#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <fstream>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lazplot {

constexpr size_t kMaxCsvQueueRecords = 100000;

// Asynchronous background CSV writer.
// Opens the file once in start() (UTF-8 path safe on Windows), formats rows with C-locale '.',
// enforces a strict non-ragged column count matching the written header, and flushes every 64 KB or 1 s.
class CsvRecorder {
public:
    CsvRecorder() = default;
    ~CsvRecorder();

    CsvRecorder(const CsvRecorder &) = delete;
    CsvRecorder &operator=(const CsvRecorder &) = delete;

    // If channelNames is non-empty, writes the header immediately and fixes column count to channelNames.size().
    // If channelNames is empty, defers header writing until the first frame arrives so column count matches actual data.
    bool start(const std::string &filePath, const std::vector<std::string> &channelNames, std::string *errOut = nullptr);
    void stop();

    void enqueueBatch(const SampleFrame *frames, size_t count);
    void enqueue(const SampleFrame &frame) { enqueueBatch(&frame, 1); }

    // Updates deferred channel names if header has not yet been written.
    void updateChannelNames(const std::vector<std::string> &names);

    bool isRecording() const noexcept { return recording_.load(std::memory_order_acquire); }
    uint64_t writtenRecords() const noexcept { return writtenRecords_.load(std::memory_order_relaxed); }
    uint64_t droppedRecords() const noexcept { return droppedRecords_.load(std::memory_order_relaxed); }
    std::string filePath() const;
    std::string lastError() const;

private:
    void writerLoop(std::ofstream ofs, bool headerAlreadyWritten, size_t fixedColCount);
    static std::string buildHeaderLine(const std::vector<std::string> &names, size_t colCount);
    static std::string escapeCsvCell(const std::string &s);

    mutable std::mutex mu_;
    std::condition_variable cv_;
    std::vector<SampleFrame> pending_;
    std::string filePath_;
    std::vector<std::string> headerNames_;
    std::string lastError_;

    std::atomic<bool> recording_{false};
    bool stopRequested_ = false;
    std::atomic<uint64_t> writtenRecords_{0};
    std::atomic<uint64_t> droppedRecords_{0};
    std::thread thread_;
};

} // namespace lazplot
