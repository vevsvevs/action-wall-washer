#pragma once

// Adapted from action-hdmi-sync-box (Copyright (c) 2026 matiserv, MIT).

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace esphome::ww_virtual {

inline constexpr size_t ZONE_COUNT = 3;
using Frame = std::array<uint8_t, ZONE_COUNT * 3>;
using Levels = std::array<float, Frame{}.size()>;
using StripLevels = std::array<uint16_t, Frame{}.size()>;

class FrameCadence {
 public:
  void observe_udp(uint32_t now, uint32_t packets) {
    if (!this->update_time_(now)) {
      this->udp_window_start_ = now;
      return;
    }
    // Socket reads can bunch or split arrivals. Use throughput across several
    // frames, keeping the count even when only the last packet is rendered.
    this->udp_window_packets_ += packets;
    const uint32_t span = now - this->udp_window_start_;
    if (span < UDP_WINDOW_US)
      return;
    this->record_period_((span + this->udp_window_packets_ / 2U) / this->udp_window_packets_);
    this->udp_window_start_ = now;
    this->udp_window_packets_ = 0;
  }

  uint32_t period() const { return this->period_; }

 private:
  static constexpr uint32_t UDP_WINDOW_US = 200000U;

  bool update_time_(uint32_t now) {
    this->elapsed_ = now - this->last_;
    this->last_ = now;
    if (!this->started_ || this->elapsed_ > 1000000U) {
      this->started_ = true;
      this->elapsed_ = this->period_ = 0;
      this->count_ = this->next_ = 0;
      this->udp_window_packets_ = 0;
      return false;
    }
    return true;
  }

  void record_period_(uint32_t period) {
    this->intervals_[this->next_] = period;
    this->next_ = (this->next_ + 1U) % this->intervals_.size();
    this->count_ = std::min(this->count_ + 1U, this->intervals_.size());
    auto sorted = this->intervals_;
    std::sort(sorted.begin(), sorted.begin() + this->count_);
    this->period_ = (sorted[(this->count_ - 1U) / 2U] + sorted[this->count_ / 2U]) / 2U;
  }

  std::array<uint32_t, 5> intervals_{};
  size_t count_{0}, next_{0};
  uint32_t last_{0}, elapsed_{0}, period_{0};
  uint32_t udp_window_start_{0}, udp_window_packets_{0};
  bool started_{false};
};

class SceneCutDetector {
 public:
  bool observe(const Levels &rgb, bool source_changed, uint8_t sensitivity) {
    constexpr size_t zones = ZONE_COUNT;
    bool cut = false;
    if (sensitivity != 0 && !source_changed && this->initialized_) {
      float total_change = 0.0f;
      float sum_squares = 0.0f;
      for (size_t i = 0; i < zones * 3; i += 3) {
        const float delta = std::max({std::abs(rgb[i] - this->previous_[i]),
                                      std::abs(rgb[i + 1] - this->previous_[i + 1]),
                                      std::abs(rgb[i + 2] - this->previous_[i + 2])});
        total_change += delta;
        sum_squares += delta * delta;
      }
      if (sum_squares > 0.0f) {
        const float strength = total_change / (255.0f * zones);
        // Equal changes in k of N zones give coverage k/N. Unequal changes
        // contribute continuously, without a per-zone threshold.
        const float coverage = (total_change * total_change) / (zones * sum_squares);
        // Level 1 starts at 0.5. Each step scales the threshold by 2^(-0.6).
        const float threshold = exp2f(-1.0f - 0.6f * (sensitivity - 1));
        cut = strength * coverage >= threshold;
      }
    }
    this->previous_ = rgb;
    this->initialized_ = true;
    return cut;
  }

 private:
  Levels previous_{};
  bool initialized_{false};
};

struct VideoTiming {
  uint32_t smoothing_us, interpolation_us;
};

inline VideoTiming video_timing(float smoothing_ms, uint32_t period, bool first, bool cut, float boost) {
  float smoothing_us = first ? 0.0f : smoothing_ms * 1000.0f;
  if (cut) {
    smoothing_us *= 1.0f - boost;
    constexpr uint32_t FAST_CUT_PERIOD_US = 8000U;
    if (period > FAST_CUT_PERIOD_US)
      period -= static_cast<uint32_t>((period - FAST_CUT_PERIOD_US) * boost + 0.5f);
  }
  return {static_cast<uint32_t>(smoothing_us + 0.5f), period};
}

// RGB targets retain eight fractional bits until the dither step.
class StripInterpolation {
 public:
  void reset() {
    this->initialized_ = false;
    this->duration_ = 0;
  }

  void retarget(const StripLevels &target, uint32_t now, uint32_t duration) {
    if (duration == 0 || !this->initialized_) {
      this->duration_ = 0;
      this->to_ = target;
      this->initialized_ = true;
    } else if (target != this->to_) {
      const auto fraction = this->progress(now);
      for (size_t i = 0; i < target.size(); ++i)
        this->from_[i] = this->level(i, fraction);
      this->to_ = target;
      this->start_ = now;
      this->duration_ = duration;
    }
  }

  uint32_t progress(uint32_t now) {
    const uint32_t elapsed = now - this->start_;
    if (elapsed >= this->duration_) {
      this->duration_ = 0;
      return SCALE;
    }
    return static_cast<uint32_t>(uint64_t{elapsed} * SCALE / this->duration_);
  }

  uint32_t remaining(uint32_t now) const {
    const uint32_t elapsed = now - this->start_;
    return elapsed < this->duration_ ? this->duration_ - elapsed : 0U;
  }

  void start_from(const Levels &levels) {
    for (size_t i = 0; i < levels.size(); ++i)
      this->to_[i] = static_cast<uint16_t>(levels[i] + 0.5f);
    this->duration_ = 0;
  }

  uint16_t level(size_t i, uint32_t fraction) const {
    if (fraction == SCALE)
      return this->to_[i];
    return (this->from_[i] * (SCALE - fraction) + this->to_[i] * fraction + SCALE / 2) / SCALE;
  }

  bool initialized() const { return this->initialized_; }

 private:
  static constexpr uint32_t SCALE = 4096;
  StripLevels from_{}, to_{};
  bool initialized_{false};
  uint32_t start_{0}, duration_{0};
};

// Interpolate the input target when requested, then smooth on the output
// clock. Keep the smoothing state in fractional RGB units for dithering.
class StripTransition {
 public:
  void reset() {
    this->interpolation_.reset();
    this->smoothing_us_ = 0;
  }

  void retarget(const StripLevels &target, uint32_t now, uint32_t interpolation_us, uint32_t smoothing_us) {
    const bool first = !this->interpolation_.initialized();
    if (!first)
      this->advance(now);

    if (smoothing_us != 0 && (first || this->smoothing_us_ == 0)) {
      for (size_t i = 0; i < target.size(); ++i)
        this->smoothed_[i] = first ? target[i] : this->interpolation_.level(i, this->progress_);
    } else if (!first && smoothing_us == 0 && this->smoothing_us_ != 0 && interpolation_us != 0) {
      // When a cut bypasses smoothing, start its ramp at the visible level.
      this->interpolation_.start_from(this->smoothed_);
    }

    this->interpolation_.retarget(target, now, interpolation_us);
    this->smoothing_us_ = smoothing_us;
    this->progress_ = this->interpolation_.progress(now);
    this->last_us_ = now;
    this->settled_ = first;
  }

  void advance(uint32_t now) {
    // A late tick can span the end of a ramp. Integrate the ramp and the
    // following constant target separately.
    const uint32_t remaining = this->interpolation_.remaining(this->last_us_);
    if (this->smoothing_us_ != 0 && remaining != 0 && now - this->last_us_ > remaining)
      this->advance_step_(this->last_us_ + remaining);
    this->advance_step_(now);
  }

  uint16_t level(size_t i) const {
    if (this->smoothing_us_ == 0)
      return this->interpolation_.level(i, this->progress_);
    return static_cast<uint16_t>(this->smoothed_[i] + 0.5f);
  }

 private:
  void advance_step_(uint32_t now) {
    const uint32_t elapsed = now - this->last_us_;
    const uint32_t previous_progress = this->progress_;
    this->progress_ = this->interpolation_.progress(now);
    this->last_us_ = now;
    const bool ramping = this->progress_ != previous_progress;
    if (elapsed == 0 || this->smoothing_us_ == 0 || (this->settled_ && !ramping))
      return;

    const float ratio = static_cast<float>(elapsed) / this->smoothing_us_;
    const float weight = -expm1f(-ratio);
    const float ramp_weight = ramping ? 1.0f - weight / ratio : 0.0f;
    this->settled_ = true;
    for (size_t i = 0; i < this->smoothed_.size(); ++i) {
      const float target = this->interpolation_.level(i, this->progress_);
      const float from = ramping ? this->interpolation_.level(i, previous_progress) : target;
      float &level = this->smoothed_[i];
      level += (from - level) * weight + (target - from) * ramp_weight;
      if (std::abs(target - level) < 0.25f)
        level = target;
      this->settled_ &= level == target;
    }
  }

  StripInterpolation interpolation_;
  Levels smoothed_{};
  uint32_t last_us_{0}, smoothing_us_{0}, progress_{0};
  bool settled_{false};
};

}  // namespace esphome::ww_virtual
