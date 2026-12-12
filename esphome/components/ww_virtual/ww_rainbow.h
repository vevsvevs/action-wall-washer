#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

namespace esphome::ww_virtual {

struct RainbowConfig {
  uint32_t speed{0};
  uint16_t width{0};

  bool operator==(const RainbowConfig &other) const { return speed == other.speed && width == other.width; }
};

class RainbowPhase {
 public:
  void update(RainbowConfig config, uint32_t now) {
    // ESPHome's speed counts hue units per millisecond. Keep a full 16-bit
    // turn with microsecond resolution, including across clock wraparound.
    const bool continuing = config == config_;
    const uint32_t elapsed = continuing ? now - last_ : now;
    const uint32_t start = continuing ? phase_ : 0U;
    const uint64_t phase = start + uint64_t(elapsed) * config.speed;
    phase_ = phase < TURN ? phase : phase % TURN;
    if (!continuing) spacing_ = 8.0f / config.width;
    last_ = now;
    config_ = config;
  }

  template<size_t N>
  void colors(std::array<float, N> &levels) const {
    static_assert(N % 3 == 0);
    // Continuous interpolation through the native ESPHome rainbow's eight
    // color landmarks, with the original peak channel level of 240.
    static constexpr std::array<std::array<float, 3>, 8> colors{{
        {255, 0, 0}, {171, 85, 0}, {171, 170, 0}, {0, 255, 0},
        {0, 171, 85}, {0, 0, 255}, {85, 0, 171}, {170, 0, 85},
    }};
    float hue = float(phase_) * (8.0f / float(TURN));
    for (size_t i = 0; i < N; i += 3) {
      if (hue >= 8.0f) hue -= 8.0f;
      const auto sector = static_cast<size_t>(hue);
      const float blend = hue - float(sector);
      const auto &from = colors[sector];
      const auto &to = colors[(sector + 1U) % colors.size()];
      for (size_t channel = 0; channel < 3; ++channel)
        levels[i + channel] = (from[channel] + (to[channel] - from[channel]) * blend) * (240.0f / 255.0f);
      hue += spacing_;
    }
  }

 private:
  static constexpr uint32_t TURN = 65536000U;
  RainbowConfig config_{};
  uint32_t phase_{0}, last_{0};
  float spacing_{0.0f};
};

}  // namespace esphome::ww_virtual
