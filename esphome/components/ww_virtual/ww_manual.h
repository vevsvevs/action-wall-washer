#pragma once

#include "ww_pipeline.h"
#include "ww_touch.h"

namespace esphome::ww_virtual {

using ManualColor = std::array<float, 3>;
inline constexpr std::array<ManualColor, 3> MANUAL_SHADES{{
    {1.0f, 0.20f, 0.015f},
    {1.0f, 0.35f, 0.05f},
    {1.0f, 0.59f, 0.22f},
}};

// 34 is the first integer peak where the warm preset's blue (1.5%)
// rounds to one. This is a digital threshold, pending optical calibration.
inline constexpr int MANUAL_FLOOR = 34;

inline Levels manual_levels(const ManualColor &rgb, float brightness) {
  Levels levels{};
  const float peak = std::max({rgb[0], rgb[1], rgb[2]});
  const float requested = peak * brightness * 255.0f;
  if (!(requested > 0.0f)) return levels;

  if (requested >= MANUAL_FLOOR) {
    // Keep fractional levels for the normal ESPHome transition above the floor.
    for (size_t c = 0; c < 3; ++c) {
      const float level = std::max(1.0f, rgb[c] * brightness * 255.0f);
      for (size_t z = 0; z < ZONE_COUNT; ++z) levels[z * 3 + c] = level;
    }
    return levels;
  }

  // Map the bottom of the slider to one through three zones' worth of
  // light. Redistribute the same total when adding a zone, center first.
  constexpr std::array<size_t, ZONE_COUNT> order{1, 0, 2};
  constexpr float start = MIN_TOUCH_BRIGHTNESS * 255.0f;
  const float fraction = std::max(0.0f, requested - start) / (MANUAL_FLOOR - start);
  const int total = MANUAL_FLOOR + static_cast<int>(fraction * (ZONE_COUNT - 1) * MANUAL_FLOOR + 0.5f);
  const int active = total / MANUAL_FLOOR;
  for (size_t c = 0; c < 3; ++c) {
    const int base = std::max(1, static_cast<int>(rgb[c] / peak * MANUAL_FLOOR + 0.5f));
    // Round once across the lit zones. Any extra codes stay on fixed
    // pixels, so even a fractional brightness needs no temporal modulation.
    const int sum = (base * total + MANUAL_FLOOR / 2) / MANUAL_FLOOR;
    for (int i = 0; i < active; ++i)
      levels[order[i] * 3 + c] = static_cast<float>(sum / active + (i < sum % active));
  }
  return levels;
}

}  // namespace esphome::ww_virtual
