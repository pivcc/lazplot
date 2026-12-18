#pragma once

#include <array>
#include <cstdint>
#include <string>

namespace lazplot {

constexpr size_t kCommandSlotCount = 6;

enum class SourceKind : int {
    Demo = 0,
    Serial = 1,
    TcpClient = 2,
    Udp = 3,
};

enum class ParserKind : int {
    Ascii = 0,
    Binary = 1,
    Framed = 2,
};

enum class BinaryValueType : int {
    Int8 = 0,
    UInt8 = 1,
    Int16 = 2,
    UInt16 = 3,
    Int32 = 4,
    UInt32 = 5,
    Float32 = 6,
    Float64 = 7,
};

enum class FrameChecksumKind : int {
    None = 0,
    Sum8 = 1,
    Xor8 = 2,
    Crc8Maxim = 3,
};

enum class FrameLengthMode : int {
    Fixed = 0,
    UInt8Len = 1,
    UInt16LeLen = 2,
};

enum class LineEndingKind : int {
    None = 0,
    LF = 1,
    CRLF = 2,
};

struct CommandSlot {
    std::string name;
    std::string payload;
    bool isHex = false;
    LineEndingKind lineEnding = LineEndingKind::CRLF;
};

struct AppConfig {
    // Connection
    SourceKind source = SourceKind::Demo;
    std::string serialPort;
    uint32_t baudRate = 115200;
    uint8_t dataBits = 8;
    uint8_t parity = 0;   // 0=None, 1=Odd, 2=Even
    uint8_t stopBits = 1; // 1 or 2
    bool dtr = true;
    bool rts = true;

    std::string netHost = "127.0.0.1";
    uint16_t netPort = 9000;
    std::string udpPeerHost;
    uint16_t udpPeerPort = 0;
    bool autoReconnect = false;

    // Demo
    uint8_t demoChannels = 4;
    uint32_t demoSampleRateHz = 200;
    int demoWaveform = 0; // 0=Sine, 1=Square, 2=Sawtooth, 3=NoisyPidStep

    // Parser
    ParserKind parser = ParserKind::Ascii;
    bool asciiHeaderNames = true;
    BinaryValueType binaryType = BinaryValueType::Float32;
    bool binaryBigEndian = false;
    uint8_t binaryChannels = 4;
    std::string framedHeaderHex = "AA 55";
    FrameLengthMode framedLengthMode = FrameLengthMode::Fixed;
    FrameChecksumKind framedChecksum = FrameChecksumKind::Crc8Maxim;
    bool framedChecksumIncludesLen = false;

    // Plot & UI
    uint32_t windowSamples = 2000;
    bool autoScaleY = true;
    double yMin = -10.0;
    double yMax = 10.0;
    bool darkMode = false;
    std::string language = "auto"; // "auto", "en", "zh-CN", "zh-TW", "ja", "ko", "de", "fr", "es", "ru", or external lang/*.ini code
    int logDisplayMode = 0; // 0=Ascii, 1=Hex, 2=Mixed
    uint32_t periodicSendMs = 1000;

    std::array<CommandSlot, kCommandSlotCount> commands = {{
        {"Ping", "PING", false, LineEndingKind::CRLF},
        {"Reset", "RST", false, LineEndingKind::CRLF},
        {"Status", "STAT?", false, LineEndingKind::CRLF},
        {"Start", "START", false, LineEndingKind::CRLF},
        {"Stop", "STOP", false, LineEndingKind::CRLF},
        {"HexSync", "AA 55 01 00", true, LineEndingKind::None},
    }};

    static std::string resolveConfigPath(bool portableFlag, const std::string &exeDir);
    bool loadFromFile(const std::string &path);
    bool saveToFile(const std::string &path) const;
};

} // namespace lazplot
