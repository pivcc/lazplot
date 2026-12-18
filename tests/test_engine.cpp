#include "core/AppConfig.hpp"
#include "core/Engine.hpp"
#include "core/FloatFormat.hpp"
#include "core/I18n.hpp"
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
    orig.language = "ja";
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
    CHECK(loaded.language == "ja");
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

void testI18nAllBuiltInLanguagesAndExternalIni() {
    namespace fs = std::filesystem;
    I18n i18n;
    CHECK(i18n.languages().size() == 9);

    // Every StrId key must roundtrip and every built-in language must provide 100% non-empty entries
    for (size_t k = 0; k < kStrIdCount; ++k) {
        StrId id = static_cast<StrId>(k);
        const char *key = I18n::keyOf(id);
        CHECK(key != nullptr && key[0] != '\0');
        StrId parsed{};
        CHECK(I18n::parseKey(key, parsed) && parsed == id);
    }

    const char *expectedCodes[] = {"en", "zh-CN", "zh-TW", "ja", "ko", "de", "fr", "es", "ru"};
    i18n.setLanguage("en");
    for (size_t li = 0; li < 9; ++li) {
        CHECK(i18n.setLanguage(expectedCodes[li]) == expectedCodes[li]);
        size_t packIdx = i18n.currentIndex();
        for (size_t k = 0; k < kStrIdCount; ++k) {
            StrId id = static_cast<StrId>(k);
            // Verify EVERY built-in language defines its OWN non-empty string (not masked by English fallback)
            CHECK(i18n.hasOwnTranslation(packIdx, id));
        }
    }

    // Verify {0} / {1} placeholder parity across all 9 built-in languages against English baseline
    i18n.setLanguage("en");
    std::vector<bool> hasArg0(kStrIdCount, false);
    std::vector<bool> hasArg1(kStrIdCount, false);
    for (size_t k = 0; k < kStrIdCount; ++k) {
        const std::string &enStr = i18n.tr(static_cast<StrId>(k));
        hasArg0[k] = (enStr.find("{0}") != std::string::npos);
        hasArg1[k] = (enStr.find("{1}") != std::string::npos);
    }
    for (const char *code : expectedCodes) {
        i18n.setLanguage(code);
        for (size_t k = 0; k < kStrIdCount; ++k) {
            const std::string &s = i18n.tr(static_cast<StrId>(k));
            CHECK((s.find("{0}") != std::string::npos) == hasArg0[k]);
            CHECK((s.find("{1}") != std::string::npos) == hasArg1[k]);
        }
    }

    // Locale normalization, Chinese exact/fallback mapping, and LANGUAGE colon-list preference resolution
    CHECK(i18n.resolveLanguageCode("zh_CN.UTF-8") == "zh-CN");
    CHECK(i18n.resolveLanguageCode("zh-Hans-SG") == "zh-CN");
    CHECK(i18n.resolveLanguageCode("zh_TW.UTF-8") == "zh-TW");
    CHECK(i18n.resolveLanguageCode("zh-Hant-HK") == "zh-TW");
    CHECK(i18n.resolveLanguageCode("zha") == "en"); // 3-letter Zhuang must NOT false-match "zh"
    CHECK(i18n.resolveLanguageCode("ja_JP.UTF-8") == "ja");
    CHECK(i18n.resolveLanguageCode("ko-KR") == "ko");
    CHECK(i18n.resolveLanguageCode("de_AT.UTF-8@euro") == "de");
    CHECK(i18n.resolveLanguageCode("fr-CA") == "fr");
    CHECK(i18n.resolveLanguageCode("es-MX") == "es");
    CHECK(i18n.resolveLanguageCode("ru_RU.UTF-8") == "ru");
    CHECK(i18n.resolveLanguageCode("POSIX") == "en");
    CHECK(i18n.resolveLanguageCode("xx-ZZ") == "en");
    CHECK(i18n.resolveLocaleList("sv:de:en") == "de");
    CHECK(i18n.resolveLocaleList("C:zh_CN:en") == "zh-CN");

    // Safe single-pass placeholder formatting (arg0 containing "{1}" must NOT be expanded)
    i18n.setLanguage("en");
    CHECK(i18n.format(StrId::StatusFramesFmt, "{1}", "7") == "Frames: {1} | Bad: 7 | ");

    // Template dump sanity
    std::string tpl = I18n::dumpTemplateIni();
    CHECK(tpl.find("btn.connect=Connect") != std::string::npos);
    CHECK(tpl.find("_meta.code=en") != std::string::npos);

    // External lang/*.ini: underscore code normalization, zh-HK custom pack, reserved "auto" rejection, override
    fs::path langDir = fs::temp_directory_path() / ("lazplot_lang_test_" + processTag());
    std::error_code ec;
    fs::remove_all(langDir, ec);
    fs::create_directories(langDir, ec);

    {
        // Underscore filename & _meta.code must normalize to "pt-BR" and remain selectable
        std::ofstream ofs(langDir / "pt_BR.ini", std::ios::binary | std::ios::trunc);
        ofs << "\xEF\xBB\xBF"
            << "[meta]\n"
            << "_meta.code=pt_BR\n"
            << "_meta.name=Português (Brasil)\n"
            << "[strings]\n"
            << "btn.connect=Conectar\n"
            << "msg.connect_failed_fmt=Falha:\\n{0}\n";
    }
    {
        // Custom zh-HK.ini must be directly reachable (not hijacked by zh-TW fallback)
        std::ofstream ofs(langDir / "zh-HK.ini", std::ios::binary | std::ios::trunc);
        ofs << "_meta.name=繁體中文 (香港)\n"
            << "btn.connect=駁線\n";
    }
    {
        // Underscore zh_CN.ini must override built-in zh-CN instead of creating a duplicate pack
        std::ofstream ofs(langDir / "zh_CN.ini", std::ios::binary | std::ios::trunc);
        ofs << "btn.connect=立即连接\n";
    }
    {
        // Reserved code "auto" must be rejected cleanly
        std::ofstream ofs(langDir / "auto.ini", std::ios::binary | std::ios::trunc);
        ofs << "btn.connect=BadAuto\n";
    }

    i18n.loadExternalDirectory(pathutil::pathToUtf8(langDir));
    CHECK(i18n.languages().size() == 11); // 9 built-in + pt-BR + zh-HK (zh_CN merged, auto rejected)
    CHECK(i18n.setLanguage("pt-BR") == "pt-BR");
    CHECK(i18n.tr(StrId::BtnConnect) == "Conectar");
    CHECK(i18n.format(StrId::MsgConnectFailedFmt, "ERR") == "Falha:\nERR");
    CHECK(i18n.tr(StrId::BtnClear) == "Clear"); // omitted key falls back to English
    CHECK(i18n.setLanguage("zh-HK") == "zh-HK");
    CHECK(i18n.tr(StrId::BtnConnect) == "駁線");
    CHECK(i18n.setLanguage("zh-CN") == "zh-CN");
    CHECK(i18n.tr(StrId::BtnConnect) == "立即连接");

    fs::remove_all(langDir, ec);
}

} // namespace

int main() {
    testDemoAllWireFormatsAndQuickStop();
    testDeterministicBurstAndCsvRecorder();
    testAppConfigRoundtripAndPortable();
    testConcurrentStartStopAndCallbackSafety();
    testI18nAllBuiltInLanguagesAndExternalIni();

    if (gFailures == 0) {
        std::printf("PASS: test_engine (all checks passed)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_engine (%d failures)\n", gFailures);
    return 1;
}
