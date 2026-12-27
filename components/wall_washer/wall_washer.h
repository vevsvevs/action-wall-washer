#pragma once

#include <memory>
#include "esphome/core/component.h"
#include "esphome/components/binary_sensor/binary_sensor.h"
#include "esphome/components/number/number.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/components/wifi/wifi_component.h"
#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/addressable_light_effect.h"
#include "esphome/components/socket/socket.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "input_activity.h"
#include "manual.h"
#include "output.h"
#include "rainbow.h"
#include "touch.h"
#include "udp_color.h"

namespace esphome::wall_washer {

class WallWasherLight final : public light::AddressableLight, public light::LightRemoteValuesListener {
 public:
  WallWasherLight()
      : internal_accessor_(pixels_.data(), effect_data_.data(),
                           light::ChannelColors(0, 1, 2)) {
    this->accessor_ = &this->internal_accessor_;
  }

  light::LightState &light_state() const { return *this->state_parent_; }
  int32_t size() const override { return ZONE_COUNT; }
  void clear_effect_data() override { effect_data_.fill(0); }
  light::LightTraits get_traits() override {
    light::LightTraits traits;
    traits.set_supported_color_modes({light::ColorMode::RGB});
    return traits;
  }
  std::unique_ptr<light::LightTransformer> create_default_transition() override {
    return light::LightOutput::create_default_transition();
  }

  void setup_state(light::LightState *state) override {
    AddressableLight::setup_state(state);
    state->add_remote_values_listener(this);
  }

  void on_light_remote_values_update() override {
    auto &light = *this->state_parent_;
    if (!light.remote_values.is_on()) {
      expected_on_ = light.remote_values;
      expected_on_.set_state(true);
      was_off_ = true;
      return;
    }

    if (was_off_) {
      was_off_ = false;
      // Home Assistant can include the unchanged color mode in a plain turn-on.
      if (selected_effect_ != 0 && light.get_current_effect_index() == 0 && light.remote_values == expected_on_)
        light.make_call().set_effect(selected_effect_).set_publish(false).set_save(false).perform();
    }
    selected_effect_ = light.get_current_effect_index();
  }

  // Native addressable effects use this RAM buffer. Overall brightness and
  // power are applied downstream, after effect generation.
  void write_state(light::LightState *) override {}

  void render_rainbow(uint32_t elapsed) {
    rainbow_active_ = true;
    rainbow_ = rainbow_zones(elapsed);
    // Effects that reuse the previous frame still have a native RGB buffer.
    for (size_t i = 0; i < pixels_.size(); ++i)
      pixels_[i] = static_cast<uint8_t>(rainbow_[i] + 0.5f);
  }

  void stop_rainbow() { rainbow_active_ = false; }

  void capture(RenderInput &input, const light::LightState &state, bool artistic_effect, float brightness) const {
    const auto &v = state.current_values;
    if (artistic_effect) {
      input.gain = brightness;
      if (rainbow_active_)
        input.target = rainbow_;
      else
        std::copy(pixels_.begin(), pixels_.end(), input.target.begin());
    } else {
      input.gain = 1.0f;
      input.target = manual_levels({v.get_red(), v.get_green(), v.get_blue()},
                                   v.get_color_brightness() * brightness);
    }
  }

 private:
  Frame pixels_{};
  std::array<uint8_t, ZONE_COUNT> effect_data_{};
  light::RawBufferColorAccessor internal_accessor_;
  Levels rainbow_{};
  light::LightColorValues expected_on_{};
  uint32_t selected_effect_{0};
  bool rainbow_active_{false}, was_off_{false};
};

class RainbowEffect final : public light::AddressableLightEffect {
 public:
  RainbowEffect(const char *name, WallWasherLight *output) : AddressableLightEffect(name), output_(output) {}

  void start() override {
    started_ = esphome::millis();
    if (get_addressable_() == output_) output_->render_rainbow(0);
  }

  void apply(light::AddressableLight &it, const Color &) override {
    if (&it == output_) output_->render_rainbow(esphome::millis() - started_);
  }

  void stop() override {
    if (get_addressable_() == output_) output_->stop_rainbow();
    AddressableLightEffect::stop();
  }

 private:
  WallWasherLight *output_;
  uint32_t started_{0};
};

class WallWasher final : public Component {
 public:
  void set_light(WallWasherLight *output) { output_ = output; }
  void set_udp(uint16_t port, uint32_t timeout_ms, uint32_t transition_ms) {
    port_ = port;
    timeout_ms_ = timeout_ms;
    transition_us_ = transition_ms * 1000U;
  }
  // Only this address may send colors. Not set: everybody on the network.
  void set_udp_from(const char *address) { from_ = inet_addr(address); }
  void set_touch(binary_sensor::BinarySensor *button, text_sensor::TextSensor *gesture) {
    button_ = button;
    gesture_ = gesture;
  }
  void set_ambilight(number::Number *brightness, number::Number *smoothing,
                     switch_::Switch *interpolation, switch_::Switch *dithering) {
    brightness_ = brightness;
    smoothing_ = smoothing;
    interpolation_ = interpolation;
    dithering_ = dithering;
  }
  void set_light_dithering(switch_::Switch *control) { light_dithering_ = control; }
  float get_setup_priority() const override { return -100.0f; }
  void setup() override;
  void loop() override;

  UdpColor &udp_color() { return udp_color_; }

  void set_cut_detection(uint8_t sensitivity) { cut_detection_ = std::min<uint8_t>(sensitivity, 10); }
  void set_cut_boost(float fraction) { cut_boost_ = std::clamp(fraction, 0.0f, 1.0f); }

  bool active() const { return source_ == Source::UDP && requested_on_; }
  float input_fps() const { return active() && cadence_.period() != 0 ? 1000000.0f / cadence_.period() : 0.0f; }
  const char *source_name() const {
    if (!requested_on_) return "Off";
    if (source_ == Source::UDP) return "HyperHDR / UDP";
    if (source_ == Source::EFFECT) return "Effect";
    return armed_ ? "Light (Ambilight standby)" : "Light";
  }

 private:
  void render_(uint32_t now, light::LightState &light, float manual_brightness, float stream_brightness);
  bool poll_(uint32_t now, bool wifi_up, bool armed);
  void open_();

  WallWasherLight *output_{nullptr};
  binary_sensor::BinarySensor *button_{nullptr};
  text_sensor::TextSensor *gesture_{nullptr};
  number::Number *brightness_{nullptr}, *smoothing_{nullptr};
  switch_::Switch *interpolation_{nullptr}, *dithering_{nullptr}, *light_dithering_{nullptr};
  TouchGestures touch_gestures_;
  TouchRamp touch_ramp_;
  size_t next_shade_{0};
  uint32_t transition_us_{250000};

  std::unique_ptr<socket::Socket> socket_;
  UdpActivity activity_;
  StreamWait wait_;
  FrameCadence cadence_;
  SceneCutDetector cuts_;
  UdpColor udp_color_;
  StripOutput wire_;
  Source source_{Source::MANUAL};
  uint32_t source_changed_ms_{0}, power_request_ms_{0}, last_open_{0}, timeout_ms_{1000};
  uint16_t port_{5568};
  uint32_t from_{0};
  float cut_boost_{0.8f};
  uint8_t cut_detection_{5};
  bool first_video_frame_{false}, scene_cut_{false};
  bool fade_window_{false}, tried_open_{false};
  bool armed_{false}, requested_on_{false}, fast_power_off_{false};
  Frame rgb_{};
  Levels udp_levels_{};
};

}  // namespace esphome::wall_washer
