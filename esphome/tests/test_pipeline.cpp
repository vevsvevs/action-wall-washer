#include <cassert>
#include <iostream>
#include "../components/ww_virtual/ww_manual.h"
#include "../components/ww_virtual/ww_pipeline.h"
#include "../components/ww_virtual/ww_rainbow.h"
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

void test_manual_light() {
  const auto &warm = MANUAL_SHADES[0];
  assert(manual_levels(warm, 0) == Levels{});
  assert(manual_levels({0, 0, 0}, 1) == Levels{});
  assert((manual_levels(warm, MIN_TOUCH_BRIGHTNESS) == Levels{0, 0, 0, 10, 1, 0, 0, 0, 0}));
  assert((manual_levels(warm, 0.20f) == Levels{0, 0, 0, 63, 6, 0, 0, 0, 0}));
  assert((manual_levels(warm, 0.25f) == Levels{21, 2, 0, 63, 6, 0, 0, 0, 0}));
  assert((manual_levels(warm, 0.50f) == Levels{98, 9, 0, 98, 10, 0, 39, 4, 0}));
  assert((manual_levels(warm, 0.55f) == Levels{91, 9, 0, 92, 9, 1, 91, 9, 0}));
  assert((manual_levels(MANUAL_SHADES[1], 0.45f) == Levels{99, 35, 2, 99, 34, 2, 0, 0, 0}));
  assert(manual_levels({1, 89.0f / 255, 13.0f / 255}, 0.45f) == manual_levels(MANUAL_SHADES[1], 0.45f));
  assert((manual_levels(MANUAL_SHADES[2], 0.45f) == Levels{99, 59, 22, 99, 58, 22, 0, 0, 0}));
  assert((manual_levels({0, 1, 0}, 1) == Levels{0, 255, 0, 0, 255, 0, 0, 255, 0}));
  assert((manual_levels({0, 0, 1}, 0.01f) == Levels{0, 0, 0, 0, 0, 11, 0, 0, 0}));
  assert(manual_levels({0.5f, 0.1f, 0.0075f}, 0.4f) == manual_levels(warm, 0.2f));
  assert(manual_levels({1, 0.2f, 4.0f / 255}, 0.45f) == manual_levels(warm, 0.45f));
  assert(manual_levels(warm, 0.75f, true)[2] > 0.0f);

  for (const auto &rgb : MANUAL_SHADES) {
    PipelineFixture fixture;
    RenderInput input;
    input.power = 1;
    std::array<int, 3> prev{};
    Frame previous{};
    for (int step = 1; step <= 10000; ++step) {
      const float level = step / 10000.0f;
      input.target = manual_levels(rgb, level);
      const auto frame = fixture.next(input, step * 1250);
      assert(!fixture.prepared.dither);
      assert(frame[3] >= 10);
      // The first nonzero code appears just past each ramp's start.
      if (step <= 2000) assert(frame[0] == 0);
      if (step >= 2020) assert(frame[0] > 0);
      if (step <= 4500) assert(frame[6] == 0);
      if (step >= 4510) assert(frame[6] > 0);
      if (step == 2500) assert(frame[0] == 21 && frame[3] == 63);
      if (step == 5000) assert(frame[6] == 39 && frame[3] == 98);

      std::array<int, 3> sum{};
      for (size_t i = 0; i < frame.size(); ++i) {
        assert(input.target[i] == frame[i]);
        if (step > 1) assert(std::abs(int(frame[i]) - previous[i]) <= 1);
        sum[i % 3] += frame[i];
      }
      for (size_t c = 0; c < 3; ++c) {
        assert(sum[c] >= prev[c]);
        if (step > 1) assert(sum[c] - prev[c] <= 1);
      }
      if (rgb == warm) {
        if (step <= 5000) assert(sum[2] == 0);
        if (step <= 5500) assert(std::abs(sum[1] - sum[0] * 0.10f) < 0.56f);
      }
      if (step < 5500) {
        input.transitioning = true;
        input.target = manual_levels(rgb, level, true);
        for (int i = 0; i < 4; ++i) assert(fixture.next(input, step * 1250 + i + 1) == frame);
        input.transitioning = false;
      }
      previous = frame;
      prev = sum;
    }
    for (size_t c = 0; c < 3; ++c) assert(prev[c] == 3 * static_cast<int>(rgb[c] * 255 + 0.5f));

    // Walk back down through the fractional-to-integer boundary with the
    // dither accumulator live, just as on a continuous touch adjustment.
    input.transitioning = true;
    for (int step = 10000; step > 0; --step) {
      const float level = step / 10000.0f;
      input.target = manual_levels(rgb, level, true);
      const auto frame = fixture.next(input, (20001 - step) * 1250);
      if (step < 5500) {
        const auto stable = manual_levels(rgb, level);
        for (size_t i = 0; i < frame.size(); ++i) assert(frame[i] == stable[i]);
      }
    }
  }
}

int main() {
  test_manual_light();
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

  // The writer can keep dithering a snapshot at the nearest quarter code.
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
  assert(sums[0] == 0 && sums[1] == 200 && sums[2] == 400);
  for (size_t i = 0; i < sums.size(); ++i)
    assert(sums[i] == 200U * static_cast<unsigned>(prepared.levels[i] * 4.0f + 0.5f));

  // Even if the writer misses the intervening off snapshot, it must start
  // a fresh error sequence when a new source generation reaches it.
  output.reset_error();
  assert(output.next(prepared)[7] == 0);
  assert(output.next(prepared)[7] == 1);
  input.power = 0.0f;
  targets.next(input, 1000000);
  input.power = 1.0f;
  assert(output.next(targets.next(input, 1001250))[7] == 0);

  // At both low-end boundaries the normal per-step residual determines
  // the first pulse.
  OutputDither edges;
  PreparedFrame edge{{0.0f, 1.0f}, 1, true, true};
  edges.next(edge);
  edge.levels = {0.25f, 0.75f};
  const auto first = edges.next(edge);
  assert(first[0] == 0 && first[1] == 1);
  assert(edges.next(edge)[0] == 1);
  assert(edges.next(edge)[1] == 0);

  assert(low_toe(0) == 0 && low_toe(6) == 0.25f && low_toe(12) == 1 && low_toe(32) == 32);
  const auto rainbow_start = rainbow_zones(0);
  assert(rainbow_start[0] == 255.0f && rainbow_start[1] == 0.0f && rainbow_start[2] == 0.0f);
  assert(rainbow_start[4] == 127.5f && rainbow_start[7] == 255.0f);
  const auto rainbow_half = rainbow_zones(RAINBOW_PERIOD_MS / 2);
  assert(rainbow_half[0] == 0.0f && rainbow_half[1] == 255.0f && rainbow_half[2] == 255.0f);
  assert(rainbow_zones(RAINBOW_PERIOD_MS) == rainbow_start);

  TouchGestures touch;
  auto event = [&](uint32_t t, bool press, bool on = true) { return touch.update(t, press, on); };
  assert(event(100, true, false) == TouchAction::NONE);
  assert(event(170, false, false) == TouchAction::ON);

  // A single tap changes the shade only after the double-tap window.
  assert(event(500, true) == TouchAction::NONE);
  assert(event(570, false) == TouchAction::NONE);
  assert(event(889, false) == TouchAction::NONE);
  assert(event(890, false) == TouchAction::NEXT_SHADE);
  assert(event(900, true) == TouchAction::NONE);
  assert(event(960, false) == TouchAction::NONE);
  assert(event(1090, true) == TouchAction::NONE);
  assert(event(1160, false) == TouchAction::OFF);
  assert(event(1490, false, false) == TouchAction::NONE);

  // A bare hold alternates direction after each start.
  assert(event(1600, true) == TouchAction::NONE);
  assert(event(1949, true) == TouchAction::NONE);
  assert(event(1950, true) == TouchAction::RAMP_UP);
  assert(event(2000, true) == TouchAction::NONE);
  assert(event(2100, false) == TouchAction::RAMP_END);
  assert(event(3000, true) == TouchAction::NONE);
  assert(event(3350, true) == TouchAction::RAMP_DOWN);
  assert(event(3500, false) == TouchAction::RAMP_END);

  // Holding a second press uses the ramp and consumes the pending tap.
  assert(event(3800, true) == TouchAction::NONE);
  assert(event(3860, false) == TouchAction::NONE);
  assert(event(3970, true) == TouchAction::NONE);
  assert(event(4320, true) == TouchAction::RAMP_UP);
  assert(event(4380, true, false) == TouchAction::RAMP_END);
  assert(event(4500, false, false) == TouchAction::NONE);

  // Holding an off light consumes the press. A short tap still turns it on.
  assert(event(5000, true, false) == TouchAction::NONE);
  assert(event(5350, true, false) == TouchAction::NONE);
  assert(event(6000, false, false) == TouchAction::NONE);
  assert(event(6100, true, false) == TouchAction::NONE);
  assert(event(6170, false, false) == TouchAction::ON);

  // A press at the end of the window dispatches the previous shade and
  // starts a new gesture instead of pairing with the previous tap.
  assert(event(6300, true) == TouchAction::NONE);
  assert(event(6350, false) == TouchAction::NONE);
  assert(event(6670, true) == TouchAction::NEXT_SHADE);
  assert(event(7020, true) == TouchAction::RAMP_DOWN);
  assert(event(7050, false) == TouchAction::RAMP_END);

  TouchGestures wrap;
  assert(wrap.update(0xfffffec0U, true, true) == TouchAction::NONE);
  assert(wrap.update(0xffffff00U, false, true) == TouchAction::NONE);
  assert(wrap.update(63, false, true) == TouchAction::NONE);
  assert(wrap.update(64, false, true) == TouchAction::NEXT_SHADE);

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

  std::cout << "PASS: manual zones, UDP acquisition, timing, filtering, dithering, touch combinations and brightness ramp\n";
}
