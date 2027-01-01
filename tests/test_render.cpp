#include <cassert>
#include <limits>
#include "../components/wall_washer/pipeline.h"
#include "../components/wall_washer/udp_color.h"

using namespace esphome::wall_washer;

int main() {
  // The timer may idle iff every phase gives the same output. Check the
  // full Q8.8 range, including the two edges of every rounding interval.
  PreparedFrame frame;
  frame.on = frame.dither = true;
  for (uint16_t level = 0; level <= 255 * 256; ++level) {
    frame.levels.back() = level;
    for (int seed = -2; seed <= 1; ++seed) {
      int8_t error = seed;
      const auto first = strip_output_level(level, true, error);
      unsigned sum = first;
      bool varies = false;
      for (int n = 1; n < 4; ++n) {
        const auto output = strip_output_level(level, true, error);
        sum += output;
        varies |= output != first;
      }
      assert(sum == (level + 32U) / 64U && error == seed);
      assert(frame.needs_dithering() == varies);
    }
  }
  frame.levels.front() = 128;
  frame.on = false;
  assert(!frame.needs_dithering());
  frame.on = true;
  frame.dither = false;
  assert(!frame.needs_dithering());

  RenderInput input;
  input.power = 1;
  input.target = {std::numeric_limits<float>::quiet_NaN(), std::numeric_limits<float>::infinity(), 300};
  assert((prepare_frame(input).levels == StripLevels{0, 0, 255 * 256}));

  FrameCadence cadence;
  constexpr uint32_t start = 0xffff0000U;
  cadence.observe_udp(start, 1);
  cadence.observe_udp(start + 200000U, 0);
  assert(cadence.period() == 0);
  cadence.observe_udp(start + 210000U, 7);
  assert(cadence.period() == 30000);
  cadence.observe_udp(start + 410000U, 10);
  assert(cadence.period() == 25000);
  cadence.observe_udp(start + 610000U, 1);
  cadence.observe_udp(start + 810000U, 5);
  cadence.observe_udp(start + 1010000U, 20);
  assert(cadence.period() == 30000);
  cadence.observe_udp(start + 1210000U, 20);
  assert(cadence.period() == 20000);

  // A partial LUT rebuild must match a fresh build, including when two
  // color channels stop sharing a curve and later become identical again.
  const Frame raw{1, 2, 3, 80, 90, 100, 230, 240, 250};
  UdpColor cached;
  cached.apply(raw);
  cached.set_balance(3, 1.0f);
  cached.set_mix(3, 0, 0.1f);
  cached.set_mix(0, 3, 0.1f);
  assert(!cached.dirty());
  for (float red : {0.8f, 1.2f, 1.0f}) {
    cached.set_balance(0, red);
    for (float blue : {1.0f, 1.5f, 0.8f}) {
      cached.set_gamma_blue(blue);
      UdpColor fresh;
      fresh.set_balance(0, red);
      fresh.set_gamma_blue(blue);
      assert(cached.apply(raw) == fresh.apply(raw));
    }
  }
}
