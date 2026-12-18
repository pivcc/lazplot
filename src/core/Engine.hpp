#pragma once

#include "core/AppConfig.hpp"
#include "core/ChannelStore.hpp"
#include "core/CsvRecorder.hpp"
#include "core/LogStore.hpp"
#include "parser/IParser.hpp"
#include "transport/ITransport.hpp"

#include <atomic>
#include <cstdint>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace lazplot {

struct EngineStats {
    bool connected = false;
    uint64_t totalRxBytes = 0;
    uint64_t totalTxBytes = 0;
    uint64_t validFrames = 0;
    uint64_t badFrames = 0;
    uint64_t checksumErrors = 0;
    double samplesPerSec = 0.0;
    double bytesPerSec = 0.0;
    uint64_t csvWritten = 0;
    uint64_t csvDropped = 0;
};

// Top-level headless acquisition engine: Transport -> Parser -> ChannelStore + LogStore + CsvRecorder.
// Zero GUI dependencies; safe to unit-test independently and drive from any UI front-end.
class Engine {
public:
    using StatusCallback = std::function<void(bool connected, const std::string &message)>;

    explicit Engine(size_t channelCapacity = kChannelCapacity,
                    size_t logSlabBytes = kDefaultLogSlabBytes,
                    size_t logMaxEntries = kDefaultLogMaxEntries);
    ~Engine();

    Engine(const Engine &) = delete;
    Engine &operator=(const Engine &) = delete;

    void setStatusCallback(StatusCallback cb);

    // Starts acquisition using an explicit Transport + Parser (ideal for testing & M2 transports).
    bool start(std::unique_ptr<ITransport> transport,
               std::unique_ptr<IParser> parser,
               std::string *errOut = nullptr,
               bool autoReconnect = false);

    // Convenience helper to start with DemoTransport + parser built from AppConfig.
    bool startDemo(const AppConfig &cfg, std::string *errOut = nullptr);

    // Starts acquisition using the source & parser specified in AppConfig (Demo/Serial/TCP/UDP).
    bool startFromConfig(const AppConfig &cfg, std::string *errOut = nullptr);

    // Stops IO thread cleanly (wakes transport via close() and joins thread).
    void stop();

    // Stops both IO and CSV recorder (used on application shutdown).
    void shutdown();

    bool isRunning() const noexcept { return running_.load(std::memory_order_acquire); }

    // Feeds synthetic raw bytes directly through the given parser into ChannelStore/LogStore/CsvRecorder
    // (used by --inspect deterministic screenshot mode & offline replay).
    void injectBytes(IParser &parser, const uint8_t *data, size_t len, int64_t tsMs = 0);

    // Thread-safe TX helpers (logs transmitted bytes into LogStore as LogDirection::Tx).
    bool sendBytes(const uint8_t *data, size_t len, std::string *errOut = nullptr, bool isBinary = false);
    bool sendCommand(const CommandSlot &cmd, std::string *errOut = nullptr);

    // CSV recording controls (independent of pause/freeze).
    bool startRecording(const std::string &filePath, std::string *errOut = nullptr);
    void stopRecording();
    bool isRecording() const noexcept { return recorder_.isRecording(); }

    void clearData();

    ChannelStore &channels() noexcept { return channels_; }
    const ChannelStore &channels() const noexcept { return channels_; }
    LogStore &logs() noexcept { return logs_; }
    const LogStore &logs() const noexcept { return logs_; }
    CsvRecorder &recorder() noexcept { return recorder_; }
    const CsvRecorder &recorder() const noexcept { return recorder_; }

    EngineStats stats() const;
    std::string transportDescription() const;

    static int64_t nowMs() noexcept;

private:
    bool stopLocked();
    void signalActiveSessionStop();
    void ioLoop(std::shared_ptr<ITransport> tr,
                std::shared_ptr<IParser> parser,
                std::shared_ptr<std::atomic<bool>> sessionStop,
                bool autoReconnect);
    void notifyStatus(bool connected, const std::string &msg);

    ChannelStore channels_;
    LogStore logs_;
    CsvRecorder recorder_;

    mutable std::mutex lifecycleMu_;
    mutable std::mutex transportMu_;
    std::shared_ptr<ITransport> transport_;
    std::shared_ptr<IParser> parser_;
    std::shared_ptr<std::atomic<bool>> activeSessionStop_;
    std::string transportDesc_;

    mutable std::mutex statusCbMu_;
    StatusCallback statusCb_;

    std::atomic<bool> running_{false};
    std::thread ioThread_;

    mutable std::mutex statsMu_;
    EngineStats stats_{};
};

} // namespace lazplot
