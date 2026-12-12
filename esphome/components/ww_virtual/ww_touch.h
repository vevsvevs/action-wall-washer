#pragma once

#include <algorithm>
#include <cmath>
#include <cstdint>

namespace esphome::ww_virtual {

enum class TouchAction { NONE, ON, OFF, RAMP_UP, RAMP_DOWN, RAMP_END, NEXT_SHADE };

class TouchGestures {
 public:
  static constexpr uint32_t HOLD_MS = 800;
  static constexpr uint32_t RAMP_HOLD_MS = 350;
  static constexpr uint32_t MULTI_TAP_GAP_MS = 320;

  TouchAction update(uint32_t now, bool pressed, bool light_on) {
    if (!light_on || (waiting_for_second_ && now - released_at_ >= MULTI_TAP_GAP_MS))
      waiting_for_second_ = false;
    if (state_ == Press::RELEASED) {
      if (pressed) {
        state_ = waiting_for_second_ ? Press::SECOND : Press::FIRST;
        waiting_for_second_ = false;
        pressed_at_ = now;
        began_on_ = light_on;
      }
      return TouchAction::NONE;
    }

    if (state_ == Press::CONSUMED) {
      if (!pressed) state_ = Press::RELEASED;
      return TouchAction::NONE;
    }
    if (state_ == Press::RAMP) {
      if (pressed && light_on) return TouchAction::NONE;
      state_ = pressed ? Press::CONSUMED : Press::RELEASED;
      return TouchAction::RAMP_END;
    }
    if (began_on_ && !light_on) {
      state_ = pressed ? Press::CONSUMED : Press::RELEASED;
      return TouchAction::NONE;
    }

    const uint32_t held = now - pressed_at_;
    const bool second = state_ == Press::SECOND;
    if (second && held >= RAMP_HOLD_MS) {
      state_ = pressed ? Press::RAMP : Press::RELEASED;
      if (!pressed) return TouchAction::NONE;
      const auto action = next_ramp_up_ ? TouchAction::RAMP_UP : TouchAction::RAMP_DOWN;
      next_ramp_up_ = !next_ramp_up_;
      return action;
    }
    if (!second && held >= HOLD_MS) {
      state_ = pressed ? Press::CONSUMED : Press::RELEASED;
      return began_on_ ? TouchAction::OFF : TouchAction::NONE;
    }
    if (pressed) return TouchAction::NONE;
    state_ = Press::RELEASED;
    if (!began_on_) return light_on ? TouchAction::NONE : TouchAction::ON;
    if (second) return TouchAction::NEXT_SHADE;
    released_at_ = now;
    waiting_for_second_ = true;
    return TouchAction::NONE;
  }

 private:
  enum class Press { RELEASED, FIRST, SECOND, RAMP, CONSUMED };

  Press state_{Press::RELEASED};
  uint32_t pressed_at_{0}, released_at_{0};
  bool waiting_for_second_{false}, began_on_{false}, next_ramp_up_{true};
};

inline constexpr float MIN_TOUCH_BRIGHTNESS = 0.005f;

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
