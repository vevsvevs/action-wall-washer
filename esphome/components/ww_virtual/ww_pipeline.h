#pragma once

// UDP activity and elapsed-time filtering adapted from
// action-hdmi-sync-box (Copyright (c) 2026 matiserv, MIT; see LICENSE-HDMI-BOX).
#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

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

struct PreparedFrame {
  Levels levels{};
  uint32_t generation{0};
  bool on{false}, dither{false};
};

// Runs in the main loop. ESPHome supplies manual transition values and
// animation pixels.
class TargetPipeline {
 public:
  PreparedFrame next(const RenderInput &input, uint32_t now) {
    if (input.power <= 0.0f) {
      if (initialized_) ++generation_;
      initialized_ = false;
      fade_duration_ = 0;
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
    const float alpha = !udp || !initialized_ || source_changed || input.filter_us == 0
                            ? 1.0f
                            : 1.0f - std::exp(-float(elapsed) / float(input.filter_us));
    const auto fade_elapsed = now - fade_started_;
    if (fade_elapsed >= fade_duration_) fade_duration_ = 0;
    const float blend = fade_duration_ ? float(fade_elapsed) / float(fade_duration_) : 1.0f;
    // UDP and effects keep dithering. Manual colors use whole codes after
    // the transition or touch adjustment ends.
    const bool dither = udp || effect || input.transitioning;
    if (!initialized_ || source_changed || dither != dither_) ++generation_;
    PreparedFrame frame{{}, generation_, true, dither};
    for (size_t i = 0; i < filtered_.size(); ++i) {
      const float target = input.target[i] * input.gain;
      auto &level = filtered_[i];
      level += (target - level) * alpha;
      if (std::abs(level - target) < 0.001f) level = target;
      mixed_[i] = blend < 1.0f ? fade_from_[i] + (level - fade_from_[i]) * blend : level;
      frame.levels[i] = std::clamp(mixed_[i] * input.power, 0.0f, 255.0f);
    }
    initialized_ = true;
    dither_ = dither;
    last_ = now;
    source_ = input.source;
    return frame;
  }

 private:
  Levels filtered_{}, mixed_{}, fade_from_{};
  uint32_t last_{0}, fade_started_{0}, fade_duration_{0}, generation_{0};
  Source source_{Source::MANUAL};
  bool initialized_{false}, dither_{false};
};

// Wall Washer 2.16's temporal dither, adapted from Q8.8 to quarters of an
// RGB code. The writer accounts for the time since its previous output step.
// Fadecandy residual feedback attribution is in THIRD-PARTY-NOTICES.txt.
class OutputDither {
 public:
  Frame next(const PreparedFrame &target, uint32_t elapsed_us, uint32_t period_us) {
    if (generation_ != target.generation) {
      reset_error();
      generation_ = target.generation;
    }
    Frame frame{};
    if (!target.dither) {
      for (size_t i = 0; i < frame.size(); ++i)
        frame[i] = static_cast<uint8_t>(target.levels[i] + 0.5f);
      return frame;
    }

    constexpr int32_t MAX_HOLD_US = 10000;
    constexpr int32_t MAX_ERROR = 4 * MAX_HOLD_US;
    const int32_t estimate_us = std::clamp<uint32_t>(std::max(elapsed_us, period_us), 1U, MAX_HOLD_US);
    const int32_t phase_us = std::clamp<uint32_t>(period_us, 1U, MAX_HOLD_US);
    for (size_t i = 0; i < frame.size(); ++i) {
      const auto quarters = static_cast<uint16_t>(target.levels[i] * 4.0f + 0.5f);
      const int base = quarters / 4U;
      const int fraction = quarters % 4U;
      if (fraction == 0) {
        frame[i] = static_cast<uint8_t>(base);
        errors_[i] = 0;
      } else {
        const int residual = previous_targets_[i] - previous_outputs_[i] * 4;
        int64_t accumulated = errors_[i] + int64_t(residual) * elapsed_us;
        // Bias the first light or dark pulse when leaving either endpoint
        // of the 0–1 interval, by a quarter code for one nominal slot.
        if (base == 0 && (previous_targets_[i] == 0 || previous_targets_[i] == 4))
          accumulated += previous_targets_[i] == 0 ? phase_us : -phase_us;
        errors_[i] = static_cast<int32_t>(std::clamp<int64_t>(accumulated, -MAX_ERROR, MAX_ERROR));
        const int32_t distance = (fraction - 2) * estimate_us + errors_[i];
        frame[i] = static_cast<uint8_t>(base + (distance >= 0));
      }
      previous_targets_[i] = quarters;
    }
    previous_outputs_ = frame;
    return frame;
  }

  void reset_error() {
    errors_.fill(0);
    previous_targets_.fill(0);
    previous_outputs_.fill(0);
  }

 private:
  std::array<int32_t, Frame{}.size()> errors_{};
  std::array<uint16_t, Frame{}.size()> previous_targets_{};
  Frame previous_outputs_{};
  uint32_t generation_{0};
};

}  // namespace esphome::ww_virtual
