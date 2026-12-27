#pragma once

#include <cstdint>

namespace esphome::wall_washer {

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

// Switched on for a stream: stay dark until it is there, instead of showing the
// saved color for a moment. The wait only counts while there is Wi-Fi, so it also
// works after a power cut, and it ends by itself when no stream comes.
class StreamWait {
 public:
  bool dark(uint32_t now, bool switched_on, bool wanted, bool streaming, bool wifi_up) {
    if (switched_on) {
      waiting_ = true;
      wifi_seen_ = false;
      started_ = now;
    }
    if (waiting_ && wifi_up && !wifi_seen_) {
      wifi_seen_ = true;
      wifi_at_ = now;
    }
    if (!wanted || streaming || now - started_ >= LONGEST_MS || (wifi_seen_ && now - wifi_at_ >= GRACE_MS))
      waiting_ = false;
    return waiting_;
  }

  static constexpr uint32_t GRACE_MS = 600, LONGEST_MS = 15000;

 private:
  uint32_t started_{0}, wifi_at_{0};
  bool waiting_{false}, wifi_seen_{false};
};

// The fast way of sending is only given up after this many misses in a row.
class Strikes {
 public:
  bool out(bool good) {
    count_ = good ? 0 : count_ + 1;
    return count_ >= 3;
  }

 private:
  uint8_t count_{0};
};

}  // namespace esphome::wall_washer
