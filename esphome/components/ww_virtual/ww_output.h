#pragma once

#include <cstddef>
#include <cstdint>
#include "ww_pipeline.h"

namespace esphome::ww_virtual {

// Main task publishes snapshots. The output task owns the SPI peripheral,
// working buffers, filters and quantization state.
class StripOutput {
 public:
  void setup();
  void submit(const RenderInput &input, uint16_t hz, bool timed);
  void log_stats(uint32_t now);

 private:
  void configure_timer_(uint32_t period);
  void run_();

  RenderInput pending_{};
  uint32_t requested_period_{0}, period_{0};
  bool ready_{false}, timer_initialized_{false}, timer_running_{false};
  uint32_t frames_{0}, faults_{0}, steps_{0}, late_steps_{0}, max_step_gap_us_{0}, stats_ms_{0};
};

}  // namespace esphome::ww_virtual
