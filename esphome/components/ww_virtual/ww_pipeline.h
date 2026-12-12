#pragma once

// UDP activity and elapsed-time filtering adapted from
// action-hdmi-sync-box (Copyright (c) 2026 matiserv, MIT; see LICENSE-HDMI-BOX).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

#include "ww_rainbow.h"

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
  RainbowConfig rainbow{};
  float power{0.0f}, gain{1.0f};
  uint32_t filter_us{100000}, source_transition_us{250000};
  Source source{Source::MANUAL};
  bool transitioning{false};

  bool operator==(const RenderInput &other) const {
    return target == other.target && rainbow == other.rainbow && power == other.power && gain == other.gain &&
           filter_us == other.filter_us &&
           source_transition_us == other.source_transition_us && source == other.source &&
           transitioning == other.transitioning;
  }
};

struct PreparedFrame {
  Levels levels{};
  uint32_t generation{0};
  bool on{false}, dither{false};
};

// Runs in the RGB preparation task. ESPHome supplies manual transition values
// and pixels for effects that are generated in the main loop.
class TargetPipeline {
 public:
  PreparedFrame next(const RenderInput &input, uint32_t now) {
    if (input.power <= 0.0f) {
      if (initialized_) ++generation_;
      initialized_ = false;
      fade_duration_ = 0;
      rainbow_ = {};
      return {{}, generation_, false, false};
    }

    const bool source_changed = initialized_ && input.source != source_;
    if (source_changed) {
      fade_from_ = mixed_;
      fade_started_ = now;
      const bool switching_udp = source_ == Source::UDP || input.source == Source::UDP;
      fade_duration_ = switching_udp && input.source != Source::EFFECT ? input.source_transition_us : 0U;
    }
    const auto elapsed = now - last_;
    const bool udp = input.source == Source::UDP;
    const bool effect = input.source == Source::EFFECT;
    const auto rainbow = effect ? input.rainbow : RainbowConfig{};
    Levels target_levels = input.target;
    if (rainbow.width != 0) {
      rainbow_phase_.update(rainbow, now);
      rainbow_phase_.colors(target_levels);
    } else if (rainbow_.width != 0) {
      rainbow_phase_ = {};
    }
    const float alpha = !udp || !initialized_ || source_changed || input.filter_us == 0
                            ? 1.0f
                            : 1.0f - std::exp(-float(elapsed) / float(input.filter_us));
    const auto fade_elapsed = now - fade_started_;
    if (fade_elapsed >= fade_duration_) fade_duration_ = 0;
    const float blend = fade_duration_ ? float(fade_elapsed) / float(fade_duration_) : 1.0f;
    // UDP and effects keep dithering. Manual colors use whole codes after
    // the transition or touch adjustment ends.
    const bool dither = udp || effect || input.transitioning;
    if (!initialized_ || source_changed || dither != dither_ || !(rainbow == rainbow_)) ++generation_;
    PreparedFrame frame{{}, generation_, true, dither};
    for (size_t i = 0; i < filtered_.size(); ++i) {
      const float target = target_levels[i] * input.gain;
      auto &level = filtered_[i];
      level += (target - level) * alpha;
      if (std::abs(level - target) < 0.001f) level = target;
      mixed_[i] = blend < 1.0f ? fade_from_[i] + (level - fade_from_[i]) * blend : level;
      frame.levels[i] = std::clamp(mixed_[i] * input.power, 0.0f, 255.0f);
    }
    initialized_ = true;
    dither_ = dither;
    rainbow_ = rainbow;
    last_ = now;
    source_ = input.source;
    return frame;
  }

 private:
  Levels filtered_{}, mixed_{}, fade_from_{};
  RainbowConfig rainbow_{};
  RainbowPhase rainbow_phase_{};
  uint32_t last_{0}, fade_started_{0}, fade_duration_{0}, generation_{0};
  Source source_{Source::MANUAL};
  bool initialized_{false}, dither_{false};
};

// The output task owns the error accumulator. It advances every output step
// even if preparation has not published a new target since the previous step.
class OutputDither {
 public:
  Frame next(const PreparedFrame &target) {
    if (generation_ != target.generation) {
      reset_error();
      generation_ = target.generation;
    }
    Frame frame{};
    for (size_t i = 0; i < frame.size(); ++i) {
      float value = target.levels[i];
      if (target.dither) value += errors_[i];
      const auto code = static_cast<uint8_t>(std::clamp(static_cast<int>(value + 0.5f), 0, 255));
      frame[i] = code;
      if (target.dither) errors_[i] = value - code;
    }
    return frame;
  }

  void reset_error() { errors_.fill(0); }

 private:
  Levels errors_{};
  uint32_t generation_{0};
};

}  // namespace esphome::ww_virtual
