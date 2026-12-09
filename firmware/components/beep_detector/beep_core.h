#pragma once

// Pure C++17 beep detector. No ESPHome includes, so tests build it on a host.
// See docs/design.md for the pipeline, data shapes and matcher state table.

#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace beep {

struct Note {  // one expected tone
  float freq_hz;
  uint32_t min_ms;
  uint32_t max_ms;
};

struct Profile {  // one machine
  std::string name;
  std::vector<Note> notes;
  uint32_t max_gap_ms;   // longest silence allowed between two notes
  uint32_t cooldown_ms;  // ignore repeats after a match
};

struct ToneEvent {  // one finished tone on one frequency channel
  uint8_t channel;
  uint32_t start_ms;
  uint32_t duration_ms;
};

struct LearnedTone {  // one tone heard in learn mode
  float freq_hz;
  uint32_t start_ms;
  uint32_t duration_ms;
  uint32_t gap_ms;  // since the previous learned tone ended, 0 for the first
};

struct DetectorConfig {
  uint32_t sample_rate{16000};
  uint16_t frame_size{256};
  float min_level_dbfs{-70.0f};  // frame RMS, 0 dBFS = full-scale square wave
  float tonality{0.3f};          // share of frame energy at the tone, 1.0 = pure tone
  uint8_t release_frames{2};     // dropouts bridged inside one tone
};

static constexpr size_t MAX_CHANNELS = 32;  // channel sets are uint32_t bitmasks
static constexpr size_t MAX_LEARNED_NOTES = 16;
static constexpr float MIN_FREQUENCY = 200.0f;

// Highest frequency a note may use at this config.
float max_frequency(const DetectorConfig &cfg);
// Width of one Goertzel bin. Distinct note frequencies must be this far apart.
float bin_hz(const DetectorConfig &cfg);

// Builds a profile from the tones heard in learn mode, with the same rules as
// tools/beep_analyze.py. Only the last signal counts: the tones after the last
// pause longer than base.max_gap_ms. Name and cooldown come from `base`.
// Returns an empty string on success, else why no profile could be built.
std::string profile_from_tones(const std::vector<LearnedTone> &tones, const Profile &base,
                               const DetectorConfig &cfg, Profile *out);
// Returns an empty string if the detector can run these profiles together,
// else what is wrong: a bad note, too many channels or two frequencies closer
// than one bin.
std::string check_profiles(const std::vector<Profile> &profiles, const DetectorConfig &cfg);
// One line for a log or a sensor, such as "3 x 2734 Hz, 260-570 ms".
std::string describe(const Profile &profile);

// On/off state of one tone over frames. A tone ends after more than
// `release` frames without "on"; the dropout frames are not counted.
class ToneGate {
 public:
  struct Span {
    uint32_t first_frame;
    uint32_t frames;
  };
  // Returns true and fills `ended` when the tone that was on has ended.
  bool step(bool on, uint32_t frame, uint8_t release, Span *ended);
  // Ends the current tone now, if any.
  bool close(Span *ended);
  bool is_on() const { return this->state_ == State::On; }

 private:
  enum class State : uint8_t { Off, On };
  State state_{State::Off};
  uint32_t first_frame_{0};
  uint32_t last_on_frame_{0};
};

// Fixed-point Goertzel filter at one frequency plus the tone gate for it.
// Cost per sample: one 32x32->64 multiply, a shift and two adds (~10 cycles
// on RV32IMC). Power is computed once per frame in float.
class ToneTracker {
 public:
  ToneTracker(float freq_hz, uint32_t sample_rate);
  void push(int32_t xw) {
    const int32_t s0 = xw + static_cast<int32_t>((static_cast<int64_t>(this->coeff_q16_) * this->s1_) >> 16) - this->s2_;
    this->s2_ = this->s1_;
    this->s1_ = s0;
  }
  // Squared DTFT magnitude of the frame at the tracked frequency. Resets the filter.
  float take_power();
  float freq_hz() const { return this->freq_hz_; }
  ToneGate &gate() { return this->gate_; }

 private:
  float freq_hz_;
  int32_t coeff_q16_;  // 2 cos(w) in Q16
  int32_t s1_{0};
  int32_t s2_{0};
  ToneGate gate_;
};

// Walks one profile's notes. See the state table in docs/design.md.
class PatternMatcher {
 public:
  PatternMatcher(const Profile &profile, std::vector<uint8_t> note_channels);
  // Returns true when this tone completes the profile.
  bool on_tone(const ToneEvent &ev);

 private:
  enum class State : uint8_t { Idle, InProgress, Cooldown };
  bool matches_(size_t note, const ToneEvent &ev) const;
  bool start_(const ToneEvent &ev);
  bool advance_(const ToneEvent &ev);

  const Profile *profile_;
  std::vector<uint8_t> note_channels_;
  uint32_t channel_mask_{0};
  State state_{State::Idle};
  size_t next_note_{0};       // valid in InProgress
  uint32_t last_end_ms_{0};   // valid in InProgress
  uint32_t fired_ms_{0};      // valid in Cooldown
};

// Learn mode: frequency from the spacing of upward zero crossings.
// Cost per sample: a compare and a few integer adds.
class ZeroCrossingLearner {
 public:
  void reset();
  void push(int32_t x, uint32_t sample_index) {
    this->sum_x_ += x;
    const int32_t v = x - this->dc_;
    if (v < -this->hysteresis_) {
      this->armed_ = true;
    } else if (this->armed_ && v >= this->hysteresis_) {
      this->armed_ = false;
      if (this->have_last_) {
        const uint32_t d = sample_index - this->last_cross_;
        if (this->n_ == 0)
          this->frame_first_cross_ = this->last_cross_;
        this->n_ += 1;
        this->sum_ += d;
        this->sum_sq_ += static_cast<uint64_t>(d) * d;
      }
      this->last_cross_ = sample_index;
      this->have_last_ = true;
    }
  }
  // Called once per frame. Returns true and fills `out` when a tone ended.
  bool end_frame(bool loud, float rms, uint32_t frame, const DetectorConfig &cfg, LearnedTone *out);

 private:
  bool finish_(const ToneGate::Span &span, const DetectorConfig &cfg, LearnedTone *out);

  // per sample
  int32_t dc_{0};
  int32_t hysteresis_{0};
  int64_t sum_x_{0};
  bool armed_{false};
  bool have_last_{false};
  uint32_t last_cross_{0};
  // per frame: intervals that ended in this frame
  uint32_t frame_first_cross_{0};  // where the first of them started
  uint32_t n_{0};
  uint32_t sum_{0};
  uint64_t sum_sq_{0};
  // per tone: timing comes from crossing positions, not frame edges
  ToneGate gate_;
  uint32_t tone_first_cross_{0};
  uint32_t tone_last_cross_{0};
  uint64_t tone_n_{0};
  uint64_t tone_sum_{0};
  // across tones
  bool have_prev_end_{false};
  uint32_t prev_end_sample_{0};
};

class Detector {
 public:
  using DetectedCallback = std::function<void(size_t profile_index)>;
  using LearnCallback = std::function<void(const LearnedTone &)>;

  // Profiles must already be valid: distinct frequencies at least one
  // Goertzel bin apart, at most MAX_CHANNELS of them (checked at config time).
  Detector(const DetectorConfig &config, std::vector<Profile> profiles);
  Detector(const Detector &) = delete;
  Detector &operator=(const Detector &) = delete;

  void on_detected(DetectedCallback cb) { this->on_detected_ = std::move(cb); }
  void on_learn(LearnCallback cb) { this->on_learn_ = std::move(cb); }
  void set_learn_mode(bool on);
  bool learn_mode() const { return this->learn_mode_; }

  void feed(const int16_t *samples, size_t count);

  const std::vector<Profile> &profiles() const { return this->profiles_; }
  size_t channel_count() const { return this->trackers_.size(); }
  uint32_t now_ms() const;

 private:
  void end_frame_();
  uint32_t frame_ms_(uint32_t frame) const;

  DetectorConfig config_;
  std::vector<Profile> profiles_;
  std::vector<ToneTracker> trackers_;
  std::vector<PatternMatcher> matchers_;
  std::vector<int16_t> window_;  // Hann, Q15
  float window_power_;           // sum of w^2, turns windowed energy into mean square
  float min_energy_;             // windowed frame energy at min_level
  float tonality_scale_;         // power >= tonality_scale_ * energy means tonal

  DetectedCallback on_detected_;
  LearnCallback on_learn_;
  bool learn_mode_{false};
  ZeroCrossingLearner learner_;

  uint32_t frame_{0};  // index of the frame being filled
  uint32_t sample_index_{0};
  uint16_t pos_{0};
  int64_t energy_{0};
};

}  // namespace beep
