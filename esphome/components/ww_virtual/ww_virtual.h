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

namespace esphome::ww_virtual {

class VirtualOutput final : public light::AddressableLight {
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
      // Include the power transition before applying the manual code floor.
      input.target = manual_levels({v.get_red(), v.get_green(), v.get_blue()},
                                   v.get_color_brightness() * brightness * input.power);
      input.power = input.power > 0.0f ? 1.0f : 0.0f;
    }
  }

 private:
  Frame pixels_{};
  std::array<uint8_t, ZONE_COUNT> effect_data_{};
  light::RawBufferColorAccessor internal_accessor_;
  Levels rainbow_{};
  bool rainbow_active_{false};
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
  void setup() { wire_.setup(); }

  void service(VirtualOutput &output, light::LightState &light,
               bool wifi_up, float filter_ms, float stream_brightness, uint32_t transition_us,
               float manual_brightness, bool adjusting, uint16_t hz) {
    const uint32_t now = esphome::millis();
    const auto index = light.get_current_effect_index();
    const bool ambilight = index != 0 && index == light.get_effect_index("Ambilight", 9);
    poll_(now, wifi_up, ambilight && light.remote_values.is_on());

    RenderInput input;
    input.power = light.current_values.get_state();
    input.transitioning = light.is_transitioning() || adjusting;
    input.source_transition_us = transition_us;
    if (activity_.active()) {
      input.source = Source::UDP;
      input.gain = std::isfinite(stream_brightness) ? std::clamp(stream_brightness, 0.0f, 1.0f) : 1.0f;
      std::copy(rgb_.begin(), rgb_.end(), input.target.begin());
    } else {
      const bool artistic = index != 0 && !ambilight;
      input.source = artistic ? Source::EFFECT : Source::MANUAL;
      output.capture(input, light, artistic, manual_brightness);
    }

    // Same default transition policy as the Box; touches can request the
    // short brightness fade even when a native effect is selected.
    const uint32_t default_transition = input.source == Source::MANUAL ? 250U : 0U;
    if (light.get_default_transition_length() != default_transition)
      light.set_default_transition_length(default_transition);

    if (source_ != input.source) {
      fade_window_ = source_ == Source::UDP && input.source == Source::MANUAL && input.power > 0;
      source_ = input.source;
      source_changed_ms_ = now;
    }
    if (fade_window_ && now - source_changed_ms_ > transition_us / 1000U + 12U)
      fade_window_ = false;
    input.filter_us = std::isfinite(filter_ms) ? uint32_t(std::clamp(filter_ms, 0.0f, 500.0f)) * 1000U : 100000U;
    const bool timed = input.power > 0 && (input.source != Source::MANUAL || input.transitioning || fade_window_);
    wire_.submit(input, hz, timed);
    wire_.log_stats(now);
  }

  bool active() const { return activity_.active(); }

 private:
  void poll_(uint32_t now, bool wifi_up, bool armed) {
    if (!wifi_up) {
      activity_.reset();
      socket_.reset();
      tried_open_ = false;
      return;
    }
    if (armed)
      activity_.expire(now, UDP_TIMEOUT_MS);
    else
      activity_.reset();

    if (!socket_ && (!tried_open_ || now - last_open_ >= 5000U)) {
      tried_open_ = true;
      last_open_ = now;
      open_();
    }
    if (!socket_) return;

    std::array<uint8_t, Frame{}.size() + 1> packet{};
    for (unsigned attempt = 0; attempt < 12; ++attempt) {
      const auto size = socket_->read(packet.data(), packet.size());
      if (size < 0) break;
      if (static_cast<size_t>(size) != rgb_.size()) continue;
      if (armed) {
        std::copy_n(packet.begin(), rgb_.size(), rgb_.begin());
        activity_.packet(now);
      }
    }
  }

  void open_() {
    auto sock = socket::socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    sockaddr_storage address{};
    auto *addr = reinterpret_cast<sockaddr *>(&address);
    const auto len = socket::set_sockaddr(addr, sizeof(address), "0.0.0.0", 5568);
    if (!sock || !len || sock->setblocking(false) < 0 || sock->bind(addr, len) < 0) {
      ESP_LOGW("ww_virtual", "Cannot listen for UDP RAW on port 5568; will retry");
      return;
    }
    socket_ = std::move(sock);
    ESP_LOGI("ww_virtual", "Listening for three UDP RAW RGB zones on port 5568");
  }

  std::unique_ptr<socket::Socket> socket_;
  UdpActivity activity_;
  StripOutput wire_;
  Source source_{Source::MANUAL};
  uint32_t source_changed_ms_{0};
  bool fade_window_{false};
  Frame rgb_{};
  uint32_t last_open_{0};
  bool tried_open_{false};
};

inline Compositor compositor;
inline TouchGestures touch_gestures;
inline TouchRamp touch_ramp;

}  // namespace esphome::ww_virtual
