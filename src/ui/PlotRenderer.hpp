#pragma once

#include "core/ChannelStore.hpp"
#include "core/I18n.hpp"
#include "ui/ThemePalette.hpp"

#include "lazcpp.hpp"

#include <cstdint>
#include <string>
#include <vector>

namespace lazplot {

struct PlotViewState {
    uint32_t windowSamples = 2000;
    size_t panOffsetFromEnd = 0; // 0 = live / rightmost edge; >0 = panned left into history
    bool autoScaleY = true;
    double manualYMin = -10.0;
    double manualYMax = 10.0;
    bool paused = false;
    bool darkMode = false;
    double dpiScale = 1.0;
    const I18n *i18n = nullptr;

    bool cursorActive = false;
    int32_t cursorX = 0;
    int32_t cursorY = 0;
};

struct PlotRect {
    int32_t left = 0;
    int32_t top = 0;
    int32_t right = 0;
    int32_t bottom = 0;

    int32_t width() const noexcept { return (right > left) ? (right - left) : 0; }
    int32_t height() const noexcept { return (bottom > top) ? (bottom - top) : 0; }
    bool contains(int32_t x, int32_t y) const noexcept {
        return x >= left && x < right && y >= top && y < bottom;
    }
};

// High-FPS offscreen RGBA anti-aliased oscilloscope renderer with zero per-frame heap allocation.
// Composites grid, Min-Max decimated Xiaolin Wu polylines, and crosshair into a single blitRgba(),
// then overlays crisp native vector text (ticks, legend, cursor readout) via Canvas bsClear.
class PlotRenderer {
public:
    PlotRenderer() = default;

    PlotRect computePlotRect(int32_t canvasW, int32_t canvasH, double dpiScale = 1.0) const noexcept;

    void render(laz::Canvas &cv,
                int32_t canvasW,
                int32_t canvasH,
                const ChannelSnapshot &snap,
                const PlotViewState &view);

    // Converts a horizontal pixel delta (mouse drag) into sample pan delta.
    size_t pixelsToSamples(int32_t dxPixels, int32_t canvasW, uint32_t windowSamples, double dpiScale = 1.0) const noexcept;

private:
    void fillRect(int32_t x0, int32_t y0, int32_t x1, int32_t y1, RgbaColor c) noexcept;
    void blendPixel(int32_t x, int32_t y, RgbaColor c, float cov) noexcept;
    void drawHLine(int32_t x0, int32_t x1, int32_t y, RgbaColor c, bool dashed = false) noexcept;
    void drawVLine(int32_t x, int32_t y0, int32_t y1, RgbaColor c, bool dashed = false) noexcept;
    void drawRectOutline(int32_t x0, int32_t y0, int32_t x1, int32_t y1, RgbaColor c) noexcept;
    void drawFilledCircle(int32_t cx, int32_t cy, int32_t r, RgbaColor c) noexcept;
    void drawAaLine(double x0, double y0, double x1, double y1, RgbaColor c, const PlotRect &clip) noexcept;

    static double niceStep(double range, int targetTicks) noexcept;

    struct YTick { int32_t py; double val; };
    struct LegendEntry { int32_t textX; std::string label; };

    int32_t bufW_ = 0;
    int32_t bufH_ = 0;
    std::vector<uint8_t> rgba_;
    std::vector<PlotPoint> decBuf_;
    std::vector<YTick> yTicks_;
    std::vector<LegendEntry> legendEntries_;
    std::vector<std::string> tipLines_;
    std::vector<RgbaColor> tipColors_;
};

} // namespace lazplot
