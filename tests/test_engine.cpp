#include "core/AppConfig.hpp"
#include "core/Engine.hpp"
#include "core/FloatFormat.hpp"
#include "core/PathUtil.hpp"

#include <atomic>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <string>
#include <thread>
#ifdef _WIN32
#include <process.h>
#else
#include <unistd.h>
#endif

using namespace lazplot;

namespace {

int gFailures = 0;

std::string processTag() {
#ifdef _WIN32
    return std::to_string(_getpid());
#else
    return std::to_string(getpid());
#endif
}

void check(bool cond, const char *expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL [test_engine.cpp:%d]: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void testDemoAllWireFormatsAndQuickStop() {
    const ParserKind formats[] = {ParserKind::Ascii, ParserKind::Binary, ParserKind::Framed};

    for (ParserKind fmt : formats) {
        Engine engine(4096, 1024 * 1024, 10000);
        AppConfig cfg;
        cfg.source = SourceKind::Demo;
        cfg.demoChannels = 6;
        cfg.demoSampleRateHz = 2000;
        cfg.demoWaveform = (fmt == ParserKind::Ascii) ? 0 : (fmt == ParserKind::Binary ? 1 : 3);
        cfg.parser = fmt;
        cfg.binaryType = BinaryValueType::Float32;
        cfg.binaryChannels = 2; // intentionally != demoChannels to verify Engine::startDemo() sync!
        cfg.framedHeaderHex = "AA 55";
        cfg.framedLengthMode = FrameLengthMode::Fixed;
        cfg.framedChecksum = FrameChecksumKind::Crc8Maxim;

        std::string err;
        CHECK(engine.startDemo(cfg, &err));
        auto waitDeadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(2000);
        while (engine.channels().size() < 60 && std::chrono::steady_clock::now() < waitDeadline) {
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        // Test command TX while running
        CommandSlot asciiCmd{"Ping", "PING", false, LineEndingKind::CRLF};
        CommandSlot hexCmd{"Sync", "AA 55 01", true, LineEndingKind::None};
        CHECK(engine.sendCommand(asciiCmd));
        CHECK(engine.sendCommand(hexCmd));

        auto t0 = std::chrono::steady_clock::now();
        engine.stop();
        auto stopMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
        CHECK(stopMs < 200); // wake-up should be < 30 ms in practice

        auto st = engine.stats();
        CHECK(!st.connected);
        CHECK(st.validFrames >= 50);
        CHECK(st.badFrames == 0);
        CHECK(st.checksumErrors == 0);
        CHECK(st.totalTxBytes == 9); // "PING\r\n" (6) + 3 hex bytes
        CHECK(engine.channels().activeChannels() == 6);
        CHECK(engine.channels().size() >= 50);
        // BinaryParser coalesces raw RX packets into ~64-byte log entries (~2.6 frames/entry for 6x float32)
        CHECK(engine.logs().totalCount() >= (fmt == ParserKind::Binary ? 15u : 50u));
    }
}

void testDeterministicBurstAndCsvRecorder() {
    namespace fs = std::filesystem;
    std::string tmpDirUtf8 = pathutil::pathToUtf8(fs::temp_directory_path());
    std::string tmpCsvUtf8 = pathutil::pathToUtf8(
        pathutil::utf8ToPath(tmpDirUtf8) / pathutil::utf8ToPath("lazplot_测试_recording_" + processTag() + ".csv"));
    std::error_code ec;
    fs::remove(pathutil::utf8ToPath(tmpCsvUtf8), ec);

    Engine engine(4096, 1024 * 1024, 10000);
    AppConfig cfg;
    cfg.parser = ParserKind::Ascii;
    cfg.demoChannels = 3;
    cfg.demoSampleRateHz = 500;
    cfg.asciiHeaderNames = true;

    DemoConfig dc;
    dc.channels = 3;
    dc.sampleRateHz = 500;
    dc.outputFormat = ParserKind::Ascii;
    dc.emitHeaderLine = true;

    auto bytes = generateDemoBurstBytes(dc, 250);
    auto parser = createParserFromConfig(cfg);

    // Start recording BEFORE injecting frames (header deferred until first frame arrives)
    std::string err;
    CHECK(engine.startRecording(tmpCsvUtf8, &err));
    engine.injectBytes(*parser, bytes.data(), bytes.size(), 1700000000000LL);
    // Also inject a 5-channel frame mid-recording to verify strict non-ragged CSV column count (stays 4 columns)
    const std::string extra = "1,2,3,4,5\n";
    engine.injectBytes(*parser, reinterpret_cast<const uint8_t *>(extra.data()), extra.size(), 1700000001000LL);
    engine.stopRecording();

    auto st = engine.stats();
    CHECK(st.validFrames == 251);
    CHECK(st.csvWritten == 251);
    CHECK(st.csvDropped == 0);
    CHECK(engine.channels().channelMeta()[0].name == "Voltage_V");

    // Verify CSV content (UTF-8 filename, deferred named header, 251 uniform 4-column rows, C-locale '.' decimal)
    std::ifstream ifs(pathutil::utf8ToPath(tmpCsvUtf8));
    CHECK(ifs.is_open());
    std::string line;
    size_t lineCount = 0;
    bool foundDecimalDot = false;
    while (std::getline(ifs, line)) {
        size_t commas = 0;
        for (char c : line) if (c == ',') ++commas;
        CHECK(commas == 3); // timestamp_ms + 3 channels = strictly 3 commas (never ragged!)
        if (lineCount == 0) {
            CHECK(line == "timestamp_ms,Voltage_V,Current_A,Temp_C");
        } else if (line.find('.') != std::string::npos) {
            foundDecimalDot = true;
        }
        ++lineCount;
    }
    CHECK(lineCount == 252);
    CHECK(foundDecimalDot);
    fs::remove(pathutil::utf8ToPath(tmpCsvUtf8), ec);
}

void testAppConfigRoundtripAndPortable() {
    namespace fs = std::filesystem;
    std::string tmpDirUtf8 = pathutil::pathToUtf8(fs::temp_directory_path());
    std::string tmpIniUtf8 = pathutil::pathToUtf8(
        pathutil::utf8ToPath(tmpDirUtf8) / pathutil::utf8ToPath("lazplot_测试_cfg_" + processTag() + ".ini"));
    std::error_code ec;
    fs::remove(pathutil::utf8ToPath(tmpIniUtf8), ec);

    AppConfig orig;
    orig.source = SourceKind::TcpClient;
    orig.serialPort = "COM12";
    orig.baudRate = 921600;
    orig.netHost = "192.168.1.42";
    orig.netPort = 5020;
    orig.parser = ParserKind::Framed;
    orig.binaryType = BinaryValueType::Int16;
    orig.binaryBigEndian = true;
    orig.binaryChannels = 6;
    orig.framedHeaderHex = "DE AD BE EF";
    orig.framedLengthMode = FrameLengthMode::UInt16LeLen;
    orig.framedChecksum = FrameChecksumKind::Sum8;
    orig.windowSamples = 8000;
    orig.autoScaleY = false;
    orig.yMin = -12.75;
    orig.yMax = 34.125;
    orig.darkMode = true;
    orig.commands[0] = {"Custom", "AT+INFO=1   ", false, LineEndingKind::LF}; // trailing spaces must survive roundtrip!

    CHECK(orig.saveToFile(tmpIniUtf8));

    AppConfig loaded;
    CHECK(loaded.loadFromFile(tmpIniUtf8));
    CHECK(loaded.source == SourceKind::TcpClient);
    CHECK(loaded.serialPort == "COM12");
    CHECK(loaded.baudRate == 921600);
    CHECK(loaded.netHost == "192.168.1.42");
    CHECK(loaded.netPort == 5020);
    CHECK(loaded.parser == ParserKind::Framed);
    CHECK(loaded.binaryType == BinaryValueType::Int16);
    CHECK(loaded.binaryBigEndian == true);
    CHECK(loaded.binaryChannels == 6);
    CHECK(loaded.framedHeaderHex == "DE AD BE EF");
    CHECK(loaded.framedLengthMode == FrameLengthMode::UInt16LeLen);
    CHECK(loaded.framedChecksum == FrameChecksumKind::Sum8);
    CHECK(loaded.windowSamples == 8000);
    CHECK(loaded.autoScaleY == false);
    CHECK(std::fabs(loaded.yMin - (-12.75)) < 1e-6);
    CHECK(std::fabs(loaded.yMax - 34.125) < 1e-6);
    CHECK(loaded.darkMode == true);
    CHECK(loaded.commands[0].name == "Custom" && loaded.commands[0].payload == "AT+INFO=1   " &&
          loaded.commands[0].lineEnding == LineEndingKind::LF);

    // Portable path check
    std::string pPath = AppConfig::resolveConfigPath(true, tmpDirUtf8);
    CHECK(pPath.find("lazplot.ini") != std::string::npos);

    fs::remove(pathutil::utf8ToPath(tmpIniUtf8), ec);
}

void testConcurrentStartStopAndCallbackSafety() {
    Engine engine(1024, 256 * 1024, 2000);
    std::atomic<int> cbCalls{0};
    // Callback intentionally queries engine state (verifies lifecycleMu_ is NOT held during notifyStatus)
    engine.setStatusCallback([&](bool, const std::string &) {
        cbCalls.fetch_add(1, std::memory_order_relaxed);
        (void)engine.isRunning();
        (void)engine.stats();
    });

    AppConfig cfg;
    cfg.source = SourceKind::Demo;
    cfg.demoChannels = 2;
    cfg.demoSampleRateHz = 500;
    cfg.parser = ParserKind::Ascii;

    std::atomic<bool> done{false};
    std::thread starter([&]() {
        for (int i = 0; i < 8; ++i) {
            std::string err;
            engine.startDemo(cfg, &err);
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
        }
        done.store(true, std::memory_order_release);
    });
    std::thread stopper([&]() {
        while (!done.load(std::memory_order_acquire)) {
            engine.stop();
            std::this_thread::sleep_for(std::chrono::milliseconds(3));
        }
    });
    std::thread sender([&]() {
        const uint8_t pkt[] = {'O', 'K', '\n'};
        while (!done.load(std::memory_order_acquire)) {
            std::string err;
            (void)engine.sendBytes(pkt, sizeof(pkt), &err, false);
            std::this_thread::sleep_for(std::chrono::milliseconds(2));
        }
    });

    starter.join();
    stopper.join();
    sender.join();
    engine.stop();
    CHECK(!engine.isRunning());
    CHECK(cbCalls.load() >= 1);

    // Concurrent TcpClientTransport::open() + close() cancellation stress (non-routable TEST-NET-1 192.0.2.1)
    TcpClientConfig tc;
    tc.host = "192.0.2.1";
    tc.port = 9;
    tc.connectTimeoutMs = 3000;
    auto tcp = createTcpClientTransport(tc);
    std::thread canceler([&]() {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        tcp->close();
    });
    auto t0 = std::chrono::steady_clock::now();
    std::string err;
    CHECK(!tcp->open(&err));
    auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now() - t0).count();
    canceler.join();
    CHECK(elapsedMs < 1500);
}

} // namespace

int main() {
    testDemoAllWireFormatsAndQuickStop();
    testDeterministicBurstAndCsvRecorder();
    testAppConfigRoundtripAndPortable();
    testConcurrentStartStopAndCallbackSafety();

    if (gFailures == 0) {
        std::printf("PASS: test_engine (all checks passed)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_engine (%d failures)\n", gFailures);
    return 1;
}
