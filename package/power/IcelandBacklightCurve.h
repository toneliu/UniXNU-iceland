// SPDX-License-Identifier: BSD-2-Clause-Patent
//
// OPD2513 panel luminance calibration shared by the KTZ8869 driver and its host tests.
//
// The points come from OxygenOS's display_brightness_config_P_D.xml:
//   410 -> 6.3 nits, 819 -> 30.3, 1228 -> 74.7, 1638 -> 140.9,
//   2048 -> 229.0, 2457 -> 338.0, 2866 -> 466.8, 3276 -> 612.8,
//   3686 -> 775.9, 4095 -> 951.0.
// The stock manual ceiling is 3542, which is 718.6 nits on this curve.

#ifndef ICELAND_BACKLIGHT_CURVE_H
#define ICELAND_BACKLIGHT_CURVE_H

#include <stdint.h>

namespace IcelandBacklightCurve {

constexpr uint32_t kMaxLevel = 3542u;
constexpr uint32_t kMinNits = 2u;
constexpr uint32_t kMinMilliNits = kMinNits * 1000u;
// Rounded from the curve at the stock manual ceiling (718616 mNits).
constexpr uint32_t kMaxNits = 719u;
constexpr uint32_t kMaxMilliNits = kMaxNits * 1000u;
constexpr uint32_t kMidNits = 183u;
constexpr uint32_t kMinLevel = 130u;
constexpr uint32_t kMarketingSampleCount = 17u;

struct Point {
    uint32_t level;
    uint32_t milliNits;
};

inline constexpr Point kCurve[] = {
    { 410u,   6300u },
    { 819u,  30300u },
    { 1228u, 74700u },
    { 1638u, 140900u },
    { 2048u, 229000u },
    { 2457u, 338000u },
    { 2866u, 466800u },
    { 3276u, 612800u },
    { 3686u, 775900u },
    { 4095u, 951000u },
};

inline uint32_t interpolate(const Point &lo, const Point &hi, uint32_t level) {
    const uint64_t span = hi.level - lo.level;
    const uint64_t nits = hi.milliNits - lo.milliNits;
    return lo.milliNits +
           (uint32_t)(((uint64_t)(level - lo.level) * nits + span / 2u) / span);
}

// A zero hardware level is off. The stock manual range is interpolated on the
// panel's measured luminance curve and rounded to whole millinits.
inline uint32_t levelToMilliNits(uint32_t level) {
    if (level == 0u) return 0u;
    if (level >= kMaxLevel) return kMaxMilliNits;

    Point lo = { 0u, 0u };
    for (const Point &hi : kCurve) {
        if (level <= hi.level) {
            const uint32_t milli = interpolate(lo, hi, level);
            return milli < kMinMilliNits ? kMinMilliNits : milli;
        }
        lo = hi;
    }
    return kMaxMilliNits;
}

// Return the lowest hardware level that darkens the measured panel curve to
// at least the requested luminance. Positive requests never turn the panel off.
inline uint32_t milliNitsToLevel(uint32_t milliNits) {
    if (milliNits == 0u) return 0u;
    if (milliNits <= kMinMilliNits) return kMinLevel;
    if (milliNits >= kMaxMilliNits) return kMaxLevel;

    uint32_t low = kMinLevel;
    uint32_t high = kMaxLevel;
    while (low < high) {
        const uint32_t middle = low + (high - low) / 2u;
        if (levelToMilliNits(middle) < milliNits) low = middle + 1u;
        else high = middle;
    }
    return low;
}

// CoreBrightness's marketing table contains equally spaced slider samples.
// Sample each physical hardware step so an uncalibrated slider position also
// tracks the panel rather than inventing a linear nits response.
inline uint32_t marketingSampleLevel(uint32_t index) {
    if (index == 0u) return kMinLevel;
    if (index >= kMarketingSampleCount - 1u) return kMaxLevel;
    const uint32_t span = kMaxLevel - kMinLevel;
    return kMinLevel +
           (uint32_t)(((uint64_t)span * index + (kMarketingSampleCount - 1u) / 2u) /
                      (kMarketingSampleCount - 1u));
}

inline uint32_t marketingSampleMilliNits(uint32_t index) {
    const uint32_t milli = levelToMilliNits(marketingSampleLevel(index));
    return milli < kMinMilliNits ? kMinMilliNits : milli;
}

}  // namespace IcelandBacklightCurve

#endif  // ICELAND_BACKLIGHT_CURVE_H
