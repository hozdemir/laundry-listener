#include "beep_detector.h"

#ifdef USE_ESP32

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome::beep_detector {

static const char *const TAG = "beep_detector";

// Room for the loop to stall without losing audio: an ntfy or Telegram request blocks it,
// and the TLS handshake alone takes about a second on the C3. 2 s of 16 kHz audio is 64 KB.
static const uint32_t RING_BUFFER_DURATION_MS = 2000;
static const uint32_t MAX_FILL_DURATION_MS = 32;
// Tones kept from one learn session; the last signal is taken from these.
static const size_t MAX_HEARD = 64;

// Flash layout of one learned profile. Bump the version when it changes.
static const uint32_t STORED_VERSION = 1;
struct StoredNote {
  float freq_hz;
  uint32_t min_ms;
  uint32_t max_ms;
};
struct StoredProfile {
  uint32_t version;
  uint32_t max_gap_ms;
  uint32_t count;  // 0: nothing learned
  StoredNote notes[beep::MAX_LEARNED_NOTES];
};

void BeepDetector::add_profile(const std::string &name, uint32_t max_gap_ms, uint32_t cooldown_ms,
                               Trigger<> *trigger) {
  this->yaml_profiles_.push_back(beep::Profile{name, {}, max_gap_ms, cooldown_ms});
  this->triggers_.push_back(trigger);
  this->profile_sensors_.push_back(nullptr);
}

void BeepDetector::add_note(float freq_hz, uint32_t min_ms, uint32_t max_ms) {
  this->yaml_profiles_.back().notes.push_back(beep::Note{freq_hz, min_ms, max_ms});
}

void BeepDetector::setup() {
  this->config_.sample_rate = this->microphone_source_->get_audio_stream_info().get_sample_rate();

  // Restore learned profiles. One that no longer fits next to the others (the
  // YAML changed since) is skipped, not deleted.
  this->learned_profiles_.resize(this->yaml_profiles_.size());
  for (size_t i = 0; i < this->yaml_profiles_.size(); i++) {
    const beep::Profile &base = this->yaml_profiles_[i];
    this->prefs_.push_back(
        global_preferences->make_preference<StoredProfile>(fnv1_hash("beep_detector_profile_" + base.name)));
    StoredProfile stored{};
    if (!this->prefs_[i].load(&stored) || stored.version != STORED_VERSION || stored.count == 0 ||
        stored.count > beep::MAX_LEARNED_NOTES)
      continue;
    beep::Profile p{base.name, {}, stored.max_gap_ms, base.cooldown_ms};
    for (uint32_t n = 0; n < stored.count; n++)
      p.notes.push_back(beep::Note{stored.notes[n].freq_hz, stored.notes[n].min_ms, stored.notes[n].max_ms});
    this->learned_profiles_[i] = std::move(p);
    const std::string err = beep::check_profiles(this->active_profiles_(), this->config_);
    if (!err.empty()) {
      ESP_LOGW(TAG, "Not using the learned profile for '%s': %s", base.name.c_str(), err.c_str());
      this->learned_profiles_[i] = beep::Profile{};
    }
  }
  this->build_detector_();
  this->publish_learned_();

  this->microphone_source_->add_data_callback([this](const std::vector<uint8_t> &data) {
    std::shared_ptr<ring_buffer::RingBuffer> rb = this->ring_buffer_.lock();
    if (rb != nullptr)
      rb->write((void *) data.data(), data.size());
  });
  this->microphone_source_->start();
}

void BeepDetector::dump_config() {
  ESP_LOGCONFIG(TAG,
                "Beep Detector:\n"
                "  Frame size: %u\n"
                "  Min level: %.1f dBFS\n"
                "  Tonality: %.2f\n"
                "  Min SNR: %.0f dB\n"
                "  Release frames: %u",
                (unsigned) this->config_.frame_size, this->config_.min_level_dbfs, this->config_.tonality,
                this->config_.min_snr_db,
                (unsigned) this->config_.release_frames);
  for (size_t i = 0; i < this->detector_->profiles().size(); i++) {
    const beep::Profile &p = this->detector_->profiles()[i];
    ESP_LOGCONFIG(TAG, "  Profile '%s' (%s): %u notes, max gap %" PRIu32 " ms, cooldown %" PRIu32 " s",
                  p.name.c_str(), this->learned_profiles_[i].notes.empty() ? "YAML" : "learned",
                  (unsigned) p.notes.size(), p.max_gap_ms, p.cooldown_ms / 1000);
    for (const beep::Note &n : p.notes)
      ESP_LOGCONFIG(TAG, "    %.0f Hz, %" PRIu32 "-%" PRIu32 " ms", n.freq_hz, n.min_ms, n.max_ms);
  }
}

void BeepDetector::loop() {
  if (!this->microphone_source_->is_running()) {
    this->audio_source_.reset();
    return;
  }
  if (!this->start_buffers_())
    return;

  // Drain everything buffered: two channels cost well under 1 ms per 100 ms of audio.
  while (this->audio_source_->fill(0, false) > 0 || this->audio_source_->available() > 0) {
    const size_t bytes = this->audio_source_->available();
    // MicrophoneSource delivers 16-bit mono, as requested in __init__.py.
    this->detector_->feed(reinterpret_cast<const int16_t *>(this->audio_source_->data()), bytes / sizeof(int16_t));
    this->audio_source_->consume(bytes);
  }
}

bool BeepDetector::start_buffers_() {
  if (this->audio_source_ != nullptr)
    return true;

  const auto &info = this->microphone_source_->get_audio_stream_info();
  const size_t frame_bytes = info.frames_to_bytes(1);
  const size_t size = (info.ms_to_bytes(RING_BUFFER_DURATION_MS) / frame_bytes) * frame_bytes;
  std::shared_ptr<ring_buffer::RingBuffer> rb = ring_buffer::RingBuffer::create(size);
  if (rb == nullptr) {
    this->status_momentary_error("ring_buffer", 15000);
    return false;
  }
  this->audio_source_ = audio::RingBufferAudioSource::create(rb, info.ms_to_bytes(MAX_FILL_DURATION_MS),
                                                             static_cast<uint8_t>(frame_bytes));
  if (this->audio_source_ == nullptr) {
    this->status_momentary_error("audio_source", 15000);
    return false;
  }
  this->ring_buffer_ = rb;
  return true;
}

void BeepDetector::set_learn_mode(bool on) {
  if (on && !this->learn_mode_)
    this->heard_.clear();
  this->learn_mode_ = on;
  if (this->detector_ != nullptr)
    this->detector_->set_learn_mode(on);
  this->publish_learned_();
  ESP_LOGI(TAG, "Learn mode %s", on ? "on" : "off");
}

void BeepDetector::set_debug_mode(bool on) {
  this->debug_mode_ = on;
  if (this->detector_ != nullptr)
    this->detector_->set_debug_mode(on);
  ESP_LOGI(TAG, "Debug mode %s: %s", on ? "on" : "off", on ? "no cooldown" : "cooldown applies");
}

bool BeepDetector::save_learned(const std::string &profile_name) {
  const int i = this->find_profile_(profile_name);
  if (i < 0) {
    ESP_LOGW(TAG, "No profile named '%s'", profile_name.c_str());
    return false;
  }
  beep::Profile p;
  std::string err = beep::profile_from_tones(this->heard_, this->yaml_profiles_[i], this->config_, &p);
  if (err.empty()) {
    std::vector<beep::Profile> active = this->active_profiles_();
    active[i] = p;
    err = beep::check_profiles(active, this->config_);
  }
  if (!err.empty()) {
    ESP_LOGW(TAG, "Not saving '%s': %s", profile_name.c_str(), err.c_str());
    return false;
  }
  ESP_LOGI(TAG, "Saved '%s': %s, max gap %" PRIu32 " ms", profile_name.c_str(), beep::describe(p).c_str(),
           p.max_gap_ms);
  this->learned_profiles_[i] = std::move(p);
  this->store_(i);
  // One signal makes one profile: saving it again under another name is a mistake.
  this->heard_.clear();
  this->publish_learned_();
  this->build_detector_();
  return true;
}

bool BeepDetector::forget_learned(const std::string &profile_name) {
  const int i = this->find_profile_(profile_name);
  if (i < 0) {
    ESP_LOGW(TAG, "No profile named '%s'", profile_name.c_str());
    return false;
  }
  if (this->learned_profiles_[i].notes.empty()) {
    ESP_LOGI(TAG, "'%s' already uses the YAML values", profile_name.c_str());
    return true;
  }
  this->learned_profiles_[i] = beep::Profile{};
  this->store_(i);
  const std::string err = beep::check_profiles(this->active_profiles_(), this->config_);
  if (!err.empty())
    ESP_LOGW(TAG, "The YAML profile for '%s' clashes with a learned one: %s", profile_name.c_str(), err.c_str());
  ESP_LOGI(TAG, "Forgot the learned profile for '%s'", profile_name.c_str());
  this->build_detector_();
  return true;
}

int BeepDetector::find_profile_(const std::string &name) const {
  for (size_t i = 0; i < this->yaml_profiles_.size(); i++) {
    if (this->yaml_profiles_[i].name == name)
      return static_cast<int>(i);
  }
  return -1;
}

std::vector<beep::Profile> BeepDetector::active_profiles_() const {
  std::vector<beep::Profile> active = this->yaml_profiles_;
  for (size_t i = 0; i < active.size(); i++) {
    if (!this->learned_profiles_[i].notes.empty())
      active[i] = this->learned_profiles_[i];
  }
  return active;
}

// Matching restarts from scratch: a signal half heard when a profile changes is lost.
void BeepDetector::build_detector_() {
  this->detector_ = std::make_unique<beep::Detector>(this->config_, this->active_profiles_());
  this->detector_->on_detected([this](size_t i) {
    ESP_LOGI(TAG, "Detected '%s'", this->detector_->profiles()[i].name.c_str());
    this->has_detected_ = true;
    this->last_detected_ms_ = millis();
    this->triggers_[i]->trigger();
  });
  this->detector_->on_near_miss([this](const beep::NearMiss &m) {
    const std::string line = this->detector_->profiles()[m.profile].name + ": " + m.reason;
    ESP_LOGI(TAG, "Near miss: %s", line.c_str());
    if (this->near_miss_sensor_ != nullptr)
      this->near_miss_sensor_->publish_state(line);
  });
  this->detector_->on_learn([this](const beep::LearnedTone &t) {
    ESP_LOGI(TAG, "learn: tone %.0f Hz, %" PRIu32 " ms, gap %" PRIu32 " ms, %.0f dB", t.freq_hz, t.duration_ms,
             t.gap_ms, t.level_db);
    if (this->heard_.size() == MAX_HEARD)
      this->heard_.erase(this->heard_.begin());
    this->heard_.push_back(t);
    this->publish_learned_();
  });
  this->detector_->set_learn_mode(this->learn_mode_);
  this->detector_->set_debug_mode(this->debug_mode_);

  for (size_t i = 0; i < this->profile_sensors_.size(); i++) {
    if (this->profile_sensors_[i] == nullptr)
      continue;
    const bool learned = !this->learned_profiles_[i].notes.empty();
    this->profile_sensors_[i]->publish_state(beep::describe(this->detector_->profiles()[i]) +
                                             (learned ? " (learned)" : " (YAML)"));
  }
}

void BeepDetector::store_(size_t index) {
  const beep::Profile &p = this->learned_profiles_[index];
  StoredProfile stored{};
  stored.version = STORED_VERSION;
  stored.max_gap_ms = p.max_gap_ms;
  stored.count = p.notes.size();
  for (size_t n = 0; n < p.notes.size(); n++)
    stored.notes[n] = StoredNote{p.notes[n].freq_hz, p.notes[n].min_ms, p.notes[n].max_ms};
  // Write now rather than at the next flash interval: the device may be unplugged right after.
  if (!this->prefs_[index].save(&stored) || !global_preferences->sync())
    ESP_LOGW(TAG, "Could not write '%s' to flash", p.name.c_str());
}

void BeepDetector::publish_learned_() {
  if (this->learned_sensor_ == nullptr)
    return;
  if (this->heard_.empty()) {
    this->learned_sensor_->publish_state(this->learn_mode_ ? "Listening" : "Nothing heard");
    return;
  }
  // The split pause is the first profile's max_gap; save_learned uses the target's.
  beep::Profile p;
  const std::string err = beep::profile_from_tones(this->heard_, this->yaml_profiles_[0], this->config_, &p);
  this->learned_sensor_->publish_state(err.empty() ? beep::describe(p) : err);
}

bool BeepDetector::detected_within(uint32_t window_ms) const {
  return this->has_detected_ && millis() - this->last_detected_ms_ < window_ms;
}

}  // namespace esphome::beep_detector

#endif
