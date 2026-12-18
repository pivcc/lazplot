#include "parser/IParser.hpp"
#include "core/FloatFormat.hpp"

#include <algorithm>
#include <cctype>
#include <string>
#include <vector>

namespace lazplot {

namespace {

bool isDelimiter(char c) noexcept {
    return c == ',' || c == ' ' || c == '\t' || c == ';';
}

bool isValidHeaderToken(std::string_view tok) noexcept {
    if (tok.empty() || tok.size() > 32) return false;
    bool hasAlpha = false;
    for (unsigned char c : tok) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z')) {
            hasAlpha = true;
        } else if (!((c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' || c == '/' || c == '(' || c == ')')) {
            return false;
        }
    }
    return hasAlpha;
}

class AsciiParser final : public IParser {
public:
    explicit AsciiParser(bool allowHeaderNames)
        : allowHeaderNames_(allowHeaderNames) {
        lineBuf_.reserve(256);
    }

    void reset() override {
        lineBuf_.clear();
        discardingOverlong_ = false;
        lastWasCr_ = false;
        headerDetected_ = false;
        seenAnyValidFrame_ = false;
        stats_ = {};
    }

    void feed(const uint8_t *data, size_t len, int64_t tsMs, const ParserCallbacks &cb) override {
        if (!data || len == 0) return;
        stats_.bytesConsumed += len;

        for (size_t i = 0; i < len; ++i) {
            char c = static_cast<char>(data[i]);
            if (c == '\r') {
                // Handle both CRLF and standalone CR: peek if next byte is LF inside same chunk;
                // if not, treat CR as line terminator and ignore a leading LF on the next chunk.
                if (discardingOverlong_) {
                    discardingOverlong_ = false;
                    lineBuf_.clear();
                } else if (!lineBuf_.empty()) {
                    processLine(tsMs, cb);
                    lineBuf_.clear();
                }
                lastWasCr_ = true;
                continue;
            }
            if (c == '\n') {
                if (lastWasCr_) {
                    lastWasCr_ = false;
                    continue;
                }
                if (discardingOverlong_) {
                    discardingOverlong_ = false;
                    lineBuf_.clear();
                } else if (!lineBuf_.empty()) {
                    processLine(tsMs, cb);
                    lineBuf_.clear();
                }
                continue;
            }
            lastWasCr_ = false;

            if (discardingOverlong_) {
                continue;
            }
            if (lineBuf_.size() >= kMaxParserLineOrFrameBytes) {
                // Hard 4 KB guard against binary noise accidentally fed into ASCII mode
                if (cb.onLogPacket) {
                    cb.onLogPacket(tsMs, reinterpret_cast<const uint8_t *>(lineBuf_.data()), lineBuf_.size(), false);
                }
                ++stats_.badFrames;
                lineBuf_.clear();
                discardingOverlong_ = true;
                continue;
            }
            lineBuf_.push_back(c);
        }
    }

    ParserStats stats() const noexcept override { return stats_; }

private:
    void processLine(int64_t tsMs, const ParserCallbacks &cb) {
        if (cb.onLogPacket) {
            cb.onLogPacket(tsMs, reinterpret_cast<const uint8_t *>(lineBuf_.data()), lineBuf_.size(), false);
        }

        std::string_view sv = floatfmt::trimAscii(lineBuf_);
        if (sv.empty()) return;

        // Split by comma / semicolon / space / tab
        std::vector<std::string_view> tokens;
        tokens.reserve(kMaxChannels);
        size_t pos = 0;
        while (pos < sv.size()) {
            while (pos < sv.size() && isDelimiter(sv[pos])) ++pos;
            if (pos >= sv.size()) break;
            size_t start = pos;
            while (pos < sv.size() && !isDelimiter(sv[pos])) ++pos;
            tokens.push_back(sv.substr(start, pos - start));
            if (tokens.size() >= kMaxChannels) break;
        }
        if (tokens.empty()) return;

        SampleFrame frame{};
        frame.timestampMs = tsMs;
        size_t validNums = 0;
        bool allNumeric = true;
        for (size_t i = 0; i < tokens.size(); ++i) {
            double v = 0.0;
            if (floatfmt::parseFiniteDouble(tokens[i], v)) {
                frame.values[validNums++] = v;
            } else {
                allNumeric = false;
            }
        }

        if (allNumeric && validNums > 0) {
            frame.channelCount = static_cast<uint8_t>(validNums);
            ++stats_.validFrames;
            seenAnyValidFrame_ = true;
            if (cb.onFrame) cb.onFrame(frame);
            return;
        }

        // Optional first-line channel header detection before any numeric frame arrives
        if (allowHeaderNames_ && !headerDetected_ && !seenAnyValidFrame_ && validNums == 0) {
            bool allHeaders = true;
            for (const auto &tok : tokens) {
                if (!isValidHeaderToken(tok)) {
                    allHeaders = false;
                    break;
                }
            }
            if (allHeaders) {
                headerDetected_ = true;
                if (cb.onHeaderNames) {
                    std::vector<std::string> names;
                    names.reserve(tokens.size());
                    for (const auto &tok : tokens) names.emplace_back(tok);
                    cb.onHeaderNames(names);
                }
                return;
            }
        }

        ++stats_.badFrames;
    }

    bool allowHeaderNames_;
    std::string lineBuf_;
    bool discardingOverlong_ = false;
    bool lastWasCr_ = false;
    bool headerDetected_ = false;
    bool seenAnyValidFrame_ = false;
    ParserStats stats_{};
};

} // namespace

std::unique_ptr<IParser> createAsciiParser(bool allowHeaderNames) {
    return std::make_unique<AsciiParser>(allowHeaderNames);
}

} // namespace lazplot
