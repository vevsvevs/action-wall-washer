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

inline constexpr float SECOND_ZONE = 0.20f;
inline constexpr float THIRD_ZONE = 0.45f;
inline constexpr float ZONE_FADE = 0.10f;

inline Levels manual_levels(const ManualColor &rgb, float brightness, bool moving = false) {
  Levels levels{};
  const float peak = std::max({rgb[0], rgb[1], rgb[2]});
  const float level = std::min(peak * brightness, 1.0f);
  if (!(level > 0.0f)) return levels;

  // One continuous budget for the whole strip. The linear part keeps the
  // bottom of the slider responsive, even with integer output codes.
  const float x = std::max(0.0f, level - MIN_TOUCH_BRIGHTNESS) / (1.0f - MIN_TOUCH_BRIGHTNESS);
  constexpr float minimum = 10.0f;
  const float total = minimum + (ZONE_COUNT * 255 - minimum) * x * (0.20f + 0.80f * x);

  // Fade each new zone in at the expense of the already lit ones.
  // The center stays on, followed by the first and then the last zone.
  constexpr std::array<size_t, ZONE_COUNT> order{1, 0, 2};
  const int existing = level <= THIRD_ZONE ? 1 : 2;
  const float start = existing == 1 ? SECOND_ZONE : THIRD_ZONE;
  const float share = std::clamp((level - start) / ZONE_FADE, 0.0f, 1.0f) / (existing + 1);

  ManualColor channel_scale{1.0f, 1.0f, 1.0f};
  if (rgb[0] > 0.0f) {
    // Use channel ratios so the correction also applies to colors stored by Home Assistant.
    const float green = rgb[1] / rgb[0];
    const float blue = rgb[2] / rgb[0];
    const float weak_blue = std::clamp((MANUAL_SHADES[1][2] - blue) / 0.03f, 0.0f, 1.0f);
    const float green_distance = std::abs(green - MANUAL_SHADES[0][1]);
    const float warm_green = std::max(0.0f, 1.0f - green_distance / 0.10f);
    constexpr float recovery_start = THIRD_ZONE + ZONE_FADE;
    constexpr float recovery_end = 0.85f;
    const float dim = std::clamp((recovery_end - level) / (recovery_end - recovery_start), 0.0f, 1.0f);
    channel_scale[1] -= 0.50f * weak_blue * warm_green * dim;

    const float blue_start = THIRD_ZONE + 0.05f * warm_green;
    const float blue_end = 0.70f + 0.10f * warm_green;
    const float blue_fade = std::clamp((blue_end - level) / (blue_end - blue_start), 0.0f, 1.0f);
    const float middle_green = std::max(0.0f, 1.0f - std::abs(green - MANUAL_SHADES[1][1]) / 0.10f);
    const float middle_blue = std::max(0.0f, 1.0f - std::abs(blue - MANUAL_SHADES[1][2]) / 0.035f);
    channel_scale[2] -= std::max(weak_blue * blue_fade, 0.60f * middle_green * middle_blue * dim);
  }

  for (size_t c = 0; c < 3; ++c) {
    const float full = rgb[c] / peak * 255.0f;
    const float scale = total / 255.0f * channel_scale[c];

    if (moving && level >= THIRD_ZONE + ZONE_FADE) {
      // Keep fractional ESPHome transitions once all three zones are even.
      for (size_t z = 0; z < ZONE_COUNT; ++z) levels[z * 3 + c] = full * scale / ZONE_COUNT;
      continue;
    }

    // Scale the full-brightness wire code, rounding only once across zones.
    // Zero is valid, including for a pure color supplied by Home Assistant.
    const int sum = static_cast<int>(std::round(full) * scale + 0.5f);
    const int added = static_cast<int>(sum * share + 0.5f);
    const int rest = sum - added;
    for (int i = 0; i < existing; ++i)
      levels[order[i] * 3 + c] = static_cast<float>(rest / existing + (i < rest % existing));
    levels[order[existing] * 3 + c] = static_cast<float>(added);
  }
  return levels;
}

}  // namespace esphome::ww_virtual
