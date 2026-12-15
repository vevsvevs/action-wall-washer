#pragma once

// UDP color tuning adapted from action-hdmi-sync-box
// (Copyright (c) 2026 matiserv, MIT; see LICENSE-HDMI-BOX).
#include "ww_frame_timing.h"

namespace esphome::ww_virtual {

class UdpColor {
 public:
  void set_balance(size_t channel, float value) {
    if (std::isfinite(value)) set_lut_value_(balance_[channel], std::clamp(value, 0.5f, 1.5f));
  }
  void set_gamma(float value) {
    if (std::isfinite(value)) set_lut_value_(gamma_, std::clamp(value, 1.0f, 2.6f));
  }
  void set_gamma_blue(float value) {
    if (std::isfinite(value)) set_lut_value_(gamma_blue_, std::clamp(value, 0.6f, 2.5f));
  }
  void set_black(float value) {
    if (std::isfinite(value)) set_lut_value_(black_, std::clamp(value, 0.0f, 100.0f));
  }
  void set_white(float value) {
    if (std::isfinite(value)) set_lut_value_(white_, std::clamp(value, 120.0f, 255.0f));
  }
  void set_saturation(float value) {
    if (std::isfinite(value) && value != saturation_) {
      saturation_ = std::clamp(value, 0.5f, 2.5f);
      dirty_ = true;
    }
  }
  void set_mix(size_t from, size_t to, float value) {
    if (!std::isfinite(value)) return;
    auto &row = mix_[to];
    const float amount = std::clamp(value, 0.0f, 0.4f);
    if (row[from] == amount) return;
    row[from] = amount;
    row[to] = 1.0f - row[(to + 1U) % 3U] - row[(to + 2U) % 3U];
    dirty_ = true;
  }

  bool dirty() const { return dirty_; }

  Levels apply(const Frame &raw) {
    if (lut_dirty_) rebuild_lut_();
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
  void set_lut_value_(float &setting, float value) {
    if (setting == value) return;
    setting = value;
    lut_dirty_ = dirty_ = true;
  }

  void rebuild_lut_() {
    const float span = white_ - black_;
    for (size_t c = 0; c < lut_.size(); ++c) {
      const float gamma = c == 2 ? gamma_ * gamma_blue_ : gamma_;
      for (size_t i = 0; i < lut_[c].size(); ++i) {
        const float input = std::clamp((float(i) - black_) / span, 0.0f, 1.0f);
        const float balanced = std::min(input * balance_[c], 1.0f);
        lut_[c][i] = 255.0f * (gamma == 1.0f ? balanced : std::pow(balanced, gamma));
      }
    }
    lut_dirty_ = false;
  }

  std::array<std::array<float, 256>, 3> lut_{};
  std::array<float, 3> balance_{1.0f, 1.0f, 0.85f};
  std::array<std::array<float, 3>, 3> mix_{{{1.0f, 0.0f, 0.0f}, {0.0f, 1.0f, 0.0f}, {0.0f, 0.0f, 1.0f}}};
  float black_{0.0f}, white_{255.0f}, gamma_{1.3f}, gamma_blue_{1.0f}, saturation_{1.5f};
  bool dirty_{true}, lut_dirty_{true};
};

}  // namespace esphome::ww_virtual
