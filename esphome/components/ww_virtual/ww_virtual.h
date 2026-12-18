#pragma once

#include <memory>
#include "esphome/components/light/addressable_light.h"
#include "esphome/components/light/addressable_light_effect.h"
#include "esphome/components/socket/socket.h"
#include "esphome/core/hal.h"
#include "esphome/core/helpers.h"
#include "esphome/core/log.h"
#include "ww_manual.h"
#include "ww_output.h"
#include "ww_rainbow.h"
#include "ww_touch.h"
#include "ww_udp_color.h"

namespace esphome::ww_virtual {

class VirtualOutput final : public light::AddressableLight, public light::LightRemoteValuesListener {
 public:
  VirtualOutput()
      : internal_accessor_(pixels_.data(), effect_data_.data(),
                           light::ChannelColors(0, 1, 2)) {
    this->accessor_ = &this->internal_accessor_;
  }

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
  RainbowEffect(const char *name, VirtualOutput *output) : AddressableLightEffect(name), output_(output) {}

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
  VirtualOutput *output_;
  uint32_t started_{0};
};

class Compositor {
 public:
  void setup(uint16_t port, uint32_t timeout_ms) {
    port_ = port;
    timeout_ms_ = timeout_ms;
    wire_.setup();
  }

  UdpColor &udp_color() { return udp_color_; }

  void set_cut_detection(uint8_t sensitivity) { cut_detection_ = std::min<uint8_t>(sensitivity, 10); }
  void set_cut_boost(float fraction) { cut_boost_ = std::clamp(fraction, 0.0f, 1.0f); }

  void service(VirtualOutput &output, light::LightState &light,
               bool wifi_up, float filter_ms, bool interpolate, float stream_brightness,
               uint32_t transition_us, float manual_brightness, bool adjusting, bool manual_dither, bool ambilight_dither) {
    const uint32_t now = esphome::millis();
    const auto index = light.get_current_effect_index();
    const bool ambilight = index != 0 && index == light.get_effect_index("Ambilight", 9);
    const bool requested_on = light.remote_values.is_on();
    if (requested_on != requested_on_) {
      fast_power_off_ = !requested_on && source_ != Source::MANUAL;
      power_request_ms_ = now;
      requested_on_ = requested_on;
    }
    armed_ = ambilight;
    const bool received = poll_(now, wifi_up, ambilight && requested_on);

    RenderInput input;
    input.power = fast_power_off_ ? 0.0f : light.current_values.get_state();
    input.source = select_source(ambilight, activity_.active(), index != 0);
    input.manual_dither = manual_dither;
    input.ambilight_dither = ambilight_dither;
    input.source_transition_us = transition_us;
    const bool source_changed = input.source != source_;
    if (input.source == Source::UDP) {
      const bool retune = udp_color_.dirty();
      if (received || source_changed || retune) {
        udp_levels_ = udp_color_.apply(rgb_);
        first_video_frame_ = source_changed;
        scene_cut_ = cuts_.observe(udp_levels_, source_changed || retune, cut_detection_);
        if (scene_cut_) ESP_LOGI("ww_virtual", "Ambilight cut detected (UDP RAW)");
      }
      input.target = udp_levels_;
      input.gain = std::isfinite(stream_brightness) ? std::clamp(stream_brightness, 0.0f, 1.0f) : 1.0f;
      const float filter = std::isfinite(filter_ms) ? std::clamp(filter_ms, 0.0f, 500.0f) : 45.0f;
      const auto timing = video_timing(filter, OUTPUT_LIMITS.interpolation() && interpolate ? cadence_.period() : 0U,
                                       first_video_frame_, scene_cut_, cut_boost_);
      input.smoothing_us = timing.smoothing_us;
      input.interpolation_us = timing.interpolation_us;
    } else {
      output.capture(input, light, input.source == Source::EFFECT, manual_brightness);
    }

    const uint32_t default_transition = input.source == Source::MANUAL ? MANUAL_TRANSITION_MS : 0U;
    if (light.get_default_transition_length() != default_transition)
      light.set_default_transition_length(default_transition);

    if (source_changed) {
      fade_window_ = input.power > 0 && (input.source == Source::UDP ||
                                        (source_ == Source::UDP && input.source == Source::MANUAL));
      source_changed_ms_ = now;
      source_ = input.source;
    }
    if (fade_window_ && now - source_changed_ms_ > transition_us / 1000U + 12U)
      fade_window_ = false;
    // Keep ticks for fades even when all video processing is switched off.
    const bool power_fade = (fast_power_off_ || requested_on_) &&
                            now - power_request_ms_ <= MANUAL_TRANSITION_MS + 12U;
    const bool timed = power_fade || (input.power > 0 && (input.dither_enabled() || input.smoothing_us ||
        input.interpolation_us || light.is_transitioning() || adjusting || fade_window_));
    wire_.submit(input, timed);
    wire_.log_stats(now);
  }

  bool active() const { return source_ == Source::UDP && requested_on_; }
  float input_fps() const { return active() && cadence_.period() != 0 ? 1000000.0f / cadence_.period() : 0.0f; }
  const char *source_name() const {
    if (!requested_on_) return "Off";
    if (source_ == Source::UDP) return "HyperHDR / UDP";
    if (source_ == Source::EFFECT) return "Effect";
    return armed_ ? "Light (Ambilight standby)" : "Light";
  }

 private:
  bool poll_(uint32_t now, bool wifi_up, bool armed) {
    if (!wifi_up) {
      activity_.reset();
      cadence_ = {};
      socket_.reset();
      tried_open_ = false;
      return false;
    }
    if (armed) {
      const bool was_active = activity_.active();
      activity_.expire(now, timeout_ms_);
      if (was_active && !activity_.active()) cadence_ = {};
    } else {
      activity_.reset();
      cadence_ = {};
    }

    if (!socket_ && (!tried_open_ || now - last_open_ >= 5000U)) {
      tried_open_ = true;
      last_open_ = now;
      open_();
    }
    if (!socket_) return false;

    std::array<uint8_t, Frame{}.size() + 1> packet{};
    uint32_t received = 0;
    for (unsigned attempt = 0; attempt < 12; ++attempt) {
      const auto size = socket_->read(packet.data(), packet.size());
      if (size < 0) break;
      if (!armed || static_cast<size_t>(size) != rgb_.size()) continue;
      std::copy_n(packet.begin(), rgb_.size(), rgb_.begin());
      activity_.packet(now);
      ++received;
    }
    if (received != 0) cadence_.observe_udp(esphome::micros(), received);
    return received != 0;
  }

  void open_() {
    auto sock = socket::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_storage address{};
    auto *addr = reinterpret_cast<sockaddr *>(&address);
    const auto len = socket::set_sockaddr(addr, sizeof(address), "0.0.0.0", port_);
    if (!sock || !len || sock->setblocking(false) < 0 || sock->bind(addr, len) < 0) {
      ESP_LOGW("ww_virtual", "Cannot listen for UDP RAW on port %u; will retry", unsigned(port_));
      return;
    }
    socket_ = std::move(sock);
    ESP_LOGI("ww_virtual", "Listening for three UDP RAW RGB zones on port %u", unsigned(port_));
  }

  std::unique_ptr<socket::Socket> socket_;
  UdpActivity activity_;
  FrameCadence cadence_;
  SceneCutDetector cuts_;
  UdpColor udp_color_;
  StripOutput wire_;
  Source source_{Source::MANUAL};
  uint32_t source_changed_ms_{0}, power_request_ms_{0}, last_open_{0}, timeout_ms_{1000};
  uint16_t port_{5568};
  float cut_boost_{0.8f};
  uint8_t cut_detection_{5};
  bool first_video_frame_{false}, scene_cut_{false};
  bool fade_window_{false}, tried_open_{false};
  bool armed_{false}, requested_on_{false}, fast_power_off_{false};
  Frame rgb_{};
  Levels udp_levels_{};
};

inline Compositor compositor;
inline TouchGestures touch_gestures;
inline TouchRamp touch_ramp;

}  // namespace esphome::ww_virtual
