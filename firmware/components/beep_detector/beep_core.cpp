#include "beep_core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace beep {

namespace {

constexpr float PI = 3.14159265358979f;
constexpr float FULL_SCALE_SQ = 32768.0f * 32768.0f;

// Learn mode accepts a frame as tonal when the zero-crossing intervals vary by
// less than this (squared coefficient of variation). A 7 kHz tone at 16 kHz
// gives ~0.04 from integer rounding; white noise gives ~0.3 and more.
constexpr float LEARN_MAX_CV2 = 0.05f;
// A tonal frame further than this from the running estimate starts a new tone.
constexpr float LEARN_MAX_DRIFT = 0.03f;
constexpr uint32_t LEARN_MIN_FRAMES = 2;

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

bool PatternMatcher::on_tone(const ToneEvent &ev) {
  if ((this->channel_mask_ & (1u << ev.channel)) == 0)
    return false;  // another machine's frequency: leave a match in progress alone

  switch (this->state_) {
    case State::Cooldown:
      if (static_cast<int32_t>(ev.start_ms - this->fired_ms_) < static_cast<int32_t>(this->profile_->cooldown_ms))
        return false;
      this->state_ = State::Idle;
      return this->start_(ev);
    case State::Idle:
      return this->start_(ev);
    case State::InProgress: {
      const int32_t gap = static_cast<int32_t>(ev.start_ms - this->last_end_ms_);
      if (gap > static_cast<int32_t>(this->profile_->max_gap_ms) || !this->matches_(this->next_note_, ev)) {
        this->state_ = State::Idle;
        return this->start_(ev);
      }
      return this->advance_(ev);
    }
  }
  return false;
}

bool PatternMatcher::matches_(size_t note, const ToneEvent &ev) const {
  const Note &n = this->profile_->notes[note];
  return ev.channel == this->note_channels_[note] && ev.duration_ms >= n.min_ms && ev.duration_ms <= n.max_ms;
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

// ----------------------------------------------------- ZeroCrossingLearner

void ZeroCrossingLearner::reset() { *this = ZeroCrossingLearner{}; }

bool ZeroCrossingLearner::end_frame(bool loud, float rms, uint32_t frame, const DetectorConfig &cfg,
                                    LearnedTone *out) {
  bool tonal = false;
  float freq = 0.0f;
  if (loud && this->n_ >= 2) {
    const float mean = static_cast<float>(this->sum_) / this->n_;
    const float var = static_cast<float>(this->sum_sq_) / this->n_ - mean * mean;
    tonal = var < LEARN_MAX_CV2 * mean * mean;
    freq = cfg.sample_rate / mean;
  }

  bool reported = false;
  ToneGate::Span span;
  if (tonal && this->gate_.is_on() && this->tone_sum_ > 0) {
    const float tone_freq = static_cast<float>(cfg.sample_rate) * this->tone_n_ / this->tone_sum_;
    if (std::fabs(freq - tone_freq) > LEARN_MAX_DRIFT * tone_freq && this->gate_.close(&span))
      reported = this->finish_(span, cfg, out);
  }
  if (this->gate_.step(tonal, frame, cfg.release_frames, &span))
    reported = this->finish_(span, cfg, out);
  if (tonal) {
    if (this->tone_n_ == 0)
      this->tone_first_cross_ = this->frame_first_cross_;
    this->tone_last_cross_ = this->last_cross_;
    this->tone_n_ += this->n_;
    this->tone_sum_ += this->sum_;
  }

  // Set up the next frame. Without sound the last crossing is stale.
  this->dc_ = static_cast<int32_t>(this->sum_x_ / cfg.frame_size);
  this->hysteresis_ = static_cast<int32_t>(rms * 0.25f);
  if (!loud)
    this->have_last_ = false;
  this->sum_x_ = 0;
  this->n_ = 0;
  this->sum_ = 0;
  this->sum_sq_ = 0;
  return reported;
}

bool ZeroCrossingLearner::finish_(const ToneGate::Span &span, const DetectorConfig &cfg, LearnedTone *out) {
  const uint64_t n = this->tone_n_;
  const uint64_t sum = this->tone_sum_;
  this->tone_n_ = 0;
  this->tone_sum_ = 0;
  if (span.frames < LEARN_MIN_FRAMES || sum == 0)
    return false;

  // The crossings span the tone minus one period; add it back.
  const uint32_t period = static_cast<uint32_t>(sum / n);
  const uint32_t first = this->tone_first_cross_;
  const uint32_t end = this->tone_last_cross_ + period;
  const auto to_ms = [&cfg](uint32_t samples) {
    return static_cast<uint32_t>(static_cast<uint64_t>(samples) * 1000u / cfg.sample_rate);
  };
  out->freq_hz = static_cast<float>(static_cast<double>(cfg.sample_rate) * n / sum);
  out->start_ms = frames_to_ms(span.first_frame, cfg);
  out->duration_ms = to_ms(end - first);
  // Back-to-back notes can overlap the previous end by part of a period:
  // that is no gap, not a wrapped-around huge one.
  const int32_t gap = static_cast<int32_t>(first - this->prev_end_sample_);
  out->gap_ms = this->have_prev_end_ && gap > 0 ? to_ms(static_cast<uint32_t>(gap)) : 0;
  this->have_prev_end_ = true;
  this->prev_end_sample_ = end;
  return true;
}

// ---------------------------------------------------------------- Detector

Detector::Detector(const DetectorConfig &config, std::vector<Profile> profiles)
    : config_(config), profiles_(std::move(profiles)), window_(config.frame_size) {
  float s1 = 0.0f;
  float s2 = 0.0f;
  for (size_t i = 0; i < this->window_.size(); i++) {
    const float w = 0.5f - 0.5f * std::cos(2.0f * PI * i / config.frame_size);
    this->window_[i] = static_cast<int16_t>(std::lround(w * 32767.0f));
    const float wq = this->window_[i] / 32768.0f;
    s1 += wq;
    s2 += wq * wq;
  }
  this->window_power_ = s2;
  this->min_energy_ = std::pow(10.0f, config.min_level_dbfs / 10.0f) * FULL_SCALE_SQ * s2;
  // A pure tone puts |X|^2 = A^2 s1^2 / 4 into its bin and A^2 s2 / 2 into the
  // frame energy, so power * 2 s2 / (s1^2 energy) is 1 for a pure tone.
  this->tonality_scale_ = config.tonality * s1 * s1 / (2.0f * s2);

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
      this->learner_.push(x, this->sample_index_);
    this->sample_index_++;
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
    const bool on = t.take_power() >= tonal_power && loud;
    ToneGate::Span span;
    if (!t.gate().step(on, this->frame_, this->config_.release_frames, &span))
      continue;
    const ToneEvent ev{static_cast<uint8_t>(ch), this->frame_ms_(span.first_frame), frames_to_ms(span.frames, this->config_)};
    for (size_t m = 0; m < this->matchers_.size(); m++) {
      if (this->matchers_[m].on_tone(ev) && this->on_detected_)
        this->on_detected_(m);
    }
  }

  if (this->learn_mode_) {
    LearnedTone tone;
    const float rms = std::sqrt(energy / this->window_power_);
    if (this->learner_.end_frame(loud, rms, this->frame_, this->config_, &tone) && this->on_learn_)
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

// Duration window: 0.7x to 1.3x the measured length, plus two frames of slack
// because detection measures in 16 ms frames.
uint32_t window_min(uint32_t ms) { return std::max<uint32_t>(30, floor_to(0.7f * ms - 32.0f, 10)); }
uint32_t window_max(uint32_t ms) { return ceil_to(1.3f * ms + 32.0f, 10); }

}  // namespace

float max_frequency(const DetectorConfig &cfg) { return cfg.sample_rate / 2.0f - cfg.sample_rate / 64.0f; }

float bin_hz(const DetectorConfig &cfg) { return static_cast<float>(cfg.sample_rate) / cfg.frame_size; }

std::string profile_from_tones(const std::vector<LearnedTone> &tones, const Profile &base, const DetectorConfig &cfg,
                               Profile *out) {
  if (tones.empty())
    return "no tone heard yet";
  size_t first = tones.size() - 1;
  while (first > 0 && tones[first].gap_ms <= base.max_gap_ms)
    first--;
  const std::vector<LearnedTone> signal(tones.begin() + first, tones.end());
  if (signal.size() > MAX_LEARNED_NOTES)
    return "the signal has " + std::to_string(signal.size()) + " tones, at most " +
           std::to_string(MAX_LEARNED_NOTES) + " fit";

  // Tones closer than one bin are one channel on the device: give them their
  // mean frequency. Chaining on the previous tone keeps the means of two
  // groups at least one bin apart.
  std::vector<size_t> order(signal.size());
  for (size_t i = 0; i < order.size(); i++)
    order[i] = i;
  std::sort(order.begin(), order.end(),
            [&signal](size_t a, size_t b) { return signal[a].freq_hz < signal[b].freq_hz; });
  std::vector<float> canon(signal.size());
  size_t groups = 0;
  for (size_t i = 0; i < order.size();) {
    size_t j = i + 1;
    double sum = signal[order[i]].freq_hz;
    while (j < order.size() && signal[order[j]].freq_hz - signal[order[j - 1]].freq_hz < bin_hz(cfg))
      sum += signal[order[j++]].freq_hz;
    const float f = std::round(static_cast<float>(sum / (j - i)));
    for (size_t k = i; k < j; k++)
      canon[order[k]] = f;
    groups++;
    i = j;
  }

  Profile p{base.name, {}, base.max_gap_ms, base.cooldown_ms};
  uint32_t lo = UINT32_MAX;
  uint32_t hi = 0;
  uint32_t max_gap = 0;
  for (size_t i = 0; i < signal.size(); i++) {
    lo = std::min(lo, window_min(signal[i].duration_ms));
    hi = std::max(hi, window_max(signal[i].duration_ms));
    if (i > 0)
      max_gap = std::max(max_gap, signal[i].gap_ms);
  }
  for (size_t i = 0; i < signal.size(); i++) {
    // One frequency: one window that fits every beep, like the `beeps` shorthand.
    if (groups == 1)
      p.notes.push_back(Note{canon[i], lo, hi});
    else
      p.notes.push_back(Note{canon[i], window_min(signal[i].duration_ms), window_max(signal[i].duration_ms)});
  }
  p.max_gap_ms = std::max(base.max_gap_ms, ceil_to(1.5f * max_gap, 100));

  for (const Note &n : p.notes) {
    if (n.freq_hz < MIN_FREQUENCY || n.freq_hz > max_frequency(cfg)) {
      char buf[96];
      std::snprintf(buf, sizeof buf, "a tone at %.0f Hz is outside %.0f-%.0f Hz", n.freq_hz, MIN_FREQUENCY,
                    max_frequency(cfg));
      return buf;
    }
  }
  *out = std::move(p);
  return "";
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
