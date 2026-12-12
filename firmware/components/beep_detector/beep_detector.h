#pragma once

#ifdef USE_ESP32

#include "beep_core.h"

#include "esphome/components/audio/audio_transfer_buffer.h"
#include "esphome/components/microphone/microphone_source.h"
#include "esphome/components/ring_buffer/ring_buffer.h"
#include "esphome/components/text_sensor/text_sensor.h"
#include "esphome/core/automation.h"
#include "esphome/core/component.h"
#include "esphome/core/preferences.h"

#include <memory>
#include <string>
#include <vector>

namespace esphome::beep_detector {

// Feeds microphone audio to beep::Detector in the main loop and fires each
// profile's on_detected trigger. The microphone task only copies samples into
// a ring buffer, the same pattern as sound_level.
//
// A profile learned on the device replaces the one from YAML and is kept in
// flash under the profile's name, so it survives reboots and updates.
class BeepDetector : public Component {
 public:
  void setup() override;
  void loop() override;
  void dump_config() override;
  float get_setup_priority() const override { return setup_priority::AFTER_CONNECTION; }

  void set_microphone_source(microphone::MicrophoneSource *source) { this->microphone_source_ = source; }
  void set_frame_size(uint16_t frame_size) { this->config_.frame_size = frame_size; }
  void set_min_level(float dbfs) { this->config_.min_level_dbfs = dbfs; }
  void set_tonality(float tonality) { this->config_.tonality = tonality; }
  void set_min_snr(float db) { this->config_.min_snr_db = db; }
  void set_release_frames(uint8_t frames) { this->config_.release_frames = frames; }
  void add_profile(const std::string &name, uint32_t max_gap_ms, uint32_t cooldown_ms, Trigger<> *trigger);
  // Appends a note to the profile added last.
  void add_note(float freq_hz, uint32_t min_ms, uint32_t max_ms);
  // Shows the profile added last, and where it comes from.
  void set_profile_sensor(text_sensor::TextSensor *sensor) { this->profile_sensors_.back() = sensor; }
  // Shows the signal heard in learn mode, as the profile it would become.
  void set_learned_sensor(text_sensor::TextSensor *sensor) { this->learned_sensor_ = sensor; }
  // Shows the last signal that started to match a profile and then broke off.
  void set_near_miss_sensor(text_sensor::TextSensor *sensor) { this->near_miss_sensor_ = sensor; }

  void set_learn_mode(bool on);
  // No cooldown while on, so a signal can be tested again and again.
  void set_debug_mode(bool on);
  // Makes the last signal heard in learn mode the named profile and keeps it
  // in flash. Returns false, and logs why, if it cannot.
  bool save_learned(const std::string &profile_name);
  // Drops the learned profile, so the YAML values apply again.
  bool forget_learned(const std::string &profile_name);
  // True if any profile fired within the last `window_ms`.
  bool detected_within(uint32_t window_ms) const;

 protected:
  bool start_buffers_();
  int find_profile_(const std::string &name) const;
  // YAML profiles with the learned ones in their place.
  std::vector<beep::Profile> active_profiles_() const;
  void build_detector_();
  void store_(size_t index);
  void publish_learned_();

  microphone::MicrophoneSource *microphone_source_{nullptr};
  beep::DetectorConfig config_;
  std::vector<beep::Profile> yaml_profiles_;
  std::vector<beep::Profile> learned_profiles_;  // no notes: none learned
  std::vector<ESPPreferenceObject> prefs_;
  std::vector<text_sensor::TextSensor *> profile_sensors_;
  text_sensor::TextSensor *learned_sensor_{nullptr};
  text_sensor::TextSensor *near_miss_sensor_{nullptr};
  std::vector<beep::LearnedTone> heard_;  // tones since learn mode came on
  std::vector<Trigger<> *> triggers_;
  std::unique_ptr<beep::Detector> detector_;
  bool learn_mode_{false};
  bool debug_mode_{false};
  bool has_detected_{false};
  uint32_t last_detected_ms_{0};

  std::unique_ptr<audio::RingBufferAudioSource> audio_source_;
  std::weak_ptr<ring_buffer::RingBuffer> ring_buffer_;
};

}  // namespace esphome::beep_detector

#endif
