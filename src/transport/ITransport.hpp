#pragma once

#include "core/AppConfig.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace lazplot {

struct SerialPortInfo {
    std::string device;      // e.g., "COM3", "/dev/ttyUSB0", "/dev/cu.usbserial-1410"
    std::string displayName; // friendly label if available
};

// Abstract byte-stream / datagram transport implemented by Demo, Serial, TCP Client, and UDP.
class ITransport {
public:
    virtual ~ITransport() = default;

    virtual bool open(std::string *errOut = nullptr) = 0;
    virtual void close() = 0;
    virtual bool isOpen() const noexcept = 0;

    // Reads up to maxLen bytes, waiting at most timeoutMs milliseconds.
    // Returns >0 bytes read, 0 on timeout, or -1 on fatal error / EOF (disconnect).
    virtual int read(uint8_t *buf, size_t maxLen, int timeoutMs, std::string *errOut = nullptr) = 0;

    // Writes len bytes (must be thread-safe against concurrent read()).
    // Returns bytes written, or -1 on error.
    virtual int write(const uint8_t *data, size_t len, std::string *errOut = nullptr) = 0;

    virtual std::string description() const = 0;
};

struct DemoConfig {
    uint8_t channels = 4;
    uint32_t sampleRateHz = 200;
    int waveform = 0; // 0=Sine, 1=Square, 2=Sawtooth, 3=NoisyPidStep
    ParserKind outputFormat = ParserKind::Ascii;
    BinaryValueType binaryType = BinaryValueType::Float32;
    bool binaryBigEndian = false;
    std::string framedHeaderHex = "AA 55";
    FrameLengthMode framedLengthMode = FrameLengthMode::Fixed;
    FrameChecksumKind framedChecksum = FrameChecksumKind::Crc8Maxim;
    bool framedChecksumIncludesLen = false;
    bool emitHeaderLine = true;
};

struct SerialConfig {
    std::string port;
    uint32_t baudRate = 115200;
    uint8_t dataBits = 8; // 5..8
    uint8_t parity = 0;   // 0=None, 1=Odd, 2=Even
    uint8_t stopBits = 1; // 1 or 2
    bool dtr = true;
    bool rts = true;
};

struct TcpClientConfig {
    std::string host = "127.0.0.1";
    uint16_t port = 9000;
    int connectTimeoutMs = 3000;
    bool autoReconnect = false;
};

struct UdpConfig {
    uint16_t listenPort = 9000;
    std::string bindAddress = "0.0.0.0";
    std::string peerHost;
    uint16_t peerPort = 0;
};

std::vector<SerialPortInfo> enumerateSerialPorts();

std::unique_ptr<ITransport> createDemoTransport(const DemoConfig &cfg);
std::unique_ptr<ITransport> createSerialTransport(const SerialConfig &cfg);
std::unique_ptr<ITransport> createTcpClientTransport(const TcpClientConfig &cfg);
std::unique_ptr<ITransport> createUdpTransport(const UdpConfig &cfg);
std::unique_ptr<ITransport> createTransportFromConfig(const AppConfig &cfg);

// Generates deterministic wire bytes for N frames (used by --inspect & automated CI tests).
std::vector<uint8_t> generateDemoBurstBytes(const DemoConfig &cfg, size_t frameCount);

} // namespace lazplot
