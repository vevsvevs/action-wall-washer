#include "output.h"

// Worker, timer and clock handling adapted from matiserv's Sync Box
// (MIT; see LICENSE). SPI symbols match ESPHome's BK7238 driver.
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

namespace esphome::wall_washer {
namespace {

constexpr char TAG[] = "ww_output";
constexpr uint32_t TIMER = BKTIMER1;
constexpr size_t PADDING = 64;
constexpr uint32_t RESET_US = 300;
constexpr uint32_t TX_TIMEOUT_US = 1200;
constexpr size_t WIRE_BYTES = 2 * PADDING + Frame{}.size() * 8;
constexpr uint32_t SPI_LENGTH = (WIRE_BYTES << SPI_TX_TRAHS_LEN_POSI) | SPI_TX_FINISH_EN;

TaskHandle_t worker_task = nullptr;
alignas(4) std::array<uint8_t, WIRE_BYTES> wire{};
bool dma_ready = false;
uint8_t dma_misses = 0;

#if CFG_GENERAL_DMA
constexpr uint32_t DMA = GDMA_CHANNEL_4;
constexpr uint8_t DMA_MISS_LIMIT = 3;
StaticSemaphore_t done_storage;
SemaphoreHandle_t dma_done = nullptr;
#endif

void write_reg(uint32_t addr, uint32_t value) { *reinterpret_cast<volatile uint32_t *>(uintptr_t(addr)) = value; }

void notify_timer(UINT8) {
  BaseType_t wake = pdFALSE;
  if (worker_task) vTaskNotifyGiveFromISR(worker_task, &wake);
  // Match Sync Box: the same tick wakes the main loop to prepare RGB.
  App.wake_loop_isrsafe(&wake);
  if (wake != pdFALSE) ::vTaskSwitchContext();
}

#if CFG_GENERAL_DMA
void notify_dma(UINT32) {
  BaseType_t wake = pdFALSE;
  xSemaphoreGiveFromISR(dma_done, &wake);
  if (wake != pdFALSE) ::vTaskSwitchContext();
}
#endif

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
#if CFG_GENERAL_DMA
  if (REG_READ(GENER_DMA4_REG20_CONF) & GDMA_X_DMA_EN) {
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
#endif
}

// Neither an IRQ nor a functioning sub-tick counter can be assumed while
// filling the FIFO. Bound repeated reads of a stalled clock as well as time.
class TxClock {
 public:
  explicit TxClock(uint32_t start) : last_(start) {}

  bool stalled(uint32_t now) {
    if (now != last_) {
      last_ = now;
      repeats_ = 0;
    }
    return ++repeats_ >= 64;
  }

 private:
  uint32_t last_;
  unsigned repeats_{0};
};

bool wait_spi(uint32_t flag, uint32_t start, uint32_t (*read_clock)()) {
  TxClock clock(start);
  while ((REG_READ(SPI_STAT) & flag) == 0) {
    const uint32_t now = read_clock();
    if (now - start > TX_TIMEOUT_US || clock.stalled(now)) return false;
  }
  return true;
}

void wait_reset(uint32_t end) {
  TxClock clock(end);
  for (;;) {
    const uint32_t now = wire_micros();
    if (now - end >= RESET_US) return;
    if (clock.stalled(now)) {
      // Even a delay starting just before the tick leaves a full tick low.
      vTaskDelay(2);
      return;
    }
  }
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
#if CFG_GENERAL_DMA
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
    const bool irq = xSemaphoreTake(dma_done, std::max<TickType_t>(2, pdMS_TO_TICKS(6))) == pdTRUE;
    // TX_FINISH also covers a missed DMA notification if SPI sent all bytes.
    success = wait_spi(TX_FINISH_INT, start, wire_micros);
    channel.param = 0;
    gdma_ctrl(CMD_GDMA_SET_DMA_ENABLE, &channel);
    // A single late interrupt should not force all future frames through FIFO.
    if (irq && success) {
      dma_misses = 0;
    } else if (++dma_misses >= DMA_MISS_LIMIT) {
      gdma_ctrl(CMD_GDMA_CFG_FIN_INT_ENABLE, &channel);
      dma_ready = false;
    }
    gdma_ctrl(CMD_GDMA_CLR_FIN_INT_STATUS, &channel);
  } else
#endif
  {
    // At 7.5 MHz the padded transfer occupies about 214 microseconds.
    // Keep the FIFO fed through the whole transfer without a task switch.
    const InterruptLock lock;
    write_reg(SPI_CONFIG, SPI_LENGTH | SPI_TX_EN);
    for (auto byte : wire) {
      if (!wait_spi(TXFIFO_WR_READ, start, wire_micros_locked)) {
        success = false;
        break;
      }
      write_reg(SPI_DAT, byte);
    }
    if (success) success = wait_spi(TX_FINISH_INT, start, wire_micros_locked);
  }
  write_reg(SPI_CONFIG, SPI_LENGTH);
  if (!success) write_reg(SPI_STAT, TX_FINISH_INT | TXFIFO_CLR_EN | RXFIFO_CLR_EN);
  return success;
}

}  // namespace

bool StripOutput::setup() {
  if (ready_) return true;
  ESP_LOGI(TAG, "Strip: %u zones, render clock %u Hz", unsigned(ZONE_COUNT), unsigned(OUTPUT_HZ));
  setup_spi();
  const auto output_priority = std::min<UBaseType_t>(uxTaskPriorityGet(nullptr) + 1U, configMAX_PRIORITIES - 1);
  ready_ = xTaskCreate([](void *self) { static_cast<StripOutput *>(self)->run_(); },
                       "ww_spi_tx", 1024, this, output_priority, &worker_task) == pdPASS;
  if (!ready_) {
    ESP_LOGE(TAG, "Could not start strip output task");
    return false;
  }
  ESP_LOGI(TAG, "P16 SPI %s, strip task priority=%u", dma_ready ? "DMA" : "FIFO", unsigned(output_priority));
  // Clear any previously latched color even if the first target is already off.
  xTaskNotifyGive(worker_task);
  return true;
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

void StripOutput::submit(const RenderInput &input, bool timed) {
  if (!ready_ || (timed == last_timed_ && last_input_ == input)) return;
  last_input_ = input;
  last_timed_ = timed;
  const auto frame = prepare_frame(input);
  const uint32_t period = timed || frame.needs_dithering() ? OUTPUT_PERIOD_US : 0U;
  const bool period_changed = period != prepared_period_;
  {
    const InterruptLock lock;
    prepared_ = frame;
    prepared_period_ = period;
  }
  // With the clock running, the next tick consumes the latest target.
  if (period == 0 || period_changed) xTaskNotifyGive(worker_task);
}

void StripOutput::run_() {
  Frame sent{};
  StripRenderer renderer;
  bool valid = false, wire_started = false;
  uint32_t wire_end = 0;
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
    if (period != period_) configure_timer_(period);
    constexpr uint32_t tick_us = portTICK_PERIOD_MS * 1000U;
    const uint32_t fallback_ticks = (period + tick_us - 1U) / tick_us;
    // Give the hardware timer one extra RTOS tick before taking over if
    // notifications stop. The one-second idle refresh is too slow for fades.
    wait = period ? fallback_ticks + (timer_running_ ? 1U : 0U) : pdMS_TO_TICKS(1000);
    if (period && notifications == 0) App.wake_loop_threadsafe();

    // Consume the latest complete target without waiting for preparation.
    // ulTaskNotifyTake clears accumulated notifications, so missed slots
    // never produce a burst of writes.
    const uint32_t now = wire_micros();
    const auto frame = renderer.next(target, now);
    const bool refresh = target.on && now - wire_end >= 1000000U;
    if (valid && !refresh && frame == sent) continue;

    if (wire_started && now - wire_end < RESET_US) wait_reset(wire_end);
    wire_started = true;
    const bool was_dma = dma_ready;
    valid = send_frame(frame);
    wire_end = wire_micros();
    if (!valid || (was_dma && dma_misses != 0)) {
      const InterruptLock lock;
      ++faults_;
      if (was_dma && !dma_ready) fell_back_ = true;
    }
    if (valid) {
      sent = frame;
    } else {
      if (!period && was_dma) wait = 1;  // Retry static updates without waiting for the idle refresh.
      renderer.reset_error(target.on && target.source == Source::MANUAL);
    }
  }
}

void StripOutput::report_faults(uint32_t now) {
  if (now - last_report_ms_ < 30000U) return;
  last_report_ms_ = now;
  uint32_t faults;
  bool fallback;
  {
    const InterruptLock lock;
    faults = faults_;
    fallback = fell_back_;
    faults_ = 0;
    fell_back_ = false;
  }
  if (faults)
    ESP_LOGW(TAG, "SPI transfer or DMA notification failures: %u%s", unsigned(faults),
             fallback ? ", switched to FIFO" : "");
}

}  // namespace esphome::wall_washer
