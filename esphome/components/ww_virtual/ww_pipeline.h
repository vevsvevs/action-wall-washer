#pragma once

// UDP activity and render flow adapted from action-hdmi-sync-box
// (Copyright (c) 2026 matiserv, MIT; see LICENSE-HDMI-BOX).
#include "ww_frame_timing.h"
#include "ww_strip_dither.h"

namespace esphome::ww_virtual {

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

inline constexpr uint32_t MANUAL_TRANSITION_MS = 250;

inline uint32_t period_for_rate(uint16_t hz) {
  hz = std::clamp<uint16_t>(hz, 300, 800);
  return (1000000U + hz / 2U) / hz;
}

enum class Source : uint8_t { MANUAL, UDP, EFFECT };

constexpr Source select_source(bool ambilight, bool udp, bool effect) {
  if (ambilight)
    return udp ? Source::UDP : Source::MANUAL;
  return effect ? Source::EFFECT : Source::MANUAL;
}

struct RenderInput {
  Levels target{};
  float power{0.0f}, gain{1.0f};
  uint32_t smoothing_us{0}, interpolation_us{0}, source_transition_us{250000};
  Source source{Source::MANUAL};
  bool manual_dither{true};

  bool operator==(const RenderInput &other) const {
    return target == other.target && power == other.power && gain == other.gain &&
           smoothing_us == other.smoothing_us && interpolation_us == other.interpolation_us &&
           source_transition_us == other.source_transition_us && source == other.source &&
           manual_dither == other.manual_dither;
  }
};

struct PreparedFrame {
  StripLevels levels{};
  uint32_t smoothing_us{0}, interpolation_us{0}, source_transition_us{0};
  Source source{Source::MANUAL};
  bool on{false}, dither{false};

  bool same_target(const PreparedFrame &other) const {
    return levels == other.levels && smoothing_us == other.smoothing_us && interpolation_us == other.interpolation_us;
  }
};

inline PreparedFrame prepare_frame(const RenderInput &input) {
  PreparedFrame frame;
  frame.on = input.power > 0.0f;
  frame.source = input.source;
  frame.source_transition_us = input.source_transition_us;
  if (!frame.on) return frame;

  frame.dither = input.source != Source::MANUAL || input.manual_dither;
  if (input.source == Source::UDP) {
    frame.smoothing_us = input.smoothing_us;
    frame.interpolation_us = input.interpolation_us;
  }
  for (size_t i = 0; i < frame.levels.size(); ++i)
    frame.levels[i] = static_cast<uint16_t>(std::clamp(input.target[i] * input.gain * input.power, 0.0f, 255.0f) *
                                            256.0f + 0.5f);
  return frame;
}

// The output task owns interpolation, smoothing and the dither accumulators.
class StripRenderer {
 public:
  Frame next(const PreparedFrame &target, uint32_t now) {
    const bool source_changed = target.source != previous_.source;
    const bool power_changed = target.on != previous_.on;
    if (power_changed || source_changed || target.dither != previous_.dither)
      reset_error(target.on && target.source == Source::MANUAL);

    if (power_changed || source_changed) {
      const bool interrupted_power_fade = fade_power_ && now - fade_started_ < fade_duration_;
      const bool source_fade = !power_changed && target.on && target.source != Source::EFFECT &&
                               (target.source == Source::UDP || previous_.source == Source::UDP);
      const bool power_fade = power_changed &&
          ((target.on ? target.source : previous_.source) != Source::MANUAL || interrupted_power_fade);
      if (power_changed || target.on) {
        fade_from_ = visible_;
        fade_started_ = now;
        fade_power_ = power_fade;
        fade_duration_ = power_fade ? MANUAL_TRANSITION_MS * 1000U : source_fade ? target.source_transition_us : 0U;
      }
      transition_.reset();
    }
    if (!initialized_ || power_changed || source_changed || !target.same_target(previous_)) {
      transition_.retarget(target.levels, now, target.interpolation_us, target.smoothing_us);
      initialized_ = true;
    } else {
      transition_.advance(now);
    }
    previous_ = target;

    float blend = 1.0f;
    if (now - fade_started_ < fade_duration_) {
      blend = static_cast<float>(now - fade_started_) / fade_duration_;
      if (fade_power_)
        blend = blend * blend * blend * (blend * (blend * 6.0f - 15.0f) + 10.0f);
    } else {
      // A fade from different UDP colors advances each zone's error differently.
      // Restore staggered phases once all three zones share the manual target.
      if (fade_duration_ && target.on && target.source == Source::MANUAL && target.dither)
        reset_error(true);
      fade_duration_ = 0;
    }

    Frame frame{};
    for (size_t i = 0; i < frame.size(); ++i) {
      const uint16_t level = transition_.level(i);
      visible_[i] = blend < 1.0f
          ? static_cast<uint16_t>(fade_from_[i] + (float(level) - fade_from_[i]) * blend + 0.5f)
          : level;
      frame[i] = strip_output_level(visible_[i], target.dither || (!target.on && blend < 1.0f), errors_[i]);
    }
    return frame;
  }

  void reset_error(bool stagger) {
    constexpr std::array<int8_t, ZONE_COUNT> phases{-1, 0, 1};
    for (size_t i = 0; i < errors_.size(); ++i)
      errors_[i] = stagger ? phases[i / 3] : 0;
  }

 private:
  PreparedFrame previous_{};
  StripTransition transition_;
  StripLevels fade_from_{}, visible_{};
  std::array<int8_t, Frame{}.size()> errors_{};
  uint32_t fade_started_{0}, fade_duration_{0};
  bool initialized_{false}, fade_power_{false};
};

}  // namespace esphome::ww_virtual
