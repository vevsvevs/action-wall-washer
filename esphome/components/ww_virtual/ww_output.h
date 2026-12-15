#pragma once

#include <cstddef>
#include <cstdint>
#include "ww_pipeline.h"

namespace esphome::ww_virtual {

// The main loop prepares and publishes RGB targets. The higher-priority
// output task owns interpolation, smoothing, dithering and SPI.
class StripOutput {
 public:
  void setup();
  void submit(const RenderInput &input, uint16_t hz, bool timed);
  void log_stats(uint32_t now);
  Frame last_frame() const;

 private:
  void configure_timer_(uint32_t period);
  void run_();

  RenderInput last_input_{};
  PreparedFrame prepared_{};
  Frame last_frame_{};
  uint32_t prepared_period_{0}, period_{0};
  bool ready_{false}, timer_initialized_{false}, timer_running_{false};
  uint32_t frames_{0}, faults_{0}, steps_{0}, late_steps_{0}, max_step_gap_us_{0};
  uint32_t preparations_{0}, max_prepare_us_{0}, stats_ms_{0};
};

}  // namespace esphome::ww_virtual
