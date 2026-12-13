// Host tests for beep_core. Every test drives the public Detector API with
// synthesized 16 kHz audio and checks which profiles fired. The last tests
// use phone recordings of real machines from tests/recordings.

#include "beep_core.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <random>
#include <string>
#include <vector>

namespace {

constexpr double FS = 16000.0;
constexpr double PI = 3.14159265358979323846;
constexpr uint32_t FRAME_MS = 16;  // 256 samples at 16 kHz

int g_failures = 0;
const char *g_test = "";

#define CHECK(cond)                                                             \
  do {                                                                          \
    if (!(cond)) {                                                              \
      std::printf("  FAIL %s: %s (line %d)\n", g_test, #cond, __LINE__);        \
      g_failures++;                                                             \
    }                                                                           \
  } while (0)

// Audio built segment by segment in float, full scale = 1.0.
struct Audio {
  std::vector<float> x;

  Audio &tone(double hz, uint32_t ms, double amp = 0.1) {
    const size_t n = static_cast<size_t>(ms * FS / 1000.0);
    for (size_t i = 0; i < n; i++)
      x.push_back(static_cast<float>(amp * std::sin(2.0 * PI * hz * i / FS)));
    return *this;
  }
  Audio &silence(uint32_t ms) {
    x.resize(x.size() + static_cast<size_t>(ms * FS / 1000.0), 0.0f);
    return *this;
  }
  Audio &beeps(double hz, int count, uint32_t on_ms, uint32_t off_ms) {
    for (int i = 0; i < count; i++)
      tone(hz, on_ms).silence(off_ms);
    return *this;
  }
  Audio &add_white_noise(double rms, uint32_t seed) {
    std::mt19937 rng(seed);
    std::normal_distribution<float> n(0.0f, static_cast<float>(rms));
    for (float &v : x)
      v += n(rng);
    return *this;
  }
  std::vector<int16_t> pcm() const {
    std::vector<int16_t> out(x.size());
    for (size_t i = 0; i < x.size(); i++) {
      const double v = std::max(-1.0, std::min(1.0, static_cast<double>(x[i])));
      out[i] = static_cast<int16_t>(std::lround(v * 32767.0));
    }
    return out;
  }
};

beep::Profile beeps_profile(const char *name, float hz, int count, uint32_t min_ms, uint32_t max_ms,
                            uint32_t cooldown_ms = 600000) {
  beep::Profile p{name, {}, 1500, cooldown_ms};
  for (int i = 0; i < count; i++)
    p.notes.push_back({hz, min_ms, max_ms});
  return p;
}

struct Result {
  std::vector<size_t> fired;
  std::vector<beep::LearnedTone> learned;
  std::vector<beep::NearMiss> misses;
};

Result run(std::vector<beep::Profile> profiles, const Audio &audio, bool learn = false,
           const beep::DetectorConfig &cfg = beep::DetectorConfig{}) {
  beep::Detector det(cfg, std::move(profiles));
  Result r;
  det.on_detected([&](size_t i) { r.fired.push_back(i); });
  det.on_learn([&](const beep::LearnedTone &t) { r.learned.push_back(t); });
  det.on_near_miss([&](const beep::NearMiss &m) { r.misses.push_back(m); });
  det.set_learn_mode(learn);
  const std::vector<int16_t> pcm = audio.pcm();
  // Odd chunk size so frames straddle feed() calls.
  for (size_t i = 0; i < pcm.size(); i += 333)
    det.feed(pcm.data() + i, std::min<size_t>(333, pcm.size() - i));
  return r;
}

using Fired = std::vector<size_t>;

void three_beeps_detected_once() {
  Audio a;
  a.silence(500).beeps(2700, 3, 300, 300).silence(2000);
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, a).fired == Fired{0});
}

void other_frequency_not_detected() {
  Audio a;
  a.silence(500).beeps(3200, 3, 300, 300).silence(2000);
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, a).fired.empty());
}

void interleaved_profiles_each_fire_once() {
  Audio a;
  a.silence(500);
  for (int i = 0; i < 3; i++)
    a.tone(2700, 300).silence(150).tone(4000, 200).silence(150);
  a.silence(2000);
  const Result r = run({beeps_profile("Washer", 2700, 3, 200, 500), beeps_profile("Dryer", 4000, 3, 100, 300)}, a);
  CHECK((r.fired == Fired{0, 1}));
}

void beeps_in_noise_at_0db_snr_detected() {
  Audio a;
  a.silence(500).beeps(2700, 3, 300, 300).silence(2000);
  const double tone_rms = 0.1 / std::sqrt(2.0);
  a.add_white_noise(tone_rms, 1);
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, a).fired == Fired{0});
}

beep::DetectorConfig snr10() {
  beep::DetectorConfig c;
  c.min_snr_db = 10.0f;
  return c;
}

// A running machine 6 dB louder than the beep: the tone holds about 20% of each
// frame, under `tonality`, but stands well above its channel's noise floor.
void beeps_under_louder_noise_detected() {
  const double tone_rms = 0.1 / std::sqrt(2.0);
  for (uint32_t seed = 1; seed <= 5; seed++) {
    Audio a;
    a.silence(3000).beeps(2700, 3, 300, 300).silence(2000);
    a.add_white_noise(tone_rms * 2.0, seed);
    CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, a, false, snr10()).fired == Fired{0});
    CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, a).fired.empty());  // off by default
  }
}

// RBJ band-pass biquad, in place.
void bandpass(std::vector<float> &x, double f0, double q) {
  const double w = 2.0 * PI * f0 / FS;
  const double alpha = std::sin(w) / (2.0 * q);
  const double a0 = 1.0 + alpha;
  const double b0 = alpha / a0, b2 = -alpha / a0, a1 = -2.0 * std::cos(w) / a0, a2 = (1.0 - alpha) / a0;
  double x1 = 0.0, x2 = 0.0, y1 = 0.0, y2 = 0.0;
  for (float &v : x) {
    const double y = b0 * v + b2 * x2 - a1 * y1 - a2 * y2;
    x2 = x1;
    x1 = v;
    y2 = y1;
    y1 = y;
    v = static_cast<float>(y);
  }
}

// Loud noise right where the machines beep, the worst case for the noise
// floor path; a steady whine at the beep frequency with 5 dB swells; and
// bursts of loud noise. None of them is a beep.
void loud_noise_near_the_beeps_never_detected() {
  const beep::Profile washer{"Washer", {{1857, 80, 540}, {2569, 70, 510}}, 1500, 0};
  const beep::Profile dryer = beeps_profile("Dryer", 2395, 3, 470, 2110, 0);
  for (uint32_t seed = 1; seed <= 3; seed++) {
    Audio band;
    band.silence(60000).add_white_noise(0.3, seed);
    bandpass(band.x, 2200, 2.0);
    CHECK(run({washer, dryer}, band, false, snr10()).fired.empty());
  }

  const size_t fs = static_cast<size_t>(FS);
  Audio hum;
  hum.tone(2700, 20000, 0.02).add_white_noise(0.05, 4);
  for (size_t start = 4 * fs; start + fs < hum.x.size(); start += 2 * fs) {
    for (size_t i = 0; i < fs / 4; i++)
      hum.x[start + i] *= 1.8f;  // 250 ms swell, 5 dB
  }
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, hum, false, snr10()).fired.empty());

  Audio bursts;
  bursts.silence(4500);
  std::mt19937 rng(5);
  std::normal_distribution<float> n(0.0f, 0.3f);
  for (size_t start = fs / 2; start + fs / 2 < bursts.x.size(); start += 6 * fs / 10) {
    for (size_t i = 0; i < 3 * fs / 10; i++)
      bursts.x[start + i] += n(rng);  // 300 ms of loud noise, 300 ms apart
  }
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, bursts, false, snr10()).fired.empty());
}

void noise_and_drum_never_detected() {
  Audio a;
  a.silence(60000).add_white_noise(0.05, 2);
  // Drum: a 250 ms thump of low-passed loud noise every 1.3 s.
  std::mt19937 rng(3);
  std::normal_distribution<float> n(0.0f, 0.3f);
  const size_t period = static_cast<size_t>(1.3 * FS);
  const size_t len = static_cast<size_t>(0.25 * FS);
  float lp = 0.0f;
  for (size_t start = 0; start + len < a.x.size(); start += period) {
    for (size_t i = 0; i < len; i++) {
      lp += 0.2f * (n(rng) - lp);
      a.x[start + i] += lp * 2.0f + n(rng) * 0.3f;
    }
  }
  const Result r = run({beeps_profile("Washer", 2700, 3, 200, 500), beeps_profile("Single", 4000, 1, 50, 2000)}, a,
                       /*learn=*/true);
  CHECK(r.fired.empty());
  CHECK(r.learned.empty());
}

void too_short_and_too_long_rejected() {
  Audio short_beeps;
  short_beeps.silence(500).beeps(2700, 3, 100, 300).silence(2000);
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, short_beeps).fired.empty());

  Audio long_beeps;
  long_beeps.silence(500).beeps(2700, 3, 800, 300).silence(2000);
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, long_beeps).fired.empty());
}

// A chime's last note rings out for as long as the room lets it: on the real
// machine it outlasts the window learned from a phone playing a recording.
// So the last note of a multi-note profile has no upper limit. A one-note
// profile keeps its limit, or any long tone would fire it.
void last_note_may_ring_on() {
  beep::Profile p{"Washer", {{1857, 80, 540}, {2569, 70, 510}}, 1500, 600000};
  Audio a;
  a.silence(500).tone(1857, 230).silence(60).tone(2569, 1500).silence(2000);
  CHECK(run({p}, a).fired == Fired{0});

  Audio first_long;  // the first note keeps its limit
  first_long.silence(500).tone(1857, 900).silence(60).tone(2569, 200).silence(2000);
  CHECK(run({p}, first_long).fired.empty());

  Audio lone;
  lone.silence(500).tone(2569, 1500).silence(2000);
  CHECK(run({beeps_profile("Single", 2569, 1, 70, 510)}, lone).fired.empty());
}

// Debug mode skips the cooldown, so the same signal can be tested again and again.
void debug_mode_repeats_detection() {
  Audio a;
  a.silence(500).beeps(2700, 3, 300, 300).silence(2000).beeps(2700, 3, 300, 300).silence(2000);
  const std::vector<beep::Profile> profiles{beeps_profile("Washer", 2700, 3, 200, 500)};
  CHECK(run(profiles, a).fired == Fired{0});

  beep::Detector det(beep::DetectorConfig{}, profiles);
  Fired fired;
  det.on_detected([&](size_t i) { fired.push_back(i); });
  det.set_debug_mode(true);
  const std::vector<int16_t> pcm = a.pcm();
  det.feed(pcm.data(), pcm.size());
  CHECK((fired == Fired{0, 0}));
}

#ifndef RECORDINGS_DIR
#define RECORDINGS_DIR "tests/recordings"
#endif

// A 16 kHz mono 16-bit WAV file, scaled by gain_db. Empty if it cannot be read.
std::vector<int16_t> load_wav(const char *name, double gain_db = 0.0) {
  const std::string path = std::string(RECORDINGS_DIR) + "/" + name;
  std::vector<int16_t> out;
  FILE *f = std::fopen(path.c_str(), "rb");
  if (f == nullptr)
    return out;
  char riff[12];
  if (std::fread(riff, 1, 12, f) == 12 && std::memcmp(riff, "RIFF", 4) == 0) {
    char id[4];
    uint32_t size = 0;
    while (std::fread(id, 1, 4, f) == 4 && std::fread(&size, 4, 1, f) == 1) {
      if (std::memcmp(id, "data", 4) != 0) {
        std::fseek(f, static_cast<long>(size + (size & 1)), SEEK_CUR);
        continue;
      }
      out.resize(size / 2);
      out.resize(std::fread(out.data(), 2, out.size(), f));
      break;
    }
  }
  std::fclose(f);
  const double g = std::pow(10.0, gain_db / 20.0);
  for (int16_t &x : out)
    x = static_cast<int16_t>(std::max(-32768.0, std::min(32767.0, std::round(x * g))));
  return out;
}

Fired run_pcm(const std::vector<beep::Profile> &profiles, const std::vector<int16_t> &pcm, bool debug) {
  beep::Detector det(beep::DetectorConfig{}, profiles);
  Fired fired;
  det.on_detected([&](size_t i) { fired.push_back(i); });
  det.set_debug_mode(debug);
  for (size_t i = 0; i < pcm.size(); i += 333)
    det.feed(pcm.data() + i, std::min<size_t>(333, pcm.size() - i));
  return fired;
}

// The profiles the prototype learned from these recordings, played from a phone.
const std::vector<beep::Profile> &recorded_profiles() {
  static const std::vector<beep::Profile> p{
      {"Washer", {{1857, 80, 540}, {2569, 70, 510}}, 1500, 600000},
      {"Dryer", {{2395, 470, 2110}, {2395, 470, 2110}, {2395, 470, 2110}}, 1500, 600000},
  };
  return p;
}

// Bosch WGB256A9NL washer: ding-dong, played twice. Louder means the dong
// rings on longer, as it does on the real machine heard close up.
void recorded_washer_detected() {
  for (double gain : {-20.0, 0.0, 10.0, 20.0, 30.0}) {
    const std::vector<int16_t> pcm = load_wav("washer-bosch-wgb256a9nl.wav", gain);
    CHECK(!pcm.empty());
    const Fired fired = run_pcm(recorded_profiles(), pcm, /*debug=*/true);
    if (fired != Fired{0, 0})
      std::printf("  washer at %+.0f dB fired %zu time(s)\n", gain, fired.size());
    CHECK((fired == Fired{0, 0}));
  }
}

// Bosch WTR85V00 dryer: three long beeps.
void recorded_dryer_detected() {
  for (double gain : {-20.0, 0.0, 20.0}) {
    const std::vector<int16_t> pcm = load_wav("dryer-bosch-wtr85v00.wav", gain);
    CHECK(!pcm.empty());
    CHECK((run_pcm(recorded_profiles(), pcm, /*debug=*/true) == Fired{1}));
  }
}

// Learn mode on the recordings gives the profiles above.
void recordings_learned() {
  const beep::DetectorConfig cfg;
  const beep::Profile base{"Machine", {{1000, 10, 20}}, 1500, 600000};
  auto learn = [&](std::vector<int16_t> pcm, bool twice) {
    if (twice) {
      std::vector<int16_t> gap(16000, 0);
      const std::vector<int16_t> once = pcm;
      pcm.insert(pcm.end(), gap.begin(), gap.end());
      pcm.insert(pcm.end(), once.begin(), once.end());
    }
    beep::Detector det(cfg, {base});
    std::vector<beep::LearnedTone> heard;
    det.on_learn([&](const beep::LearnedTone &t) { heard.push_back(t); });
    det.set_learn_mode(true);
    det.feed(pcm.data(), pcm.size());
    beep::Profile p = base;
    const std::string err = beep::profile_from_tones(heard, base, cfg, &p);
    if (!err.empty())
      std::printf("  %s\n", err.c_str());
    CHECK(err.empty());
    return p;
  };

  const beep::Profile washer = learn(load_wav("washer-bosch-wgb256a9nl.wav"), false);  // plays twice already
  CHECK(washer.notes.size() == 2);
  if (washer.notes.size() == 2) {
    CHECK(std::fabs(washer.notes[0].freq_hz - 1857.0f) <= 20.0f);
    CHECK(std::fabs(washer.notes[1].freq_hz - 2568.0f) <= 20.0f);
  }
  const beep::Profile dryer = learn(load_wav("dryer-bosch-wtr85v00.wav"), true);
  CHECK(dryer.notes.size() == 3);
  for (const beep::Note &n : dryer.notes)
    CHECK(std::fabs(n.freq_hz - 2395.0f) <= 20.0f);

  // Each learned profile hears its own machine and not the other one.
  const std::vector<beep::Profile> both{washer, dryer};
  CHECK((run_pcm(both, load_wav("washer-bosch-wgb256a9nl.wav"), true) == Fired{0, 0}));
  CHECK((run_pcm(both, load_wav("dryer-bosch-wtr85v00.wav"), true) == Fired{1}));
}

// A short echo of a beep, heard when the device is close to the machine,
// must not break the match in progress.
void short_echo_ignored() {
  Audio a;
  a.silence(500).tone(2700, 300).silence(120).tone(2700, 40).silence(140)
      .tone(2700, 300).silence(120).tone(2700, 40).silence(140).tone(2700, 300).silence(2000);
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, a).fired == Fired{0});
}

void near_miss_reported() {
  const beep::Profile melody{"Melody", {{2000, 150, 350}, {2500, 150, 350}, {3000, 300, 500}}, 1500, 600000};
  const beep::Profile washer = beeps_profile("Washer", 2700, 3, 200, 500);

  // Two of three beeps, then nothing: overdue once max_gap has passed.
  Audio two;
  two.silence(500).beeps(2700, 2, 300, 300).silence(3000);
  Result r = run({washer}, two);
  CHECK(r.fired.empty());
  CHECK(r.misses.size() == 1);
  CHECK(r.misses[0].profile == 0 && r.misses[0].matched == 2);
  CHECK(r.misses[0].reason == "note 3 of 3 did not come within 1500 ms");

  // A middle note too long.
  Audio long_note;
  long_note.silence(500).tone(2000, 250).silence(100).tone(2500, 700).silence(100).tone(3000, 400).silence(3000);
  r = run({melody}, long_note);
  CHECK(r.fired.empty());
  CHECK(r.misses.size() == 1);
  CHECK(r.misses[0].matched == 1);
  CHECK(r.misses[0].reason.rfind("note 2 of 3 lasted ", 0) == 0);
  CHECK(r.misses[0].reason.find("expected 150-350 ms") != std::string::npos);

  // The wrong note.
  Audio wrong;
  wrong.silence(500).tone(2000, 250).silence(100).tone(3000, 400).silence(3000);
  r = run({melody}, wrong);
  CHECK(r.misses.size() == 1);
  CHECK(r.misses[0].reason == "note 2 of 3 was 3000 Hz, expected 2500 Hz");

  // A full signal is no near miss, and neither is a lone tone that matches nothing.
  Audio full;
  full.silence(500).beeps(2700, 3, 300, 300).silence(3000).tone(2700, 1500).silence(3000);
  r = run({washer}, full);
  CHECK(r.fired == Fired{0});
  CHECK(r.misses.empty());
}

void gap_longer_than_max_gap_resets() {
  Audio spread;
  spread.silence(500).beeps(2700, 3, 300, 2000).silence(2000);
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, spread).fired.empty());

  // Two beeps, a long pause, then the full pattern: the first two are dropped.
  Audio restart;
  restart.silence(500).beeps(2700, 2, 300, 300).silence(3000).beeps(2700, 3, 300, 300).silence(2000);
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500)}, restart).fired == Fired{0});
}

void melody_detected_in_order_only() {
  beep::Profile melody{"Melody", {{2000, 150, 350}, {2500, 150, 350}, {3000, 300, 500}}, 1500, 600000};

  Audio in_order;
  in_order.silence(500).tone(2000, 250).silence(100).tone(2500, 250).silence(100).tone(3000, 400).silence(2000);
  CHECK(run({melody}, in_order).fired == Fired{0});

  Audio shuffled;
  shuffled.silence(500).tone(2500, 250).silence(100).tone(3000, 400).silence(100).tone(2000, 250).silence(2000);
  CHECK(run({melody}, shuffled).fired.empty());
}

void cooldown_suppresses_then_expires() {
  Audio a;
  a.silence(500).beeps(2700, 3, 300, 300);
  a.silence(10000).beeps(2700, 3, 300, 300);  // inside the 60 s cooldown
  CHECK(run({beeps_profile("Washer", 2700, 3, 200, 500, 60000)}, a).fired == Fired{0});

  a.silence(60000).beeps(2700, 3, 300, 300).silence(2000);  // after it
  CHECK((run({beeps_profile("Washer", 2700, 3, 200, 500, 60000)}, a).fired == Fired{0, 0}));
}

void learn_mode_reports_frequency_and_timing() {
  Audio a;
  a.silence(500).tone(2734, 412).silence(588).tone(2734, 412).silence(1000);
  const Result r = run({}, a, /*learn=*/true);
  CHECK(r.learned.size() == 2);
  for (const beep::LearnedTone &t : r.learned) {
    CHECK(std::fabs(t.freq_hz - 2734.0f) <= 0.03f * 2734.0f);
    CHECK(std::abs(static_cast<int>(t.duration_ms) - 412) <= static_cast<int>(FRAME_MS));
  }
  if (r.learned.size() == 2) {
    CHECK(r.learned[0].gap_ms == 0);
    CHECK(std::abs(static_cast<int>(r.learned[1].gap_ms) - 588) <= static_cast<int>(2 * FRAME_MS));
    std::printf("  learn: tone %.0f Hz, %u ms, gap %u ms\n", r.learned[1].freq_hz,
                static_cast<unsigned>(r.learned[1].duration_ms), static_cast<unsigned>(r.learned[1].gap_ms));
  }

  // Off by default: the same audio logs nothing.
  CHECK(run({}, a).learned.empty());
}

void learn_mode_splits_back_to_back_notes() {
  Audio a;
  a.silence(500).tone(2000, 300).tone(3000, 300).silence(1000);
  const Result r = run({}, a, /*learn=*/true);
  CHECK(r.learned.size() == 2);
  if (r.learned.size() == 2) {
    CHECK(std::fabs(r.learned[0].freq_hz - 2000.0f) <= 60.0f);
    CHECK(std::fabs(r.learned[1].freq_hz - 3000.0f) <= 90.0f);
  }
}

// The last signal becomes the profile; a stray button beep before a long
// pause is left out. The learned profile then detects the same audio.
// Learn mode needs two plays of a signal that agree: play `a` twice.
std::vector<beep::LearnedTone> learn_twice(const Audio &a) {
  Audio both = a;
  both.x.insert(both.x.end(), a.x.begin(), a.x.end());
  return run({}, both, /*learn=*/true).learned;
}

void learned_beeps_profile_detects_signal() {
  Audio a;
  a.silence(500).tone(3500, 120).silence(3000).beeps(2700, 3, 300, 300).silence(2000);
  beep::Profile p;
  const std::string err = beep::profile_from_tones(learn_twice(a), beeps_profile("Washer", 1000, 1, 10, 20, 1000), beep::DetectorConfig{}, &p);
  CHECK(err.empty());
  CHECK(p.name == "Washer");
  CHECK(p.cooldown_ms == 1000);
  CHECK(p.notes.size() == 3);
  for (const beep::Note &n : p.notes) {
    CHECK(std::fabs(n.freq_hz - 2700.0f) <= 40.0f);
    CHECK(n.freq_hz == p.notes[0].freq_hz && n.min_ms == p.notes[0].min_ms && n.max_ms == p.notes[0].max_ms);
    CHECK(n.min_ms <= 150 && n.max_ms >= 600 && n.max_ms <= 700);
  }
  CHECK(p.max_gap_ms == 1500);
  CHECK(beep::describe(p).rfind("3 x 27", 0) == 0);
  CHECK(run({p}, a).fired == Fired{0});
  // The stray beep alone does not match it.
  Audio stray;
  stray.silence(500).tone(3500, 120).silence(2000);
  CHECK(run({p}, stray).fired.empty());
}

void learned_melody_profile_keeps_order() {
  Audio a;
  a.silence(500).tone(2093, 200).silence(150).tone(2637, 200).silence(150).tone(3136, 400).silence(2000);
  beep::Profile p;
  CHECK(beep::profile_from_tones(learn_twice(a), beeps_profile("Dryer", 1000, 1, 10, 20), beep::DetectorConfig{}, &p).empty());
  CHECK(p.notes.size() == 3);
  if (p.notes.size() == 3) {
    CHECK(std::fabs(p.notes[0].freq_hz - 2093.0f) <= 40.0f);
    CHECK(std::fabs(p.notes[1].freq_hz - 2637.0f) <= 40.0f);
    CHECK(std::fabs(p.notes[2].freq_hz - 3136.0f) <= 50.0f);
    CHECK(p.notes[2].min_ms > p.notes[0].min_ms && p.notes[2].max_ms > p.notes[0].max_ms);  // own window per note
  }
  CHECK(beep::describe(p).rfind("3 notes: ", 0) == 0);
  CHECK(run({p}, a).fired == Fired{0});
  Audio reversed;
  reversed.silence(500).tone(3136, 400).silence(150).tone(2637, 200).silence(150).tone(2093, 200).silence(2000);
  CHECK(run({p}, reversed).fired.empty());
}

// Three tones with no pause between them, like a chime: learn mode splits
// them by frequency, and the learned profile detects the chime and nothing
// else. Note lengths vary between machines, so try short and long ones.
void learned_gapless_chime_detected() {
  for (const uint32_t ms : {120u, 250u, 500u}) {
    Audio a;
    a.silence(500).tone(2093, ms).tone(2637, ms).tone(3136, ms).silence(2000);
    const Result r = run({}, a, /*learn=*/true);
    CHECK(r.learned.size() == 3);
    beep::Profile p;
    CHECK(beep::profile_from_tones(learn_twice(a), beeps_profile("Washer", 1000, 1, 10, 20), beep::DetectorConfig{}, &p).empty());
    CHECK(p.notes.size() == 3);
    CHECK(run({p}, a).fired == Fired{0});
    // The same chime in noise, and twice in a row with the cooldown off.
    Audio noisy = a;
    noisy.add_white_noise(0.02, 7);
    CHECK(run({p}, noisy).fired == Fired{0});
    beep::Profile no_cooldown = p;
    no_cooldown.cooldown_ms = 0;
    Audio twice;
    twice.silence(500).tone(2093, ms).tone(2637, ms).tone(3136, ms).silence(1000).tone(2093, ms).tone(2637, ms).tone(3136, ms).silence(2000);
    CHECK(run({no_cooldown}, twice).fired == (Fired{0, 0}));
    // Two of the three notes are not enough.
    Audio partial;
    partial.silence(500).tone(2093, ms).tone(2637, ms).silence(2000);
    CHECK(run({p}, partial).fired.empty());
    std::printf("  %u ms notes: %s\n", static_cast<unsigned>(ms), beep::describe(p).c_str());
  }
}

// A chime modelled on a real washer recording: a warbling first note with
// overtones and a side component that win some frames (twice the overtone
// is far louder than the fundamental), then, with no pause, a
// loud second note that drops 20 dB after 110 ms and rings out. A faint room
// tone follows. Learn mode must find two notes, and the profile must detect
// the chime but not a lone beep at the second note's pitch.
Audio washer_chime(uint32_t seed, double ring_s = 0.12) {
  Audio a;
  a.silence(500);
  const size_t n1 = static_cast<size_t>(0.25 * FS);
  for (size_t i = 0; i < n1; i++) {
    const double t = i / FS;
    // Twice, for 24 ms, the fundamental drops 14 dB below the overtone, as in
    // the recording: no longer than detection bridges, but the overtone wins.
    const bool overtone_only = (t >= 0.06 && t < 0.084) || (t >= 0.16 && t < 0.184);
    if (overtone_only) {
      a.x.push_back(static_cast<float>(0.05 * (0.09 * std::sin(2.0 * PI * 1860.0 * t) + 0.45 * std::sin(2.0 * PI * 3720.0 * t))));
      continue;
    }
    const double am = 0.55 + 0.45 * std::sin(2.0 * PI * 30.0 * t);  // dips to -20 dB
    const double side = 0.55 - 0.45 * std::sin(2.0 * PI * 30.0 * t);
    a.x.push_back(static_cast<float>(0.05 * am * (std::sin(2.0 * PI * 1860.0 * t) + 0.45 * std::sin(2.0 * PI * 3720.0 * t) +
                                                  0.28 * std::sin(2.0 * PI * 5580.0 * t)) +
                                     0.016 * side * std::sin(2.0 * PI * 2240.0 * t)));
  }
  const size_t n2 = static_cast<size_t>((0.33 + 3.0 * ring_s) * FS);
  for (size_t i = 0; i < n2; i++) {
    const double t = i / FS;
    const double env = t < 0.11 ? 0.12 : 0.012 * std::exp(-(t - 0.11) / ring_s);
    a.x.push_back(static_cast<float>(env * (std::sin(2.0 * PI * 2485.0 * t) + 0.05 * std::sin(2.0 * PI * 4970.0 * t))));
  }
  a.silence(80).tone(800, 100, 0.002).silence(2000);
  return a.add_white_noise(0.0005, seed);
}

void learned_warbling_chime_detected() {
  const Audio a = washer_chime(11);
  // Two plays with different noise.
  Audio both = a;
  const Audio b = washer_chime(14);
  both.x.insert(both.x.end(), b.x.begin(), b.x.end());
  beep::Profile p;
  CHECK(beep::profile_from_tones(run({}, both, /*learn=*/true).learned, beeps_profile("Washer", 1000, 1, 10, 20), beep::DetectorConfig{}, &p).empty());
  CHECK(p.notes.size() == 2);
  if (p.notes.size() == 2) {
    CHECK(std::fabs(p.notes[0].freq_hz - 1860.0f) <= 15.0f);
    CHECK(std::fabs(p.notes[1].freq_hz - 2485.0f) <= 15.0f);
  }
  std::printf("  warbling chime: %s\n", beep::describe(p).c_str());
  CHECK(run({p}, a).fired == Fired{0});
  CHECK(run({p}, washer_chime(12)).fired == Fired{0});
  // In a reverberant room the last note rings on for twice as long.
  CHECK(run({p}, washer_chime(13, 0.24)).fired == Fired{0});
  Audio lone;
  lone.silence(500).tone(2485, 110, 0.12).silence(2000);
  CHECK(run({p}, lone).fired.empty());
}

void learned_profile_rejects_bad_input() {
  const beep::DetectorConfig cfg;
  const beep::Profile base = beeps_profile("Washer", 1000, 1, 10, 20);
  beep::Profile p = base;
  CHECK(!beep::profile_from_tones({}, base, cfg, &p).empty());
  CHECK(p.notes.size() == 1);  // untouched on error

  std::vector<beep::LearnedTone> many;
  for (uint32_t i = 0; i <= beep::MAX_LEARNED_NOTES; i++)
    many.push_back({2700.0f, i * 600, 300, i == 0 ? 0u : 300u, -20.0f});
  CHECK(!beep::profile_from_tones(many, base, cfg, &p).empty());
  // Two plays of three after a long pause: only the last two plays count.
  for (uint32_t k = 0; k < 6; k++)
    many.push_back({2700.0f, 20000 + (k / 3) * 5000 + (k % 3) * 600, 300, 0, -20.0f});
  CHECK(beep::profile_from_tones(many, base, cfg, &p).empty());
  CHECK(p.notes.size() == 3);
  // A faint tone after the signal is dropped, not taken as a play.
  many.push_back({800.0f, many.back().start_ms + 3000, 50, 0, -45.0f});
  CHECK(beep::profile_from_tones(many, base, cfg, &p).empty());
  CHECK(p.notes.size() == 3 && p.notes[0].freq_hz == 2700.0f);

  CHECK(!beep::profile_from_tones({{150.0f, 0, 300, 0, -20.0f}, {150.0f, 5000, 300, 0, -20.0f}}, base, cfg, &p).empty());
}

void harmonic_attack_folds_into_note() {
  const beep::DetectorConfig cfg;
  const beep::Profile base = beeps_profile("Dryer", 1000, 1, 10, 20);
  beep::Profile p;
  // What a Bosch dryer heard close up gave: a 26 ms 2x harmonic, then three beeps.
  // Played twice; the second time without the attack.
  const std::vector<beep::LearnedTone> heard = {{4787.0f, 3100, 26, 0, -47.0f},
                                                {2395.0f, 3138, 1069, 12, -41.0f},
                                                {2395.0f, 5110, 1129, 903, -40.0f},
                                                {2395.0f, 7111, 1144, 872, -40.0f},
                                                {2395.0f, 13100, 1080, 0, -41.0f},
                                                {2395.0f, 15110, 1120, 0, -40.0f},
                                                {2395.0f, 17111, 1140, 0, -40.0f}};
  CHECK(beep::profile_from_tones(heard, base, cfg, &p).empty());
  CHECK(beep::describe(p).rfind("3 x 2395", 0) == 0);
  CHECK(p.notes[0].max_ms >= 2 * 1107);  // the attack counts towards the first beep
  // A harmonic note after a real pause is a note of its own.
  const std::vector<beep::LearnedTone> melody = {{4790.0f, 0, 300, 0, -30.0f}, {2395.0f, 500, 300, 200, -30.0f},
                                                 {4790.0f, 5000, 300, 0, -30.0f}, {2395.0f, 5500, 300, 200, -30.0f}};
  CHECK(beep::profile_from_tones(melody, base, cfg, &p).empty());
  CHECK(p.notes.size() == 2 && p.notes[0].freq_hz == 4790.0f);
  // So is a longer one right before it.
  const std::vector<beep::LearnedTone> slide = {{4790.0f, 0, 400, 0, -30.0f}, {2395.0f, 410, 300, 10, -30.0f},
                                                {4790.0f, 5000, 400, 0, -30.0f}, {2395.0f, 5410, 300, 10, -30.0f}};
  CHECK(beep::profile_from_tones(slide, base, cfg, &p).empty());
  CHECK(p.notes.size() == 2);
}

void learning_needs_two_plays_that_agree() {
  const beep::DetectorConfig cfg;
  const beep::Profile base = beeps_profile("Washer", 1000, 1, 10, 20);
  beep::Profile p = base;
  // The washer chime as heard on the device, then through a phone's speaker.
  const beep::LearnedTone ding{1858.0f, 0, 237, 0, -54.0f}, dong{2486.0f, 300, 200, 63, -48.0f};
  const beep::LearnedTone phone{5139.0f, 300, 125, 66, -48.0f};
  auto at = [](beep::LearnedTone t, uint32_t ms) { t.start_ms += ms; return t; };

  std::string err = beep::profile_from_tones({ding, dong}, base, cfg, &p);
  CHECK(err.rfind("heard once: 2 notes: 1858 2486 Hz", 0) == 0);
  CHECK(p.notes.size() == 1);  // untouched
  err = beep::profile_from_tones({ding, dong, at(ding, 3000), at(phone, 3000)}, base, cfg, &p);
  CHECK(err.rfind("plays differ: ", 0) == 0);
  // A third play that agrees with the second wins.
  CHECK(beep::profile_from_tones({ding, dong, at(ding, 3000), at(phone, 3000), at(ding, 6000), at(phone, 6000)}, base, cfg, &p).empty());
  CHECK(beep::describe(p) == "2 notes: 1858 5139 Hz");
  // Agreeing plays: mean frequency, a window that fits both lengths.
  beep::LearnedTone longer = at(dong, 3000);
  longer.freq_hz = 2490.0f;
  longer.duration_ms = 380;
  CHECK(beep::profile_from_tones({ding, dong, at(ding, 3000), longer}, base, cfg, &p).empty());
  CHECK(p.notes.size() == 2 && p.notes[1].freq_hz == 2488.0f);
  CHECK(p.notes[1].min_ms <= 100 && p.notes[1].max_ms >= 790);
  // Too far apart in length or pitch is not the same signal.
  longer.duration_ms = 480;
  CHECK(!beep::profile_from_tones({ding, dong, at(ding, 3000), longer}, base, cfg, &p).empty());
  longer.duration_ms = 200;
  longer.freq_hz = 2560.0f;
  CHECK(!beep::profile_from_tones({ding, dong, at(ding, 3000), longer}, base, cfg, &p).empty());
}

void check_profiles_finds_conflicts() {
  const beep::DetectorConfig cfg;
  CHECK(beep::check_profiles({beeps_profile("A", 2700, 3, 200, 500), beeps_profile("B", 4000, 5, 100, 400)}, cfg).empty());
  CHECK(beep::check_profiles({beeps_profile("A", 2700, 3, 200, 500), beeps_profile("B", 2700, 1, 100, 400)}, cfg).empty());
  CHECK(!beep::check_profiles({beeps_profile("A", 2700, 3, 200, 500), beeps_profile("B", 2740, 5, 100, 400)}, cfg).empty());
  CHECK(!beep::check_profiles({beeps_profile("A", 2700, 3, 500, 200)}, cfg).empty());
  CHECK(!beep::check_profiles({beep::Profile{"A", {}, 1500, 0}}, cfg).empty());
}

struct Test {
  const char *name;
  void (*fn)();
};

const Test TESTS[] = {
    {"three_beeps_detected_once", three_beeps_detected_once},
    {"other_frequency_not_detected", other_frequency_not_detected},
    {"interleaved_profiles_each_fire_once", interleaved_profiles_each_fire_once},
    {"beeps_in_noise_at_0db_snr_detected", beeps_in_noise_at_0db_snr_detected},
    {"noise_and_drum_never_detected", noise_and_drum_never_detected},
    {"too_short_and_too_long_rejected", too_short_and_too_long_rejected},
    {"last_note_may_ring_on", last_note_may_ring_on},
    {"debug_mode_repeats_detection", debug_mode_repeats_detection},
    {"short_echo_ignored", short_echo_ignored},
    {"near_miss_reported", near_miss_reported},
    {"gap_longer_than_max_gap_resets", gap_longer_than_max_gap_resets},
    {"beeps_under_louder_noise_detected", beeps_under_louder_noise_detected},
    {"loud_noise_near_the_beeps_never_detected", loud_noise_near_the_beeps_never_detected},
    {"recorded_washer_detected", recorded_washer_detected},
    {"recorded_dryer_detected", recorded_dryer_detected},
    {"recordings_learned", recordings_learned},
    {"melody_detected_in_order_only", melody_detected_in_order_only},
    {"cooldown_suppresses_then_expires", cooldown_suppresses_then_expires},
    {"learn_mode_reports_frequency_and_timing", learn_mode_reports_frequency_and_timing},
    {"learn_mode_splits_back_to_back_notes", learn_mode_splits_back_to_back_notes},
    {"learned_beeps_profile_detects_signal", learned_beeps_profile_detects_signal},
    {"learned_melody_profile_keeps_order", learned_melody_profile_keeps_order},
    {"learned_gapless_chime_detected", learned_gapless_chime_detected},
    {"learned_warbling_chime_detected", learned_warbling_chime_detected},
    {"learned_profile_rejects_bad_input", learned_profile_rejects_bad_input},
    {"harmonic_attack_folds_into_note", harmonic_attack_folds_into_note},
    {"learning_needs_two_plays_that_agree", learning_needs_two_plays_that_agree},
    {"check_profiles_finds_conflicts", check_profiles_finds_conflicts},
};

}  // namespace

int main() {
  for (const Test &t : TESTS) {
    g_test = t.name;
    const int before = g_failures;
    t.fn();
    std::printf("%s %s\n", g_failures == before ? "ok  " : "FAIL", t.name);
  }
  std::printf("%d failure(s)\n", g_failures);
  return g_failures == 0 ? EXIT_SUCCESS : EXIT_FAILURE;
}
