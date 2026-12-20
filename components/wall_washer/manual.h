#pragma once

#include "frame_timing.h"

namespace esphome::wall_washer {

using ManualColor = std::array<float, 3>;
inline constexpr std::array<ManualColor, 3> MANUAL_SHADES{{
    {1.0f, 80.0f / 255.0f, 0.0f},
    {1.0f, 135.0f / 255.0f, 6.0f / 255.0f},
    {1.0f, 205.0f / 255.0f, 150.0f / 255.0f},
}};

inline Levels manual_levels(const ManualColor &rgb, float brightness) {
  Levels levels{};
  for (size_t z = 0; z < ZONE_COUNT; ++z)
    for (size_t c = 0; c < rgb.size(); ++c)
      levels[z * rgb.size() + c] = rgb[c] * brightness * 255.0f;
  return levels;
}

}  // namespace esphome::wall_washer
