#pragma once

#include "frame_timing.h"

namespace esphome::wall_washer {

// Keep acquisition and frame-rate estimation on the same stream lifetime.
class UdpActivity {
 public:
  // A short outage can preserve an established stream, but never a lone
  // candidate packet or timing samples from the previous connection.
  void update(uint32_t now, uint32_t timeout_ms, bool armed, bool connected) {
    if (state_ == State::IDLE) return;
    const uint32_t age = now - last_packet_;
    if (!armed || age >= timeout_ms || (!active() && (!connected || age > ACQUIRE_MS))) {
      reset();
    } else if (!connected && state_ == State::LIVE) {
      state_ = State::HOLD;
      cadence_ = {};
    }
  }

  void received(uint32_t now, uint32_t now_us, uint32_t count) {
    if (count == 0) return;
    state_ = count > 1 || state_ != State::IDLE ? State::LIVE : State::CANDIDATE;
    last_packet_ = now;
    cadence_.observe_udp(now_us, count);
  }

  void reset() { *this = {}; }
  bool active() const { return state_ == State::LIVE || state_ == State::HOLD; }
  uint32_t period() const { return cadence_.period(); }

 private:
  enum class State : uint8_t { IDLE, CANDIDATE, LIVE, HOLD };
  static constexpr uint32_t ACQUIRE_MS = 400;
  FrameCadence cadence_;
  uint32_t last_packet_{0};
  State state_{State::IDLE};
};

inline bool accept_packet(size_t size, uint32_t sender, uint32_t allowed) {
  return size == Frame{}.size() && (allowed == 0 || sender == allowed);
}

}  // namespace esphome::wall_washer
