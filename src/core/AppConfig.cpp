#include "core/AppConfig.hpp"
#include "core/FloatFormat.hpp"
#include "core/PathUtil.hpp"

#include <algorithm>
#include <charconv>
#include <filesystem>
#include <fstream>
#include <locale>

namespace lazplot {

namespace {

std::string escapeIniValue(const std::string &v) {
    std::string out;
    out.reserve(v.size());
    for (char c : v) {
        if (c == '\\') out += "\\\\";
        else if (c == '\r') out += "\\r";
        else if (c == '\n') out += "\\n";
        else out.push_back(c);
    }
    return out;
}

std::string unescapeIniValue(std::string_view sv) {
    std::string out;
    out.reserve(sv.size());
    for (size_t i = 0; i < sv.size(); ++i) {
        if (sv[i] == '\\' && i + 1 < sv.size()) {
            char next = sv[++i];
            if (next == 'n') out.push_back('\n');
            else if (next == 'r') out.push_back('\r');
            else if (next == '\\') out.push_back('\\');
            else {
                out.push_back('\\');
                out.push_back(next);
            }
        } else {
            out.push_back(sv[i]);
        }
    }
    return out;
}

bool parseInt32(std::string_view sv, int &out) {
    sv = floatfmt::trimAscii(sv);
    if (sv.empty()) return false;
    if (sv.front() == '+') {
        sv.remove_prefix(1);
        if (sv.empty() || sv.front() == '-' || sv.front() == '+') return false;
    }
    int v = 0;
    auto res = std::from_chars(sv.data(), sv.data() + sv.size(), v);
    if (res.ec != std::errc() || res.ptr != sv.data() + sv.size()) return false;
    out = v;
    return true;
}

bool parseBool(std::string_view sv, bool &out) {
    sv = floatfmt::trimAscii(sv);
    if (sv == "1" || sv == "true" || sv == "True" || sv == "TRUE") {
        out = true;
        return true;
    }
    if (sv == "0" || sv == "false" || sv == "False" || sv == "FALSE") {
        out = false;
        return true;
    }
    return false;
}

} // namespace

std::string AppConfig::resolveConfigPath(bool portableFlag, const std::string &exeDir) {
    namespace fs = std::filesystem;
    if (!exeDir.empty()) {
        fs::path base = pathutil::utf8ToPath(exeDir);
        std::error_code ec;
        if (portableFlag || fs::exists(base / "lazplot.portable", ec)) {
            return pathutil::pathToUtf8(base / "lazplot.ini");
        }
    } else if (portableFlag) {
        return "lazplot.ini";
    }

#ifdef _WIN32
    std::string appData = pathutil::getEnvUtf8("APPDATA");
    if (!appData.empty()) {
        return pathutil::pathToUtf8(pathutil::utf8ToPath(appData) / "lazplot" / "config.ini");
    }
    return "lazplot.ini";
#elif defined(__APPLE__)
    std::string home = pathutil::getEnvUtf8("HOME");
    if (!home.empty()) {
        return pathutil::pathToUtf8(pathutil::utf8ToPath(home) / "Library" / "Application Support" / "lazplot" / "config.ini");
    }
    return "lazplot.ini";
#else
    std::string xdg = pathutil::getEnvUtf8("XDG_CONFIG_HOME");
    if (!xdg.empty()) {
        return pathutil::pathToUtf8(pathutil::utf8ToPath(xdg) / "lazplot" / "config.ini");
    }
    std::string home = pathutil::getEnvUtf8("HOME");
    if (!home.empty()) {
        return pathutil::pathToUtf8(pathutil::utf8ToPath(home) / ".config" / "lazplot" / "config.ini");
    }
    return "lazplot.ini";
#endif
}

bool AppConfig::saveToFile(const std::string &path) const {
    namespace fs = std::filesystem;
    std::error_code ec;
    fs::path p = pathutil::utf8ToPath(path);
    if (p.has_parent_path()) {
        fs::create_directories(p.parent_path(), ec);
    }

    std::ofstream ofs(p, std::ios::binary | std::ios::trunc);
    if (!ofs.is_open()) return false;
    ofs.imbue(std::locale::classic());

    ofs << "[connection]\n";
    ofs << "source=" << static_cast<int>(source) << "\n";
    ofs << "serial_port=" << escapeIniValue(serialPort) << "\n";
    ofs << "baud_rate=" << baudRate << "\n";
    ofs << "data_bits=" << static_cast<int>(dataBits) << "\n";
    ofs << "parity=" << static_cast<int>(parity) << "\n";
    ofs << "stop_bits=" << static_cast<int>(stopBits) << "\n";
    ofs << "dtr=" << (dtr ? 1 : 0) << "\n";
    ofs << "rts=" << (rts ? 1 : 0) << "\n";
    ofs << "net_host=" << escapeIniValue(netHost) << "\n";
    ofs << "net_port=" << netPort << "\n";
    ofs << "udp_peer_host=" << escapeIniValue(udpPeerHost) << "\n";
    ofs << "udp_peer_port=" << udpPeerPort << "\n";
    ofs << "auto_reconnect=" << (autoReconnect ? 1 : 0) << "\n";
    ofs << "demo_channels=" << static_cast<int>(demoChannels) << "\n";
    ofs << "demo_rate_hz=" << demoSampleRateHz << "\n";
    ofs << "demo_waveform=" << demoWaveform << "\n\n";

    ofs << "[format]\n";
    ofs << "parser=" << static_cast<int>(parser) << "\n";
    ofs << "ascii_header_names=" << (asciiHeaderNames ? 1 : 0) << "\n";
    ofs << "binary_type=" << static_cast<int>(binaryType) << "\n";
    ofs << "binary_big_endian=" << (binaryBigEndian ? 1 : 0) << "\n";
    ofs << "binary_channels=" << static_cast<int>(binaryChannels) << "\n";
    ofs << "framed_header_hex=" << escapeIniValue(framedHeaderHex) << "\n";
    ofs << "framed_length_mode=" << static_cast<int>(framedLengthMode) << "\n";
    ofs << "framed_checksum=" << static_cast<int>(framedChecksum) << "\n";
    ofs << "framed_checksum_includes_len=" << (framedChecksumIncludesLen ? 1 : 0) << "\n\n";

    ofs << "[plot]\n";
    ofs << "window_samples=" << windowSamples << "\n";
    ofs << "auto_scale_y=" << (autoScaleY ? 1 : 0) << "\n";
    ofs << "y_min=" << floatfmt::formatCompact(yMin, 12) << "\n";
    ofs << "y_max=" << floatfmt::formatCompact(yMax, 12) << "\n";
    ofs << "dark_mode=" << (darkMode ? 1 : 0) << "\n";
    ofs << "language=" << escapeIniValue(language) << "\n";
    ofs << "log_display_mode=" << logDisplayMode << "\n";
    ofs << "periodic_send_ms=" << periodicSendMs << "\n\n";

    ofs << "[commands]\n";
    for (size_t i = 0; i < kCommandSlotCount; ++i) {
        ofs << "cmd" << i << "_name=" << escapeIniValue(commands[i].name) << "\n";
        ofs << "cmd" << i << "_payload=" << escapeIniValue(commands[i].payload) << "\n";
        ofs << "cmd" << i << "_hex=" << (commands[i].isHex ? 1 : 0) << "\n";
        ofs << "cmd" << i << "_eol=" << static_cast<int>(commands[i].lineEnding) << "\n";
    }
    ofs.flush();
    return ofs.good();
}

bool AppConfig::loadFromFile(const std::string &path) {
    std::ifstream ifs(pathutil::utf8ToPath(path), std::ios::binary);
    if (!ifs.is_open()) return false;

    std::string section;
    std::string line;
    while (std::getline(ifs, line)) {
        // Strip only CR/LF at end of line so trailing spaces in saved command payloads are preserved
        std::string_view rawLine(line);
        while (!rawLine.empty() && (rawLine.back() == '\r' || rawLine.back() == '\n')) {
            rawLine.remove_suffix(1);
        }
        std::string_view trimmed = floatfmt::trimAscii(rawLine);
        if (trimmed.empty() || trimmed.front() == '#' || trimmed.front() == ';') continue;
        if (trimmed.front() == '[' && trimmed.back() == ']') {
            section = std::string(trimmed.substr(1, trimmed.size() - 2));
            continue;
        }
        size_t eq = rawLine.find('=');
        if (eq == std::string_view::npos) continue;
        std::string_view key = floatfmt::trimAscii(rawLine.substr(0, eq));
        std::string_view rawVal = rawLine.substr(eq + 1);
        std::string val = unescapeIniValue(rawVal);

        int iv = 0;
        bool bv = false;
        double dv = 0.0;

        if (section == "connection") {
            if (key == "source" && parseInt32(val, iv) && iv >= 0 && iv <= 3) source = static_cast<SourceKind>(iv);
            else if (key == "serial_port") serialPort = val;
            else if (key == "baud_rate" && parseInt32(val, iv) && iv > 0) baudRate = static_cast<uint32_t>(iv);
            else if (key == "data_bits" && parseInt32(val, iv) && iv >= 5 && iv <= 8) dataBits = static_cast<uint8_t>(iv);
            else if (key == "parity" && parseInt32(val, iv) && iv >= 0 && iv <= 2) parity = static_cast<uint8_t>(iv);
            else if (key == "stop_bits" && parseInt32(val, iv) && (iv == 1 || iv == 2)) stopBits = static_cast<uint8_t>(iv);
            else if (key == "dtr" && parseBool(val, bv)) dtr = bv;
            else if (key == "rts" && parseBool(val, bv)) rts = bv;
            else if (key == "net_host") netHost = val;
            else if (key == "net_port" && parseInt32(val, iv) && iv >= 0 && iv <= 65535) netPort = static_cast<uint16_t>(iv);
            else if (key == "udp_peer_host") udpPeerHost = val;
            else if (key == "udp_peer_port" && parseInt32(val, iv) && iv >= 0 && iv <= 65535) udpPeerPort = static_cast<uint16_t>(iv);
            else if (key == "auto_reconnect" && parseBool(val, bv)) autoReconnect = bv;
            else if (key == "demo_channels" && parseInt32(val, iv) && iv >= 1 && iv <= 16) demoChannels = static_cast<uint8_t>(iv);
            else if (key == "demo_rate_hz" && parseInt32(val, iv) && iv >= 1 && iv <= 100000) demoSampleRateHz = static_cast<uint32_t>(iv);
            else if (key == "demo_waveform" && parseInt32(val, iv) && iv >= 0 && iv <= 3) demoWaveform = iv;
        } else if (section == "format") {
            if (key == "parser" && parseInt32(val, iv) && iv >= 0 && iv <= 2) parser = static_cast<ParserKind>(iv);
            else if (key == "ascii_header_names" && parseBool(val, bv)) asciiHeaderNames = bv;
            else if (key == "binary_type" && parseInt32(val, iv) && iv >= 0 && iv <= 7) binaryType = static_cast<BinaryValueType>(iv);
            else if (key == "binary_big_endian" && parseBool(val, bv)) binaryBigEndian = bv;
            else if (key == "binary_channels" && parseInt32(val, iv) && iv >= 1 && iv <= 16) binaryChannels = static_cast<uint8_t>(iv);
            else if (key == "framed_header_hex") framedHeaderHex = val;
            else if (key == "framed_length_mode" && parseInt32(val, iv) && iv >= 0 && iv <= 2) framedLengthMode = static_cast<FrameLengthMode>(iv);
            else if (key == "framed_checksum" && parseInt32(val, iv) && iv >= 0 && iv <= 3) framedChecksum = static_cast<FrameChecksumKind>(iv);
            else if (key == "framed_checksum_includes_len" && parseBool(val, bv)) framedChecksumIncludesLen = bv;
        } else if (section == "plot") {
            if (key == "window_samples" && parseInt32(val, iv) && iv >= 50 && iv <= 65536) windowSamples = static_cast<uint32_t>(iv);
            else if (key == "auto_scale_y" && parseBool(val, bv)) autoScaleY = bv;
            else if (key == "y_min" && floatfmt::parseFiniteDouble(val, dv)) yMin = dv;
            else if (key == "y_max" && floatfmt::parseFiniteDouble(val, dv)) yMax = dv;
            else if (key == "dark_mode" && parseBool(val, bv)) darkMode = bv;
            else if (key == "language" && !val.empty()) language = val;
            else if (key == "log_display_mode" && parseInt32(val, iv) && iv >= 0 && iv <= 2) logDisplayMode = iv;
            else if (key == "periodic_send_ms" && parseInt32(val, iv) && iv >= 10 && iv <= 60000) periodicSendMs = static_cast<uint32_t>(iv);
        } else if (section == "commands") {
            for (size_t i = 0; i < kCommandSlotCount; ++i) {
                std::string pfx = "cmd" + std::to_string(i) + "_";
                if (key == pfx + "name") commands[i].name = val;
                else if (key == pfx + "payload") commands[i].payload = val;
                else if (key == pfx + "hex" && parseBool(val, bv)) commands[i].isHex = bv;
                else if (key == pfx + "eol" && parseInt32(val, iv) && iv >= 0 && iv <= 2) commands[i].lineEnding = static_cast<LineEndingKind>(iv);
            }
        }
    }
    if (yMax <= yMin) {
        yMin = -10.0;
        yMax = 10.0;
    }
    return true;
}

} // namespace lazplot
