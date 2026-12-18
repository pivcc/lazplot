#include "core/ChannelStore.hpp"
#include "core/LogStore.hpp"
#include "core/RingBuffer.hpp"

#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using namespace lazplot;

namespace {

int gFailures = 0;

void check(bool cond, const char *expr, int line) {
    if (!cond) {
        std::fprintf(stderr, "FAIL [test_buffers.cpp:%d]: %s\n", line, expr);
        ++gFailures;
    }
}

#define CHECK(expr) check((expr), #expr, __LINE__)

void testRingBufferWrap() {
    RingBuffer<int> rb(4);
    CHECK(rb.empty());
    for (int i = 1; i <= 7; ++i) rb.push(i);
    CHECK(rb.size() == 4);
    CHECK(rb.totalWritten() == 7);
    CHECK(rb.at(0) == 4 && rb.at(1) == 5 && rb.at(2) == 6 && rb.at(3) == 7);
    CHECK(rb.latest() == 7);

    std::vector<int> lin;
    rb.copyLinearTo(lin);
    CHECK(lin.size() == 4 && lin[0] == 4 && lin[3] == 7);
}

void testChannelStoreAndFrozenSnapshot() {
    ChannelStore store(128);
    std::vector<SampleFrame> batch;
    for (int i = 0; i < 300; ++i) {
        SampleFrame f{};
        f.timestampMs = 1000 + i;
        f.channelCount = 2;
        f.values[0] = static_cast<double>(i);
        f.values[1] = static_cast<double>(-i);
        batch.push_back(f);
    }
    store.appendBatch(batch.data(), batch.size());

    CHECK(store.size() == 128);
    CHECK(store.totalSamples() == 300);
    CHECK(store.activeChannels() == 2);

    auto meta = store.channelMeta();
    CHECK(meta[0].hasData && std::fabs(meta[0].minVal - 0.0) < 1e-9 && std::fabs(meta[0].maxVal - 299.0) < 1e-9);
    CHECK(std::fabs(meta[0].meanVal - 149.5) < 1e-6);

    // Take frozen Copy-on-Pause snapshot
    ChannelSnapshot frozen;
    store.snapshot(frozen);
    CHECK(frozen.sampleCount == 128);
    CHECK(std::fabs(frozen.channels[0].front() - 172.0) < 1e-9);
    CHECK(std::fabs(frozen.channels[0].back() - 299.0) < 1e-9);

    // Continue pushing live data; frozen snapshot MUST remain completely unaffected
    for (int i = 300; i < 500; ++i) {
        SampleFrame f{};
        f.timestampMs = 1000 + i;
        f.channelCount = 2;
        f.values[0] = 9999.0;
        f.values[1] = -9999.0;
        store.append(f);
    }
    CHECK(std::fabs(frozen.channels[0].front() - 172.0) < 1e-9);
    CHECK(std::fabs(frozen.channels[0].back() - 299.0) < 1e-9);
}

void testMinMaxDecimationSpikePreservation() {
    constexpr size_t N = 50000;
    std::vector<double> wave(N, 0.0);
    for (size_t i = 0; i < N; ++i) {
        wave[i] = std::sin(static_cast<double>(i) * 0.01);
    }
    // Inject two 1-sample transient spikes
    wave[12345] = 999.0;
    wave[37777] = -888.0;

    std::vector<PlotPoint> dec;
    decimateMinMax(wave.data(), wave.size(), 0, wave.size(), 400, dec);
    CHECK(dec.size() <= 800);
    CHECK(dec.size() >= 400);

    bool foundPosSpike = false;
    bool foundNegSpike = false;
    for (size_t i = 0; i < dec.size(); ++i) {
        if (i > 0) CHECK(dec[i].sampleIndex >= dec[i - 1].sampleIndex);
        if (std::fabs(dec[i].value - 999.0) < 1e-9) foundPosSpike = true;
        if (std::fabs(dec[i].value - (-888.0)) < 1e-9) foundNegSpike = true;
    }
    CHECK(foundPosSpike);
    CHECK(foundNegSpike);
}

void testLogStoreSlabWrapAndFilter() {
    // Small slab (8192 bytes) to exercise circular slab wrap & eviction cleanly
    LogStore smallLog(8192, 500);
    for (int i = 1; i <= 400; ++i) {
        std::string msg = "PKT-" + std::to_string(i) + (i % 10 == 0 ? " ALARM_SPIKE" : " normal_telemetry_payload_0123456789");
        smallLog.appendText(1000 + i, LogDirection::Rx, msg);
    }
    CHECK(smallLog.totalCount() < 400); // slab evicted oldest entries cleanly
    CHECK(smallLog.totalCount() > 100);

    // Verify newest-first row 0 is PKT-400
    LogEntryView top;
    CHECK(smallLog.getNewestFirst(0, top));
    CHECK(top.seq == 400);
    std::string topText = LogStore::formatPayload(top.payload.data(), top.payload.size(), LogDisplayMode::Ascii);
    CHECK(topText.find("PKT-400") != std::string::npos);

    // Filter test + monotonic seq eviction after more writes
    smallLog.setFilter("alarm_spike");
    size_t visBefore = smallLog.visibleCount();
    CHECK(visBefore > 5);
    LogEntryView filtTop;
    CHECK(smallLog.getNewestFirst(0, filtTop));
    CHECK(filtTop.seq == 400);

    // Lock viewHeadSeq = 400 (pause tracking) and append 20 more packets
    uint64_t pausedHead = smallLog.latestSeq();
    for (int i = 401; i <= 420; ++i) {
        smallLog.appendText(1000 + i, LogDirection::Rx, "PKT-" + std::to_string(i) + " ALARM_SPIKE");
    }
    LogEntryView pausedTop;
    CHECK(smallLog.getNewestFirst(0, pausedTop, pausedHead));
    CHECK(pausedTop.seq == 400);

    LogEntryView liveTop;
    CHECK(smallLog.getNewestFirst(0, liveTop, 0));
    CHECK(liveTop.seq == 420);

    // Verify 500,000-entry capacity scaling (O(1) append, zero crash)
    LogStore bigLog(kDefaultLogSlabBytes, kDefaultLogMaxEntries);
    const uint8_t samplePkt[] = {0xAA, 0x55, 0x01, 0x02, 0x03, 0x04, 0x05, 0x06};
    for (int i = 0; i < 505000; ++i) {
        bigLog.append(i, LogDirection::Rx, samplePkt, sizeof(samplePkt), kLogFlagBinary);
    }
    CHECK(bigLog.totalCount() == kDefaultLogMaxEntries);
    CHECK(bigLog.latestSeq() == 505000);
    CHECK(bigLog.oldestLiveSeq() == 5001);

    LogEntryView newest;
    CHECK(bigLog.getNewestFirst(0, newest));
    CHECK(newest.seq == 505000);
    CHECK(LogStore::formatPayload(newest.payload.data(), newest.payload.size(), LogDisplayMode::Hex) == "AA 55 01 02 03 04 05 06");
}

} // namespace

int main() {
    testRingBufferWrap();
    testChannelStoreAndFrozenSnapshot();
    testMinMaxDecimationSpikePreservation();
    testLogStoreSlabWrapAndFilter();

    if (gFailures == 0) {
        std::printf("PASS: test_buffers (all checks passed)\n");
        return 0;
    }
    std::fprintf(stderr, "FAIL: test_buffers (%d failures)\n", gFailures);
    return 1;
}
