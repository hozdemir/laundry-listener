#include "beep_detector.h"

#ifdef USE_ESP32

#include "esphome/core/hal.h"
#include "esphome/core/log.h"

#include <cinttypes>

namespace esphome::beep_detector {

static const char *const TAG = "beep_detector";

// Room for the loop to stall (Wi-Fi, an HTTP notification) without losing audio.
static const uint32_t RING_BUFFER_DURATION_MS = 500;
static const uint32_t MAX_FILL_DURATION_MS = 32;

void BeepDetector::add_profile(const std::string &name, uint32_t max_gap_ms, uint32_t cooldown_ms,
                               Trigger<> *trigger) {
  this->profiles_.push_back(beep::Profile{name, {}, max_gap_ms, cooldown_ms});
  this->triggers_.push_back(trigger);
}

void BeepDetector::add_note(float freq_hz, uint32_t min_ms, uint32_t max_ms) {
  this->profiles_.back().notes.push_back(beep::Note{freq_hz, min_ms, max_ms});
}

void BeepDetector::setup() {
  this->config_.sample_rate = this->microphone_source_->get_audio_stream_info().get_sample_rate();
  this->detector_ = std::make_unique<beep::Detector>(this->config_, std::move(this->profiles_));

  this->detector_->on_detected([this](size_t i) {
    ESP_LOGI(TAG, "Detected '%s'", this->detector_->profiles()[i].name.c_str());
    this->has_detected_ = true;
    this->last_detected_ms_ = millis();
    this->triggers_[i]->trigger();
  });
  this->detector_->on_learn([](const beep::LearnedTone &t) {
    ESP_LOGI(TAG, "learn: tone %.0f Hz, %" PRIu32 " ms, gap %" PRIu32 " ms", t.freq_hz, t.duration_ms, t.gap_ms);
  });
  this->detector_->set_learn_mode(this->learn_mode_);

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
                "  Release frames: %u",
                (unsigned) this->config_.frame_size, this->config_.min_level_dbfs, this->config_.tonality,
                (unsigned) this->config_.release_frames);
  for (const beep::Profile &p : this->detector_->profiles()) {
    ESP_LOGCONFIG(TAG, "  Profile '%s': %u notes, max gap %" PRIu32 " ms, cooldown %" PRIu32 " s", p.name.c_str(),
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
  this->learn_mode_ = on;
  if (this->detector_ != nullptr)
    this->detector_->set_learn_mode(on);
  ESP_LOGI(TAG, "Learn mode %s", on ? "on" : "off");
}

bool BeepDetector::detected_within(uint32_t window_ms) const {
  return this->has_detected_ && millis() - this->last_detected_ms_ < window_ms;
}

}  // namespace esphome::beep_detector

#endif
