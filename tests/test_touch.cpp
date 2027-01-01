#include <cassert>
#include <limits>
#include "../components/wall_washer/touch.h"

using namespace esphome::wall_washer;

int main() {
  for (bool stream : {false, true}) {
    TouchGestures touch;
    TouchRamp ramp;
    uint32_t now = 0xffffff00U;
    auto hold = [&](float initial, TouchAction direction) {
      assert(touch.update(now, true, true, initial, stream) == TouchAction::NONE);
      now += TouchGestures::RAMP_HOLD_MS;
      const auto action = touch.update(now, true, true, initial, stream);
      assert(action == direction);
      ramp.start(now, initial, action == TouchAction::RAMP_UP, stream);
      const float start = ramp.level(now);
      now += 200;
      const float end = ramp.level(now);
      assert(direction == TouchAction::RAMP_UP ? end > start : end < start);
      assert(touch.update(now, false, true, initial, stream) == TouchAction::RAMP_END);
      ramp.finish();
      now += 100;
      return end;
    };

    // At full power the very first hold dims. Releasing part way through
    // and holding again reverses the actual direction.
    const float dimmed = hold(1.0f, TouchAction::RAMP_DOWN);
    hold(dimmed, TouchAction::RAMP_UP);

    // Remote changes can put either control at its limit between holds.
    const float raised = hold(stream ? MIN_STREAM_BRIGHTNESS : MIN_TOUCH_BRIGHTNESS, TouchAction::RAMP_UP);
    hold(raised, TouchAction::RAMP_DOWN);
    hold(std::numeric_limits<float>::quiet_NaN(), TouchAction::RAMP_DOWN);
    hold(1.0f, TouchAction::RAMP_DOWN);
    hold(0.5f, TouchAction::RAMP_UP);
    hold(0.04f, stream ? TouchAction::RAMP_UP : TouchAction::RAMP_DOWN);
  }
}
