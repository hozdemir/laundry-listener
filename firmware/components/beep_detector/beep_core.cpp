#include "beep_core.h"

#include <algorithm>
#include <cmath>
#include <cinttypes>
#include <cstdio>

namespace beep {

namespace {

constexpr float PI = 3.14159265358979f;
constexpr float FULL_SCALE_SQ = 32768.0f * 32768.0f;

// Learn mode counts a frame as tonal when the peak bin and its two neighbours
// hold this share of the power in the learn band. A Hann-windowed pure tone
// puts over 90% there; white noise about 3%; a chime note with harmonics and a
// second component at -10 dB still about 60%.
constexpr float LEARN_MIN_SHARE = 0.35f;
// ...and the three bins must hold this many times the mean bin power 3 to 6
// bins away, on each side separately (about 13 dB per bin). A sloped
// spectrum, such as the drum's low rumble, fails on its louder side; a Hann
// sidelobe is 31 dB down there.
constexpr float LEARN_MIN_PROMINENCE = 60.0f;
constexpr int LEARN_SIDE_NEAR = 3;
constexpr int LEARN_SIDE_FAR = 6;
// A peak at 2x or 3x the tone, within LEARN_MAX_DRIFT, is its harmonic.
constexpr int LEARN_MAX_HARMONIC = 3;
// profile_from_tones drops tones this much quieter than the loudest one.
constexpr float LEARN_MAX_LEVEL_DROP_DB = 20.0f;
// A tonal frame further than this from the running estimate starts a new tone.
constexpr float LEARN_MAX_DRIFT = 0.03f;
// A learned tone needs this many frames where it was a clear peak (tonal_),
// so noise that passes once by chance and then lingers is not a tone.
constexpr uint32_t LEARN_MIN_FRAMES = 2;
// A tone at 2x or 3x the next one that ends at most this many frames before
// it starts, and is shorter, is that note's attack: a click can make the
// harmonic the loudest peak for a frame or two before the fundamental
// settles. profile_from_tones folds it into the note.
constexpr uint32_t LEARN_ATTACK_FRAMES = 3;
// Two plays agree if each note's longer length is at most twice the shorter
// one plus this: a short note's edges move by a frame either way.
constexpr uint32_t LEARN_PLAY_SLACK_MS = 32;

uint32_t frames_to_ms(uint64_t frames, const DetectorConfig &cfg) {
  return static_cast<uint32_t>(frames * cfg.frame_size * 1000u / cfg.sample_rate);
}

}  // namespace

// ---------------------------------------------------------------- ToneGate

bool ToneGate::step(bool on, uint32_t frame, uint8_t release, Span *ended) {
  switch (this->state_) {
    case State::Off:
      if (on) {
        this->state_ = State::On;
        this->first_frame_ = frame;
        this->last_on_frame_ = frame;
      }
      return false;
    case State::On:
      if (on) {
        this->last_on_frame_ = frame;
        return false;
      }
      if (frame - this->last_on_frame_ <= release)
        return false;
      return this->close(ended);
  }
  return false;
}

bool ToneGate::close(Span *ended) {
  if (this->state_ != State::On)
    return false;
  this->state_ = State::Off;
  *ended = Span{this->first_frame_, this->last_on_frame_ - this->first_frame_ + 1};
  return true;
}

// ------------------------------------------------------------- ToneTracker

ToneTracker::ToneTracker(float freq_hz, uint32_t sample_rate)
    : freq_hz_(freq_hz),
      coeff_q16_(static_cast<int32_t>(std::lround(2.0 * std::cos(2.0 * PI * freq_hz / sample_rate) * 65536.0))) {}

float ToneTracker::take_power() {
  const float s1 = static_cast<float>(this->s1_);
  const float s2 = static_cast<float>(this->s2_);
  const float c = static_cast<float>(this->coeff_q16_) / 65536.0f;
  this->s1_ = 0;
  this->s2_ = 0;
  return s1 * s1 + s2 * s2 - c * s1 * s2;
}

// ---------------------------------------------------------- PatternMatcher

PatternMatcher::PatternMatcher(const Profile &profile, std::vector<uint8_t> note_channels)
    : profile_(&profile), note_channels_(std::move(note_channels)) {
  for (uint8_t ch : this->note_channels_)
    this->channel_mask_ |= 1u << ch;
}

bool PatternMatcher::on_tone(const ToneEvent &ev, NearMiss *miss) {
  if ((this->channel_mask_ & (1u << ev.channel)) == 0)
    return false;  // another machine's frequency: leave a match in progress alone

  switch (this->state_) {
    case State::Cooldown:
      if (!this->ignore_cooldown_ &&
          static_cast<int32_t>(ev.start_ms - this->fired_ms_) < static_cast<int32_t>(this->profile_->cooldown_ms))
        return false;
      this->state_ = State::Idle;
      return this->start_(ev);
    case State::Idle:
      return this->start_(ev);
    case State::InProgress: {
      const int32_t gap = static_cast<int32_t>(ev.start_ms - this->last_end_ms_);
      // A blip under half the next note's minimum is an echo or a dropout's
      // tail, not a wrong note: skip it and keep the match going.
      if (gap <= static_cast<int32_t>(this->profile_->max_gap_ms) &&
          2 * ev.duration_ms < this->profile_->notes[this->next_note_].min_ms)
        return false;
      const bool late = gap > static_cast<int32_t>(this->profile_->max_gap_ms);
      if (late || !this->matches_(this->next_note_, ev)) {
        if (miss != nullptr) {
          miss->matched = this->next_note_;
          miss->reason = late ? this->overdue_() : this->mismatch_(ev);
        }
        this->state_ = State::Idle;
        return this->start_(ev);  // the breaking tone may start a new match
      }
      return this->advance_(ev);
    }
  }
  return false;
}

// The last note of a multi-note profile may ring on past max_ms: a chime's
// final note fades out over a time that depends on the room and the distance.
// A one-note profile keeps its upper limit, or any long tone would fire it.
bool PatternMatcher::matches_(size_t note, const ToneEvent &ev) const {
  const auto &notes = this->profile_->notes;
  const Note &n = notes[note];
  const bool open_end = notes.size() > 1 && note + 1 == notes.size();
  return ev.channel == this->note_channels_[note] && ev.duration_ms >= n.min_ms &&
         (open_end || ev.duration_ms <= n.max_ms);
}

bool PatternMatcher::expire(uint32_t now_ms, uint32_t active_channels, NearMiss *miss) {
  if (this->state_ != State::InProgress || (this->channel_mask_ & active_channels) != 0 ||
      static_cast<int32_t>(now_ms - this->last_end_ms_) <= static_cast<int32_t>(this->profile_->max_gap_ms))
    return false;
  if (miss != nullptr) {
    miss->matched = this->next_note_;
    miss->reason = this->overdue_();
  }
  this->state_ = State::Idle;
  return true;
}

float PatternMatcher::channel_freq_(uint8_t channel) const {
  for (size_t i = 0; i < this->note_channels_.size(); i++) {
    if (this->note_channels_[i] == channel)
      return this->profile_->notes[i].freq_hz;
  }
  return 0.0f;
}

std::string PatternMatcher::overdue_() const {
  char buf[96];
  std::snprintf(buf, sizeof(buf), "note %u of %u did not come within %" PRIu32 " ms",
                static_cast<unsigned>(this->next_note_ + 1), static_cast<unsigned>(this->profile_->notes.size()),
                this->profile_->max_gap_ms);
  return buf;
}

std::string PatternMatcher::mismatch_(const ToneEvent &ev) const {
  const auto &notes = this->profile_->notes;
  const Note &n = notes[this->next_note_];
  const unsigned at = static_cast<unsigned>(this->next_note_ + 1);
  const unsigned of = static_cast<unsigned>(notes.size());
  char buf[128];
  if (ev.channel != this->note_channels_[this->next_note_]) {
    std::snprintf(buf, sizeof(buf), "note %u of %u was %.0f Hz, expected %.0f Hz", at, of,
                  this->channel_freq_(ev.channel), n.freq_hz);
  } else if (notes.size() > 1 && this->next_note_ + 1 == notes.size()) {
    std::snprintf(buf, sizeof(buf), "note %u of %u lasted %" PRIu32 " ms, expected at least %" PRIu32 " ms", at, of,
                  ev.duration_ms, n.min_ms);
  } else {
    std::snprintf(buf, sizeof(buf), "note %u of %u lasted %" PRIu32 " ms, expected %" PRIu32 "-%" PRIu32 " ms", at,
                  of, ev.duration_ms, n.min_ms, n.max_ms);
  }
  return buf;
}

bool PatternMatcher::start_(const ToneEvent &ev) {
  if (!this->matches_(0, ev))
    return false;
  this->next_note_ = 0;
  return this->advance_(ev);
}

bool PatternMatcher::advance_(const ToneEvent &ev) {
  this->next_note_ += 1;
  this->last_end_ms_ = ev.start_ms + ev.duration_ms;
  if (this->next_note_ < this->profile_->notes.size()) {
    this->state_ = State::InProgress;
    return false;
  }
  this->state_ = State::Cooldown;
  this->fired_ms_ = this->last_end_ms_;
  return true;
}

// --------------------------------------------------------- SpectralLearner

// The bank starts at bin 1, below MIN_FREQUENCY, so a peak near the bottom of
// the band is judged against neighbours on both sides.
SpectralLearner::SpectralLearner(const DetectorConfig &cfg) : bin_hz_(bin_hz(cfg)) {
  const int first = 1;
  this->first_peak_ = static_cast<size_t>(std::ceil(MIN_FREQUENCY / this->bin_hz_)) - first;
  const int last = static_cast<int>(std::floor(max_frequency(cfg) / this->bin_hz_));
  this->first_bin_ = static_cast<float>(first);
  // A Hann-windowed full-scale sine on a bin: |X| = 32767 * N / 4, and its
  // main lobe adds half of that power again in the two neighbours.
  const float peak = 32767.0f * cfg.frame_size / 4.0f;
  this->full_scale_ = 1.5f * peak * peak;
  for (int k = first; k <= last; k++)
    this->bank_.emplace_back(k * this->bin_hz_, cfg.sample_rate);
  this->power_.resize(this->bank_.size());
}

void SpectralLearner::reset() {
  for (ToneTracker &t : this->bank_)
    t.take_power();
  this->gate_ = ToneGate{};
  this->weight_sum_ = 0.0;
  this->freq_sum_ = 0.0;
  this->clear_frames_ = 0;
  this->have_prev_end_ = false;
}

float SpectralLearner::local_power_(size_t i) const {
  float p = this->power_[i];
  if (i > 0)
    p += this->power_[i - 1];
  if (i + 1 < this->power_.size())
    p += this->power_[i + 1];
  return p;
}

bool SpectralLearner::tonal_(size_t i) const {
  const float p = this->local_power_(i);
  if (this->power_sum_ <= 0.0f || p < LEARN_MIN_SHARE * this->power_sum_)
    return false;
  const int n = static_cast<int>(this->power_.size());
  for (const int dir : {-1, 1}) {
    float side = 0.0f;
    int count = 0;
    for (int d = LEARN_SIDE_NEAR; d <= LEARN_SIDE_FAR; d++) {
      const int k = static_cast<int>(i) + dir * d;
      if (k >= 0 && k < n) {
        side += this->power_[k];
        count++;
      }
    }
    if (count > 0 && p < LEARN_MIN_PROMINENCE * side / count)
      return false;
  }
  return true;
}

namespace {

// Share of a Hann window's sum that lies in its first (or last) fraction q.
float hann_part(float q) { return q - std::sin(2.0f * PI * q) / (2.0f * PI); }

// How much of an edge frame a steady tone covers, from the frame's power
// relative to a full frame: the bin amplitude grows with the window share.
float covered(float power, float full) {
  if (full <= 0.0f || power >= full)
    return 1.0f;
  const float target = std::sqrt(power / full);
  float lo = 0.0f;
  float hi = 1.0f;
  for (int i = 0; i < 20; i++) {
    const float mid = 0.5f * (lo + hi);
    (hann_part(mid) < target ? lo : hi) = mid;
  }
  return 0.5f * (lo + hi);
}

}  // namespace

// Parabola through the log power of the peak bin and its neighbours.
float SpectralLearner::freq_(size_t i) const {
  float delta = 0.0f;
  if (i > 0 && i + 1 < this->power_.size() && this->power_[i - 1] > 0.0f && this->power_[i + 1] > 0.0f) {
    const float a = std::log(this->power_[i - 1]);
    const float b = std::log(this->power_[i]);
    const float c = std::log(this->power_[i + 1]);
    const float den = a - 2.0f * b + c;
    if (den < 0.0f)
      delta = std::max(-0.5f, std::min(0.5f, 0.5f * (a - c) / den));
  }
  return (this->first_bin_ + i + delta) * this->bin_hz_;
}

bool SpectralLearner::end_frame(bool loud, uint32_t frame, const DetectorConfig &cfg, LearnedTone *out) {
  // Share and peak use only the learn band: mains hum below it does not count.
  this->power_sum_ = 0.0f;
  float power_all = 0.0f;
  size_t peak = this->first_peak_;
  for (size_t i = 0; i < this->bank_.size(); i++) {
    this->power_[i] = this->bank_[i].take_power();
    power_all += this->power_[i];
    if (i < this->first_peak_)
      continue;
    this->power_sum_ += this->power_[i];
    if (this->power_[i] > this->power_[peak])
      peak = i;
  }
  const bool peak_tonal = loud && this->tonal_(peak);

  bool reported = false;
  ToneGate::Span span;
  // A new tone must be a clear peak (tonal_). The tone in progress goes on by
  // the looser test detection uses, its share of the frame's power, so learned
  // lengths match what detection will measure.
  bool on = false;
  size_t used = peak;
  if (this->gate_.is_on() && this->weight_sum_ > 0.0) {
    const float tone = static_cast<float>(this->freq_sum_ / this->weight_sum_);
    const float pos = tone / this->bin_hz_ - this->first_bin_;
    size_t own = static_cast<size_t>(std::max<float>(this->first_peak_, std::min(pos + 0.5f, this->bank_.size() - 1.0f)));
    if (own > this->first_peak_ && this->power_[own - 1] > this->power_[own])
      own--;
    else if (own + 1 < this->bank_.size() && this->power_[own + 1] > this->power_[own])
      own++;
    bool harmonic = false;
    for (int h = 2; h <= LEARN_MAX_HARMONIC; h++)
      harmonic = harmonic || std::fabs(this->freq_(peak) - h * tone) <= LEARN_MAX_DRIFT * h * tone;
    if (loud && this->local_power_(own) >= cfg.tonality * power_all) {
      on = true;
      used = own;
    } else if (peak_tonal && harmonic) {
      // Only an overtone won this frame: the note goes on, its estimate does not change.
      on = true;
      used = SIZE_MAX;
    } else if (peak_tonal && std::fabs(this->freq_(peak) - tone) > LEARN_MAX_DRIFT * tone) {
      // A new note right after this one: end it now, without waiting for release.
      if (this->gate_.close(&span))
        reported = this->finish_(span, cfg, out);
    }
  }
  if (!on)
    on = peak_tonal;
  if (this->gate_.step(on, frame, cfg.release_frames, &span))
    reported = this->finish_(span, cfg, out);
  if (on && used != SIZE_MAX) {
    const float p = this->local_power_(used);
    if (this->weight_sum_ == 0.0) {
      this->first_power_ = p;
      this->max_power_ = 0.0f;
    }
    this->last_power_ = p;
    this->max_power_ = std::max(this->max_power_, p);
    if (this->tonal_(used))
      this->clear_frames_++;
    const double w = this->power_[used];
    this->freq_sum_ += w * this->freq_(used);
    this->weight_sum_ += w;
  }
  return reported;
}

bool SpectralLearner::finish_(const ToneGate::Span &span, const DetectorConfig &cfg, LearnedTone *out) {
  const double weight = this->weight_sum_;
  const double freq = weight > 0.0 ? this->freq_sum_ / weight : 0.0;
  const uint32_t clear = this->clear_frames_;
  this->weight_sum_ = 0.0;
  this->freq_sum_ = 0.0;
  this->clear_frames_ = 0;
  if (clear < LEARN_MIN_FRAMES || weight <= 0.0)
    return false;
  // The first and last frame usually hold only part of the tone: trim them
  // by how much of the frame the tone fills.
  const float frame_ms = 1000.0f * cfg.frame_size / cfg.sample_rate;
  const float start = (span.first_frame + 1.0f - covered(this->first_power_, this->max_power_)) * frame_ms;
  const float end = (span.first_frame + span.frames - 1.0f + covered(this->last_power_, this->max_power_)) * frame_ms;
  out->freq_hz = static_cast<float>(freq);
  out->level_db = 10.0f * std::log10(std::max(this->max_power_, 1.0f) / this->full_scale_);
  out->start_ms = static_cast<uint32_t>(std::lround(start));
  out->duration_ms = static_cast<uint32_t>(std::lround(std::max(frame_ms, end - start)));
  out->gap_ms = this->have_prev_end_ && start > this->prev_end_ms_
                    ? static_cast<uint32_t>(std::lround(start - this->prev_end_ms_))
                    : 0;
  this->have_prev_end_ = true;
  this->prev_end_ms_ = end;
  return true;
}

// ---------------------------------------------------------------- Detector

Detector::Detector(const DetectorConfig &config, std::vector<Profile> profiles)
    : config_(config), profiles_(std::move(profiles)), window_(config.frame_size), learner_(config) {
  float s1 = 0.0f;
  float s2 = 0.0f;
  for (size_t i = 0; i < this->window_.size(); i++) {
    const float w = 0.5f - 0.5f * std::cos(2.0f * PI * i / config.frame_size);
    this->window_[i] = static_cast<int16_t>(std::lround(w * 32767.0f));
    const float wq = this->window_[i] / 32768.0f;
    s1 += wq;
    s2 += wq * wq;
  }
  this->min_energy_ = std::pow(10.0f, config.min_level_dbfs / 10.0f) * FULL_SCALE_SQ * s2;
  // A pure tone puts |X|^2 = A^2 s1^2 / 4 into its bin and A^2 s2 / 2 into the
  // frame energy, so power * 2 s2 / (s1^2 energy) is 1 for a pure tone.
  this->tonality_scale_ = config.tonality * s1 * s1 / (2.0f * s2);
  this->noisy_scale_ = NOISY_TONALITY * s1 * s1 / (2.0f * s2);
  this->snr_scale_ = config.min_snr_db > 0.0f ? std::pow(10.0f, config.min_snr_db / 10.0f) : 0.0f;
  const float frames_per_s = static_cast<float>(config.sample_rate) / config.frame_size;
  this->floor_rise_ = std::pow(10.0f, FLOOR_RISE_DB_PER_S / 10.0f / frames_per_s);
  // A pure tone 30 dB below min_level: a floor this low only matters until it rises.
  this->floor_min_ = 1e-3f * (s1 * s1 / (2.0f * s2)) * this->min_energy_;

  this->matchers_.reserve(this->profiles_.size());
  for (const Profile &p : this->profiles_) {
    std::vector<uint8_t> channels;
    channels.reserve(p.notes.size());
    for (const Note &n : p.notes) {
      size_t ch = 0;
      while (ch < this->trackers_.size() && this->trackers_[ch].freq_hz() != n.freq_hz)
        ch++;
      if (ch == this->trackers_.size())
        this->trackers_.emplace_back(n.freq_hz, config.sample_rate);
      channels.push_back(static_cast<uint8_t>(ch));
    }
    this->matchers_.emplace_back(p, std::move(channels));
  }
  this->floors_.assign(this->trackers_.size(), -1.0f);  // -1: no frame seen yet
  this->smoothed_.assign(this->trackers_.size(), 0.0f);
}

void Detector::set_debug_mode(bool on) {
  for (PatternMatcher &m : this->matchers_)
    m.set_ignore_cooldown(on);
}

void Detector::set_learn_mode(bool on) {
  if (on && !this->learn_mode_)
    this->learner_.reset();
  this->learn_mode_ = on;
}

uint32_t Detector::now_ms() const { return this->frame_ms_(this->frame_); }

uint32_t Detector::frame_ms_(uint32_t frame) const { return frames_to_ms(frame, this->config_); }

// Per sample: one Q15 window multiply, a 64-bit energy add, then one Goertzel
// step per channel. About 15 + 10 * channels cycles on the ESP32-C3, so two
// channels at 16 kHz use well under 1% of the 160 MHz core.
void Detector::feed(const int16_t *samples, size_t count) {
  for (size_t i = 0; i < count; i++) {
    const int32_t x = samples[i];
    const int32_t xw = (x * this->window_[this->pos_]) >> 15;
    this->energy_ += xw * xw;  // |xw| <= 32767, so the square fits in int32
    for (ToneTracker &t : this->trackers_)
      t.push(xw);
    if (this->learn_mode_)
      this->learner_.push(xw);
    if (++this->pos_ == this->config_.frame_size)
      this->end_frame_();
  }
}

void Detector::end_frame_() {
  const float energy = static_cast<float>(this->energy_);
  const bool loud = energy >= this->min_energy_;
  const float tonal_power = this->tonality_scale_ * energy;

  for (size_t ch = 0; ch < this->trackers_.size(); ch++) {
    ToneTracker &t = this->trackers_[ch];
    const float power = t.take_power();
    // The noise floor tracks the channel's quietest recent (smoothed) power: a
    // steady hum or a running machine raises it, a beep is too short to.
    float &floor = this->floors_[ch];
    float &smoothed = this->smoothed_[ch];
    const bool clear = this->snr_scale_ > 0.0f && floor >= 0.0f && power >= this->snr_scale_ * floor &&
                       power >= this->noisy_scale_ * energy;
    smoothed = floor < 0.0f ? power : smoothed + (power - smoothed) / FLOOR_SMOOTH_FRAMES;
    floor = floor < 0.0f ? smoothed : std::min(smoothed, floor * this->floor_rise_);
    floor = std::max(floor, this->floor_min_);
    const bool on = loud && (power >= tonal_power || clear);
    ToneGate::Span span;
    if (!t.gate().step(on, this->frame_, this->config_.release_frames, &span))
      continue;
    const ToneEvent ev{static_cast<uint8_t>(ch), this->frame_ms_(span.first_frame), frames_to_ms(span.frames, this->config_)};
    for (size_t m = 0; m < this->matchers_.size(); m++) {
      NearMiss miss{m, 0, {}};
      if (this->matchers_[m].on_tone(ev, &miss) && this->on_detected_)
        this->on_detected_(m);
      if (miss.matched > 0 && this->on_near_miss_)
        this->on_near_miss_(miss);
    }
  }

  uint32_t active = 0;
  for (size_t ch = 0; ch < this->trackers_.size(); ch++) {
    if (this->trackers_[ch].gate().is_on())
      active |= 1u << ch;
  }
  const uint32_t now = this->frame_ms_(this->frame_ + 1);
  for (size_t m = 0; m < this->matchers_.size(); m++) {
    NearMiss miss{m, 0, {}};
    if (this->matchers_[m].expire(now, active, &miss) && this->on_near_miss_)
      this->on_near_miss_(miss);
  }

  if (this->learn_mode_) {
    LearnedTone tone;
    if (this->learner_.end_frame(loud, this->frame_, this->config_, &tone) && this->on_learn_)
      this->on_learn_(tone);
  }

  this->energy_ = 0;
  this->pos_ = 0;
  this->frame_++;
}

// ------------------------------------------------------- learned profiles

namespace {

uint32_t floor_to(float v, uint32_t step) { return v <= 0.0f ? 0 : static_cast<uint32_t>(v / step) * step; }
uint32_t ceil_to(float v, uint32_t step) { return static_cast<uint32_t>(std::ceil(v / step)) * step; }

// Duration window: 0.5x to 2x the measured length, plus two frames of slack
// because detection measures in 16 ms frames. Wide on purpose: how long a
// ringing note stays above the detection threshold depends on the room and
// the distance (one chime's last note lasted 210 ms in a clean recording and
// 370 ms in a room), and the order of the notes is what tells signals apart.
uint32_t window_min(uint32_t ms) { return std::max<uint32_t>(30, floor_to(0.5f * ms - 32.0f, 10)); }
uint32_t window_max(uint32_t ms) { return ceil_to(2.0f * ms + 32.0f, 10); }

}  // namespace

float max_frequency(const DetectorConfig &cfg) { return cfg.sample_rate / 2.0f - cfg.sample_rate / 64.0f; }

float bin_hz(const DetectorConfig &cfg) { return static_cast<float>(cfg.sample_rate) / cfg.frame_size; }

std::vector<LearnedTone> fold_attacks(const std::vector<LearnedTone> &tones, const DetectorConfig &cfg) {
  const uint32_t attack_ms = (LEARN_ATTACK_FRAMES * 1000u * cfg.frame_size) / cfg.sample_rate;
  std::vector<LearnedTone> out;
  for (size_t i = 0; i < tones.size(); i++) {
    const LearnedTone &t = tones[i];
    if (i + 1 < tones.size()) {
      const LearnedTone &n = tones[i + 1];
      bool harmonic = false;
      for (int h = 2; h <= LEARN_MAX_HARMONIC; h++)
        harmonic = harmonic || std::fabs(t.freq_hz - h * n.freq_hz) <= LEARN_MAX_DRIFT * h * n.freq_hz;
      if (harmonic && n.gap_ms <= attack_ms && t.duration_ms < n.duration_ms) {
        // The next note starts here; its gap is this tone's.
        LearnedTone note = n;
        note.duration_ms = n.start_ms + n.duration_ms - t.start_ms;
        note.start_ms = t.start_ms;
        note.gap_ms = t.gap_ms;
        note.level_db = std::max(t.level_db, n.level_db);
        out.push_back(note);
        i++;
        continue;
      }
    }
    out.push_back(t);
  }
  return out;
}

namespace {

using Play = std::vector<LearnedTone>;

// Whether two plays of a signal heard the same notes: same count, each note
// within one bin and within the 0.5x-2x duration window of the other.
bool plays_agree(const Play &a, const Play &b, const DetectorConfig &cfg) {
  if (a.size() != b.size())
    return false;
  for (size_t i = 0; i < a.size(); i++) {
    if (std::fabs(a[i].freq_hz - b[i].freq_hz) >= bin_hz(cfg))
      return false;
    const uint32_t lo = std::min(a[i].duration_ms, b[i].duration_ms);
    const uint32_t hi = std::max(a[i].duration_ms, b[i].duration_ms);
    if (hi > 2 * lo + LEARN_PLAY_SLACK_MS)
      return false;
  }
  return true;
}

// Builds a profile that fits both plays; a and b agree (or are the same play).
std::string build_profile(const Play &a, const Play &b, const Profile &base, const DetectorConfig &cfg, Profile *out) {
  const size_t n = b.size();
  std::vector<float> freq(n);
  for (size_t i = 0; i < n; i++)
    freq[i] = 0.5f * (a[i].freq_hz + b[i].freq_hz);

  // Tones closer than one bin are one channel on the device: give them their
  // mean frequency. Chaining on the previous tone keeps the means of two
  // groups at least one bin apart.
  std::vector<size_t> order(n);
  for (size_t i = 0; i < n; i++)
    order[i] = i;
  std::sort(order.begin(), order.end(), [&freq](size_t x, size_t y) { return freq[x] < freq[y]; });
  std::vector<float> canon(n);
  size_t groups = 0;
  for (size_t i = 0; i < n;) {
    size_t j = i + 1;
    double sum = freq[order[i]];
    while (j < n && freq[order[j]] - freq[order[j - 1]] < bin_hz(cfg))
      sum += freq[order[j++]];
    const float f = std::round(static_cast<float>(sum / (j - i)));
    for (size_t k = i; k < j; k++)
      canon[order[k]] = f;
    groups++;
    i = j;
  }

  Profile p{base.name, {}, base.max_gap_ms, base.cooldown_ms};
  std::vector<uint32_t> lo(n), hi(n);
  uint32_t all_lo = UINT32_MAX;
  uint32_t all_hi = 0;
  uint32_t max_gap = 0;
  for (size_t i = 0; i < n; i++) {
    lo[i] = std::min(window_min(a[i].duration_ms), window_min(b[i].duration_ms));
    hi[i] = std::max(window_max(a[i].duration_ms), window_max(b[i].duration_ms));
    all_lo = std::min(all_lo, lo[i]);
    all_hi = std::max(all_hi, hi[i]);
    if (i > 0)
      max_gap = std::max({max_gap, a[i].gap_ms, b[i].gap_ms});
  }
  for (size_t i = 0; i < n; i++) {
    // One frequency: one window that fits every beep, like the `beeps` shorthand.
    if (groups == 1)
      p.notes.push_back(Note{canon[i], all_lo, all_hi});
    else
      p.notes.push_back(Note{canon[i], lo[i], hi[i]});
  }
  p.max_gap_ms = std::max(base.max_gap_ms, ceil_to(1.5f * max_gap, 100));

  for (const Note &note : p.notes) {
    if (note.freq_hz < MIN_FREQUENCY || note.freq_hz > max_frequency(cfg)) {
      char buf[96];
      std::snprintf(buf, sizeof buf, "a tone at %.0f Hz is outside %.0f-%.0f Hz", note.freq_hz, MIN_FREQUENCY,
                    max_frequency(cfg));
      return buf;
    }
  }
  *out = std::move(p);
  return "";
}

// The profile one play alone would give, for messages.
std::string describe_play(const Play &play, const Profile &base, const DetectorConfig &cfg) {
  Profile p;
  const std::string err = build_profile(play, play, base, cfg, &p);
  return err.empty() ? describe(p) : err;
}

}  // namespace

std::string profile_from_tones(const std::vector<LearnedTone> &tones, const Profile &base, const DetectorConfig &cfg,
                               Profile *out) {
  if (tones.empty())
    return "no tone heard yet";
  std::vector<LearnedTone> merged = fold_attacks(tones, cfg);
  float loudest = merged[0].level_db;
  for (const LearnedTone &t : merged)
    loudest = std::max(loudest, t.level_db);
  std::vector<LearnedTone> kept;
  for (const LearnedTone &t : merged) {
    if (t.level_db >= loudest - LEARN_MAX_LEVEL_DROP_DB) {
      // Gaps between the kept tones, now that faint ones in between are gone.
      LearnedTone k = t;
      if (!kept.empty()) {
        const LearnedTone &p = kept.back();
        const int64_t gap = static_cast<int64_t>(t.start_ms) - (static_cast<int64_t>(p.start_ms) + p.duration_ms);
        k.gap_ms = gap > 0 ? static_cast<uint32_t>(gap) : 0;
      } else {
        k.gap_ms = 0;
      }
      kept.push_back(k);
    }
  }

  // Plays: runs of tones split by pauses longer than base.max_gap_ms.
  std::vector<Play> plays;
  for (const LearnedTone &t : kept) {
    if (plays.empty() || t.gap_ms > base.max_gap_ms)
      plays.emplace_back();
    plays.back().push_back(t);
  }
  const Play &last = plays.back();
  if (last.size() > MAX_LEARNED_NOTES)
    return "the signal has " + std::to_string(last.size()) + " tones, at most " + std::to_string(MAX_LEARNED_NOTES) +
           " fit";
  if (plays.size() < 2)
    return "heard once: " + describe_play(last, base, cfg) + "; play it again";
  // An earlier play must agree with the last one, so one bad hearing cannot
  // become the profile. Any earlier play will do: a key beep between two
  // plays does not spoil them.
  for (size_t i = plays.size() - 1; i-- > 0;) {
    if (plays_agree(plays[i], last, cfg))
      return build_profile(plays[i], last, base, cfg, out);
  }
  return "plays differ: " + describe_play(plays[plays.size() - 2], base, cfg) + " / " + describe_play(last, base, cfg) +
         "; play it again";
}

std::string check_profiles(const std::vector<Profile> &profiles, const DetectorConfig &cfg) {
  std::vector<float> freqs;
  char buf[160];
  for (const Profile &p : profiles) {
    if (p.notes.empty())
      return "profile '" + p.name + "' has no notes";
    for (const Note &n : p.notes) {
      if (n.freq_hz < MIN_FREQUENCY || n.freq_hz > max_frequency(cfg) || n.min_ms > n.max_ms) {
        std::snprintf(buf, sizeof buf, "profile '%s' has a bad note: %.0f Hz, %u-%u ms", p.name.c_str(), n.freq_hz,
                      static_cast<unsigned>(n.min_ms), static_cast<unsigned>(n.max_ms));
        return buf;
      }
      freqs.push_back(n.freq_hz);
    }
  }
  std::sort(freqs.begin(), freqs.end());
  freqs.erase(std::unique(freqs.begin(), freqs.end()), freqs.end());
  if (freqs.size() > MAX_CHANNELS)
    return "more than " + std::to_string(MAX_CHANNELS) + " distinct frequencies";
  for (size_t i = 1; i < freqs.size(); i++) {
    if (freqs[i] - freqs[i - 1] < bin_hz(cfg)) {
      std::snprintf(buf, sizeof buf, "%.0f Hz and %.0f Hz are closer than one bin (%.1f Hz)", freqs[i - 1], freqs[i],
                    bin_hz(cfg));
      return buf;
    }
  }
  return "";
}

std::string describe(const Profile &profile) {
  char buf[48];
  if (profile.notes.empty())
    return "no notes";
  bool one_freq = true;
  uint32_t lo = UINT32_MAX;
  uint32_t hi = 0;
  for (const Note &n : profile.notes) {
    one_freq = one_freq && n.freq_hz == profile.notes[0].freq_hz;
    lo = std::min(lo, n.min_ms);
    hi = std::max(hi, n.max_ms);
  }
  if (one_freq) {
    std::snprintf(buf, sizeof buf, "%u x %.0f Hz, %u-%u ms", static_cast<unsigned>(profile.notes.size()),
                  profile.notes[0].freq_hz, static_cast<unsigned>(lo), static_cast<unsigned>(hi));
    return buf;
  }
  std::string s = std::to_string(profile.notes.size()) + " notes:";
  for (const Note &n : profile.notes) {
    std::snprintf(buf, sizeof buf, " %.0f", n.freq_hz);
    s += buf;
  }
  return s + " Hz";
}

}  // namespace beep
