#include "core/Engine.hpp"

#include <chrono>

namespace lazplot {

Engine::Engine(size_t channelCapacity, size_t logSlabBytes, size_t logMaxEntries)
    : channels_(channelCapacity),
      logs_(logSlabBytes, logMaxEntries) {}

Engine::~Engine() {
    shutdown();
}

int64_t Engine::nowMs() noexcept {
    using namespace std::chrono;
    return duration_cast<milliseconds>(system_clock::now().time_since_epoch()).count();
}

void Engine::setStatusCallback(StatusCallback cb) {
    std::lock_guard<std::mutex> lk(statusCbMu_);
    statusCb_ = std::move(cb);
}

void Engine::notifyStatus(bool connected, const std::string &msg) {
    StatusCallback cb;
    {
        std::lock_guard<std::mutex> lk(statusCbMu_);
        cb = statusCb_;
    }
    if (cb) {
        cb(connected, msg);
    }
}

void Engine::signalActiveSessionStop() {
    std::shared_ptr<ITransport> tr;
    std::shared_ptr<std::atomic<bool>> stopFlag;
    {
        std::lock_guard<std::mutex> lk(transportMu_);
        tr = transport_;
        stopFlag = activeSessionStop_;
    }
    if (stopFlag) {
        stopFlag->store(true, std::memory_order_release);
    }
    if (tr) {
        tr->close();
    }
}

bool Engine::stopLocked() {
    // Signal and close any active session (covers races where another start() published
    // a new session before we acquired lifecycleMu_).
    signalActiveSessionStop();

    if (ioThread_.joinable()) {
        if (ioThread_.get_id() == std::this_thread::get_id()) {
            ioThread_.detach();
        } else {
            ioThread_.join();
        }
    }
    bool wasConnected = running_.exchange(false, std::memory_order_acq_rel);
    {
        std::lock_guard<std::mutex> lk(transportMu_);
        transport_.reset();
        parser_.reset();
        activeSessionStop_.reset();
    }
    {
        std::lock_guard<std::mutex> lk(statsMu_);
        stats_.connected = false;
        stats_.samplesPerSec = 0.0;
        stats_.bytesPerSec = 0.0;
    }
    return wasConnected;
}

bool Engine::start(std::unique_ptr<ITransport> transport,
                   std::unique_ptr<IParser> parser,
                   std::string *errOut,
                   bool autoReconnect) {
    // Phase 1: abort any in-flight open()/read()/write() WITHOUT holding lifecycleMu_
    signalActiveSessionStop();

    std::unique_lock<std::mutex> lc(lifecycleMu_);
    bool prevWasConnected = stopLocked();
    if (prevWasConnected) {
        logs_.appendText(nowMs(), LogDirection::Info, "Disconnected");
    }

    if (!transport || !parser) {
        lc.unlock();
        if (prevWasConnected) {
            notifyStatus(false, "Disconnected");
        }
        if (errOut) *errOut = "Null transport or parser";
        return false;
    }

    auto sessionStop = std::make_shared<std::atomic<bool>>(false);
    std::shared_ptr<ITransport> sharedTr(std::move(transport));
    std::shared_ptr<IParser> sharedParser(std::move(parser));
    sharedParser->reset();

    // Publish transport & session stop token BEFORE calling open() so a concurrent stop()
    // can immediately cancel an in-flight non-blocking TCP connect() without deadlocking.
    {
        std::lock_guard<std::mutex> lk(transportMu_);
        transport_ = sharedTr;
        parser_ = sharedParser;
        activeSessionStop_ = sessionStop;
        transportDesc_ = sharedTr->description();
    }

    std::string openErr;
    bool opened = !sessionStop->load(std::memory_order_acquire) && sharedTr->open(&openErr);
    bool cancelled = sessionStop->load(std::memory_order_acquire);
    if (!opened || cancelled) {
        {
            std::lock_guard<std::mutex> lk(transportMu_);
            if (transport_ == sharedTr) {
                transport_.reset();
                parser_.reset();
                activeSessionStop_.reset();
            }
        }
        sharedTr->close();
        std::string finalErr = !openErr.empty()
                                   ? openErr
                                   : (cancelled ? "Connect cancelled" : "Failed to open transport");
        std::string logDetail = !openErr.empty()
                                    ? openErr
                                    : (cancelled ? "Cancelled" : sharedTr->description());
        lc.unlock();
        if (errOut) *errOut = finalErr;
        logs_.appendText(nowMs(), LogDirection::Error, "Connect failed: " + logDetail);
        notifyStatus(false, finalErr);
        return false;
    }

    std::string desc = sharedTr->description();
    {
        std::lock_guard<std::mutex> lk(transportMu_);
        transportDesc_ = desc;
    }
    {
        std::lock_guard<std::mutex> lk(statsMu_);
        stats_ = {};
        stats_.connected = true;
    }

    running_.store(true, std::memory_order_release);
    try {
        ioThread_ = std::thread(&Engine::ioLoop, this, sharedTr, sharedParser, sessionStop, autoReconnect);
    } catch (const std::exception &ex) {
        running_.store(false, std::memory_order_release);
        sessionStop->store(true, std::memory_order_release);
        {
            std::lock_guard<std::mutex> lk(transportMu_);
            if (transport_ == sharedTr) {
                transport_.reset();
                parser_.reset();
                activeSessionStop_.reset();
            }
        }
        {
            std::lock_guard<std::mutex> lk(statsMu_);
            stats_.connected = false;
        }
        sharedTr->close();
        std::string threadErr = std::string("Failed to start I/O thread: ") + ex.what();
        lc.unlock();
        if (errOut) *errOut = threadErr;
        logs_.appendText(nowMs(), LogDirection::Error, threadErr);
        notifyStatus(false, threadErr);
        return false;
    }

    lc.unlock();
    logs_.appendText(nowMs(), LogDirection::Info, "Connected: " + desc);
    if (!sessionStop->load(std::memory_order_acquire) && running_.load(std::memory_order_acquire)) {
        notifyStatus(true, "Connected: " + desc);
    }
    return true;
}

bool Engine::startDemo(const AppConfig &cfg, std::string *errOut) {
    DemoConfig dc;
    dc.channels = cfg.demoChannels;
    dc.sampleRateHz = cfg.demoSampleRateHz;
    dc.waveform = cfg.demoWaveform;
    dc.outputFormat = cfg.parser;
    dc.binaryType = cfg.binaryType;
    dc.binaryBigEndian = cfg.binaryBigEndian;
    dc.framedHeaderHex = cfg.framedHeaderHex;
    dc.framedLengthMode = cfg.framedLengthMode;
    dc.framedChecksum = cfg.framedChecksum;
    dc.framedChecksumIncludesLen = cfg.framedChecksumIncludesLen;
    dc.emitHeaderLine = cfg.asciiHeaderNames;

    AppConfig parserCfg = cfg;
    parserCfg.binaryChannels = cfg.demoChannels;
    return start(createDemoTransport(dc), createParserFromConfig(parserCfg), errOut, false);
}

bool Engine::startFromConfig(const AppConfig &cfg, std::string *errOut) {
    if (cfg.source == SourceKind::Demo) {
        return startDemo(cfg, errOut);
    }
    bool autoRec = (cfg.source == SourceKind::TcpClient) && cfg.autoReconnect;
    return start(createTransportFromConfig(cfg), createParserFromConfig(cfg), errOut, autoRec);
}

void Engine::stop() {
    // Phase 1: signal stop & abort any in-flight open()/read()/write() WITHOUT holding lifecycleMu_
    signalActiveSessionStop();

    // Phase 2: serialize thread join and resource teardown
    bool wasConnected = false;
    {
        std::lock_guard<std::mutex> lc(lifecycleMu_);
        wasConnected = stopLocked();
    }
    if (wasConnected) {
        logs_.appendText(nowMs(), LogDirection::Info, "Disconnected");
        notifyStatus(false, "Disconnected");
    }
}

void Engine::shutdown() {
    stop();
    recorder_.stop();
}

void Engine::injectBytes(IParser &parser, const uint8_t *data, size_t len, int64_t tsMs) {
    if (!data || len == 0) return;
    if (tsMs == 0) tsMs = nowMs();

    std::vector<SampleFrame> batch;
    batch.reserve(256);

    ParserCallbacks cb;
    cb.onFrame = [&](const SampleFrame &f) {
        batch.push_back(f);
    };
    cb.onLogPacket = [&](int64_t t, const uint8_t *p, size_t n, bool isBin) {
        logs_.append(t, LogDirection::Rx, p, n, isBin ? kLogFlagBinary : kLogFlagNone);
    };
    cb.onHeaderNames = [&](const std::vector<std::string> &names) {
        channels_.setChannelNames(names);
        recorder_.updateChannelNames(names);
    };

    auto beforePs = parser.stats();
    parser.feed(data, len, tsMs, cb);
    if (!batch.empty()) {
        channels_.appendBatch(batch.data(), batch.size());
        recorder_.enqueueBatch(batch.data(), batch.size());
    }

    auto afterPs = parser.stats();
    uint64_t dValid = (afterPs.validFrames >= beforePs.validFrames) ? (afterPs.validFrames - beforePs.validFrames) : afterPs.validFrames;
    uint64_t dBad = (afterPs.badFrames >= beforePs.badFrames) ? (afterPs.badFrames - beforePs.badFrames) : afterPs.badFrames;
    uint64_t dCsum = (afterPs.checksumErrors >= beforePs.checksumErrors) ? (afterPs.checksumErrors - beforePs.checksumErrors) : afterPs.checksumErrors;
    std::lock_guard<std::mutex> lk(statsMu_);
    stats_.totalRxBytes += len;
    stats_.validFrames += dValid;
    stats_.badFrames += dBad;
    stats_.checksumErrors += dCsum;
}

bool Engine::sendBytes(const uint8_t *data, size_t len, std::string *errOut, bool isBinary) {
    if (!data || len == 0) return true;
    std::shared_ptr<ITransport> tr;
    std::shared_ptr<std::atomic<bool>> stopFlag;
    {
        std::lock_guard<std::mutex> lk(transportMu_);
        tr = transport_;
        stopFlag = activeSessionStop_;
    }
    if (!tr || !tr->isOpen()) {
        if (errOut) *errOut = "Not connected";
        return false;
    }

    size_t totalWritten = 0;
    std::string writeErr;
    while (totalWritten < len && (!stopFlag || !stopFlag->load(std::memory_order_acquire))) {
        int w = tr->write(data + totalWritten, len - totalWritten, &writeErr);
        if (w <= 0) {
            if (errOut) *errOut = writeErr.empty() ? "Write failed" : writeErr;
            logs_.appendText(nowMs(), LogDirection::Error, "TX failed: " + (writeErr.empty() ? "short/failed write" : writeErr));
            if (totalWritten > 0) {
                logs_.append(nowMs(), LogDirection::Tx, data, totalWritten, isBinary ? kLogFlagBinary : kLogFlagNone);
                std::lock_guard<std::mutex> lk(statsMu_);
                stats_.totalTxBytes += static_cast<uint64_t>(totalWritten);
            }
            return false;
        }
        totalWritten += static_cast<size_t>(w);
    }

    if (totalWritten > 0) {
        logs_.append(nowMs(), LogDirection::Tx, data, totalWritten, isBinary ? kLogFlagBinary : kLogFlagNone);
        std::lock_guard<std::mutex> lk(statsMu_);
        stats_.totalTxBytes += static_cast<uint64_t>(totalWritten);
    }
    if (totalWritten < len && errOut) {
        *errOut = "Write aborted: disconnecting";
    }
    return totalWritten == len;
}

bool Engine::sendCommand(const CommandSlot &cmd, std::string *errOut) {
    std::vector<uint8_t> bytes;
    if (cmd.isHex) {
        if (!parseHexBytes(cmd.payload, bytes)) {
            if (errOut) *errOut = "Invalid HEX payload: " + cmd.payload;
            return false;
        }
    } else {
        bytes.assign(cmd.payload.begin(), cmd.payload.end());
        if (cmd.lineEnding == LineEndingKind::LF) {
            bytes.push_back('\n');
        } else if (cmd.lineEnding == LineEndingKind::CRLF) {
            bytes.push_back('\r');
            bytes.push_back('\n');
        }
    }
    if (bytes.empty()) return true;
    return sendBytes(bytes.data(), bytes.size(), errOut, cmd.isHex);
}

bool Engine::startRecording(const std::string &filePath, std::string *errOut) {
    size_t act = channels_.activeChannels();
    std::vector<std::string> names;
    if (act > 0) {
        auto meta = channels_.channelMeta();
        names.reserve(act);
        for (size_t i = 0; i < act; ++i) names.push_back(meta[i].name);
    }
    // If act == 0, passing empty names defers CSV header writing until the first frame arrives
    bool ok = recorder_.start(filePath, names, errOut);
    if (ok) {
        logs_.appendText(nowMs(), LogDirection::Info, "CSV recording started: " + filePath);
    }
    return ok;
}

void Engine::stopRecording() {
    bool wasRec = recorder_.isRecording();
    recorder_.stop();
    if (wasRec) {
        uint64_t written = recorder_.writtenRecords();
        logs_.appendText(nowMs(), LogDirection::Info,
                         "CSV recording stopped (" + std::to_string(written) + " rows)");
    }
}

void Engine::clearData() {
    channels_.clear();
    logs_.clear();
}

EngineStats Engine::stats() const {
    EngineStats s;
    {
        std::lock_guard<std::mutex> lk(statsMu_);
        s = stats_;
    }
    s.csvWritten = recorder_.writtenRecords();
    s.csvDropped = recorder_.droppedRecords();
    return s;
}

std::string Engine::transportDescription() const {
    std::lock_guard<std::mutex> lk(transportMu_);
    return transportDesc_;
}

void Engine::ioLoop(std::shared_ptr<ITransport> tr,
                    std::shared_ptr<IParser> parser,
                    std::shared_ptr<std::atomic<bool>> sessionStop,
                    bool autoReconnect) {
    std::vector<uint8_t> readBuf(16384);
    std::vector<SampleFrame> batch;
    batch.reserve(512);

    auto rateWindowStart = std::chrono::steady_clock::now();
    uint64_t windowBytes = 0;
    uint64_t windowSamples = 0;

    ParserCallbacks cb;
    cb.onFrame = [&](const SampleFrame &f) {
        batch.push_back(f);
    };
    cb.onLogPacket = [&](int64_t ts, const uint8_t *p, size_t n, bool isBin) {
        logs_.append(ts, LogDirection::Rx, p, n, isBin ? kLogFlagBinary : kLogFlagNone);
    };
    cb.onHeaderNames = [&](const std::vector<std::string> &names) {
        channels_.setChannelNames(names);
        recorder_.updateChannelNames(names);
    };

    ParserStats prevPs = parser ? parser->stats() : ParserStats{};

    while (sessionStop && !sessionStop->load(std::memory_order_acquire) && tr && parser) {
        std::string readErr;
        int n = tr->read(readBuf.data(), readBuf.size(), 25, &readErr);
        if (n < 0) {
            if (sessionStop->load(std::memory_order_acquire)) break;

            std::string msg = readErr.empty() ? "Connection closed by peer" : readErr;
            logs_.appendText(nowMs(), LogDirection::Error, msg);
            {
                std::lock_guard<std::mutex> lk(statsMu_);
                stats_.connected = false;
                stats_.samplesPerSec = 0.0;
                stats_.bytesPerSec = 0.0;
            }

            if (autoReconnect) {
                notifyStatus(false, "Reconnecting (" + msg + ")...");
                tr->close();

                int backoffMs = 200;
                bool reconnected = false;
                while (!sessionStop->load(std::memory_order_acquire)) {
                    for (int slept = 0; slept < backoffMs && !sessionStop->load(std::memory_order_acquire); slept += 15) {
                        std::this_thread::sleep_for(std::chrono::milliseconds(15));
                    }
                    if (sessionStop->load(std::memory_order_acquire)) break;

                    std::string recErr;
                    if (tr->open(&recErr)) {
                        if (sessionStop->load(std::memory_order_acquire)) {
                            tr->close();
                            break;
                        }
                        parser->reset();
                        prevPs = parser->stats();
                        {
                            std::lock_guard<std::mutex> lk(statsMu_);
                            stats_.connected = true;
                        }
                        logs_.appendText(nowMs(), LogDirection::Info, "Reconnected: " + tr->description());
                        notifyStatus(true, "Reconnected: " + tr->description());
                        reconnected = true;
                        break;
                    }
                    backoffMs = std::min(backoffMs * 2, 2000);
                }
                if (reconnected) {
                    continue;
                }
            }

            if (sessionStop->load(std::memory_order_acquire)) break;
            running_.store(false, std::memory_order_release);
            notifyStatus(false, msg);
            break;
        }

        if (n > 0) {
            batch.clear();
            parser->feed(readBuf.data(), static_cast<size_t>(n), nowMs(), cb);

            if (!batch.empty()) {
                channels_.appendBatch(batch.data(), batch.size());
                recorder_.enqueueBatch(batch.data(), batch.size());
            }

            windowBytes += static_cast<uint64_t>(n);
            windowSamples += static_cast<uint64_t>(batch.size());

            auto curPs = parser->stats();
            uint64_t dValid = (curPs.validFrames >= prevPs.validFrames) ? (curPs.validFrames - prevPs.validFrames) : curPs.validFrames;
            uint64_t dBad = (curPs.badFrames >= prevPs.badFrames) ? (curPs.badFrames - prevPs.badFrames) : curPs.badFrames;
            uint64_t dCsum = (curPs.checksumErrors >= prevPs.checksumErrors) ? (curPs.checksumErrors - prevPs.checksumErrors) : curPs.checksumErrors;
            prevPs = curPs;

            std::lock_guard<std::mutex> lk(statsMu_);
            stats_.totalRxBytes += static_cast<uint64_t>(n);
            stats_.validFrames += dValid;
            stats_.badFrames += dBad;
            stats_.checksumErrors += dCsum;
        }

        auto now = std::chrono::steady_clock::now();
        double dt = std::chrono::duration<double>(now - rateWindowStart).count();
        if (dt >= 0.5) {
            std::lock_guard<std::mutex> lk(statsMu_);
            stats_.bytesPerSec = static_cast<double>(windowBytes) / dt;
            stats_.samplesPerSec = static_cast<double>(windowSamples) / dt;
            windowBytes = 0;
            windowSamples = 0;
            rateWindowStart = now;
        }
    }
}

} // namespace lazplot
