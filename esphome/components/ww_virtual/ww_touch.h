#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace esphome::ww_virtual {

enum class TouchAction { NONE, ON, OFF, BRIGHTNESS_STEP, RAMP_UP, RAMP_DOWN, RAMP_END, NEXT_SHADE };

class TouchGestures {
 public:
  static constexpr uint32_t HOLD_MS = 800;
  static constexpr uint32_t RAMP_HOLD_MS = 350;
  static constexpr uint32_t MULTI_TAP_GAP_MS = 320;

  TouchAction update(uint32_t now, bool pressed, bool light_on) {
    if (pressed && !pressed_) {
      pressed_ = true;
      pressed_at_ = now;
      ignore_release_ = !light_on;
      if (!light_on) {
        taps_ = 0;
        return TouchAction::ON;
      }
      if (settled_(now)) return finish_taps_();
    }

    if (!light_on) {
      taps_ = 0;
      ignore_release_ = true;
      pressed_ = pressed;
      if (ramping_) {
        ramping_ = false;
        return TouchAction::RAMP_END;
      }
      return TouchAction::NONE;
    }

    if (pressed_ && !ignore_release_) {
      const uint32_t held = now - pressed_at_;
      if (taps_ == 0 && held >= HOLD_MS) {
        ignore_release_ = true;
        pressed_ = pressed;
        return TouchAction::OFF;
      }
      if (taps_ != 0 && held >= RAMP_HOLD_MS) {
        const auto taps = taps_;
        taps_ = 0;
        ignore_release_ = true;
        if (!pressed) {
          pressed_ = false;
          return TouchAction::NONE;
        }
        ramping_ = true;
        return taps == 1 ? TouchAction::RAMP_UP : TouchAction::RAMP_DOWN;
      }
    }

    if (!pressed && pressed_) {
      pressed_ = false;
      if (ramping_) {
        ramping_ = false;
        return TouchAction::RAMP_END;
      }
      if (!ignore_release_) {
        released_at_ = now;
        if (++taps_ == 3) {
          taps_ = 0;
          return TouchAction::NEXT_SHADE;
        }
      }
    }

    if (!pressed_ && settled_(now)) return finish_taps_();
    return TouchAction::NONE;
  }

 private:
  bool settled_(uint32_t now) const { return taps_ && now - released_at_ >= MULTI_TAP_GAP_MS; }

  TouchAction finish_taps_() {
    const auto taps = taps_;
    taps_ = 0;
    return taps == 1 ? TouchAction::BRIGHTNESS_STEP : TouchAction::NONE;
  }

  uint32_t pressed_at_{0}, released_at_{0};
  uint8_t taps_{0};
  bool pressed_{false}, ignore_release_{false}, ramping_{false};
};

inline constexpr float MIN_TOUCH_BRIGHTNESS = 0.005f;

inline float next_brightness_step(float current) {
  constexpr float half_ha_code = 0.5f / 255.0f;
  for (const float step : {MIN_TOUCH_BRIGHTNESS, 0.02f, 0.08f, 0.28f, 1.0f})
    if (current < step - half_ha_code) return step;
  return MIN_TOUCH_BRIGHTNESS;
}

class TouchRamp {
 public:
  void start(uint32_t now, float initial, bool brighter, bool stream) {
    started_ = now;
    initial_ = std::isfinite(initial) ? std::clamp(initial, 0.0f, 1.0f) : 1.0f;
    step_ = brighter ? 0.00025f : -0.00025f;
    stream_ = stream;
    active_ = true;
  }

  float level(uint32_t now) const {
    return std::clamp(initial_ + float(now - started_) * step_, std::min(initial_, MIN_TOUCH_BRIGHTNESS), 1.0f);
  }
  bool active() const { return active_; }
  bool moving(uint32_t now) const { return active_ && level(now) != level(now + 1U); }
  bool stream() const { return stream_; }
  void finish() { active_ = false; }

 private:
  uint32_t started_{0};
  float initial_{0.0f}, step_{0.0f};
  bool stream_{false}, active_{false};
};

}  // namespace esphome::ww_virtual
