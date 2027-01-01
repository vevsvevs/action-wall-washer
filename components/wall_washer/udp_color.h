#pragma once

// UDP color tuning adapted from action-hdmi-syncbox
// (Copyright (c) 2026 matiserv, MIT; see LICENSE).
#include "frame_timing.h"

namespace esphome::wall_washer {

class UdpColor {
 public:
  void set_balance(size_t channel, float value) {
    if (channel < balance_.size() && std::isfinite(value))
      set_value_(balance_[channel], std::clamp(value, 0.5f, 1.5f), 1U << channel);
  }
  void set_gamma(float value) {
    if (std::isfinite(value)) set_value_(gamma_, std::clamp(value, 1.0f, 2.6f));
  }
  void set_gamma_blue(float value) {
    if (std::isfinite(value)) set_value_(gamma_blue_, std::clamp(value, 0.6f, 2.5f), 1U << 2);
  }
  void set_black(float value) {
    if (std::isfinite(value)) set_value_(black_, std::clamp(value, 0.0f, 100.0f));
  }
  void set_white(float value) {
    if (std::isfinite(value)) set_value_(white_, std::clamp(value, 120.0f, 255.0f));
  }
  void set_saturation(float value) {
    if (std::isfinite(value)) set_value_(saturation_, std::clamp(value, 0.5f, 2.5f), 0);
  }
  void set_mix(size_t from, size_t to, float value) {
    if (from >= mix_.size() || to >= mix_.size() || from == to || !std::isfinite(value)) return;
    auto &row = mix_[to];
    const float amount = std::clamp(value, 0.0f, 0.4f);
    if (row[from] == amount) return;
    row[from] = amount;
    row[to] = 1.0f - row[(to + 1U) % 3U] - row[(to + 2U) % 3U];
    dirty_ = true;
  }

  bool dirty() const { return dirty_; }

  Levels apply(const Frame &raw) {
    if (dirty_channels_) rebuild_lut_();
    Levels result{};
    for (size_t z = 0; z < ZONE_COUNT; ++z) {
      const size_t i = z * 3;
      const std::array<float, 3> color{lut_[0][raw[i]], lut_[1][raw[i + 1]], lut_[2][raw[i + 2]]};
      std::array<float, 3> mixed{};
      for (size_t c = 0; c < mixed.size(); ++c)
        for (size_t j = 0; j < color.size(); ++j)
          mixed[c] += mix_[c][j] * color[j];
      const float gray = (mixed[0] + mixed[1] + mixed[2]) / 3.0f;
      for (size_t c = 0; c < mixed.size(); ++c)
        result[i + c] = std::clamp(gray + (mixed[c] - gray) * saturation_, 0.0f, 255.0f);
    }
    dirty_ = false;
    return result;
  }

 private:
  static constexpr uint8_t ALL_CHANNELS = 0b111;

  void set_value_(float &setting, float value, uint8_t channels = ALL_CHANNELS) {
    if (setting == value) return;
    setting = value;
    dirty_channels_ |= channels;
    dirty_ = true;
  }

  void rebuild_lut_() {
    const float span = white_ - black_;
    for (size_t c = 0; c < lut_.size(); ++c) {
      if (!(dirty_channels_ & (1U << c))) continue;
      const float gamma = c == 2 ? gamma_ * gamma_blue_ : gamma_;
      // The default R and G curves are identical. Avoid 256 extra powers.
      if (c != 0 && balance_[c] == balance_[0] && gamma == gamma_) {
        lut_[c] = lut_[0];
        continue;
      }
      for (size_t i = 0; i < lut_[c].size(); ++i) {
        const float input = std::clamp((float(i) - black_) / span, 0.0f, 1.0f);
        const float balanced = std::min(input * balance_[c], 1.0f);
        lut_[c][i] = 255.0f * (gamma == 1.0f ? balanced : std::pow(balanced, gamma));
      }
    }
    dirty_channels_ = 0;
  }

  std::array<std::array<float, 256>, 3> lut_{};
  std::array<float, 3> balance_{1.0f, 1.0f, 0.85f};
  std::array<std::array<float, 3>, 3> mix_{{{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}};
  float black_{0.0f}, white_{255.0f}, gamma_{1.3f}, gamma_blue_{1.0f}, saturation_{1.5f};
  uint8_t dirty_channels_{ALL_CHANNELS};
  bool dirty_{true};
};

}  // namespace esphome::wall_washer
