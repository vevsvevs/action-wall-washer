#pragma once

#include <cstdint>
#include "pipeline.h"

namespace esphome::wall_washer {

// The main loop prepares and publishes RGB targets. The higher-priority
// output task owns interpolation, smoothing, dithering and SPI.
class StripOutput {
 public:
  bool setup();
  // Timed effects and transitions always tick. Static colors tick only
  // when the prepared levels actually require dithering.
  void submit(const RenderInput &input, bool timed);
  void report_faults(uint32_t now);

 private:
  void configure_timer_(uint32_t period);
  void run_();

  RenderInput last_input_{};
  PreparedFrame prepared_{};
  uint32_t prepared_period_{0}, period_{0};
  bool ready_{false}, last_timed_{false}, timer_initialized_{false}, timer_running_{false};
  bool fell_back_{false};
  uint32_t faults_{0}, last_report_ms_{0};
};

}  // namespace esphome::wall_washer
