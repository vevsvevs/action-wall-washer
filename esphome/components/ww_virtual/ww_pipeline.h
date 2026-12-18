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

// Same BK7238 budget as Sync Box. The three physical zones are fixed here.
struct OutputLimits {
  uint32_t hz;
  constexpr bool dithering() const { return hz >= 300U; }
  constexpr bool interpolation() const { return hz >= 120U; }
  constexpr uint32_t period_us() const { return (1000000U + hz / 2U) / hz; }
};

constexpr OutputLimits output_limits(uint32_t zones) {
  return {std::min<uint32_t>(800U, 19600U / zones)};
}

static_assert(ZONE_COUNT > 0 && ZONE_COUNT <= 19600);
inline constexpr auto OUTPUT_LIMITS = output_limits(ZONE_COUNT);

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
  bool manual_dither{true}, ambilight_dither{true};

  bool dither_enabled() const {
    return OUTPUT_LIMITS.dithering() && (source == Source::MANUAL ? manual_dither : ambilight_dither);
  }

  bool operator==(const RenderInput &other) const {
    return target == other.target && power == other.power && gain == other.gain &&
           smoothing_us == other.smoothing_us && interpolation_us == other.interpolation_us &&
           source_transition_us == other.source_transition_us && source == other.source &&
           manual_dither == other.manual_dither && ambilight_dither == other.ambilight_dither;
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
  frame.dither = input.dither_enabled();
  if (!frame.on) return frame;

  if (input.source == Source::UDP) {
    frame.smoothing_us = input.smoothing_us;
    frame.interpolation_us = OUTPUT_LIMITS.interpolation() ? input.interpolation_us : 0U;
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
        fade_dither_ = previous_.dither;
        fade_from_ = visible_;
        fade_started_ = now;
        fade_power_ = power_fade;
        fade_duration_ = power_fade ? MANUAL_TRANSITION_MS * 1000U : source_fade ? target.source_transition_us : 0U;
      }
      transition_.reset();
    }
    // Source and power fades already generate intermediate levels. Resume
    // normal video timing on the first tick after the fade, even without UDP.
    const bool fading = now - fade_started_ < fade_duration_;
    if (!initialized_ || power_changed || source_changed || fading != was_fading_ || !target.same_target(previous_)) {
      transition_.retarget(target.levels, now, fading ? 0U : target.interpolation_us, fading ? 0U : target.smoothing_us);
      initialized_ = true;
    } else {
      transition_.advance(now);
    }
    was_fading_ = fading;
    previous_ = target;

    float blend = 1.0f;
    if (fading) {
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

    const bool dither = target.on ? target.dither : (fading && fade_dither_);
    Frame frame{};
    for (size_t i = 0; i < frame.size(); ++i) {
      const uint16_t level = transition_.level(i);
      visible_[i] = blend < 1.0f
          ? static_cast<uint16_t>(fade_from_[i] + (float(level) - fade_from_[i]) * blend + 0.5f)
          : level;
      frame[i] = strip_output_level(visible_[i], dither, errors_[i]);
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
  bool initialized_{false}, was_fading_{false}, fade_power_{false}, fade_dither_{false};
};

}  // namespace esphome::ww_virtual
