#include "wall_washer.h"

#include <cerrno>

namespace esphome::wall_washer {

void WallWasher::setup() {
  ambilight_index_ = output_->light_state().get_effect_index("Ambilight", 9);
  if (!wire_.setup()) {
    mark_failed();
    return;
  }
  gesture_->publish_state("None");
}

void WallWasher::loop() {
  auto &light = output_->light_state();
  const uint32_t now = esphome::millis();
  const bool light_on = light.remote_values.is_on();
  const bool stream = active();
  const float initial = stream ? brightness_->state / 100.0f : light.current_values.get_brightness();
  const auto action = touch_gestures_.update(now, button_->state, light_on, initial, stream);
  if (const char *gesture = gesture_name(action))
    gesture_->publish_state(gesture);
  switch (action) {
    case TouchAction::ON:
      light.turn_on().perform();
      break;
    case TouchAction::OFF:
      light.turn_off().perform();
      break;
    case TouchAction::RAMP_UP:
    case TouchAction::RAMP_DOWN:
      touch_ramp_.start(now, initial, action == TouchAction::RAMP_UP, stream);
      break;
    case TouchAction::RAMP_END:
      if (touch_ramp_.active()) {
        if (light_on) {
          const float level = touch_ramp_.level(now);
          if (touch_ramp_.stream()) {
            auto call = brightness_->make_call();
            call.set_value(std::round(level * 100.0f));
            call.perform();
          } else {
            light.make_call().set_brightness(level).set_transition_length(0).perform();
          }
        }
        touch_ramp_.finish();
      }
      break;
    case TouchAction::NEXT_SHADE: {
      const auto &rgb = MANUAL_SHADES[next_shade_];
      next_shade_ = (next_shade_ + 1) % MANUAL_SHADES.size();
      light.set_default_transition_length(MANUAL_TRANSITION_MS);
      light.turn_on().set_effect("None").set_rgb(rgb[0], rgb[1], rgb[2])
          .set_color_brightness(1.0f).perform();
      break;
    }
    case TouchAction::NONE:
      break;
  }

  float manual_brightness = light.current_values.get_brightness();
  float udp_brightness = brightness_->state / 100.0f;
  if (touch_ramp_.active()) {
    const float level = touch_ramp_.level(now);
    if (touch_ramp_.stream())
      udp_brightness = level;
    else
      manual_brightness = level;
  }
  render_(now, light, manual_brightness, udp_brightness);
}

void WallWasher::render_(uint32_t now, light::LightState &light, float manual_brightness, float stream_brightness) {
  const auto index = light.get_current_effect_index();
  const bool ambilight = index != 0 && index == ambilight_index_;
  const bool requested_on = light.remote_values.is_on();
  if (requested_on != requested_on_) {
    fast_power_off_ = !requested_on && source_ != Source::MANUAL;
    power_request_ms_ = now;
    requested_on_ = requested_on;
  }
  armed_ = ambilight;
  const bool listen = ambilight && requested_on;
  const bool received = poll_(now, listen && wifi::global_wifi_component->is_connected(), listen);

  RenderInput input;
  input.power = fast_power_off_ ? 0.0f : light.current_values.get_state();
  input.source = select_source(ambilight, activity_.active(), index != 0);
  input.manual_dither = light_dithering_->state;
  input.ambilight_dither = dithering_->state;
  input.source_transition_us = transition_us_;
  const bool source_changed = input.source != source_;
  if (input.source == Source::UDP) {
    const bool retune = udp_color_.dirty();
    if (received || source_changed || retune) {
      udp_levels_ = udp_color_.apply(rgb_);
      first_video_frame_ = source_changed;
      scene_cut_ = cuts_.observe(udp_levels_, source_changed || retune, cut_detection_);
    }
    input.target = udp_levels_;
    input.gain = std::isfinite(stream_brightness) ? std::clamp(stream_brightness, 0.0f, 1.0f) : 1.0f;
    const float filter_ms = smoothing_->state;
    const float filter = std::isfinite(filter_ms) ? std::clamp(filter_ms, 0.0f, 500.0f) : 45.0f;
    const auto timing = video_timing(filter, interpolation_->state ? activity_.period() : 0U,
                                     first_video_frame_, scene_cut_, cut_boost_);
    input.smoothing_us = timing.smoothing_us;
    input.interpolation_us = timing.interpolation_us;
  } else {
    output_->capture(input, light, input.source == Source::EFFECT, manual_brightness);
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
  if (fade_window_ && now - source_changed_ms_ > transition_us_ / 1000U + 12U)
    fade_window_ = false;
  // Keep ticks for fades even when all video processing is switched off.
  const bool power_fade = (fast_power_off_ || requested_on_) &&
                          now - power_request_ms_ <= MANUAL_TRANSITION_MS + 12U;
  // The driver can idle on a steady, integer manual level. Keep the clock
  // running across changing video/effect targets to avoid timer churn.
  const bool animate = input.source != Source::MANUAL && input.dither_enabled();
  const bool timed = power_fade || (input.power > 0 && (animate || input.smoothing_us || input.interpolation_us ||
      light.is_transitioning() || touch_ramp_.moving(now) || fade_window_));
  wire_.submit(input, timed);
  wire_.report_faults(now);
}

bool WallWasher::poll_(uint32_t now, bool wifi_up, bool armed) {
  activity_.update(now, timeout_ms_, armed, wifi_up);
  if (!armed || !wifi_up) {
    socket_.reset();
    tried_open_ = drain_pending_ = false;
    return false;
  }

  if (!socket_ && (!tried_open_ || now - last_open_ >= 5000U)) {
    tried_open_ = true;
    last_open_ = now;
    open_();
  }
  if (!socket_ || (!drain_pending_ && !socket_->ready())) return false;

  // One extra byte distinguishes an oversized, truncated datagram from RGB.
  std::array<uint8_t, Frame{}.size() + 1> packet{};
  uint32_t received = 0;
  drain_pending_ = true;
  for (unsigned attempt = 0; attempt < 12; ++attempt) {
    sockaddr_in peer{};
    socklen_t len = sizeof(peer);
    const auto size = socket_->recvfrom(packet.data(), packet.size(), reinterpret_cast<sockaddr *>(&peer), &len);
    if (size < 0) {
      const int error = errno;
      if (error == EINTR) continue;
      drain_pending_ = false;
      if (error != EAGAIN && error != EWOULDBLOCK) {
        ESP_LOGW("wall_washer", "UDP read failed (%d), will retry", error);
        socket_.reset();
        last_open_ = now;
      }
      break;
    }
    if (!accept_packet(size, ntohl(peer.sin_addr.s_addr), sender_)) continue;
    std::copy_n(packet.begin(), rgb_.size(), rgb_.begin());
    ++received;
  }
  if (received) activity_.received(now, esphome::micros(), received);
  return received != 0;
}

void WallWasher::open_() {
  auto sock = socket::socket_udp_loop_monitored(AF_INET, IPPROTO_UDP);
  sockaddr_storage address{};
  auto *addr = reinterpret_cast<sockaddr *>(&address);
  const auto len = socket::set_sockaddr(addr, sizeof(address), "0.0.0.0", port_);
  if (!sock || !len || sock->setblocking(false) < 0 || sock->bind(addr, len) < 0) {
    ESP_LOGW("wall_washer", "Cannot listen for UDP RAW on port %u; will retry", unsigned(port_));
    return;
  }
  socket_ = std::move(sock);
  ESP_LOGI("wall_washer", "Listening for three UDP RAW RGB zones on port %u", unsigned(port_));
}

}  // namespace esphome::wall_washer
