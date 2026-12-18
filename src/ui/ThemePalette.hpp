#pragma once

#include "core/ChannelStore.hpp"

#include <array>
#include <cstdint>

namespace lazplot {

struct RgbaColor {
    uint8_t r = 0;
    uint8_t g = 0;
    uint8_t b = 0;
    uint8_t a = 255;

    // LCL TColor is 0x00BBGGRR
    constexpr uint32_t toLclColor() const noexcept {
        return static_cast<uint32_t>(r) |
               (static_cast<uint32_t>(g) << 8) |
               (static_cast<uint32_t>(b) << 16);
    }
};

struct PlotPalette {
    RgbaColor outerBg;
    RgbaColor plotBg;
    RgbaColor gridMinor;
    RgbaColor gridMajor;
    RgbaColor zeroAxis;
    RgbaColor border;
    RgbaColor textPrimary;
    RgbaColor textMuted;
    RgbaColor crosshair;
    RgbaColor tooltipBg;
    RgbaColor tooltipBorder;
    RgbaColor badgeLiveBg;
    RgbaColor badgePausedBg;
    std::array<RgbaColor, kMaxChannels> traces;
};

inline const PlotPalette &getPlotPalette(bool darkMode) noexcept {
    static const PlotPalette kDark = {
        {24, 27, 34, 255},    // outerBg
        {17, 20, 27, 255},    // plotBg
        {24, 29, 40, 255},    // gridMinor
        {34, 41, 56, 255},    // gridMajor
        {62, 74, 98, 255},    // zeroAxis
        {52, 60, 76, 255},    // border
        {228, 232, 240, 255}, // textPrimary
        {142, 152, 172, 255}, // textMuted
        {120, 145, 190, 180}, // crosshair
        {26, 30, 40, 224},    // tooltipBg
        {76, 154, 255, 220},  // tooltipBorder
        {22, 128, 86, 255},   // badgeLiveBg
        {196, 118, 24, 255},  // badgePausedBg
        {{
            {0, 229, 160, 255},   // CH1 Emerald
            {255, 159, 67, 255},  // CH2 Amber
            {76, 154, 255, 255},  // CH3 Azure
            {255, 92, 138, 255},  // CH4 Rose
            {197, 134, 255, 255}, // CH5 Violet
            {56, 232, 255, 255},  // CH6 Cyan
            {255, 209, 102, 255}, // CH7 Gold
            {140, 233, 154, 255}, // CH8 Mint
            {255, 127, 80, 255},  // CH9 Coral
            {116, 192, 252, 255}, // CH10 Sky
            {247, 131, 172, 255}, // CH11 Pink
            {169, 227, 75, 255},  // CH12 Lime
            {255, 169, 77, 255},  // CH13 Tangerine
            {145, 167, 255, 255}, // CH14 Periwinkle
            {99, 230, 190, 255},  // CH15 Teal
            {229, 153, 247, 255}, // CH16 Orchid
        }}
    };

    static const PlotPalette kLight = {
        {244, 246, 250, 255}, // outerBg
        {255, 255, 255, 255}, // plotBg
        {240, 243, 248, 255}, // gridMinor
        {222, 228, 238, 255}, // gridMajor
        {165, 178, 198, 255}, // zeroAxis
        {196, 204, 218, 255}, // border
        {30, 36, 48, 255},    // textPrimary
        {92, 104, 124, 255},  // textMuted
        {70, 96, 140, 170},   // crosshair
        {250, 252, 255, 232}, // tooltipBg
        {42, 114, 224, 220},  // tooltipBorder
        {20, 138, 92, 255},   // badgeLiveBg
        {208, 122, 16, 255},  // badgePausedBg
        {{
            {0, 146, 98, 255},    // CH1 Emerald
            {217, 104, 0, 255},   // CH2 Amber
            {24, 104, 228, 255},  // CH3 Azure
            {214, 40, 90, 255},   // CH4 Rose
            {124, 58, 237, 255},  // CH5 Violet
            {2, 132, 199, 255},   // CH6 Cyan
            {180, 118, 0, 255},   // CH7 Ochre
            {21, 128, 61, 255},   // CH8 Forest
            {220, 74, 40, 255},   // CH9 Vermilion
            {37, 99, 235, 255},   // CH10 Royal
            {190, 24, 93, 255},   // CH11 Magenta
            {77, 124, 15, 255},   // CH12 Olive
            {194, 65, 12, 255},   // CH13 Rust
            {79, 70, 229, 255},   // CH14 Indigo
            {13, 148, 136, 255},  // CH15 Teal
            {147, 51, 234, 255},  // CH16 Purple
        }}
    };

    return darkMode ? kDark : kLight;
}

} // namespace lazplot
