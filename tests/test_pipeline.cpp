#include <cassert>
#include <iostream>
#include <string_view>
#include "../components/wall_washer/manual.h"
#include "../components/wall_washer/pipeline.h"
#include "../components/wall_washer/rainbow.h"
#include "../components/wall_washer/touch.h"
#include "../components/wall_washer/udp_color.h"

using namespace esphome::wall_washer;

struct PipelineFixture {
  Frame next(const RenderInput &input, uint32_t now) { return render.next(prepare_frame(input), now); }

  StripRenderer render;
};

void test_manual_light() {
  const auto &warm = MANUAL_SHADES[0];
  const auto &medium = MANUAL_SHADES[1];
  const auto &cold = MANUAL_SHADES[2];
  assert(manual_levels(warm, 0) == Levels{});
  assert(manual_levels({0, 0, 0}, 1) == Levels{});

  PipelineFixture fixture;
  RenderInput input;
  input.power = 1.0f;
  input.manual_dither = false;
  uint32_t now = 0;
  for (const auto &rgb : MANUAL_SHADES) {
    for (const float brightness : {0.005f, 0.1f, 0.33f, 0.34f, 0.66f, 0.67f, 1.0f}) {
      input.target = manual_levels(rgb, brightness);
      const auto frame = fixture.next(input, now += 1250);
      for (size_t z = 0; z < ZONE_COUNT; ++z) {
        for (size_t c = 0; c < 3; ++c) {
          const auto expected = static_cast<uint8_t>(rgb[c] * brightness * 255.0f + 0.5f);
          assert(frame[z * 3 + c] == expected);
        }
      }
    }
  }
  assert((manual_levels(warm, 1) == Levels{255, 80, 0, 255, 80, 0, 255, 80, 0}));
  assert((manual_levels(medium, 1) == Levels{255, 135, 6, 255, 135, 6, 255, 135, 6}));
  assert((manual_levels(cold, 1) == Levels{255, 205, 150, 255, 205, 150, 255, 205, 150}));

  // Stable fractional light is dithered by default. Phase seeds distribute
  // the pulses over three zones while leaving each zone's average unchanged.
  PipelineFixture staggered;
  input = {};
  input.power = 1.0f;
  input.target = manual_levels({1, 0, 0}, 0.25f / 255.0f);
  std::array<unsigned, 3> sums{};
  for (uint32_t t = 0; t < 16; ++t) {
    const auto frame = staggered.next(input, t * 1250);
    assert(frame[0] + frame[3] + frame[6] <= 1);
    for (size_t z = 0; z < ZONE_COUNT; ++z) sums[z] += frame[z * 3];
  }
  assert((sums == std::array<unsigned, 3>{4, 4, 4}));
  input.manual_dither = false;
  assert(staggered.next(input, 20000) == Frame{});
  input.target = manual_levels({1, 0, 0}, 1.5f / 255.0f);
  assert((staggered.next(input, 21250) == Frame{2, 0, 0, 2, 0, 0, 2, 0, 0}));
  input.power = 0.5f;
  assert((staggered.next(input, 22500) == Frame{1, 0, 0, 1, 0, 0, 1, 0, 0}));
  input.power = 0.0f;
  assert(staggered.next(input, 23750) == Frame{});
}

void test_minimum_light() {
  TouchRamp ramp;
  for (float initial : {0.005f, 0.1f, 1.0f}) {
    ramp.start(0, initial, false, false);
    assert(ramp.level(0) >= MIN_TOUCH_BRIGHTNESS);
    assert(ramp.level(3000) == 3.0f / 255.0f && !ramp.moving(3000));
    assert(std::round(ramp.level(3000) * 255) == 3);
  }
  ramp.start(0, 0.005f, true, false);
  assert(ramp.level(0) == MIN_TOUCH_BRIGHTNESS && ramp.moving(0));

  // Return from three different UDP colors with uneven worker ticks. Once
  // settled, no channel should pulse in unison across the entire fixture.
  for (const auto &rgb : MANUAL_SHADES) {
    PipelineFixture fixture;
    RenderInput input;
    input.power = 1;
    input.source = Source::UDP;
    input.target[1] = 1;
    input.target[4] = 30;
    input.target[7] = 31;
    fixture.next(input, 0);
    fixture.next(input, 300000);
    input.source = Source::MANUAL;
    input.target = manual_levels(rgb, MIN_TOUCH_BRIGHTNESS);
    std::array<unsigned, 9> sums{};
    constexpr unsigned ticks = 8000;
    for (unsigned t = 0; t < 200 + ticks; ++t) {
      const auto frame = fixture.next(input, 301250 + t * 1250 + (t % 5) * 61);
      if (t < 200) continue;
      for (size_t c = 0; c < 3; ++c) {
        const int sum = frame[c] + frame[c + 3] + frame[c + 6];
        assert(std::abs(sum - 3.0f * std::round(input.target[c] * 4) / 4) < 1);
      }
      for (size_t i = 0; i < frame.size(); ++i) sums[i] += frame[i];
    }
    for (size_t i = 0; i < sums.size(); ++i)
      assert(sums[i] == std::round(input.target[i] * 4) * (ticks / 4));
  }
}

void test_scene_cuts() {
  SceneCutDetector cuts;
  Levels levels{};
  assert(!cuts.observe(levels, false, 5));
  levels[0] = 100;
  assert(!cuts.observe(levels, false, 5));  // Local change only.
  levels[3] = 80;
  levels[6] = 100;
  assert(cuts.observe(levels, false, 5));
  assert(!cuts.observe(levels, false, 5));
  levels.fill(255);
  assert(!cuts.observe(levels, true, 10));
  levels.fill(0);
  assert(!cuts.observe(levels, false, 0));
  assert(!cuts.observe(levels, false, 10));
  // A uniform change of 25 is below the old fixed threshold of 32.
  levels.fill(25);
  assert(cuts.observe(levels, false, 5));
  levels.fill(0);
  assert(!cuts.observe(levels, false, 4));
  levels.fill(127.5f);
  assert(cuts.observe(levels, false, 1));

  auto timing = video_timing(45, 20000, false, true, 0.8f);
  assert(timing.smoothing_us == 9000 && timing.interpolation_us == 10400);
  timing = video_timing(45, 20000, false, true, 1);
  assert(timing.smoothing_us == 0 && timing.interpolation_us == 8000);
  timing = video_timing(45, 20000, false, true, 0);
  assert(timing.smoothing_us == 45000 && timing.interpolation_us == 20000);
  timing = video_timing(45, 20000, false, false, 1);
  assert(timing.smoothing_us == 45000 && timing.interpolation_us == 20000);
  assert(video_timing(45, 5000, false, true, 1).interpolation_us == 5000);
  assert(video_timing(45, 0, false, true, 1).interpolation_us == 0);
  assert(video_timing(45, 20000, true, false, 1).smoothing_us == 0);
}

void test_udp() {
  UdpActivity signal;
  signal.packet(10);
  signal.expire(411, 1000);
  signal.packet(420);
  assert(!signal.active());
  signal.packet(500);
  assert(signal.active());
  signal.expire(1499, 1000);
  assert(signal.active());
  signal.expire(1500, 1000);
  assert(!signal.active());
  signal.packet(0xfffffff0U);
  signal.packet(20);
  assert(signal.active());
  signal.reset();
  assert(!signal.active());

  assert(select_source(true, false, true) == Source::MANUAL);
  assert(select_source(true, true, true) == Source::UDP);
  assert(select_source(false, true, true) == Source::EFFECT);
  assert(select_source(false, true, false) == Source::MANUAL);

  FrameCadence cadence;
  for (uint32_t t = 0; t < 230000; t += 20000)
    cadence.observe_udp(t, 2);
  assert(cadence.period() == 10000);
  cadence.observe_udp(2000000, 1);
  assert(cadence.period() == 0);

  UdpColor color;
  color.set_balance(2, 1.0f);
  color.set_gamma(1.0f);
  color.set_saturation(1.0f);
  const Frame raw{25, 50, 75, 120, 120, 120, 200, 150, 25};
  auto tuned = color.apply(raw);
  for (size_t i = 0; i < raw.size(); ++i) assert(std::abs(tuned[i] - raw[i]) < 0.001f);
  assert(!color.dirty());
  color.set_mix(1, 0, 0.4f);
  color.set_mix(2, 0, 0.2f);
  assert(color.dirty());
  tuned = color.apply(raw);
  assert(std::abs(tuned[0] - 45) < 0.001f);
  for (size_t i = 3; i < 6; ++i) assert(std::abs(tuned[i] - 120) < 0.001f);
  color.set_black(50);
  color.set_white(200);
  color.set_balance(1, 0.5f);
  color.set_gamma_blue(2.0f);
  tuned = color.apply(raw);
  assert(tuned[1] == 0);
  assert(std::abs(tuned[2] - 255.0f / 36) < 0.001f);
  assert(std::abs(tuned[4] - 59.5f) < 0.001f);
  assert(tuned[8] == 0);

  // The manual toggle only affects manual light. A steady UDP target
  // retains all quarter codes, including with interpolation and smoothing off.
  PipelineFixture raw_output;
  RenderInput input;
  input.manual_dither = false;
  input.power = 1.0f;
  input.source_transition_us = 0;
  raw_output.next(input, 0);
  input.source = Source::UDP;
  input.gain = 0.5f;
  input.target.fill(1);
  raw_output.next(input, 0);
  unsigned total = 0;
  for (uint32_t t = 1250; t <= 50000; t += 1250)
    total += raw_output.next(input, t)[0];
  assert(total == 20);

  // New packet targets are interpolated on the worker clock, not the
  // receive cadence. With zero smoothing a scene cut can bypass it entirely.
  PipelineFixture interpolation;
  input.gain = 1.0f;
  input.interpolation_us = 20000;
  input.target.fill(0);
  input.source = Source::MANUAL;
  interpolation.next(input, 0);
  input.source = Source::UDP;
  assert(interpolation.next(input, 1000)[0] == 0);
  input.target.fill(200);
  assert(interpolation.next(input, 10000)[0] == 0);
  assert(interpolation.next(input, 20000)[0] == 100);
  assert(interpolation.next(input, 30000)[0] == 200);
  input.interpolation_us = 0;
  input.target.fill(20);
  assert(interpolation.next(input, 31250)[0] == 20);

  // Elapsed-time smoothing is independent of task wake jitter.
  PipelineFixture regular, jittered;
  input.smoothing_us = 100000;
  input.target.fill(0);
  input.source = Source::MANUAL;
  regular.next(input, 0);
  jittered.next(input, 0);
  input.source = Source::UDP;
  regular.next(input, 0);
  jittered.next(input, 0);
  input.target.fill(200);
  regular.next(input, 1000);
  jittered.next(input, 1000);
  for (uint32_t t : {26000U, 51000U, 76000U}) regular.next(input, t);
  for (uint32_t t : {31000U, 66000U}) jittered.next(input, t);
  assert(std::abs(int(regular.next(input, 101000)[0]) - 126) <= 1);
  assert(std::abs(int(jittered.next(input, 101000)[0]) - 126) <= 1);

  // Preserve the integrated smoothing even if a late output tick spans
  // both a ramp and the constant tail after it.
  StripTransition transition;
  StripLevels fixed{};
  transition.retarget(fixed, 0, 0, 0);
  fixed.fill(200 * 256);
  transition.retarget(fixed, 1000, 20000, 10000);
  transition.advance(31000);
  const float expected = 200.0f - 100.0f * (1.0f - std::exp(-2.0f)) * std::exp(-1.0f);
  assert(std::abs(transition.level(0) / 256.0f - expected) < 0.01f);
}

void test_source_and_effects() {
  PipelineFixture fixture;
  RenderInput input;
  input.power = 1.0f;
  input.target.fill(100);
  assert(fixture.next(input, 0)[0] == 100);
  input.source = Source::UDP;
  input.target.fill(200);
  assert(fixture.next(input, 1250)[0] == 100);
  assert(fixture.next(input, 126250)[0] == 150);
  assert(fixture.next(input, 251250)[0] == 200);
  input.source = Source::MANUAL;
  input.manual_dither = false;
  input.target.fill(50);
  assert(fixture.next(input, 252500)[0] == 200);
  assert(fixture.next(input, 377500)[0] == 125);
  assert(fixture.next(input, 502500)[0] == 50);

  // Local effects keep their RGB and dithering. Changing to an effect cancels
  // the source fade; turning it off fades the last visible frame.
  input.source = Source::EFFECT;
  input.target = {5, 6, 7, 37, 0, 0, 0, 32, 255};
  input.gain = 0.25f;
  std::array<unsigned, 9> sums{};
  for (uint32_t t = 503750; t < 508750; t += 1250) {
    const auto frame = fixture.next(input, t);
    for (size_t i = 0; i < sums.size(); ++i) sums[i] += frame[i];
  }
  for (size_t i = 0; i < sums.size(); ++i) assert(sums[i] == input.target[i]);
  input.power = 0.0f;
  assert(fixture.next(input, 508750)[8] == 64);
  assert(fixture.next(input, 633750)[8] == 32);
  assert(fixture.next(input, 758750) == Frame{});
}

void test_waiting_for_stream() {
  // Switched on for a stream: dark until it is there.
  StreamWait wait;
  assert(wait.dark(1000, true, true, false, true));
  assert(wait.dark(1050, false, true, false, true));
  assert(!wait.dark(1066, false, true, true, true));
  assert(!wait.dark(9000, false, true, false, true));  // The stream stopped later: no waiting.
  // No stream comes: show the light after all.
  assert(wait.dark(20000, true, true, false, true));
  assert(wait.dark(20599, false, true, false, true));
  assert(!wait.dark(20600, false, true, false, true));
  // After a power cut Wi-Fi needs a few seconds.
  StreamWait boot;
  assert(boot.dark(0, true, true, false, false));
  assert(boot.dark(4000, false, true, false, false));
  assert(boot.dark(4100, false, true, false, true));
  assert(boot.dark(4699, false, true, false, true));
  assert(!boot.dark(4700, false, true, false, true));
  // Never forever, also when the clock wraps, and not for a light without a stream.
  assert(boot.dark(0xfffffff0U, true, true, false, false));
  assert(boot.dark(5000, false, true, false, false));
  assert(!boot.dark(15000, false, true, false, false));
  assert(!boot.dark(100, true, false, false, true));

  Strikes strikes;
  assert(!strikes.out(false) && !strikes.out(false) && !strikes.out(true));
  assert(!strikes.out(false) && !strikes.out(false) && strikes.out(false));

  // Dark while waiting, then up to the stream without a trace of the saved color.
  PipelineFixture fixture;
  RenderInput input;
  input.target.fill(255);
  assert(fixture.next(input, 0) == Frame{});
  assert(fixture.next(input, 50000) == Frame{});
  input.power = 1.0f;
  input.source = Source::UDP;
  input.target.fill(40);
  for (uint32_t t = 51250; t < 400000; t += 1250) assert(fixture.next(input, t)[0] <= 40);
  assert(fixture.next(input, 400000)[0] == 40);
}

int main() {
  test_waiting_for_stream();
  test_manual_light();
  test_minimum_light();
  test_scene_cuts();
  test_udp();
  test_source_and_effects();

  static_assert(OUTPUT_LIMITS.hz == 800 && OUTPUT_LIMITS.period_us() == 1250);
  static_assert(output_limits(28).hz == 700);
  static_assert(output_limits(65).dithering() && !output_limits(66).dithering());
  static_assert(output_limits(163).interpolation() && !output_limits(164).interpolation());
  RenderInput options;
  options.power = 1;
  options.ambilight_dither = false;
  assert(prepare_frame(options).dither);
  options.source = Source::EFFECT;
  assert(!prepare_frame(options).dither);
  options.source = Source::UDP;
  options.smoothing_us = 45000;
  options.interpolation_us = 16667;
  auto frame = prepare_frame(options);
  assert(!frame.dither && frame.smoothing_us == 45000 && frame.interpolation_us == 16667);
  options.ambilight_dither = true;
  options.manual_dither = false;
  assert(prepare_frame(options).dither);
  options.source = Source::MANUAL;
  assert(!prepare_frame(options).dither);

  int8_t error = 0;
  assert(strip_output_level(31, true, error) == 0);
  assert(strip_output_level(32, true, error) == 0);
  assert(strip_output_level(32, true, error) == 1);
  assert(strip_output_level(384, false, error) == 2 && error == 0);
  assert(strip_output_level(255 * 256, true, error) == 255);

  assert(low_toe(0) == 0 && low_toe(6) == 0.25f && low_toe(12) == 1 && low_toe(32) == 32);
  const auto rainbow_start = rainbow_zones(0);
  assert(rainbow_start[0] == 255.0f && rainbow_start[1] == 0.0f && rainbow_start[2] == 0.0f);
  assert(rainbow_start[4] == 127.5f && rainbow_start[7] == 255.0f);
  const auto rainbow_half = rainbow_zones(RAINBOW_PERIOD_MS / 2);
  assert(rainbow_half[0] == 0.0f && rainbow_half[1] == 255.0f && rainbow_half[2] == 255.0f);
  assert(rainbow_zones(RAINBOW_PERIOD_MS) == rainbow_start);

  assert(std::string_view(gesture_name(TouchAction::ON)) == "Single");
  assert(std::string_view(gesture_name(TouchAction::NEXT_SHADE)) == "Single");
  assert(std::string_view(gesture_name(TouchAction::OFF)) == "Double");
  assert(std::string_view(gesture_name(TouchAction::RAMP_UP)) == "Long");
  assert(std::string_view(gesture_name(TouchAction::RAMP_DOWN)) == "Long");
  assert(!gesture_name(TouchAction::RAMP_END) && !gesture_name(TouchAction::NONE));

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
  assert(std::abs(ramp.level(1001) - 0.3004375f) < 0.00001f);
  assert(std::abs(ramp.level(1800) - 0.65f) < 0.00001f);
  assert(ramp.level(6000) == 1.0f);
  assert(ramp.moving(1800) && !ramp.moving(6000));
  ramp.finish();
  assert(!ramp.active());
  ramp.start(6000, 0.5f, false, true);
  assert(ramp.stream() && std::abs(ramp.level(7000) - 0.0625f) < 0.00001f);
  assert(ramp.level(9000) == MIN_STREAM_BRIGHTNESS);
  assert(!ramp.moving(9000));

  std::cout << "PASS: manual zones, UDP acquisition, timing, filtering, dithering, touch combinations and brightness ramp\n";
}
