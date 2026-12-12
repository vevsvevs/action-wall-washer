#include "ww_output.h"

// Worker, timer and clock handling adapted from matiserv's Sync Box
// (MIT; see LICENSE-HDMI-BOX). SPI symbols match ESPHome's BK7238 driver.
#include "esphome/core/application.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"

extern "C" {
#include "rtos_pub.h"
#include "arm_arch.h"
#include "bk_timer.h"
#include "bk_timer_pub.h"
#include "general_dma.h"
#include "general_dma_pub.h"
#include "gpio_pub.h"
#include "icu_pub.h"
#include "intc_pub.h"
#include "semphr.h"
#include "spi_bk7231n.h"
}

namespace esphome::ww_virtual {
namespace {

constexpr char TAG[] = "ww_output";
constexpr uint32_t TIMER = BKTIMER1;
constexpr uint32_t DMA = GDMA_CHANNEL_4;
constexpr size_t PADDING = 64;
constexpr uint32_t RESET_US = 300;
constexpr uint32_t TX_TIMEOUT_US = 1200;
constexpr size_t WIRE_BYTES = 2 * PADDING + Frame{}.size() * 8;
constexpr uint32_t SPI_LENGTH = (WIRE_BYTES << SPI_TX_TRAHS_LEN_POSI) | SPI_TX_FINISH_EN;

TaskHandle_t worker_task = nullptr;
TaskHandle_t prepare_task = nullptr;
StaticSemaphore_t done_storage;
SemaphoreHandle_t dma_done = nullptr;
alignas(4) std::array<uint8_t, WIRE_BYTES> wire{};
bool dma_ready = false;

void write_reg(uint32_t addr, uint32_t value) { *reinterpret_cast<volatile uint32_t *>(uintptr_t(addr)) = value; }

void notify_timer(UINT8) {
  BaseType_t wake = pdFALSE;
  if (worker_task) vTaskNotifyGiveFromISR(worker_task, &wake);
  if (prepare_task) vTaskNotifyGiveFromISR(prepare_task, &wake);
  // Match Sync Box: the same tick also requests fresh ESPHome effect and
  // transition values.
  App.wake_loop_isrsafe(&wake);
  if (wake != pdFALSE) ::vTaskSwitchContext();
}

void notify_dma(UINT32) {
  BaseType_t wake = pdFALSE;
  xSemaphoreGiveFromISR(dma_done, &wake);
  if (wake != pdFALSE) ::vTaskSwitchContext();
}

// BK7238's RTOS tick uses timer 0 even when timer 1 is unavailable.
uint32_t wire_micros_locked() {
  auto read_counter = []() -> uint32_t {
    write_reg(TIMER0_2_READ_CTL, TIMER0_2_READ_OP_BIT);
    for (unsigned attempt = 0; attempt < 1000; ++attempt) {
      if ((REG_READ(TIMER0_2_READ_CTL) & TIMER0_2_READ_OP_BIT) == 0) return REG_READ(TIMER0_2_READ_VALUE);
    }
    return 0;
  };
  uint32_t tick = xTaskGetTickCountFromISR();
  const bool pending = (REG_READ(TIMER0_2_CTL) & TIMERCTL0_INT_BIT) != 0;
  uint32_t sub_tick = read_counter();
  if (pending) {
    ++tick;
  } else if (REG_READ(TIMER0_2_CTL) & TIMERCTL0_INT_BIT) {
    ++tick;
    sub_tick = read_counter();
  }
  return tick * (portTICK_PERIOD_MS * 1000U) + sub_tick / 26U;
}

uint32_t wire_micros() {
  const InterruptLock lock;
  return wire_micros_locked();
}

void setup_spi() {
  intc_disable(IRQ_SPI);  // The worker observes TX_FINISH directly.
  uint32_t value = PWD_SPI_CLK_BIT;
  sddev_control(ICU_DEV_NAME, CMD_CLK_PWR_DOWN, &value);
  value = PCLK_POSI_SPI;
  sddev_control(ICU_DEV_NAME, CMD_CONF_PCLK_DCO, &value);
  value = PWD_SPI_CLK_BIT;
  sddev_control(ICU_DEV_NAME, CMD_CLK_PWR_UP, &value);
  // 120 MHz DCO / (2 * 8) = 7.5 MHz. P16 uses MSB-first SPI DMA.
  write_reg(SPI_CTRL, (8U << SPI_CKR_POSI) | CTRL_NSSMD_3 | MSTEN | SPIEN);
  write_reg(SPI_CONFIG, SPI_LENGTH);
  write_reg(SPI_STAT, TX_FINISH_INT | TXFIFO_CLR_EN | RXFIFO_CLR_EN);
  value = GFUNC_MODE_SPI_DMA;
  sddev_control(GPIO_DEV_NAME, CMD_GPIO_ENABLE_SECOND, &value);
  if (!CFG_GENERAL_DMA || (REG_READ(GENER_DMA4_REG20_CONF) & GDMA_X_DMA_EN)) {
    ESP_LOGW(TAG, "DMA unavailable, using SPI FIFO in the output task");
    return;
  }
  dma_done = xSemaphoreCreateBinaryStatic(&done_storage);
  if (!dma_done) return;

  GDMACFG_TPYES_ST config{};
  config.channel = DMA;
  config.srcdat_width = 32;
  config.dstdat_width = 8;
  config.srcptr_incr = 1;
  config.src_start_addr = wire.data();
  config.dst_start_addr = reinterpret_cast<void *>(SPI_DAT);
  config.src_module = GDMA_X_SRC_DTCM_RD_REQ;
  config.dst_module = GDMA_X_DST_GSPI_TX_REQ;
  config.u.type4.src_loop_start_addr = wire.data();
  config.u.type4.src_loop_end_addr = wire.data() + wire.size();
  config.fin_handler = notify_dma;
  gdma_ctrl(CMD_GDMA_CFG_TYPE4, &config);
  GDMA_CFG_ST channel{};
  channel.channel = DMA;
  gdma_ctrl(CMD_GDMA_CFG_WORK_MODE, &channel);
  gdma_ctrl(CMD_GDMA_CFG_SRCADDR_LOOP, &channel);
  channel.param = wire.size();
  gdma_ctrl(CMD_GDMA_SET_TRANS_LENGTH, &channel);
  dma_ready = true;
}

bool wait_wire_done(uint32_t start, uint32_t (*read_clock)()) {
  while ((REG_READ(SPI_STAT) & TX_FINISH_INT) == 0) {
    if (read_clock() - start > TX_TIMEOUT_US) return false;
  }
  return true;
}

bool send_frame(const Frame &frame) {
  size_t offset = PADDING;
  for (const uint8_t level : frame) {
    for (uint8_t bit = 0x80; bit; bit >>= 1)
      wire[offset++] = level & bit ? 0xFE : 0xC0;
  }
  write_reg(SPI_STAT, TX_FINISH_INT | TXFIFO_CLR_EN | RXFIFO_CLR_EN);
  const uint32_t start = wire_micros();
  bool success = true;
  if (dma_ready) {
    GDMA_CFG_ST channel{};
    channel.channel = DMA;
    xSemaphoreTake(dma_done, 0);
    gdma_ctrl(CMD_GDMA_CLR_FIN_INT_STATUS, &channel);
    channel.param = reinterpret_cast<uintptr_t>(wire.data());
    gdma_ctrl(CMD_GDMA_SET_SRC_START_ADDR, &channel);
    channel.param = 1;
    gdma_ctrl(CMD_GDMA_SET_DMA_ENABLE, &channel);
    write_reg(SPI_CONFIG, SPI_LENGTH | SPI_TX_EN);
    const bool irq = xSemaphoreTake(dma_done, pdMS_TO_TICKS(6)) == pdTRUE;
    // TX_FINISH also covers a missed DMA notification if SPI sent all bytes.
    success = (irq || (REG_READ(SPI_STAT) & TX_FINISH_INT)) && wait_wire_done(start, wire_micros);
    channel.param = 0;
    gdma_ctrl(CMD_GDMA_SET_DMA_ENABLE, &channel);
    if (!irq || !success) {
      gdma_ctrl(CMD_GDMA_CFG_FIN_INT_ENABLE, &channel);
      dma_ready = false;
    }
    gdma_ctrl(CMD_GDMA_CLR_FIN_INT_STATUS, &channel);
  } else {
    // At 7.5 MHz the padded transfer occupies about 214 microseconds.
    // Keep the FIFO fed through the whole transfer without a task switch.
    const InterruptLock lock;
    write_reg(SPI_CONFIG, SPI_LENGTH | SPI_TX_EN);
    for (auto byte : wire) {
      while ((REG_READ(SPI_STAT) & TXFIFO_WR_READ) == 0) {
        if (wire_micros_locked() - start > TX_TIMEOUT_US) {
          success = false;
          break;
        }
      }
      if (!success) break;
      write_reg(SPI_DAT, byte);
    }
    if (success) success = wait_wire_done(start, wire_micros_locked);
  }
  write_reg(SPI_CONFIG, SPI_LENGTH);
  if (!success) write_reg(SPI_STAT, TX_FINISH_INT | TXFIFO_CLR_EN | RXFIFO_CLR_EN);
  return success;
}

}  // namespace

void StripOutput::setup() {
  if (ready_) return;
  setup_spi();
  const auto output_priority = std::min<UBaseType_t>(uxTaskPriorityGet(nullptr) + 2U, configMAX_PRIORITIES - 1);
  const auto prepare_priority = output_priority - 1U;
  if (xTaskCreate([](void *self) { static_cast<StripOutput *>(self)->prepare_(); },
                  "ww_rgb", 1024, this, prepare_priority, &prepare_task) != pdPASS) {
    ESP_LOGE(TAG, "Could not start RGB preparation task");
    return;
  }
  ready_ = xTaskCreate([](void *self) { static_cast<StripOutput *>(self)->run_(); },
                       "ww_spi_tx", 1024, this, output_priority, &worker_task) == pdPASS;
  if (!ready_) {
    vTaskDelete(prepare_task);
    prepare_task = nullptr;
    ESP_LOGE(TAG, "Could not start strip output task");
    return;
  }
  ESP_LOGI(TAG, "P16 SPI %s, RGB task priority=%u, strip task priority=%u",
           dma_ready ? "DMA" : "FIFO", unsigned(prepare_priority), unsigned(output_priority));
}

void StripOutput::configure_timer_(uint32_t period) {
  portENTER_CRITICAL();
  if (timer_running_) {
    uint32_t channel = TIMER;
    bk_timer_ctrl(CMD_TIMER_UNIT_DISABLE, &channel);
    timer_running_ = false;
  }
  period_ = period;
#if !CFG_SUPPORT_BLE
  constexpr uint32_t busy_or_prescaled =
      (1U << TIMER) | (TIMERCTLA_CLKDIV_MASK << TIMERCTLA_CLKDIV_POSI);
  if (period != 0 && (REG_READ(TIMER0_2_CTL) & busy_or_prescaled) == 0) {
    if (timer_initialized_) {
      // The SDK initializer rewrites the shared timer control register,
      // including pending interrupts. Keep its callback and update only timer 1.
      write_reg(REG_TIMERCTLA_PERIOD_ADDR(TIMER), period * 26U);
    } else {
      timer_param_t config{};
      config.channel = TIMER;
      config.div = 1;
      config.period = period;
      config.t_Int_Handler = notify_timer;
      timer_initialized_ = bk_timer_ctrl(CMD_TIMER_INIT_PARAM_US, &config) == BK_TIMER_SUCCESS;
    }
    if (timer_initialized_) {
      uint32_t channel = TIMER;
      timer_running_ = bk_timer_ctrl(CMD_TIMER_UNIT_ENABLE, &channel) == BK_TIMER_SUCCESS;
    }
  }
#endif
  portEXIT_CRITICAL();
}

void StripOutput::submit(const RenderInput &input, uint16_t hz, bool timed) {
  if (!ready_) return;
  const uint32_t period = timed ? period_for_rate(hz) : 0U;
  bool wake;
  {
    const InterruptLock lock;
    const bool changed = !(pending_ == input);
    if (changed) pending_ = input;
    wake = period != requested_period_ || (period == 0 && changed);
    requested_period_ = period;
  }
  if (wake) xTaskNotifyGive(prepare_task);
}

void StripOutput::prepare_() {
  TargetPipeline pipeline;
  uint32_t previous_period = 0;
  while (true) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    RenderInput input;
    uint32_t period;
    {
      const InterruptLock lock;
      input = pending_;
      period = requested_period_;
    }
    const uint32_t start = wire_micros();
    const auto frame = pipeline.next(input, start);
    const uint32_t duration = wire_micros() - start;
    {
      const InterruptLock lock;
      prepared_ = frame;
      prepared_period_ = period;
      ++preparations_;
      max_prepare_us_ = std::max(max_prepare_us_, duration);
    }
    // At an active cadence the writer picks up a new period on its next
    // wake. Notify directly when entering or leaving that cadence.
    const bool wake_output = period == 0 || previous_period == 0;
    previous_period = period;
    if (wake_output) xTaskNotifyGive(worker_task);
  }
}

void StripOutput::run_() {
  Frame sent{};
  OutputDither dither;
  bool valid = false, wire_started = false, timed_step_seen = false;
  uint32_t previous_step = 0, wire_end = 0;
  TickType_t wait = pdMS_TO_TICKS(1000);
  while (true) {
    const uint32_t notifications = ulTaskNotifyTake(pdTRUE, wait);
    PreparedFrame target;
    uint32_t period;
    {
      const InterruptLock lock;
      target = prepared_;
      period = prepared_period_;
    }
    if (period != period_) {
      configure_timer_(period);
      timed_step_seen = false;
    }
    constexpr uint32_t tick_us = portTICK_PERIOD_MS * 1000U;
    const uint32_t fallback_ticks = (period + tick_us - 1U) / tick_us;
    if (timer_running_ || !period) {
      wait = pdMS_TO_TICKS(1000);
    } else {
      wait = fallback_ticks;
    }

    // With no timer notification, the writer's timeout wakes preparation.
    if (period && notifications == 0) xTaskNotifyGive(prepare_task);

    // Consume the latest complete target without waiting for preparation.
    // ulTaskNotifyTake clears accumulated notifications, so missed slots
    // never produce a burst of writes.
    const uint32_t now = wire_micros();
    if (period) {
      const uint32_t expected = timer_running_ ? period : fallback_ticks * tick_us;
      const uint32_t gap = now - previous_step;
      const InterruptLock lock;
      ++steps_;
      if (timed_step_seen) {
        max_step_gap_us_ = std::max(max_step_gap_us_, gap);
        if (gap > expected + expected / 2U) ++late_steps_;
      }
      previous_step = now;
      timed_step_seen = true;
    }
    const auto frame = dither.next(target);
    const bool refresh = target.on && now - wire_end >= 1000000U;
    if (valid && !refresh && frame == sent) continue;

    const uint32_t since_wire = wire_micros() - wire_end;
    if (wire_started && since_wire < RESET_US)
      delayMicroseconds(RESET_US - since_wire);
    wire_started = true;
    const bool was_dma = dma_ready;
    valid = send_frame(frame);
    wire_end = wire_micros();
    {
      const InterruptLock lock;
      if (valid) ++frames_;
      if (!valid || (was_dma && !dma_ready)) ++faults_;
    }
    if (valid)
      sent = frame;
    else
      dither.reset_error();
  }
}

void StripOutput::log_stats(uint32_t now) {
  if (!ready_ || now - stats_ms_ < 30000U) return;
  uint32_t frames, faults, steps, late, longest, period, preparations, prepare_us;
  bool timer;
  {
    const InterruptLock lock;
    frames = frames_;
    faults = faults_;
    steps = steps_;
    late = late_steps_;
    longest = max_step_gap_us_;
    period = period_;
    timer = timer_running_;
    preparations = preparations_;
    prepare_us = max_prepare_us_;
    frames_ = faults_ = steps_ = late_steps_ = max_step_gap_us_ = 0;
    preparations_ = max_prepare_us_ = 0;
  }
  const float seconds = float(now - stats_ms_) / 1000.0f;
  ESP_LOGI(TAG, "steps/s=%.1f tx/s=%.1f period_us=%u clock=%s max_step_gap_us=%u late_steps=%u faults=%u "
                "rgb/s=%.1f max_rgb_us=%u",
           steps / seconds, frames / seconds, unsigned(period), !period ? "idle" : timer ? "timer" : "RTOS",
           unsigned(longest), unsigned(late), unsigned(faults), preparations / seconds, unsigned(prepare_us));
  stats_ms_ = now;
}

}  // namespace esphome::ww_virtual
