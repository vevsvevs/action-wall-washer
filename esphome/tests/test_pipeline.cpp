#include <cassert>
#include <iostream>
#include "../components/ww_virtual/ww_pipeline.h"
#include "../components/ww_virtual/ww_touch.h"

using namespace esphome::ww_virtual;

struct PipelineFixture {
  Frame next(const RenderInput &input, uint32_t now) {
    prepared = targets.next(input, now);
    return output.next(prepared);
  }

  const Levels &levels() const { return prepared.levels; }

  TargetPipeline targets;
  OutputDither output;
  PreparedFrame prepared;
};

int main() {
  UdpActivity signal;
  signal.packet(10);
  signal.expire(411, UDP_TIMEOUT_MS);
  signal.packet(420);
  assert(!signal.active());
  signal.packet(500);
  assert(signal.active());
  signal.expire(5499, UDP_TIMEOUT_MS);
  assert(signal.active());
  signal.expire(5500, UDP_TIMEOUT_MS);
  assert(!signal.active());
  signal.packet(0xfffffff0U);
  signal.packet(20);
  assert(signal.active());
  signal.reset();
  assert(!signal.active());

  assert(period_for_rate(0) == 3333);
  assert(period_for_rate(300) == 3333);
  assert(period_for_rate(400) == 2500);
  assert(period_for_rate(800) == 1250);
  assert(period_for_rate(1000) == 1250);

  PipelineFixture fixed;
  RenderInput input;
  input.power = 1.0f;
  input.target.fill(1.25f);
  for (uint32_t t = 0; t < 10000; t += 1250) {
    const auto frame = fixed.next(input, t);
    for (auto v : frame) assert(v == 1);
  }
  input.transitioning = true;
  unsigned sum = 0;
  for (uint32_t t = 10000; t < 15000; t += 1250) {
    const auto frame = fixed.next(input, t);
    for (auto v : frame) assert(v == frame[0] && (v == 1 || v == 2));
    sum += frame[0];
  }
  assert(sum == 5);
  input.transitioning = false;
  assert(fixed.next(input, 15000)[0] == 1);
  input.power = 0.0f;
  assert(fixed.next(input, 16250) == Frame{});

  // Effects retain raw RGB and dither brightness-scaled animation frames
  // even after ESPHome's transition ends.
  PipelineFixture effect;
  input.source = Source::EFFECT;
  input.power = 1.0f;
  input.gain = 0.25f;
  input.target = {5, 6, 7, 37, 0, 0, 0, 32, 255};
  std::array<unsigned, 9> sums{};
  for (uint32_t t = 0; t < 5000; t += 1250) {
    const auto frame = effect.next(input, t);
    for (size_t i = 0; i < frame.size(); ++i) sums[i] += frame[i];
  }
  for (size_t i = 0; i < sums.size(); ++i) assert(sums[i] == input.target[i]);

  // Like the Box, effects use the latest RGB in each zone. UDP smoothing
  // has no effect on a native animation.
  input.filter_us = 500000;
  input.gain = 1.0f;
  input.target = {0, 0, 0, 0, 80, 0, 0, 0, 200};
  assert((effect.next(input, 5000) == Frame{0, 0, 0, 0, 80, 0, 0, 0, 200}));
  input.target = {200, 0, 0, 0, 80, 0, 0, 0, 0};
  assert((effect.next(input, 6250) == Frame{200, 0, 0, 0, 80, 0, 0, 0, 0}));
  input.gain = 0.5f;
  assert((effect.next(input, 7500) == Frame{100, 0, 0, 0, 40, 0, 0, 0, 0}));

  // The UDP response depends on elapsed time and is source-local.
  PipelineFixture regular, jittered;
  input.source = Source::UDP;
  input.gain = 1.0f;
  input.filter_us = 100000;
  input.target.fill(0.0f);
  regular.next(input, 0);
  jittered.next(input, 0);
  input.target.fill(200.0f);
  for (uint32_t t : {25000U, 50000U, 75000U}) regular.next(input, t);
  for (uint32_t t : {30000U, 65000U}) jittered.next(input, t);
  regular.next(input, 100000);
  jittered.next(input, 100000);
  assert(std::abs(regular.levels()[0] - 126.424f) < 0.01f);
  assert(std::abs(regular.levels()[0] - jittered.levels()[0]) < 0.001f);

  // At zero filter, different UDP targets still use dithering while moving.
  // A static UDP target keeps dithering while RAW remains the source.
  PipelineFixture raw;
  input.filter_us = 0;
  input.gain = 0.5f;
  bool saw_zero = false, saw_one = false;
  for (uint32_t t = 0; t < 250000; t += 1250) {
    input.target.fill(1.0f);
    input.target[8] = 1.0f + (t / 16000 % 2);
    const auto frame = raw.next(input, t);
    saw_zero |= frame[0] == 0;
    saw_one |= frame[0] == 1;
  }
  assert(saw_zero && saw_one);
  for (uint32_t tau : {0U, 100000U, 400000U}) {
    PipelineFixture static_raw;
    input.filter_us = tau;
    input.target.fill(1.0f);
    for (uint32_t t = 0; t < 3000000; t += 1250) static_raw.next(input, t);

    unsigned high = 0;
    for (uint32_t t = 3000000; t < 3050000; t += 1250) {
      const auto frame = static_raw.next(input, t);
      for (auto v : frame) assert(v == frame[0] && v <= 1);
      high += frame[0];
    }
    assert(high == 20);

    input.source = Source::MANUAL;
    static_raw.next(input, 3050000);
    for (uint32_t t = 3300000; t < 3350000; t += 1250) assert(static_raw.next(input, t)[0] == 1);
    input.source = Source::UDP;
  }

  // With the filter enabled, dithering persists while a target is being
  // approached, and a switch to manual fades from the rendered levels.
  PipelineFixture fades;
  input.filter_us = 100000;
  input.gain = 1.0f;
  input.target.fill(1.25f);
  fades.next(input, 0xffffff00U);
  input.target.fill(7.5f);
  fades.next(input, 99744);
  assert(fades.levels()[0] > 4.0f && fades.levels()[0] < 6.0f);
  unsigned settled_sum = 0;
  for (uint32_t t = 2200000; t < 2205000; t += 1250) settled_sum += fades.next(input, t)[0];
  assert(settled_sum == 30);
  input.source = Source::MANUAL;
  input.target.fill(0.0f);
  fades.next(input, 2300000);
  assert(fades.levels()[0] == 7.5f);
  assert(fades.next(input, 2425000)[0] == 4);
  assert(fades.levels()[0] == 3.75f);
  // Returning from UDP to a steady manual state interpolates the color
  // and rounds each result. A manual LightState transition can still dither.
  for (uint32_t t : {2425000U, 2426250U, 2427500U, 2428750U})
    assert(fades.next(input, t)[0] == 4);
  assert(fades.next(input, 2550000) == Frame{});

  // The writer can keep dithering the same snapshot independently of the
  // producer. Values below a quarter still contribute to the average.
  TargetPipeline targets;
  OutputDither output;
  input.source = Source::UDP;
  input.filter_us = 0;
  input.target = {0.12f, 0.13f, 0.375f, 1.24f, 254.96f, 255.0f, 0.0f, 0.30f, 1.0f};
  const auto prepared = targets.next(input, 0);
  sums = {};
  for (unsigned step = 0; step < 800; ++step) {
    const auto frame = output.next(prepared);
    for (size_t i = 0; i < frame.size(); ++i) sums[i] += frame[i];
  }
  assert(sums[0] == 96 && sums[1] == 104 && sums[2] == 300);
  for (size_t i = 0; i < sums.size(); ++i)
    assert(std::abs(float(sums[i]) - prepared.levels[i] * 800.0f) <= 1.0f);

  // Even if the writer misses the intervening off snapshot, it must start
  // a fresh error sequence when a new source generation reaches it.
  output.reset_error();
  assert(output.next(prepared)[7] == 0);
  input.power = 0.0f;
  targets.next(input, 1000000);
  input.power = 1.0f;
  assert(output.next(targets.next(input, 1001250))[7] == 0);

  // Rainbow uses the time of each RGB step, including steps between the
  // old 8-bit hue changes, with the original speed and three-zone spacing.
  TargetPipeline rainbow;
  RenderInput rainbow_input;
  rainbow_input.power = 1.0f;
  rainbow_input.source = Source::EFFECT;
  rainbow_input.filter_us = 500000;
  rainbow_input.rainbow = {10, 3};
  auto previous = rainbow.next(rainbow_input, 0).levels;
  assert(previous[0] == 240.0f && previous[1] == 0.0f && previous[2] == 0.0f);
  assert(previous[4] > previous[3] && previous[4] > previous[5]);
  assert(previous[8] > previous[6] && previous[8] > previous[7]);
  for (uint32_t t = 1250; t <= 6600000; t += 1250) {
    const auto levels = rainbow.next(rainbow_input, t).levels;
    assert(levels != previous);
    for (size_t i = 0; i < levels.size(); ++i)
      assert(std::abs(levels[i] - previous[i]) < 0.26f);
    previous = levels;
  }
  TargetPipeline slow, fast;
  slow.next(rainbow_input, 0);
  const auto slow_levels = slow.next(rainbow_input, 1024000).levels;
  rainbow_input.rainbow.speed = 40;
  fast.next(rainbow_input, 0);
  assert(fast.next(rainbow_input, 256000).levels == slow_levels);

  TargetPipeline wrapping, reference;
  rainbow_input.rainbow.speed = 10;
  constexpr uint32_t near_wrap = 0xfffffe00U;
  const uint32_t same_phase = near_wrap % 6553600U;
  assert(wrapping.next(rainbow_input, near_wrap).levels == reference.next(rainbow_input, same_phase).levels);
  assert(wrapping.next(rainbow_input, near_wrap + 1250U).levels ==
         reference.next(rainbow_input, same_phase + 1250U).levels);

  TouchGestures touch;
  auto event = [&](uint32_t t, bool press, bool on = true) { return touch.update(t, press, on); };
  assert(event(100, true, false) == TouchAction::ON);
  assert(event(950, true) == TouchAction::NONE);
  assert(event(1000, false) == TouchAction::NONE);
  assert(event(1400, false) == TouchAction::NONE);

  // A single short click advances a step only when the multi-tap window closes.
  assert(event(1500, true) == TouchAction::NONE);
  assert(event(1550, false) == TouchAction::NONE);
  assert(event(1869, false) == TouchAction::NONE);
  assert(event(1870, false) == TouchAction::BRIGHTNESS_STEP);
  assert(next_brightness_step(0.0f) == 0.005f);
  assert(next_brightness_step(0.005f) == 0.02f);
  assert(next_brightness_step(1.0f / 255.0f) == 0.02f);
  assert(next_brightness_step(0.02f) == 0.08f);
  assert(next_brightness_step(0.08f) == 0.28f);
  assert(next_brightness_step(0.28f) == 1.0f);
  assert(next_brightness_step(1.0f) == 0.005f);
  assert(next_brightness_step(0.19f) == 0.28f);

  assert(event(2000, true) == TouchAction::NONE);
  assert(event(2050, false) == TouchAction::NONE);
  assert(event(2200, true) == TouchAction::NONE);
  assert(event(2549, true) == TouchAction::NONE);
  assert(event(2550, true) == TouchAction::RAMP_UP);
  assert(event(3500, true) == TouchAction::NONE);
  assert(event(3600, false) == TouchAction::RAMP_END);
  assert(event(4000, false) == TouchAction::NONE);

  for (uint32_t t : {4200U, 4350U}) {
    assert(event(t, true) == TouchAction::NONE);
    assert(event(t + 50, false) == TouchAction::NONE);
  }
  assert(event(4500, true) == TouchAction::NONE);
  assert(event(4850, true) == TouchAction::RAMP_DOWN);
  assert(event(5000, false) == TouchAction::RAMP_END);

  for (uint32_t t : {5200U, 5350U}) {
    assert(event(t, true) == TouchAction::NONE);
    assert(event(t + 50, false) == TouchAction::NONE);
  }
  assert(event(5500, true) == TouchAction::NONE);
  assert(event(5550, false) == TouchAction::NEXT_SHADE);
  assert(event(5900, false) == TouchAction::NONE);

  assert(event(6000, true) == TouchAction::NONE);
  assert(event(6050, false) == TouchAction::NONE);
  assert(event(6200, true) == TouchAction::NONE);
  assert(event(6250, false) == TouchAction::NONE);
  assert(event(6570, false) == TouchAction::NONE);

  assert(event(7000, true) == TouchAction::NONE);
  assert(event(7799, true) == TouchAction::NONE);
  assert(event(7800, true) == TouchAction::OFF);
  assert(event(8000, false, false) == TouchAction::NONE);

  TouchGestures wrap;
  assert(wrap.update(0xffffff00U, true, true) == TouchAction::NONE);
  assert(wrap.update(544, false, true) == TouchAction::OFF);

  TouchRamp ramp;
  ramp.start(1000, 0.3f, true, false);
  assert(ramp.active() && !ramp.stream());
  assert(std::abs(ramp.level(1001) - 0.30025f) < 0.00001f);
  assert(std::abs(ramp.level(1800) - 0.5f) < 0.00001f);
  assert(ramp.level(6000) == 1.0f);
  assert(ramp.moving(1800) && !ramp.moving(6000));
  ramp.finish();
  assert(!ramp.active());
  ramp.start(6000, 0.5f, false, true);
  assert(ramp.stream() && std::abs(ramp.level(7000) - 0.25f) < 0.00001f);
  assert(ramp.level(9000) == MIN_TOUCH_BRIGHTNESS);
  assert(!ramp.moving(9000));

  std::cout << "PASS: UDP acquisition, timing, filtering, dithering, touch combinations and brightness ramp\n";
}
