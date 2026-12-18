#include "core/FloatFormat.hpp"
#include "parser/IParser.hpp"

#include <clocale>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <string>
#include <vector>

using namespace lazplot;

namespace {

int gFailures = 0;

void check(bool cond, const char *expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL [test_parsers.cpp:%d]: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

bool approxEq(double a, double b, double eps = 1e-5) {
    return std::fabs(a - b) <= eps;
}

void testFloatFormat() {
    double v = 0.0;
    CHECK(floatfmt::parseFiniteDouble("  +12.345 \r\n", v) && approxEq(v, 12.345));
    CHECK(floatfmt::parseFiniteDouble("-0.0025", v) && approxEq(v, -0.0025));
    CHECK(floatfmt::parseFiniteDouble("1.5e3", v) && approxEq(v, 1500.0));
    CHECK(!floatfmt::parseFiniteDouble("nan", v));
    CHECK(!floatfmt::parseFiniteDouble("inf", v));
    CHECK(!floatfmt::parseFiniteDouble("-inf", v));
    CHECK(!floatfmt::parseFiniteDouble("12,34", v));
    CHECK(!floatfmt::parseFiniteDouble("12.3abc", v));
    CHECK(!floatfmt::parseFiniteDouble("++1.0", v));
    CHECK(!floatfmt::parseFiniteDouble("0xAA", v));
    CHECK(!floatfmt::parseFiniteDouble("-0x10", v));
    CHECK(!floatfmt::parseFiniteDouble("", v));

    CHECK(floatfmt::formatDouble(3.14159, 4) == "3.1416");
    CHECK(floatfmt::formatDouble(-1e-9, 6) == "0.000000");
    CHECK(floatfmt::formatCompact(12.3400, 4) == "12.34");
    CHECK(floatfmt::formatCompact(5.0000, 4) == "5");
    CHECK(floatfmt::formatCompact(-0.0, 4) == "0");

    // Scientific notation exponents ending in '0' must NOT be stripped!
    std::string bigCompact = floatfmt::formatCompact(1.5e100, 4);
    double parsedBig = 0.0;
    CHECK(floatfmt::parseFiniteDouble(bigCompact, parsedBig));
    CHECK(std::fabs((parsedBig - 1.5e100) / 1.5e100) < 1e-3);

    std::string bigFixed = floatfmt::formatDouble(1e100, 6);
    double parsedBig2 = 0.0;
    CHECK(floatfmt::parseFiniteDouble(bigFixed, parsedBig2));
    CHECK(std::fabs((parsedBig2 - 1e100) / 1e100) < 1e-3);

    // Mutate LC_NUMERIC if a comma-decimal locale is installed and verify C-locale invariance
    const char *prevLoc = std::setlocale(LC_NUMERIC, nullptr);
    std::string savedLoc = prevLoc ? prevLoc : "C";
    if (std::setlocale(LC_NUMERIC, "de_DE.UTF-8") || std::setlocale(LC_NUMERIC, "fr_FR.UTF-8") ||
        std::setlocale(LC_NUMERIC, "German_Germany.1252")) {
        CHECK(floatfmt::parseFiniteDouble("3.25", v) && approxEq(v, 3.25));
        CHECK(!floatfmt::parseFiniteDouble("3,25", v));
        CHECK(floatfmt::formatDouble(3.25, 2) == "3.25");
        std::setlocale(LC_NUMERIC, savedLoc.c_str());
    }
}

void testHexAndCrc() {
    std::vector<uint8_t> bytes;
    CHECK(parseHexBytes("AA 55 0x01, 02:ff", bytes));
    CHECK(bytes.size() == 5 && bytes[0] == 0xAA && bytes[1] == 0x55 && bytes[2] == 0x01 && bytes[3] == 0x02 && bytes[4] == 0xFF);
    CHECK(!parseHexBytes("AA 5", bytes));
    CHECK(!parseHexBytes("0xAA 0x", bytes));
    CHECK(!parseHexBytes("0x 0xAA", bytes));
    CHECK(!parseHexBytes("0x0xAA", bytes));
    CHECK(!parseHexBytes("ZZ", bytes));
    CHECK(!parseHexBytes("   ", bytes));

    // Known CRC8-MAXIM test vector: "123456789" -> 0xA1
    const uint8_t vec[] = {'1', '2', '3', '4', '5', '6', '7', '8', '9'};
    CHECK(crc8Maxim(vec, sizeof(vec)) == 0xA1u);
}

void testAsciiParser() {
    auto parser = createAsciiParser(true);
    std::vector<SampleFrame> frames;
    std::vector<std::string> headers;
    size_t logLines = 0;

    ParserCallbacks cb;
    cb.onFrame = [&](const SampleFrame &f) { frames.push_back(f); };
    cb.onHeaderNames = [&](const std::vector<std::string> &h) { headers = h; };
    cb.onLogPacket = [&](int64_t, const uint8_t *, size_t, bool isBin) {
        CHECK(!isBin);
        ++logLines;
    };

    const std::string input =
        "Volt,Curr,Temp\r\n"
        "1.25, 2.50, -3.75\r\n"
        "10.0\t20.0;30.0\n"
        "bad,row,nan\n"
        "1.0, inf, 2.0\r\n"
        "\r\n"
        "1,2,3,4,5,6,7,8,9,10,11,12,13,14,15,16,17,18\n";

    // Feed 3 bytes at a time to stress chunk splitting (including splitting \r and \n)
    for (size_t i = 0; i < input.size(); i += 3) {
        size_t chunk = std::min<size_t>(3, input.size() - i);
        parser->feed(reinterpret_cast<const uint8_t *>(input.data() + i), chunk, 1000 + static_cast<int64_t>(i), cb);
    }

    CHECK(headers.size() == 3 && headers[0] == "Volt" && headers[1] == "Curr" && headers[2] == "Temp");
    CHECK(frames.size() == 3);
    if (frames.size() == 3) {
        CHECK(frames[0].channelCount == 3 && approxEq(frames[0].values[0], 1.25) && approxEq(frames[0].values[2], -3.75));
        CHECK(frames[1].channelCount == 3 && approxEq(frames[1].values[1], 20.0));
        CHECK(frames[2].channelCount == kMaxChannels && approxEq(frames[2].values[15], 16.0));
    }
    CHECK(parser->stats().validFrames == 3);
    CHECK(parser->stats().badFrames == 2);
    CHECK(logLines >= 5);

    // Runaway >4096-byte line guard + recovery on next valid line
    std::string runaway(5000, 'A');
    runaway += "\n42.5, -7.5\n";
    parser->feed(reinterpret_cast<const uint8_t *>(runaway.data()), runaway.size(), 2000, cb);
    CHECK(frames.size() == 4);
    CHECK(approxEq(frames.back().values[0], 42.5) && approxEq(frames.back().values[1], -7.5));
    CHECK(parser->stats().badFrames == 3);
}

void testBinaryParserAllTypes() {
    const BinaryValueType types[] = {
        BinaryValueType::Int8, BinaryValueType::UInt8,
        BinaryValueType::Int16, BinaryValueType::UInt16,
        BinaryValueType::Int32, BinaryValueType::UInt32,
        BinaryValueType::Float32, BinaryValueType::Float64
    };
    const double testVals[3] = {12.0, 45.0, 99.0};
    const double signedVals[3] = {-12.0, 45.5, -99.25};

    for (BinaryValueType t : types) {
        for (int be = 0; be <= 1; ++be) {
            bool bigEndian = (be == 1);
            auto parser = createBinaryParser(t, bigEndian, 3);
            size_t elemSz = binaryValueSize(t);
            std::vector<uint8_t> stream(elemSz * 3 * 2, 0);

            bool isUnsigned = (t == BinaryValueType::UInt8 || t == BinaryValueType::UInt16 || t == BinaryValueType::UInt32);
            bool isFloat = (t == BinaryValueType::Float32 || t == BinaryValueType::Float64);

            for (size_t f = 0; f < 2; ++f) {
                for (size_t ch = 0; ch < 3; ++ch) {
                    double v = isUnsigned ? testVals[ch] : (isFloat ? signedVals[ch] : std::trunc(signedVals[ch]));
                    encodeBinaryScalar(v, t, bigEndian, stream.data() + (f * 3 + ch) * elemSz);
                }
            }

            std::vector<SampleFrame> out;
            ParserCallbacks cb;
            cb.onFrame = [&](const SampleFrame &fr) { out.push_back(fr); };

            // Feed 1 byte at a time to stress alignment & fragmentation
            for (size_t i = 0; i < stream.size(); ++i) {
                parser->feed(&stream[i], 1, 500, cb);
            }

            CHECK(out.size() == 2);
            if (out.size() == 2) {
                for (size_t ch = 0; ch < 3; ++ch) {
                    double expected = isUnsigned ? testVals[ch] : (isFloat ? signedVals[ch] : std::trunc(signedVals[ch]));
                    CHECK(approxEq(out[0].values[ch], expected, 1e-4));
                    CHECK(approxEq(out[1].values[ch], expected, 1e-4));
                }
            }
        }
    }

    // Float32/Float64 NaN & Inf rejection across both LE and BE
    const BinaryValueType floatTypes[] = {BinaryValueType::Float32, BinaryValueType::Float64};
    const double badDoubles[] = {
        std::numeric_limits<double>::quiet_NaN(),
        std::numeric_limits<double>::infinity(),
        -std::numeric_limits<double>::infinity()
    };
    for (BinaryValueType ft : floatTypes) {
        for (int be = 0; be <= 1; ++be) {
            auto fp = createBinaryParser(ft, be == 1, 1);
            size_t sz = binaryValueSize(ft);
            std::vector<uint8_t> raw(sz);
            std::vector<SampleFrame> out;
            ParserCallbacks cb;
            cb.onFrame = [&](const SampleFrame &fr) { out.push_back(fr); };
            for (double bv : badDoubles) {
                encodeBinaryScalar(bv, ft, be == 1, raw.data());
                fp->feed(raw.data(), raw.size(), 600, cb);
            }
            CHECK(out.empty());
            CHECK(fp->stats().badFrames == 3);
        }
    }

    // 1-channel UInt8 log coalescing check (128 bytes -> 2 log entries of 64 bytes, NOT 128 entries)
    auto u8p = createBinaryParser(BinaryValueType::UInt8, false, 1);
    std::vector<uint8_t> u8stream(128, 7u);
    size_t u8LogPackets = 0;
    size_t u8Frames = 0;
    ParserCallbacks u8cb;
    u8cb.onFrame = [&](const SampleFrame &) { ++u8Frames; };
    u8cb.onLogPacket = [&](int64_t, const uint8_t *, size_t n, bool) {
        CHECK(n == 64);
        ++u8LogPackets;
    };
    u8p->feed(u8stream.data(), u8stream.size(), 700, u8cb);
    CHECK(u8Frames == 128);
    CHECK(u8LogPackets == 2);
}

void testFramedParserResyncAndChecksums() {
    const FrameChecksumKind checksums[] = {
        FrameChecksumKind::None,
        FrameChecksumKind::Sum8,
        FrameChecksumKind::Xor8,
        FrameChecksumKind::Crc8Maxim
    };
    const FrameLengthMode lenModes[] = {
        FrameLengthMode::Fixed,
        FrameLengthMode::UInt8Len,
        FrameLengthMode::UInt16LeLen
    };

    const std::vector<uint8_t> hdr = {0xAAu, 0x55u};

    for (auto lm : lenModes) {
        for (auto cs : checksums) {
            bool incLen = (lm != FrameLengthMode::Fixed && cs == FrameChecksumKind::Crc8Maxim);
            auto parser = createFramedParser(hdr, lm, BinaryValueType::Int16, false, 2, cs, incLen);

            auto buildFrame = [&](int16_t a, int16_t b) {
                std::vector<uint8_t> f = hdr;
                size_t lenPos = f.size();
                size_t lenSz = 0;
                if (lm == FrameLengthMode::UInt8Len) {
                    f.push_back(4);
                    lenSz = 1;
                } else if (lm == FrameLengthMode::UInt16LeLen) {
                    f.push_back(4);
                    f.push_back(0);
                    lenSz = 2;
                }
                size_t payPos = f.size();
                uint8_t payload[4];
                encodeBinaryScalar(a, BinaryValueType::Int16, false, payload);
                encodeBinaryScalar(b, BinaryValueType::Int16, false, payload + 2);
                f.insert(f.end(), payload, payload + 4);
                if (cs != FrameChecksumKind::None) {
                    const uint8_t *start = (incLen && lenSz > 0) ? (f.data() + lenPos) : (f.data() + payPos);
                    size_t span = (incLen && lenSz > 0) ? (lenSz + 4) : 4;
                    f.push_back(computeFrameChecksum(cs, start, span));
                }
                return f;
            };

            std::vector<uint8_t> stream;
            // Leading garbage
            stream.insert(stream.end(), {0x00, 0x11, 0xAA, 0x22});

            // Valid frame 1
            auto f1 = buildFrame(-1234, 5678);
            stream.insert(stream.end(), f1.begin(), f1.end());

            // True embedded-header resync test: start a fake frame header (0xAA 0x55 + 1 garbage byte)
            // immediately followed by a valid frame whose checksum passes, proving 1-byte sliding-window resync!
            if (cs != FrameChecksumKind::None) {
                stream.insert(stream.end(), {0xAA, 0x55});
                if (lm == FrameLengthMode::UInt8Len) stream.push_back(4);
                else if (lm == FrameLengthMode::UInt16LeLen) stream.insert(stream.end(), {4, 0});
                stream.push_back(0x99); // truncated fake payload byte -> next bytes are valid f2 starting with AA 55!
            }

            // Malicious oversized length header for variable length modes
            if (lm == FrameLengthMode::UInt16LeLen) {
                stream.insert(stream.end(), {0xAA, 0x55, 0xFF, 0x7F}); // 32767 > 4096
            }

            // Valid frame 2
            auto f2 = buildFrame(32000, -32000);
            stream.insert(stream.end(), f2.begin(), f2.end());

            std::vector<SampleFrame> out;
            ParserCallbacks cb;
            cb.onFrame = [&](const SampleFrame &fr) { out.push_back(fr); };

            // Feed 2 bytes at a time
            for (size_t i = 0; i < stream.size(); i += 2) {
                size_t chunk = std::min<size_t>(2, stream.size() - i);
                parser->feed(stream.data() + i, chunk, 900, cb);
            }

            CHECK(out.size() == 2);
            if (out.size() == 2) {
                CHECK(approxEq(out[0].values[0], -1234.0) && approxEq(out[0].values[1], 5678.0));
                CHECK(approxEq(out[1].values[0], 32000.0) && approxEq(out[1].values[1], -32000.0));
            }
            if (cs != FrameChecksumKind::None) {
                CHECK(parser->stats().checksumErrors >= 1);
            }
        }
    }
}

} // namespace

int main() {
    testFloatFormat();
    testHexAndCrc();
    testAsciiParser();
    testBinaryParserAllTypes();
    testFramedParserResyncAndChecksums();

    if (gFailures == 0) {
        std::printf("PASS: test_parsers (all checks passed)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_parsers (%d failures)\n", gFailures);
    return 1;
}
