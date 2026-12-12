#pragma once

// UDP activity and elapsed-time filtering adapted from
// action-hdmi-sync-box (Copyright (c) 2026 matiserv, MIT; see LICENSE-HDMI-BOX).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "strip_dither.h"

namespace esphome::ww_virtual {

inline constexpr size_t ZONE_COUNT = 3;
using Frame = std::array<uint8_t, ZONE_COUNT * 3>;
using Levels = std::array<float, Frame{}.size()>;

class UdpActivity {
 public:
  void packet(uint32_t now) {
    if (candidate_ && now - last_packet_ <= 400U) active_ = true;
    candidate_ = true;
    last_packet_ = now;
  }

  void expire(uint32_t now, uint32_t timeout_ms) {
    if (active_ && now - last_packet_ >= timeout_ms)
      reset();
    else if (!active_ && candidate_ && now - last_packet_ > 400U)
      candidate_ = false;
  }

  void reset() { *this = {}; }
  bool active() const { return active_; }

 private:
  uint32_t last_packet_{0};
  bool candidate_{false};
  bool active_{false};
};

inline constexpr uint32_t UDP_TIMEOUT_MS = 5000;
inline constexpr uint16_t DEFAULT_RATE_HZ = 800;

inline uint32_t period_for_rate(uint16_t hz) {
  hz = std::clamp<uint16_t>(hz, 300, 800);
  return (1000000U + hz / 2U) / hz;
}

enum class Source : uint8_t { MANUAL, UDP, EFFECT };

struct RenderInput {
  Levels target{};
  float power{0.0f}, gain{1.0f};
  uint32_t filter_us{100000}, source_transition_us{250000};
  Source source{Source::MANUAL};
  bool transitioning{false};

  bool operator==(const RenderInput &other) const {
    return target == other.target && power == other.power && gain == other.gain && filter_us == other.filter_us &&
           source_transition_us == other.source_transition_us && source == other.source &&
           transitioning == other.transitioning;
  }
};

// Mirrors the Box's UDP filter and brightness-scaled source crossfade.
// ESPHome supplies the floating manual transition and animation pixels.
class RenderPipeline {
 public:
  Frame next(const RenderInput &input, uint32_t now) {
    if (input.power <= 0.0f) {
      *this = {};
      return {};
    }

    const bool source_changed = initialized_ && input.source != source_;
    if (source_changed) {
      fade_from_ = mixed_;
      fade_started_ = now;
      const bool switching_udp = source_ == Source::UDP || input.source == Source::UDP;
      fade_duration_ = switching_udp && input.source != Source::EFFECT ? input.source_transition_us : 0U;
      errors_.fill(0);
    }
    const auto elapsed = now - last_;
    const bool udp = input.source == Source::UDP;
    const bool effect = input.source == Source::EFFECT;
    const float alpha = !udp || !initialized_ || source_changed || input.filter_us == 0
                            ? 1.0f
                            : 1.0f - std::exp(-float(elapsed) / float(input.filter_us));
    const auto fade_elapsed = now - fade_started_;
    if (fade_elapsed >= fade_duration_) fade_duration_ = 0;
    const float blend = fade_duration_ ? float(fade_elapsed) / float(fade_duration_) : 1.0f;
    for (size_t i = 0; i < filtered_.size(); ++i) {
      const float target = input.target[i] * input.gain;
      auto &level = filtered_[i];
      level += (target - level) * alpha;
      if (std::abs(level - target) < 0.001f) level = target;
      mixed_[i] = blend < 1.0f ? fade_from_[i] + (level - fade_from_[i]) * blend : level;
    }

    // UDP RAW and art effects stay dithered. Manual colors settle to
    // stable codes once the transition or touch adjustment ends.
    const bool dither = udp || effect || input.transitioning;
    if (!dither) errors_.fill(0);
    Frame frame{};
    for (size_t i = 0; i < frame.size(); ++i) {
      const float value = std::clamp(mixed_[i] * input.power, 0.0f, 255.0f);
      if (dither) {
        const auto quarters = static_cast<uint16_t>(std::floor(value * 4.0f + 0.5f));
        frame[i] = syncbox::dither_strip_quarters(quarters, errors_[i]);
      } else {
        frame[i] = static_cast<uint8_t>(value + 0.5f);
      }
    }
    initialized_ = true;
    last_ = now;
    source_ = input.source;
    return frame;
  }

  void reset_error() { errors_.fill(0); }
  const Levels &levels() const { return mixed_; }

 private:
  Levels filtered_{}, mixed_{}, fade_from_{};
  std::array<int8_t, Frame{}.size()> errors_{};
  uint32_t last_{0}, fade_started_{0}, fade_duration_{0};
  Source source_{Source::MANUAL};
  bool initialized_{false};
};

}  // namespace esphome::ww_virtual
