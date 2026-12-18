#include "ui/PlotRenderer.hpp"
#include "core/FloatFormat.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

namespace lazplot {

static inline int32_t scPx(int32_t px, double s) noexcept {
    return static_cast<int32_t>(std::lround(static_cast<double>(px) * s));
}

// Estimates monospace display column width of a UTF-8 string (1 col for Latin/Cyrillic, 2 cols for CJK/Hangul/Fullwidth)
static int32_t estimateUtf8Cols(std::string_view s) noexcept {
    int32_t cols = 0;
    size_t i = 0;
    while (i < s.size()) {
        uint8_t b = static_cast<uint8_t>(s[i]);
        uint32_t cp = b;
        size_t adv = 1;
        if ((b & 0x80u) == 0u) {
            cp = b;
            adv = 1;
        } else if ((b & 0xE0u) == 0xC0u && i + 1 < s.size()) {
            cp = ((b & 0x1Fu) << 6) | (static_cast<uint8_t>(s[i + 1]) & 0x3Fu);
            adv = 2;
        } else if ((b & 0xF0u) == 0xE0u && i + 2 < s.size()) {
            cp = ((b & 0x0Fu) << 12) |
                 ((static_cast<uint8_t>(s[i + 1]) & 0x3Fu) << 6) |
                 (static_cast<uint8_t>(s[i + 2]) & 0x3Fu);
            adv = 3;
        } else if ((b & 0xF8u) == 0xF0u && i + 3 < s.size()) {
            cp = ((b & 0x07u) << 18) |
                 ((static_cast<uint8_t>(s[i + 1]) & 0x3Fu) << 12) |
                 ((static_cast<uint8_t>(s[i + 2]) & 0x3Fu) << 6) |
                 (static_cast<uint8_t>(s[i + 3]) & 0x3Fu);
            adv = 4;
        }
        bool wide = (cp >= 0x1100u && cp <= 0x115Fu) ||
                    (cp >= 0x2E80u && cp <= 0xA4CFu) ||
                    (cp >= 0xAC00u && cp <= 0xD7A3u) ||
                    (cp >= 0xF900u && cp <= 0xFAFFu) ||
                    (cp >= 0xFE10u && cp <= 0xFE6Fu) ||
                    (cp >= 0xFF00u && cp <= 0xFF60u) ||
                    (cp >= 0xFFE0u && cp <= 0xFFE6u) ||
                    (cp >= 0x20000u && cp <= 0x3FFFDu);
        cols += wide ? 2 : 1;
        i += adv;
    }
    return cols;
}

PlotRect PlotRenderer::computePlotRect(int32_t canvasW, int32_t canvasH, double dpiScale) const noexcept {
    const double s = std::clamp(dpiScale, 1.0, 3.0);
    PlotRect r;
    const int32_t marginL = scPx(68, s);
    const int32_t marginT = scPx(30, s);
    const int32_t marginR = scPx(18, s);
    const int32_t marginB = scPx(28, s);
    r.left = std::clamp<int32_t>(marginL, 0, std::max<int32_t>(0, canvasW - 1));
    r.top = std::clamp<int32_t>(marginT, 0, std::max<int32_t>(0, canvasH - 1));
    r.right = std::clamp<int32_t>(canvasW - marginR, r.left, canvasW);
    r.bottom = std::clamp<int32_t>(canvasH - marginB, r.top, canvasH);
    return r;
}

size_t PlotRenderer::pixelsToSamples(int32_t dxPixels, int32_t canvasW, uint32_t windowSamples, double dpiScale) const noexcept {
    PlotRect pr = computePlotRect(canvasW, 200, dpiScale);
    int32_t pw = std::max<int32_t>(1, pr.width());
    double s = (static_cast<double>(std::abs(dxPixels)) * static_cast<double>(windowSamples)) / static_cast<double>(pw);
    return static_cast<size_t>(std::max(0.0, s));
}

void PlotRenderer::fillRect(int32_t x0, int32_t y0, int32_t x1, int32_t y1, RgbaColor c) noexcept {
    x0 = std::clamp<int32_t>(x0, 0, bufW_);
    y0 = std::clamp<int32_t>(y0, 0, bufH_);
    x1 = std::clamp<int32_t>(x1, 0, bufW_);
    y1 = std::clamp<int32_t>(y1, 0, bufH_);
    if (x0 >= x1 || y0 >= y1) return;

    if (c.a == 255) {
        for (int32_t y = y0; y < y1; ++y) {
            uint8_t *row = rgba_.data() + static_cast<size_t>(y) * static_cast<size_t>(bufW_) * 4u + static_cast<size_t>(x0) * 4u;
            for (int32_t x = x0; x < x1; ++x) {
                row[0] = c.r;
                row[1] = c.g;
                row[2] = c.b;
                row[3] = 255;
                row += 4;
            }
        }
    } else {
        const float alpha = static_cast<float>(c.a) / 255.0f;
        const float inv = 1.0f - alpha;
        for (int32_t y = y0; y < y1; ++y) {
            uint8_t *row = rgba_.data() + static_cast<size_t>(y) * static_cast<size_t>(bufW_) * 4u + static_cast<size_t>(x0) * 4u;
            for (int32_t x = x0; x < x1; ++x) {
                row[0] = static_cast<uint8_t>(c.r * alpha + row[0] * inv);
                row[1] = static_cast<uint8_t>(c.g * alpha + row[1] * inv);
                row[2] = static_cast<uint8_t>(c.b * alpha + row[2] * inv);
                row[3] = 255;
                row += 4;
            }
        }
    }
}

void PlotRenderer::blendPixel(int32_t x, int32_t y, RgbaColor c, float cov) noexcept {
    if (x < 0 || y < 0 || x >= bufW_ || y >= bufH_ || cov <= 0.0f) return;
    float alpha = std::clamp(cov, 0.0f, 1.0f) * (static_cast<float>(c.a) / 255.0f);
    if (alpha <= 0.002f) return;
    uint8_t *p = rgba_.data() + (static_cast<size_t>(y) * static_cast<size_t>(bufW_) + static_cast<size_t>(x)) * 4u;
    if (alpha >= 0.995f) {
        p[0] = c.r;
        p[1] = c.g;
        p[2] = c.b;
        p[3] = 255;
    } else {
        float inv = 1.0f - alpha;
        p[0] = static_cast<uint8_t>(c.r * alpha + p[0] * inv);
        p[1] = static_cast<uint8_t>(c.g * alpha + p[1] * inv);
        p[2] = static_cast<uint8_t>(c.b * alpha + p[2] * inv);
        p[3] = 255;
    }
}

void PlotRenderer::drawHLine(int32_t x0, int32_t x1, int32_t y, RgbaColor c, bool dashed) noexcept {
    if (y < 0 || y >= bufH_) return;
    if (x0 > x1) std::swap(x0, x1);
    x0 = std::clamp<int32_t>(x0, 0, bufW_ - 1);
    x1 = std::clamp<int32_t>(x1, 0, bufW_ - 1);
    for (int32_t x = x0; x <= x1; ++x) {
        if (dashed && ((x & 7) >= 4)) continue;
        blendPixel(x, y, c, 1.0f);
    }
}

void PlotRenderer::drawVLine(int32_t x, int32_t y0, int32_t y1, RgbaColor c, bool dashed) noexcept {
    if (x < 0 || x >= bufW_) return;
    if (y0 > y1) std::swap(y0, y1);
    y0 = std::clamp<int32_t>(y0, 0, bufH_ - 1);
    y1 = std::clamp<int32_t>(y1, 0, bufH_ - 1);
    for (int32_t y = y0; y <= y1; ++y) {
        if (dashed && ((y & 7) >= 4)) continue;
        blendPixel(x, y, c, 1.0f);
    }
}

void PlotRenderer::drawRectOutline(int32_t x0, int32_t y0, int32_t x1, int32_t y1, RgbaColor c) noexcept {
    drawHLine(x0, x1 - 1, y0, c);
    drawHLine(x0, x1 - 1, y1 - 1, c);
    drawVLine(x0, y0, y1 - 1, c);
    drawVLine(x1 - 1, y0, y1 - 1, c);
}

void PlotRenderer::drawFilledCircle(int32_t cx, int32_t cy, int32_t r, RgbaColor c) noexcept {
    for (int32_t dy = -r; dy <= r; ++dy) {
        for (int32_t dx = -r; dx <= r; ++dx) {
            float d = std::sqrt(static_cast<float>(dx * dx + dy * dy));
            if (d <= static_cast<float>(r) + 0.5f) {
                float cov = std::clamp(static_cast<float>(r) + 0.5f - d, 0.0f, 1.0f);
                blendPixel(cx + dx, cy + dy, c, cov);
            }
        }
    }
}

// Liang-Barsky double-precision clip + Xiaolin Wu anti-aliased line renderer.
// Clipping in double before casting prevents int32 overflow UB & phantom lines on extreme samples.
void PlotRenderer::drawAaLine(double x0, double y0, double x1, double y1, RgbaColor c, const PlotRect &clip) noexcept {
    if (!std::isfinite(x0) || !std::isfinite(y0) || !std::isfinite(x1) || !std::isfinite(y1)) return;
    if (clip.width() <= 0 || clip.height() <= 0) return;

    const double minX = static_cast<double>(clip.left) - 1.0;
    const double maxX = static_cast<double>(clip.right) + 1.0;
    const double minY = static_cast<double>(clip.top) - 1.0;
    const double maxY = static_cast<double>(clip.bottom) + 1.0;

    double t0 = 0.0;
    double t1 = 1.0;
    const double ddx = x1 - x0;
    const double ddy = y1 - y0;
    auto clipEdge = [&](double p, double q) -> bool {
        if (p == 0.0) return q >= 0.0;
        double r = q / p;
        if (p < 0.0) {
            if (r > t1) return false;
            if (r > t0) t0 = r;
        } else {
            if (r < t0) return false;
            if (r < t1) t1 = r;
        }
        return true;
    };
    if (!clipEdge(-ddx, x0 - minX) || !clipEdge(ddx, maxX - x0) ||
        !clipEdge(-ddy, y0 - minY) || !clipEdge(ddy, maxY - y0)) {
        return;
    }

    const double cx0 = x0 + t0 * ddx;
    const double cy0 = y0 + t0 * ddy;
    const double cx1 = x0 + t1 * ddx;
    const double cy1 = y0 + t1 * ddy;

    float fx0 = static_cast<float>(cx0);
    float fy0 = static_cast<float>(cy0);
    float fx1 = static_cast<float>(cx1);
    float fy1 = static_cast<float>(cy1);

    auto plot = [&](int32_t px, int32_t py, float cov) {
        if (px >= clip.left && px < clip.right && py >= clip.top && py < clip.bottom) {
            blendPixel(px, py, c, cov);
        }
    };

    bool steep = std::fabs(fy1 - fy0) > std::fabs(fx1 - fx0);
    if (steep) {
        std::swap(fx0, fy0);
        std::swap(fx1, fy1);
    }
    if (fx0 > fx1) {
        std::swap(fx0, fx1);
        std::swap(fy0, fy1);
    }

    float dx = fx1 - fx0;
    float dy = fy1 - fy0;
    float gradient = (dx < 1e-4f) ? 0.0f : (dy / dx);

    auto fpart = [](float v) { return v - std::floor(v); };
    auto rfpart = [&](float v) { return 1.0f - fpart(v); };

    // First endpoint
    float xend = std::round(fx0);
    float yend = fy0 + gradient * (xend - fx0);
    float xgap = rfpart(fx0 + 0.5f);
    int32_t xpxl1 = static_cast<int32_t>(xend);
    int32_t ypxl1 = static_cast<int32_t>(std::floor(yend));
    if (steep) {
        plot(ypxl1, xpxl1, rfpart(yend) * xgap);
        plot(ypxl1 + 1, xpxl1, fpart(yend) * xgap);
    } else {
        plot(xpxl1, ypxl1, rfpart(yend) * xgap);
        plot(xpxl1, ypxl1 + 1, fpart(yend) * xgap);
    }
    float intery = yend + gradient;

    // Second endpoint
    xend = std::round(fx1);
    yend = fy1 + gradient * (xend - fx1);
    xgap = fpart(fx1 + 0.5f);
    int32_t xpxl2 = static_cast<int32_t>(xend);
    int32_t ypxl2 = static_cast<int32_t>(std::floor(yend));
    if (steep) {
        plot(ypxl2, xpxl2, rfpart(yend) * xgap);
        plot(ypxl2 + 1, xpxl2, fpart(yend) * xgap);
    } else {
        plot(xpxl2, ypxl2, rfpart(yend) * xgap);
        plot(xpxl2, ypxl2 + 1, fpart(yend) * xgap);
    }

    int32_t minLoop = steep ? clip.top : clip.left;
    int32_t maxLoop = steep ? (clip.bottom - 1) : (clip.right - 1);
    int32_t startX = std::max(xpxl1 + 1, minLoop - 1);
    int32_t endX = std::min(xpxl2 - 1, maxLoop + 1);
    if (startX > xpxl1 + 1) {
        intery += gradient * static_cast<float>(startX - (xpxl1 + 1));
    }

    if (steep) {
        for (int32_t x = startX; x <= endX; ++x) {
            int32_t iy = static_cast<int32_t>(std::floor(intery));
            plot(iy, x, rfpart(intery));
            plot(iy + 1, x, fpart(intery));
            intery += gradient;
        }
    } else {
        for (int32_t x = startX; x <= endX; ++x) {
            int32_t iy = static_cast<int32_t>(std::floor(intery));
            plot(x, iy, rfpart(intery));
            plot(x, iy + 1, fpart(intery));
            intery += gradient;
        }
    }
}

double PlotRenderer::niceStep(double range, int targetTicks) noexcept {
    if (range <= 0.0 || !std::isfinite(range) || targetTicks <= 0) return 1.0;
    double rough = range / static_cast<double>(targetTicks);
    double exp10 = std::pow(10.0, std::floor(std::log10(rough)));
    double frac = rough / exp10;
    double niceFrac = 1.0;
    if (frac <= 1.5) niceFrac = 1.0;
    else if (frac <= 3.0) niceFrac = 2.0;
    else if (frac <= 7.0) niceFrac = 5.0;
    else niceFrac = 10.0;
    return niceFrac * exp10;
}

void PlotRenderer::render(laz::Canvas &cv,
                          int32_t canvasW,
                          int32_t canvasH,
                          const ChannelSnapshot &snap,
                          const PlotViewState &view) {
    if (canvasW < 32 || canvasH < 32) return;

    if (bufW_ != canvasW || bufH_ != canvasH) {
        bufW_ = canvasW;
        bufH_ = canvasH;
        rgba_.resize(static_cast<size_t>(bufW_) * static_cast<size_t>(bufH_) * 4u);
    }

    const PlotPalette &pal = getPlotPalette(view.darkMode);
    const PlotRect pr = computePlotRect(canvasW, canvasH, view.dpiScale);
    const int32_t pw = pr.width();
    const int32_t ph = pr.height();
    if (pw < 16 || ph < 16) {
        fillRect(0, 0, bufW_, bufH_, pal.outerBg);
        cv.blitRgba(0, 0, bufW_, bufH_, rgba_.data(), bufW_ * 4);
        return;
    }

    // 1. Background & inner plot area
    fillRect(0, 0, bufW_, bufH_, pal.outerBg);
    fillRect(pr.left, pr.top, pr.right, pr.bottom, pal.plotBg);

    // 2. Visible sample range [startIdx, endIdx)
    const size_t total = snap.sampleCount;
    const size_t winN = std::clamp<size_t>(view.windowSamples, 10, kChannelCapacity);
    size_t pan = std::min(view.panOffsetFromEnd, (total > winN) ? (total - winN) : 0u);
    size_t endIdx = (total > pan) ? (total - pan) : 0u;
    size_t startIdx = (endIdx > winN) ? (endIdx - winN) : 0u;
    size_t visCount = (endIdx > startIdx) ? (endIdx - startIdx) : 0u;

    // 3. Determine Y range
    double yMin = view.manualYMin;
    double yMax = view.manualYMax;
    if (view.autoScaleY && visCount > 0 && snap.activeChannels > 0) {
        bool foundAny = false;
        double dMin = 0.0;
        double dMax = 0.0;
        for (size_t ch = 0; ch < snap.activeChannels; ++ch) {
            if (!snap.meta[ch].enabled || snap.channels[ch].size() < endIdx) continue;
            const double *ptr = snap.channels[ch].data();
            for (size_t i = startIdx; i < endIdx; ++i) {
                double v = ptr[i];
                if (!std::isfinite(v)) continue;
                if (!foundAny) {
                    dMin = dMax = v;
                    foundAny = true;
                } else {
                    if (v < dMin) dMin = v;
                    if (v > dMax) dMax = v;
                }
            }
        }
        if (foundAny) {
            double span = dMax - dMin;
            if (span < 1e-6) {
                double pad = std::max(1.0, std::fabs(dMax) * 0.1);
                yMin = dMin - pad;
                yMax = dMax + pad;
            } else {
                double pad = span * 0.12;
                yMin = dMin - pad;
                yMax = dMax + pad;
            }
        }
    }
    if (!std::isfinite(yMin) || !std::isfinite(yMax) || yMax <= yMin) {
        yMin = -10.0;
        yMax = 10.0;
    }

    const double ySpan = yMax - yMin;
    auto valToY = [&](double v) -> double {
        double frac = (v - yMin) / ySpan;
        return static_cast<double>(pr.bottom - 1) - frac * static_cast<double>(ph - 2);
    };
    auto idxToX = [&](size_t idx) -> double {
        if (winN <= 1) return static_cast<double>(pr.left);
        double rel = static_cast<double>(idx - startIdx) / static_cast<double>(std::max<size_t>(1, winN - 1));
        return static_cast<double>(pr.left) + rel * static_cast<double>(pw - 1);
    };

    // 4. Gridlines (Y nice ticks + 8 vertical divisions + zero axis)
    const double dpi = std::clamp(view.dpiScale, 1.0, 3.0);
    const double yStep = niceStep(ySpan, std::clamp(ph / std::max<int32_t>(24, scPx(55, dpi)), 3, 10));
    yTicks_.clear();
    if (yStep > 0.0 && std::isfinite(yStep)) {
        const double firstTick = std::ceil(yMin / yStep) * yStep;
        int iter = 0;
        for (double tv = firstTick; tv <= yMax + yStep * 0.001 && yTicks_.size() < 20 && iter < 64; ++iter) {
            double yCoord = valToY(tv);
            if (std::isfinite(yCoord) && yCoord >= static_cast<double>(pr.top + 4) && yCoord <= static_cast<double>(pr.bottom - 4)) {
                int32_t py = static_cast<int32_t>(std::lround(yCoord));
                drawHLine(pr.left, pr.right - 1, py, pal.gridMajor);
                yTicks_.push_back({py, tv});
            }
            double nextTv = tv + yStep;
            if (!(nextTv > tv)) break; // guard against IEEE-754 ULP stall at large magnitudes
            tv = nextTv;
        }
    }
    // Zero reference line
    if (yMin < 0.0 && yMax > 0.0) {
        double zyCoord = valToY(0.0);
        if (std::isfinite(zyCoord) && zyCoord >= static_cast<double>(pr.top) && zyCoord < static_cast<double>(pr.bottom)) {
            int32_t zy = static_cast<int32_t>(std::lround(zyCoord));
            drawHLine(pr.left, pr.right - 1, zy, pal.zeroAxis);
        }
    }
    // Vertical gridlines (8 major columns)
    const int xDivs = 8;
    for (int i = 1; i < xDivs; ++i) {
        int32_t px = pr.left + (pw * i) / xDivs;
        drawVLine(px, pr.top, pr.bottom - 1, pal.gridMajor);
    }

    // 5. Render each enabled channel with Min-Max peak-preserving decimation + Xiaolin Wu AA
    if (visCount == 1 && snap.activeChannels > 0) {
        const int32_t ptR = std::max<int32_t>(2, scPx(2, dpi));
        for (size_t ch = 0; ch < snap.activeChannels; ++ch) {
            if (!snap.meta[ch].enabled || snap.channels[ch].size() <= startIdx) continue;
            double v = snap.channels[ch][startIdx];
            if (!std::isfinite(v)) continue;
            double yd = valToY(v);
            if (!std::isfinite(yd) || yd < static_cast<double>(pr.top) || yd >= static_cast<double>(pr.bottom)) continue;
            RgbaColor col = pal.traces[snap.meta[ch].colorIndex % kMaxChannels];
            drawFilledCircle(static_cast<int32_t>(std::lround(idxToX(startIdx))), static_cast<int32_t>(std::lround(yd)), ptR, col);
        }
    } else if (visCount >= 2 && snap.activeChannels > 0) {
        for (size_t ch = 0; ch < snap.activeChannels; ++ch) {
            if (!snap.meta[ch].enabled || snap.channels[ch].size() < endIdx) continue;
            RgbaColor col = pal.traces[snap.meta[ch].colorIndex % kMaxChannels];
            decimateMinMax(snap.channels[ch].data(), snap.channels[ch].size(),
                           startIdx, endIdx, static_cast<size_t>(std::max<int32_t>(1, pw)), decBuf_);
            if (decBuf_.size() < 2) continue;

            double prevX = idxToX(decBuf_[0].sampleIndex);
            double prevY = valToY(decBuf_[0].value);
            for (size_t k = 1; k < decBuf_.size(); ++k) {
                double curX = idxToX(decBuf_[k].sampleIndex);
                double curY = valToY(decBuf_[k].value);
                drawAaLine(prevX, prevY, curX, curY, col, pr);
                // Subtle second pass shifted for crisp visibility on HiDPI displays
                drawAaLine(prevX, prevY + 0.75 * dpi, curX, curY + 0.75 * dpi,
                           {col.r, col.g, col.b, 145}, pr);
                prevX = curX;
                prevY = curY;
            }
        }
    }

    // 6. Plot frame border
    drawRectOutline(pr.left, pr.top, pr.right, pr.bottom, pal.border);

    // 7. Legend swatch dots & LIVE/PAUSED badge pill in top header strip
    const std::string &badgeTxt = view.i18n
                                      ? view.i18n->tr(view.paused ? StrId::BadgePaused : StrId::BadgeLive)
                                      : (view.paused ? std::string("PAUSED") : std::string("LIVE"));
    int32_t badgeW = scPx(std::max<int32_t>(46, estimateUtf8Cols(badgeTxt) * 8 + 18), dpi);
    fillRect(pr.left, scPx(5, dpi), pr.left + badgeW, scPx(25, dpi), view.paused ? pal.badgePausedBg : pal.badgeLiveBg);

    int32_t legendX = pr.left + badgeW + scPx(14, dpi);
    legendEntries_.clear();
    for (size_t ch = 0; ch < snap.activeChannels; ++ch) {
        if (legendX > pr.right - scPx(80, dpi)) break;
        RgbaColor col = pal.traces[snap.meta[ch].colorIndex % kMaxChannels];
        if (!snap.meta[ch].enabled) {
            col.a = 70;
        }
        fillRect(legendX, scPx(11, dpi), legendX + scPx(10, dpi), scPx(19, dpi), col);
        std::string lbl = snap.meta[ch].name;
        if (snap.meta[ch].hasData) {
            lbl += ": " + floatfmt::formatCompact(snap.meta[ch].latest, 3);
        }
        int32_t lblCols = estimateUtf8Cols(lbl);
        legendEntries_.push_back({legendX + scPx(14, dpi), std::move(lbl)});
        legendX += scPx(18 + lblCols * 7 + 12, dpi);
    }

    // 8. Cursor crosshair + highlight markers + tooltip card backing
    bool showTooltip = false;
    size_t hoverSampleIdx = 0;
    int32_t tipX = 0, tipY = 0, tipW = 0, tipH = 0;
    tipLines_.clear();
    tipColors_.clear();

    if (view.cursorActive && pr.contains(view.cursorX, view.cursorY) && visCount > 0) {
        drawVLine(view.cursorX, pr.top + 1, pr.bottom - 2, pal.crosshair, true);
        drawHLine(pr.left + 1, pr.right - 2, view.cursorY, pal.crosshair, true);

        double rel = static_cast<double>(view.cursorX - pr.left) / static_cast<double>(std::max<int32_t>(1, pw - 1));
        size_t off = static_cast<size_t>(std::round(rel * static_cast<double>(std::max<size_t>(1, winN - 1))));
        hoverSampleIdx = std::min(startIdx + off, endIdx - 1);

        uint64_t globalIdx = (snap.totalSamplesSeen >= snap.sampleCount)
                                 ? (snap.totalSamplesSeen - snap.sampleCount + hoverSampleIdx)
                                 : hoverSampleIdx;
        std::string sampleHdr = view.i18n
                                    ? view.i18n->format(StrId::PlotSampleFmt, std::to_string(globalIdx))
                                    : ("Sample #" + std::to_string(globalIdx));
        tipLines_.push_back(std::move(sampleHdr));
        tipColors_.push_back(pal.textMuted);

        const int32_t markerR = std::max<int32_t>(3, scPx(3, dpi));
        for (size_t ch = 0; ch < snap.activeChannels && tipLines_.size() <= 9; ++ch) {
            if (!snap.meta[ch].enabled || snap.channels[ch].size() <= hoverSampleIdx) continue;
            double v = snap.channels[ch][hoverSampleIdx];
            RgbaColor col = pal.traces[snap.meta[ch].colorIndex % kMaxChannels];
            if (std::isfinite(v)) {
                double xd = idxToX(hoverSampleIdx);
                double yd = valToY(v);
                if (std::isfinite(xd) && std::isfinite(yd) &&
                    xd >= static_cast<double>(pr.left) && xd < static_cast<double>(pr.right) &&
                    yd >= static_cast<double>(pr.top) && yd < static_cast<double>(pr.bottom)) {
                    drawFilledCircle(static_cast<int32_t>(std::lround(xd)), static_cast<int32_t>(std::lround(yd)), markerR, col);
                }
            }
            tipLines_.push_back(snap.meta[ch].name + ": " + floatfmt::formatCompact(v, 4));
            tipColors_.push_back(col);
        }

        int32_t maxCols = 12;
        for (const auto &l : tipLines_) maxCols = std::max(maxCols, estimateUtf8Cols(l));
        const int32_t tipLineH = scPx(16, dpi);
        tipW = scPx(std::min<int32_t>(260, maxCols * 7 + 34), dpi);
        tipH = static_cast<int32_t>(tipLines_.size()) * tipLineH + scPx(12, dpi);
        tipX = view.cursorX + scPx(14, dpi);
        tipY = view.cursorY + scPx(12, dpi);
        if (tipX + tipW > pr.right - 4) tipX = view.cursorX - tipW - scPx(14, dpi);
        if (tipY + tipH > pr.bottom - 4) tipY = pr.bottom - tipH - 4;
        tipX = std::max(pr.left + 4, tipX);
        tipY = std::max(pr.top + 4, tipY);

        fillRect(tipX, tipY, tipX + tipW, tipY + tipH, pal.tooltipBg);
        drawRectOutline(tipX, tipY, tipX + tipW, tipY + tipH, pal.tooltipBorder);
        // Color swatch dots beside each channel readout inside tooltip
        for (size_t i = 1; i < tipLines_.size(); ++i) {
            int32_t sy = tipY + scPx(10, dpi) + static_cast<int32_t>(i) * tipLineH;
            fillRect(tipX + scPx(7, dpi), sy, tipX + scPx(13, dpi), sy + scPx(6, dpi), tipColors_[i]);
        }
        showTooltip = true;
    }

    // 9. Single fast RGBA push to LCL Canvas
    cv.blitRgba(0, 0, bufW_, bufH_, rgba_.data(), bufW_ * 4);

    // 10. Crisp native vector text overlay (bsClear = 1)
    cv.brush(0, 1);
    cv.font("", 9, 0x00FFFFFFu, 1);
    cv.textOut(pr.left + scPx(8, dpi), scPx(7, dpi), badgeTxt);

    cv.font("", 9, pal.textPrimary.toLclColor(), 0);
    for (const auto &le : legendEntries_) {
        cv.textOut(le.textX, scPx(7, dpi), le.label);
    }

    cv.font("", 8, pal.textMuted.toLclColor(), 0);
    for (const auto &yt : yTicks_) {
        std::string txt = floatfmt::formatCompact(yt.val, 3);
        int32_t approxW = scPx(static_cast<int32_t>(txt.size()) * 6, dpi);
        int32_t tx = std::max<int32_t>(4, pr.left - approxW - scPx(8, dpi));
        cv.textOut(tx, yt.py - scPx(6, dpi), txt);
    }

    // X-axis sample indices
    uint64_t baseGlobal = (snap.totalSamplesSeen >= snap.sampleCount)
                              ? (snap.totalSamplesSeen - snap.sampleCount)
                              : 0u;
    const int32_t maxXLabelLeft = std::max(pr.left, pr.right - scPx(36, dpi));
    for (int i = 0; i <= xDivs; i += 2) {
        int32_t px = pr.left + (pw * i) / xDivs;
        size_t sIdx = startIdx + static_cast<size_t>((static_cast<uint64_t>(winN) * static_cast<uint64_t>(i)) / static_cast<uint64_t>(xDivs));
        std::string xLbl = std::to_string(baseGlobal + sIdx);
        int32_t tx = std::clamp<int32_t>(px - scPx(static_cast<int32_t>(xLbl.size()) * 3, dpi), pr.left, maxXLabelLeft);
        cv.textOut(tx, pr.bottom + scPx(5, dpi), xLbl);
    }

    if (visCount == 0) {
        cv.font("", 10, pal.textMuted.toLclColor(), 0);
        const std::string &hint = view.i18n
                                      ? view.i18n->tr(StrId::PlotWaitingHint)
                                      : std::string("Waiting for telemetry... Click Connect (Demo / Serial / TCP / UDP)");
        int32_t approxHalfW = scPx(std::min<int32_t>(260, (estimateUtf8Cols(hint) * 7) / 2), dpi);
        int32_t emptyX = std::max(pr.left + scPx(8, dpi), pr.left + pw / 2 - approxHalfW);
        cv.textOut(emptyX, pr.top + ph / 2 - scPx(8, dpi), hint);
    }

    if (showTooltip) {
        const int32_t tipLineH = scPx(16, dpi);
        for (size_t i = 0; i < tipLines_.size(); ++i) {
            cv.font("", 8, (i == 0 ? pal.textMuted : pal.textPrimary).toLclColor(), i == 0 ? 0 : 1);
            int32_t textLeft = (i == 0) ? (tipX + scPx(8, dpi)) : (tipX + scPx(18, dpi));
            cv.textOut(textLeft, tipY + scPx(6, dpi) + static_cast<int32_t>(i) * tipLineH, tipLines_[i]);
        }
    }
}

} // namespace lazplot
