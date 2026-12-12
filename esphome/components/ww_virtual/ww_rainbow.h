#pragma once

#include "ww_pipeline.h"

namespace esphome::ww_virtual {

// ESPHome's standard Rainbow speed of 10 completes a 65535-unit hue
// cycle in 6553.5 ms. Round to the effect clock's millisecond resolution.
inline constexpr uint32_t RAINBOW_PERIOD_MS = 6554;

// Wall Washer 2.16's curve stretches the first code of an emerging channel.
// Apply it before overall brightness so the effect has the same color path.
inline float low_toe(float value) {
  if (value >= 32.0f) return value;
  if (value <= 12.0f) {
    const float x = value / 12.0f;
    return x * x;
  }
  const float t = (value - 12.0f) / 20.0f;
  const float t2 = t * t;
  const float t3 = t2 * t;
  return 1.0f + 31.0f * (3.0f * t2 - 2.0f * t3) + (20.0f / 6.0f) * (t3 - 2.0f * t2 + t) +
         20.0f * (t3 - t2);
}

inline Levels rainbow_zones(uint32_t elapsed_ms) {
  static constexpr std::array<std::array<float, 3>, 6> colors{{
      {255.0f, 0.0f, 0.0f}, {255.0f, 255.0f, 0.0f}, {0.0f, 255.0f, 0.0f},
      {0.0f, 255.0f, 255.0f}, {0.0f, 0.0f, 255.0f}, {255.0f, 0.0f, 255.0f},
  }};
  const float start = float(elapsed_ms % RAINBOW_PERIOD_MS) * (6.0f / float(RAINBOW_PERIOD_MS));
  Levels result{};
  for (size_t zone = 0; zone < ZONE_COUNT; ++zone) {
    const float phase = start + float(zone) * 0.5f;
    const auto sector = static_cast<size_t>(phase);
    const float fraction = phase - float(sector);
    const auto &from = colors[sector % colors.size()];
    const auto &to = colors[(sector + 1U) % colors.size()];
    for (size_t channel = 0; channel < from.size(); ++channel)
      result[zone * 3 + channel] = low_toe(from[channel] + (to[channel] - from[channel]) * fraction);
  }
  return result;
}

}  // namespace esphome::ww_virtual
