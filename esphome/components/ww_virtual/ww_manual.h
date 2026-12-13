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

inline constexpr int MANUAL_CHANNEL_MIN = 85;
inline constexpr float SECOND_ZONE = 1.0f / 3.0f;
inline constexpr float THIRD_ZONE = 2.0f / 3.0f;

inline Levels manual_levels(const ManualColor &rgb, float brightness) {
  Levels levels{};
  const float peak = std::max({rgb[0], rgb[1], rgb[2]});
  const float level = std::min(peak * brightness, 1.0f);
  if (!(level > 0.0f)) return levels;

  constexpr std::array<size_t, ZONE_COUNT> order{1, 0, 2};
  const int active = 1 + (level > SECOND_ZONE) + (level > THIRD_ZONE);
  const float progress = active == 1
      ? std::max(0.0f, level - MIN_TOUCH_BRIGHTNESS) / (SECOND_ZONE - MIN_TOUCH_BRIGHTNESS)
      : std::clamp(level * ZONE_COUNT - (active - 1), 0.0f, 1.0f);

  constexpr float channel_span = 255 - MANUAL_CHANNEL_MIN;
  const int base = active * MANUAL_CHANNEL_MIN;
  // Keep the strongest channel's total continuous when the zone count changes.
  const float peak_total = active == 1 ? MANUAL_CHANNEL_MIN + channel_span * progress
                                       : 255.0f * (active - 1 + progress);
  const float gain = (peak_total - base) / channel_span;

  for (size_t c = 0; c < rgb.size(); ++c) {
    if (rgb[c] <= 0.0f) continue;
    // Apply the requested color within the range above the new zero.
    const float full = std::round(channel_span * rgb[c] / peak);
    const int sum = base + static_cast<int>(std::round(full * gain));
    for (int i = 0; i < active; ++i)
      levels[order[i] * 3 + c] = static_cast<float>(sum / active + (i < sum % active));
  }
  return levels;
}

}  // namespace esphome::ww_virtual
