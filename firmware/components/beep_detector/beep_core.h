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

struct NearMiss {  // a signal that started to match a profile, then broke off
  size_t profile;     // index into Detector::profiles()
  size_t matched;     // notes that matched before it broke off, at least 1
  std::string reason;  // such as "note 2 of 2 lasted 560 ms, expected 70-510 ms"
};

struct LearnedTone {  // one tone heard in learn mode
  float freq_hz;
  uint32_t start_ms;
  uint32_t duration_ms;
  uint32_t gap_ms;  // since the previous learned tone ended, 0 for the first
  float level_db;   // loudest frame, dB relative to a full-scale sine
};

struct DetectorConfig {
  uint32_t sample_rate{16000};
  uint16_t frame_size{256};
  float min_level_dbfs{-70.0f};  // frame RMS, 0 dBFS = full-scale square wave
  float tonality{0.3f};          // share of frame energy at the tone, 1.0 = pure tone
  uint8_t release_frames{2};     // dropouts bridged inside one tone
  // Second way for a frame to count as tone on, for beeps in a loud room: the
  // tone stands this far above its own channel's noise floor and still holds
  // NOISY_TONALITY of the frame. 0, the default, turns it off: next to a real
  // washer the splashing of the wash passed for notes (see docs/design.md).
  float min_snr_db{0.0f};
};

// Share of the frame the tone must hold on the noise-floor path, about what a
// tone 13 dB below broadband noise holds. White noise alone holds about 1%.
static constexpr float NOISY_TONALITY = 0.05f;
// How fast a channel's noise floor rises, in dB per second. It falls at once.
static constexpr float FLOOR_RISE_DB_PER_S = 3.0f;
// The floor follows the channel's power smoothed over about this many frames:
// the raw power of noise dips far below its mean now and then, and a floor
// that took those dips would sit too low.
static constexpr float FLOOR_SMOOTH_FRAMES = 4.0f;

static constexpr size_t MAX_CHANNELS = 32;  // channel sets are uint32_t bitmasks
static constexpr size_t MAX_LEARNED_NOTES = 16;
static constexpr float MIN_FREQUENCY = 200.0f;

// Highest frequency a note may use at this config.
float max_frequency(const DetectorConfig &cfg);
// Width of one Goertzel bin. Distinct note frequencies must be this far apart.
float bin_hz(const DetectorConfig &cfg);

// Folds a short harmonic heard just before a note (its attack) into that note.
std::vector<LearnedTone> fold_attacks(const std::vector<LearnedTone> &tones, const DetectorConfig &cfg);

// Builds a profile from the tones heard in learn mode, with the same rules as
// tools/beep_analyze.py. Pauses longer than base.max_gap_ms split the tones
// into plays of the signal. The last play must agree with an earlier one (same
// notes, each within a bin and a 0.5x-2x length of the other); the profile
// fits both.
// Tones more than 20 dB below the loudest one are dropped first, so faint room
// sounds do not end up in the profile.
// Name and cooldown come from `base`.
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
  // Returns true when this tone completes the profile. When it breaks off a
  // match that had at least one note, sets `miss->matched` and `miss->reason`
  // (if `miss` is not null) and returns false.
  bool on_tone(const ToneEvent &ev, NearMiss *miss = nullptr);
  // Called once per frame: gives up a match whose next note is overdue, as a
  // near miss. `active_channels` are the channels with a tone on right now; a
  // tone that started in time may still turn out to be the next note.
  bool expire(uint32_t now_ms, uint32_t active_channels, NearMiss *miss = nullptr);
  // Skips the cooldown, so the same signal fires every time it is heard.
  void set_ignore_cooldown(bool on) { this->ignore_cooldown_ = on; }

 private:
  enum class State : uint8_t { Idle, InProgress, Cooldown };
  bool matches_(size_t note, const ToneEvent &ev) const;
  std::string mismatch_(const ToneEvent &ev) const;
  std::string overdue_() const;
  float channel_freq_(uint8_t channel) const;
  bool start_(const ToneEvent &ev);
  bool advance_(const ToneEvent &ev);

  const Profile *profile_;
  std::vector<uint8_t> note_channels_;
  uint32_t channel_mask_{0};
  State state_{State::Idle};
  bool ignore_cooldown_{false};
  size_t next_note_{0};       // valid in InProgress
  uint32_t last_end_ms_{0};   // valid in InProgress
  uint32_t fired_ms_{0};      // valid in Cooldown
};

// Learn mode: frequency from the spectrum. A bank of Goertzel filters, one per
// bin from MIN_FREQUENCY to max_frequency(), gives each frame's spectrum. The
// strongest bin, refined between bins by parabolic interpolation, is the
// frame's tone if it holds enough of the frame's power. A tone goes on while
// its own frequency keeps that share, so harmonics or a second component that
// briefly win a frame do not split it. Once on, a tone goes on by detection's
// own test and release, so learned lengths match what detection measures.
// Edge frames are trimmed by how much of them the tone fills. Cost per sample: one Goertzel step per bin (about 120), so learn
// mode uses roughly 10% of the ESP32-C3; detection alone stays under 1%.
class SpectralLearner {
 public:
  explicit SpectralLearner(const DetectorConfig &cfg);
  void reset();
  void push(int32_t xw) {
    for (ToneTracker &t : this->bank_)
      t.push(xw);
  }
  // Called once per frame. Returns true and fills `out` when a tone ended.
  bool end_frame(bool loud, uint32_t frame, const DetectorConfig &cfg, LearnedTone *out);

 private:
  float local_power_(size_t i) const;
  bool tonal_(size_t i) const;
  float freq_(size_t i) const;
  bool finish_(const ToneGate::Span &span, const DetectorConfig &cfg, LearnedTone *out);

  std::vector<ToneTracker> bank_;
  std::vector<float> power_;
  float first_bin_;     // bin number of bank_[0]
  size_t first_peak_;  // first bank index at or above MIN_FREQUENCY
  float bin_hz_;
  float full_scale_;  // local power of a full-scale sine
  float power_sum_{0.0f};
  // per tone
  ToneGate gate_;
  double weight_sum_{0.0};
  double freq_sum_{0.0};
  float first_power_{0.0f};  // the tone's power in its first, last and loudest frame
  float last_power_{0.0f};
  float max_power_{0.0f};
  uint32_t clear_frames_{0};  // frames where the tone was a clear peak
  // across tones
  bool have_prev_end_{false};
  float prev_end_ms_{0.0f};
};

class Detector {
 public:
  using DetectedCallback = std::function<void(size_t profile_index)>;
  using LearnCallback = std::function<void(const LearnedTone &)>;
  using NearMissCallback = std::function<void(const NearMiss &)>;

  // Profiles must already be valid: distinct frequencies at least one
  // Goertzel bin apart, at most MAX_CHANNELS of them (checked at config time).
  Detector(const DetectorConfig &config, std::vector<Profile> profiles);
  Detector(const Detector &) = delete;
  Detector &operator=(const Detector &) = delete;

  void on_detected(DetectedCallback cb) { this->on_detected_ = std::move(cb); }
  void on_learn(LearnCallback cb) { this->on_learn_ = std::move(cb); }
  void on_near_miss(NearMissCallback cb) { this->on_near_miss_ = std::move(cb); }
  void set_learn_mode(bool on);
  bool learn_mode() const { return this->learn_mode_; }
  // Debug mode: no cooldown, so one signal can be played and detected again
  // and again while testing.
  void set_debug_mode(bool on);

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
  float min_energy_;             // windowed frame energy at min_level
  float tonality_scale_;         // power >= tonality_scale_ * energy means tonal
  float noisy_scale_;            // the same at NOISY_TONALITY
  float snr_scale_;              // power >= snr_scale_ * floor clears the noise floor, 0: off
  float floor_rise_;             // per frame
  float floor_min_;              // keeps a floor rising after digital silence
  std::vector<float> floors_;    // per channel, power units
  std::vector<float> smoothed_;  // per channel, power smoothed for the floor

  DetectedCallback on_detected_;
  LearnCallback on_learn_;
  NearMissCallback on_near_miss_;
  bool learn_mode_{false};
  SpectralLearner learner_;

  uint32_t frame_{0};  // index of the frame being filled
  uint16_t pos_{0};
  int64_t energy_{0};
};

}  // namespace beep
