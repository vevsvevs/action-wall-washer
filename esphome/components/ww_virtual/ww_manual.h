#pragma once

#include "ww_pipeline.h"
#include "ww_touch.h"

namespace esphome::ww_virtual {

using ManualColor = std::array<float, 3>;
inline constexpr int MEDIUM_GREEN = 135;
inline constexpr int MEDIUM_BLUE = 6;
inline constexpr std::array<ManualColor, 3> MANUAL_SHADES{{
    {1.0f, 80.0f / 255.0f, 0.0f},
    {1.0f, MEDIUM_GREEN / 255.0f, MEDIUM_BLUE / 255.0f},
    {1.0f, 205.0f / 255.0f, 150.0f / 255.0f},
}};

inline constexpr int MANUAL_CHANNEL_MIN = 30;
inline constexpr float SECOND_ZONE = 1.0f / 3.0f;
inline constexpr float THIRD_ZONE = 2.0f / 3.0f;

inline Levels manual_levels(const ManualColor &rgb, float brightness) {
  Levels levels{};
  const float peak = std::max({rgb[0], rgb[1], rgb[2]});
  const float level = std::min(peak * brightness, 1.0f);
  if (!(level > 0.0f)) return levels;

  std::array<int, 3> full{};
  for (size_t c = 0; c < rgb.size(); ++c)
    full[c] = static_cast<int>(std::round(255.0f * rgb[c] / peak));

  // Match the rounded preset so it also works with RGB stored by Home Assistant.
  const bool medium = full == std::array<int, 3>{255, MEDIUM_GREEN, MEDIUM_BLUE};
  int weakest = 255;
  for (size_t c = 0; c < full.size(); ++c) {
    if (medium && c == 2) continue;
    if (full[c] < MANUAL_CHANNEL_MIN)
      full[c] = 0;
    else
      weakest = std::min(weakest, full[c]);
  }

  // Keep the mix at the bottom of the slider. Cap the lift so a faint
  // accent in a custom RGB color cannot force a near-maximum setting.
  constexpr float max_single_zone_minimum = 100.0f;
  const float minimum = std::min(max_single_zone_minimum, 255.0f * MANUAL_CHANNEL_MIN / weakest);
  constexpr std::array<size_t, ZONE_COUNT> order{1, 0, 2};
  const int active = 1 + (level > SECOND_ZONE) + (level > THIRD_ZONE);
  const float progress = active == 1
      ? std::max(0.0f, level - MIN_TOUCH_BRIGHTNESS) / (SECOND_ZONE - MIN_TOUCH_BRIGHTNESS)
      : std::clamp(level * ZONE_COUNT - (active - 1), 0.0f, 1.0f);

  // Keep the strongest channel's total continuous when the zone count changes.
  const float peak_total = active == 1 ? minimum + (255.0f - minimum) * progress
                                       : 255.0f * (active - 1 + progress);
  const float gain = peak_total / 255.0f;

  for (size_t c = 0; c < rgb.size(); ++c) {
    if (full[c] == 0) continue;
    // Keep the small blue contribution steady without lifting the whole mix.
    const int floor = medium && c == 2 ? 1 : MANUAL_CHANNEL_MIN;
    const int sum = std::max(active * floor, static_cast<int>(std::round(full[c] * gain)));
    for (int i = 0; i < active; ++i)
      levels[order[i] * 3 + c] = static_cast<float>(sum / active + (i < sum % active));
  }
  return levels;
}

}  // namespace esphome::ww_virtual
