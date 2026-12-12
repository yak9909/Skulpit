#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <chrono>
#include <cmath>
#include <numbers>
#include <random>
#include <vector>

#include "AllocGuard.h"
#include "TestSignals.h"
#include "skulpit/Engine.h"

using namespace skulpit;

namespace {
// mono 信号を、ブロックの長さ block（0 なら 1〜4096 の乱数）で Engine に通す
std::vector<float> runEngine(Engine& e, std::vector<float> x, int block, uint32_t seed = 1) {
  std::mt19937 rng(seed);
  std::uniform_int_distribution<int> d(1, 4096);
  size_t i = 0;
  while (i < x.size()) {
    const int n = static_cast<int>(std::min<size_t>(block > 0 ? block : d(rng), x.size() - i));
    float* ch[1] = {x.data() + i};
    e.process(ch, 1, n);
    i += n;
  }
  return x;
}

Params bypassParams(ShiftMode mode) {
  Params p;
  p.shiftMode = mode;
  p.noMidiMode = NoMidiMode::Bypass;
  p.formantMode = FormantMode::None;
  return p;
}

Engine makeEngine(double sr, const Params& p, TargetSource src) {
  Engine e;
  e.prepare(sr, 4096, 1, SKULPIT_MODEL_PATH);
  e.setParams(p);
  e.target().setSource(src);
  return e;
}
} // namespace

TEST_CASE("engine_latency_matches_measured") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  for (double sr : {44100.0, 48000.0, 96000.0}) {
    Engine e = makeEngine(sr, bypassParams(mode), TargetSource::Midi);
    const int lat = e.latencySamples();
    std::vector<float> x(static_cast<size_t>(lat + sr), 0.f);
    x[1000] = 1.f;
    auto y = runEngine(e, x, 512);
    size_t peak = 0;
    for (size_t i = 0; i < y.size(); ++i) if (std::abs(y[i]) > std::abs(y[peak])) peak = i;
    INFO("sr " << sr << " latency " << lat << " peak at " << peak);
    REQUIRE(std::abs(static_cast<long>(peak) - (1000 + lat)) <= 1);
    REQUIRE(std::abs(y[peak] - 1.f) < 1e-3f);
  }
}

TEST_CASE("engine_block_size_invariance") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  auto x = testsig::vowel(48000, 160, 1.5);
  Params p;
  p.shiftMode = mode;
  Engine a = makeEngine(48000, p, TargetSource::Fixed);
  a.target().setFixedNote(62);
  Engine b = makeEngine(48000, p, TargetSource::Fixed);
  b.target().setFixedNote(62);
  auto ya = runEngine(a, x, 64), yb = runEngine(b, x, 0, 7);
  float maxDiff = 0;
  for (size_t i = 0; i < x.size(); ++i) maxDiff = std::max(maxDiff, std::abs(ya[i] - yb[i]));
  REQUIRE(maxDiff < 1e-5f);
}

TEST_CASE("engine_hits_fixed_target") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  auto x = testsig::vowel(48000, 150, 2.0);
  Params p;
  p.shiftMode = mode;
  p.retuneMs = 0;
  Engine e = makeEngine(48000, p, TargetSource::Fixed);
  e.target().setFixedNote(60);
  const int lat = e.latencySamples();
  x.resize(x.size() + lat, 0.f);
  auto y = runEngine(e, x, 512);
  const double f0 = testsig::estimateF0(y, 48000, lat + 48000, 24000);
  INFO("got " << f0);
  REQUIRE(std::abs(f0 - 261.63) <= 0.02 * 261.63);
}

TEST_CASE("engine_sine_target") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  auto x = testsig::vowel(48000, 150, 4.0);
  Params p;
  p.shiftMode = mode;
  p.retuneMs = 0;
  Engine e = makeEngine(48000, p, TargetSource::Sine);
  e.target().setSine(60, 12, 4);
  const int lat = e.latencySamples();
  x.resize(x.size() + lat, 0.f);
  auto y = runEngine(e, x, 512);
  int ok = 0, total = 0;
  for (double t = 0.5; t < 3.6; t += 0.25) {
    const double target = 60 + 12 * std::sin(2 * std::numbers::pi * t / 4);
    const double f0 = testsig::estimateF0(y, 48000, lat + static_cast<int>(t * 48000) - 1200, 2400);
    const double cents = f0 > 0 ? 1200 * std::log2(f0 / midiToHz(static_cast<float>(target))) : 9999;
    ++total;
    if (std::abs(cents) <= 50) ++ok;
    UNSCOPED_INFO("t " << t << " target " << target << " cents " << cents);
  }
  REQUIRE(ok >= 0.9 * total);
}

TEST_CASE("engine_stereo_identical") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  auto x = testsig::vowel(48000, 170, 1.0);
  Engine e;
  e.prepare(48000, 512, 2, SKULPIT_MODEL_PATH);
  e.setParams({.shiftMode = mode});
  e.target().setSource(TargetSource::Fixed);
  e.target().setFixedNote(64);
  auto l = x, r = x;
  for (size_t i = 0; i + 512 <= x.size(); i += 512) {
    float* ch[2] = {l.data() + i, r.data() + i};
    e.process(ch, 2, 512);
  }
  for (size_t i = 0; i < x.size(); ++i) REQUIRE(std::abs(l[i] - r[i]) < 1e-3f);  // Signalsmith の計算誤差は許す
}

TEST_CASE("engine_no_alloc_in_process") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  Engine e;
  e.prepare(48000, 512, 2, SKULPIT_MODEL_PATH);
  e.setParams({.shiftMode = mode});
  e.target().setSource(TargetSource::Fixed);
  e.target().setFixedNote(64);
  auto x = testsig::vowel(48000, 170, 1.2);
  auto l = x, r = x;
  AllocGuard g;
  for (size_t i = 0; i + 512 <= x.size() && i < 100 * 512; i += 512) {
    float* ch[2] = {l.data() + i, r.data() + i};
    e.process(ch, 2, 512);
  }
  REQUIRE(g.count() == 0);
}

TEST_CASE("engine_silence_and_dc_are_safe") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  std::vector<std::vector<float>> inputs = {std::vector<float>(48000, 0.f),
                                            testsig::whiteNoise(48000, 3e-5f, 5),
                                            std::vector<float>(48000, 0.5f)};
  for (auto& x : inputs) {
    Engine e = makeEngine(48000, Params{.shiftMode = mode}, TargetSource::Fixed);
    e.target().setFixedNote(60);
    float inPeak = 0;
    for (float v : x) inPeak = std::max(inPeak, std::abs(v));
    auto y = runEngine(e, x, 256);
    for (float v : y) {
      REQUIRE(std::isfinite(v));
      REQUIRE(std::abs(v) <= inPeak * 2.f + 1e-6f);
    }
  }
}

TEST_CASE("engine_reset_clears_state") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  Engine e = makeEngine(48000, Params{.shiftMode = mode}, TargetSource::Fixed);
  e.target().setFixedNote(60);
  runEngine(e, testsig::vowel(48000, 150, 1.0), 512);
  e.reset();
  auto y = runEngine(e, std::vector<float>(48000, 0.f), 512);
  float m = 0;
  for (float v : y) m = std::max(m, std::abs(v));
  REQUIRE(m < 1e-6f);
}

TEST_CASE("engine_realtime_budget") {
#ifdef NDEBUG
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  const double limit = mode == ShiftMode::World ? 2.2 : mode == ShiftMode::Stretch ? 1.5 : 1.1;  // 空いている PC での実測は 1.5・1.05・0.78
  Engine e;
  e.prepare(48000, 512, 2, SKULPIT_MODEL_PATH);
  e.setParams({.shiftMode = mode});
  e.target().setSource(TargetSource::Fixed);
  e.target().setFixedNote(64);
  const auto x = testsig::vowel(48000, 170, 10.0);
  double sec = 1e9;
  for (int attempt = 0; attempt < 3 && sec >= limit; ++attempt) {  // PC が混んでいる時のために 3 回まで
    auto l = x, r = x;
    const auto t0 = std::chrono::steady_clock::now();
    for (size_t i = 0; i + 512 <= x.size(); i += 512) {
      float* ch[2] = {l.data() + i, r.data() + i};
      e.process(ch, 2, 512);
    }
    sec = std::min(sec, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
  }
  INFO("mode " << static_cast<int>(mode) << ": 10 s stereo took " << sec << " s");
  REQUIRE(sec < limit);
#endif
}

TEST_CASE("engine_reset_does_not_wait") {
#ifdef NDEBUG
  // 再生中の reset は、推論スレッドを待たない。その後もふつうに動く
  Engine e;
  e.prepare(48000, 512, 1, SKULPIT_MODEL_PATH);
  e.setWaitForDetector(false);
  Params p;
  p.retuneMs = 0;
  e.setParams(p);
  e.target().setSource(TargetSource::Fixed);
  e.target().setFixedNote(60);
  const auto x = testsig::vowel(48000, 150, 1.0);
  std::vector<double> times;
  for (int k = 0; k < 200; ++k) {
    auto y = x;
    float* ch[1] = {y.data()};
    e.process(ch, 1, 4096);  // 推論を頼んだ直後になる長さ
    const auto t0 = std::chrono::steady_clock::now();
    e.reset();
    times.push_back(std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count());
  }
  std::sort(times.begin(), times.end());
  INFO("median " << times[100] << " ms, 99% " << times[197] << " ms, max " << times.back() << " ms");
  CHECK(times[197] < 1.0);  // 上の 2 回は、ほかのプログラムの割り込みとみて除く
  e.setWaitForDetector(true);
  auto y = testsig::vowel(48000, 150, 2.5);
  float* ch[1] = {y.data()};
  e.process(ch, 1, static_cast<int>(y.size()));
  const double f = testsig::estimateF0(y, 48000, 96000, 9600);
  INFO("got " << f);
  CHECK(std::abs(f - 261.63) <= 0.02 * 261.63);
#endif
}

TEST_CASE("engine_debug_cost", "[.debug]") {
  for (int useModel = 0; useModel < 2; ++useModel) {
    Engine e;
    e.prepare(48000, 512, 2, useModel ? SKULPIT_MODEL_PATH : "");
    e.target().setSource(TargetSource::Fixed);
    e.target().setFixedNote(64);
    for (int mode = 0; mode < 2; ++mode) {
      Params p; p.formantMode = mode ? FormantMode::TrueEnvelope : FormantMode::None;
      e.setParams(p);
      auto x = testsig::vowel(48000, 170, 5.0);
      auto l = x, r = x;
      const auto t0 = std::chrono::steady_clock::now();
      for (size_t i = 0; i + 512 <= x.size(); i += 512) { float* ch[2] = {l.data() + i, r.data() + i}; e.process(ch, 2, 512); }
      printf("model %d TE %d: %.3f s per 5 s\n", useModel, mode, std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
    }
  }
}

namespace {
// 150 Hz の母音 3 秒に、1 秒でノート 60、2 秒でノート 64 を鳴らす
std::vector<float> renderNotes(int block) {
  Params p;
  p.retuneMs = 0;
  p.noMidiMode = NoMidiMode::Bypass;
  Engine e = makeEngine(48000, p, TargetSource::Midi);
  auto x = testsig::vowel(48000, 150, 3.0);
  x.resize(x.size() + static_cast<size_t>(e.latencySamples()), 0.f);
  const int total = static_cast<int>(x.size());
  for (int i = 0; i < total; i += block) {
    const int n = std::min(block, total - i);
    if (48000 >= i && 48000 < i + n) e.addEvent(48000 - i, {NoteEvent::Type::On, 60});
    if (96000 >= i && 96000 < i + n) {
      e.addEvent(96000 - i, {NoteEvent::Type::On, 64});
      e.addEvent(96000 - i, {NoteEvent::Type::Off, 60});
    }
    float* ch[1] = {x.data() + i};
    e.process(ch, 1, n);
  }
  return {x.begin() + e.latencySamples(), x.end()};
}
} // namespace

TEST_CASE("engine_note_timing") {
  // ノートは、検出の遅れに関係なく、音の中の同じ位置から効く
  const auto x = testsig::vowel(48000, 150, 3.0);
  const auto y = renderNotes(512);
  CHECK(std::equal(x.begin(), x.begin() + 46560, y.begin()));  // 0.97 秒までは元のまま
  for (int at : {50400, 72000, 84000}) {
    const double f = testsig::estimateF0(y, 48000, at, 9600);
    INFO("at " << at << " got " << f);
    CHECK(std::abs(f - 261.63) <= 0.02 * 261.63);
  }
  for (int at : {98400, 120000, 130000}) {
    const double f = testsig::estimateF0(y, 48000, at, 9600);
    INFO("at " << at << " got " << f);
    CHECK(std::abs(f - 329.63) <= 0.02 * 329.63);
  }
}

TEST_CASE("engine_note_timing_block_invariant") {
  const auto a = renderNotes(512);
  CHECK(a == renderNotes(32));
  CHECK(a == renderNotes(4096));
}

namespace {
double rms(const std::vector<float>& y, size_t a, size_t b) {
  double e = 0;
  for (size_t i = a; i < b; ++i) e += static_cast<double>(y[i]) * y[i];
  return std::sqrt(e / static_cast<double>(b - a));
}
std::vector<float> renderWith(std::vector<float> x, const Params& p, TargetSource src) {
  Engine e = makeEngine(48000, p, src);
  e.target().setFixedNote(57);
  x.resize(x.size() + static_cast<size_t>(e.latencySamples()), 0.f);
  const auto y = runEngine(e, x, 512);
  return {y.begin() + e.latencySamples(), y.end()};
}
} // namespace

TEST_CASE("engine_residual_gain") {
  // 「声以外の音量」は雑音だけに効き、動かした声の大きさは変えない
  auto x = testsig::vowel(48000, 150, 1.0);
  const auto v = x, nz = testsig::whiteNoise(48000, 0.05f, 5);
  x.insert(x.end(), nz.begin(), nz.end());
  x.insert(x.end(), v.begin(), v.end());
  Params p;
  p.retuneMs = 0;
  const auto a = renderWith(x, p, TargetSource::Fixed);
  for (float db : {-12.f, 6.f}) {
    p.residualGainDb = db;
    const auto b = renderWith(x, p, TargetSource::Fixed);
    const double noise = 20 * std::log10(rms(b, 60000, 84000) / rms(a, 60000, 84000));
    const double voice = 20 * std::log10(rms(b, 108000, 132000) / rms(a, 108000, 132000));
    INFO("gain " << db << " noise " << noise << " voice " << voice);
    CHECK(std::abs(noise - db) < 0.5);
    CHECK(std::abs(voice) < 0.1);
  }
}

TEST_CASE("engine_bypassed_voice_ignores_residual_gain") {
  // ノートが無くてそのまま通している声は「声以外」ではない
  Params p;
  p.noMidiMode = NoMidiMode::Bypass;
  p.residualGainDb = -24.f;
  const auto x = testsig::vowel(48000, 150, 2.0);
  const auto y = renderWith(x, p, TargetSource::Midi);
  CHECK(std::equal(x.begin() + 24000, x.begin() + 72000, y.begin() + 24000));
}

TEST_CASE("engine_gain_change_no_click") {
  Params p;
  p.retuneMs = 0;
  Engine e = makeEngine(48000, p, TargetSource::Fixed);
  e.target().setFixedNote(57);
  auto x = testsig::vowel(48000, 150, 3.0);
  const int half = 48000 * 2;
  float* a[1] = {x.data()};
  e.process(a, 1, half);
  p.voiceGainDb = -24.f;
  e.setParams(p);
  float* b[1] = {x.data() + half};
  e.process(b, 1, static_cast<int>(x.size()) - half);
  auto step = [&](int from, int to) {
    float m = 0.f;
    for (int i = from; i < to; ++i) m = std::max(m, std::abs(x[i] - x[i - 1]));
    return m;
  };
  const float before = step(half - 24000, half - 500), after = step(half - 500, static_cast<int>(x.size()));
  INFO("before " << before << " after " << after);
  CHECK(after <= before);
  CHECK(rms(x, half + 4800, half + 24000) < 0.1 * rms(x, half - 24000, half - 4800));
}

TEST_CASE("engine_event_overflow_safe") {
  // 一度に大量の MIDI が来ても落ちず、最後の AllOff は必ず効く
  Params p;
  p.noMidiMode = NoMidiMode::Bypass;
  Engine e = makeEngine(48000, p, TargetSource::Midi);
  const auto x = testsig::vowel(48000, 150, 2.0);
  auto y = x;
  y.resize(x.size() + static_cast<size_t>(e.latencySamples()), 0.f);
  long allocs = 0;
  {
    const AllocGuard g;
    for (int i = 0; i < 4999; ++i) e.addEvent(i / 10, {NoteEvent::Type::On, i % 128});
    e.addEvent(500, {NoteEvent::Type::AllOff});
    float* ch[1] = {y.data()};
    e.process(ch, 1, static_cast<int>(y.size()));
    allocs = g.count();
  }
  CHECK(allocs == 0);
  CHECK(std::equal(x.begin() + 4800, x.end() - 1000, y.begin() + e.latencySamples() + 4800));
}

namespace {
// 信号 y の区間 [a, b) で、周波数 hz の成分の大きさ（Goertzel 法、窓なし）
double toneEnergy(const std::vector<float>& y, size_t a, size_t b, double hz, double sr) {
  const double w = 2 * std::numbers::pi * hz / sr;
  double re = 0, im = 0;
  for (size_t i = a; i < b; ++i) { re += y[i] * std::cos(w * i); im += y[i] * std::sin(w * i); }
  return re * re + im * im;
}
} // namespace

TEST_CASE("engine_no_original_pitch_left") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  // 150 Hz の母音を +7 半音（約 224.7 Hz）へ。元の倍音（150 の倍数）が新しい倍音より 30 dB 以上小さいこと
  auto x = testsig::vowel(48000, 150, 2.0);
  Params p;
  p.shiftMode = mode;
  p.retuneMs = 0;
  p.formantMode = FormantMode::None;
  Engine e = makeEngine(48000, p, TargetSource::Fixed);
  e.target().setFixedNote(hzToMidi(150.f) + 7.f);
  const int lat = e.latencySamples();
  x.resize(x.size() + lat, 0.f);
  auto y = runEngine(e, x, 512);
  const size_t a = lat + 48000, b = lat + 86400;
  const double newHz = 150.0 * std::exp2(7.0 / 12.0);
  double eOld = 0, eNew = 0;
  for (int k = 1; k <= 4; ++k) { eOld += toneEnergy(y, a, b, 150.0 * k * (k == 3 ? 1 : 1), 48000); eNew += toneEnergy(y, a, b, newHz * k, 48000); }
  // 450 Hz（元の 3 倍音）は新しい 2 倍音 449.5 Hz とほぼ重なるので除く
  eOld -= toneEnergy(y, a, b, 450.0, 48000);
  INFO("old/new dB " << 10 * std::log10(eOld / eNew));
  REQUIRE(10 * std::log10(eOld / eNew) < -30.0);
}

TEST_CASE("engine_voicing_crossfade_no_double") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  // 母音 0.6 秒 → 白色雑音 0.6 秒 → 母音 0.6 秒。雑音の区間は元の雑音そのもの（相関 > 0.99）
  auto v = testsig::vowel(48000, 160, 0.6);
  auto nz = testsig::whiteNoise(static_cast<int>(v.size()), 0.2f, 21);
  std::vector<float> x = v;
  x.insert(x.end(), nz.begin(), nz.end());
  x.insert(x.end(), v.begin(), v.end());
  Params p;
  p.shiftMode = mode;
  p.retuneMs = 0;
  Engine e = makeEngine(48000, p, TargetSource::Fixed);
  e.target().setFixedNote(67);
  const int lat = e.latencySamples();
  x.resize(x.size() + lat, 0.f);
  auto y = runEngine(e, x, 512);
  const size_t a = v.size() + 4800, b = 2 * v.size() - 4800;  // 境目の前後 0.1 秒を除く
  double xy = 0, xx = 0, yy = 0;
  for (size_t i = a; i < b; ++i) { xy += x[i] * y[i + lat]; xx += x[i] * x[i]; yy += y[i + lat] * y[i + lat]; }
  INFO("noise correlation " << xy / std::sqrt(xx * yy));
  REQUIRE(xy / std::sqrt(xx * yy) > 0.99);
}

TEST_CASE("engine_gate_timing_at_boundaries") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  // 切り替えの時刻が音とそろっていること。雑音→母音の直後に元の声が漏れず、母音→雑音の直後は元の雑音に戻る
  for (double sr : {44100.0, 48000.0, 96000.0}) {
    auto v = testsig::vowel(sr, 160, 0.6);
    auto nz = testsig::whiteNoise(static_cast<int>(v.size()), 0.05f, 21);
    std::vector<float> x = v;
    x.insert(x.end(), nz.begin(), nz.end());
    x.insert(x.end(), v.begin(), v.end());
    Params p;
    p.shiftMode = mode;
    p.retuneMs = 0;
    p.formantMode = FormantMode::None;
    Engine e = makeEngine(sr, p, TargetSource::Fixed);
    e.target().setFixedNote(67);
    const int lat = e.latencySamples();
    x.resize(x.size() + lat, 0.f);
    const auto y = runEngine(e, x, 512);
    auto corr = [&](double from, double to) {
      double xy = 0, xx = 0, yy = 0;
      for (size_t i = static_cast<size_t>(from * sr); i < static_cast<size_t>(to * sr); ++i) {
        xy += x[i] * y[i + lat]; xx += x[i] * x[i]; yy += y[i + lat] * y[i + lat];
      }
      return xy / std::sqrt(xx * yy);
    };
    const double onset = corr(1.2 + 0.020, 1.2 + 0.060);   // 母音の頭：元の声と似ていてはいけない
    const double offset = corr(0.6 + 0.030, 0.6 + 0.070);  // 雑音の頭：元の雑音のまま
    INFO("sr " << sr << " onset corr " << onset << " offset corr " << offset);
    CHECK(std::abs(onset) < 0.3);
    CHECK(offset > 0.95);
  }
}

TEST_CASE("engine_gate_starts_on_frame_boundary") {
  // 元の音からシフトした音へ移り始める時刻は、声と判定したフレームの頭ちょうどであること。
  // シフトの遅れが kHop の倍数でなくても（サンプルレートごとに違う）ずれない
  for (double sr : {22050.0, 44100.0, 48000.0, 88200.0, 96000.0}) {
    auto x = testsig::whiteNoise(static_cast<int>(0.6 * sr), 0.05f, 21);
    const auto v = testsig::vowel(sr, 160, 0.6);
    x.insert(x.end(), v.begin(), v.end());
    Params p;
    p.shiftMode = ShiftMode::Psola;
    p.retuneMs = 0;
    Engine e = makeEngine(sr, p, TargetSource::Fixed);
    e.target().setFixedNote(67);
    const size_t lat = static_cast<size_t>(e.latencySamples());
    x.resize(x.size() + lat, 0.f);
    const auto y = runEngine(e, x, 512);
    size_t t = 0;
    while (t + lat < y.size() && y[t + lat] == x[t]) ++t;
    INFO("sr " << sr << " first change at " << t << " (" << t % kHop << " into the frame)");
    REQUIRE(t + lat < y.size());
    CHECK(t % kHop <= 1);
  }
}

TEST_CASE("engine_fast_glide_keeps_target") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  // 声が 0.12 秒で 215 → 135 Hz に落ちても、出力は目標の高さのまま（元の下がり方が残らない）
  for (double sr : {44100.0, 48000.0}) {
    std::vector<float> f0;
    for (int ms = 0; ms < 1200; ++ms) {
      const double u = std::clamp((ms - 500) / 120.0, 0.0, 1.0);
      f0.push_back(static_cast<float>(215.0 * std::pow(135.0 / 215.0, u)));
    }
    auto x = testsig::vowelContour(sr, f0);
    Params p;
    p.shiftMode = mode;
    p.retuneMs = 0;
    p.formantMode = FormantMode::None;
    Engine e = makeEngine(sr, p, TargetSource::Fixed);
    e.target().setFixedNote(61);
    const int lat = e.latencySamples();
    x.resize(x.size() + lat, 0.f);
    const auto y = runEngine(e, x, 512);
    // 目標の 1 周期だけずらした自分自身との一致度（30 ms の窓）
    const double lag = sr / midiToHz(61);
    double worst = 1, sum = 0;
    int cnt = 0;
    for (double t = 0.46; t < 0.68; t += 0.01, ++cnt) {
      const int W = static_cast<int>(0.03 * sr), a = lat + static_cast<int>(t * sr - W / 2 - lag / 2);
      double xy = 0, xx = 0, yy = 0;
      for (int i = 0; i < W; ++i) {
        const double q = a + i + lag;
        const int k = static_cast<int>(q);
        const double b = y[k] + (q - k) * (y[k + 1] - y[k]);
        xy += y[a + i] * b; xx += y[a + i] * y[a + i]; yy += b * b;
      }
      const double r = xy / std::sqrt(xx * yy + 1e-20);
      worst = std::min(worst, r);
      sum += r;
    }
    INFO("sr " << sr << " glide worst " << worst << " mean " << sum / cnt);
    CHECK(worst > 0.8);
    CHECK(sum / cnt > 0.93);
  }
}

TEST_CASE("engine_formant_keeps_level") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  // 高域の無い録音（11 kHz 標本化相当）の高い声を大きく下げても、補正が雑音を持ち上げて音量が跳ねない
  const double sr = 44100;
  std::vector<float> f0;
  for (int ms = 0; ms < 900; ++ms) f0.push_back(ms < 400 ? 400.f : static_cast<float>(400 + 140 * std::sin((ms - 400) * 0.00628)));
  const auto low = testsig::vowelContour(sr / 4, f0, {500, 1400, 2800});
  std::vector<float> x(low.size() * 4);
  for (size_t i = 0; i < x.size(); ++i) {
    const float a = low[i / 4], b = low[std::min(i / 4 + 1, low.size() - 1)];
    x[i] = std::clamp(8.f * (a + static_cast<float>(i % 4) * 0.25f * (b - a)), -0.9f, 0.9f);  // 振り切れた録音
  }
  Params p;
  p.shiftMode = mode;
  p.retuneMs = 0;
  Engine e = makeEngine(sr, p, TargetSource::Fixed);
  e.target().setFixedNote(53);
  const int lat = e.latencySamples();
  x.resize(x.size() + lat, 0.f);
  const auto y = runEngine(e, x, 512);
  float peak = 0;
  for (float v : y) peak = std::max(peak, std::abs(v));
  INFO("peak rise dB " << 20 * std::log10(peak / 0.9f));
  CHECK(peak <= 0.9f * 2.01f);
}

TEST_CASE("engine_low_quality_voice_is_shifted") {
  // 帯域が狭く雑音の多い録音でも、声の区間がまとめて声と判定される（途中で元の高さに戻らない）
  std::vector<float> f0;
  for (int ms = 0; ms < 2000; ++ms) f0.push_back(static_cast<float>(240 + 60 * std::sin(ms * 0.006)));
  auto x = testsig::vowelContour(48000, f0);
  const auto nz = testsig::whiteNoise(static_cast<int>(x.size()), 0.22f, 9);
  for (size_t i = 0; i < x.size(); ++i) x[i] += nz[i];
  Engine e = makeEngine(48000, Params{}, TargetSource::Fixed);
  e.target().setFixedNote(60);
  int voiced = 0, good = 0, total = 0;
  for (size_t i = 0; i + 128 <= x.size(); i += 128) {
    float* ch[1] = {x.data() + i};
    e.process(ch, 1, 128);
    const double ms = (static_cast<double>(i + 64) - e.pitchLatencySamples()) / 48.0;
    if (ms < 100 || ms > 1900) continue;
    const float f = e.lastDetected().f0Hz;
    ++total;
    voiced += f > 0.f;
    good += f > 0.f && std::abs(12 * std::log2(f / f0[static_cast<size_t>(ms)])) < 1.0;
  }
  INFO("voiced " << voiced << " good " << good << " / " << total);
  CHECK(voiced > 0.97 * total);
  CHECK(good > 0.95 * total);
}

TEST_CASE("engine_voice_under_sibilant_shifts_low_band_only") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  INFO("mode " << static_cast<int>(mode));
  // サ行の強い雑音に声の出だしが重なる所：声（低域）は動き、雑音（高域）は元のまま残る
  const double sr = 48000;
  const int n = 48000, on = 19200, hissEnd = 22080;  // 声は 0.40 秒から、雑音は 0.30〜0.46 秒
  const auto v = testsig::vowel(sr, 250, 1.0);
  auto hiss = testsig::whiteNoise(n, 0.5f, 4);
  for (int pass = 0; pass < 4; ++pass)  // 高域だけにする
    for (int i = n - 1; i > 0; --i) hiss[i] = 0.5f * (hiss[i] - hiss[i - 1]);
  std::vector<float> x(n, 0.f), hi(n, 0.f);
  for (int i = 0; i < n; ++i) {
    if (i >= on) x[i] += 0.5f * v[i];
    if (i >= 14400 && i < hissEnd) { hi[i] = 8.f * hiss[i]; x[i] += hi[i]; }
  }
  Params p;
  p.shiftMode = mode;
  p.retuneMs = 0;
  p.formantMode = FormantMode::None;
  Engine e = makeEngine(sr, p, TargetSource::Fixed);
  e.target().setFixedNote(hzToMidi(250.f) - 5.f);
  const int lat = e.latencySamples();
  x.resize(x.size() + lat, 0.f);
  const auto y = runEngine(e, x, 512);
  const size_t a = on + 480, b = hissEnd;  // 声が始まって 10 ms 後から、雑音の終わりまで
  double oldE = 0, newE = 0;
  for (int k = 1; k <= 3; ++k) {
    oldE += toneEnergy(y, lat + a, lat + b, 250.0 * k, sr);
    newE += toneEnergy(y, lat + a, lat + b, 250.0 * k * std::exp2(-5.0 / 12), sr);
  }
  // 高域は元の雑音と同じ（1 次の差分を 4 回とって高域だけを比べる）
  auto high = [](std::vector<float> s) {
    for (int pass = 0; pass < 4; ++pass) for (size_t i = s.size() - 1; i > 0; --i) s[i] -= s[i - 1];
    return s;
  };
  const auto hy = high(y), hh = high(hi);
  double xy = 0, xx = 0, yy = 0;
  for (size_t i = a; i < b; ++i) { xy += hh[i] * hy[i + lat]; xx += hh[i] * hh[i]; yy += hy[i + lat] * hy[i + lat]; }
  INFO("old/new dB " << 10 * std::log10(oldE / newE) << " high corr " << xy / std::sqrt(xx * yy));
  CHECK(10 * std::log10(oldE / newE) < -3.0);
  CHECK(xy / std::sqrt(xx * yy) > 0.9);
}

TEST_CASE("engine_mode_switch_keeps_voice") {
  // 声の途中で方式を替えても、途切れず、目標の高さのままで、メモリの確保もしない
  const ShiftMode first = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  const ShiftMode second = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  if (first == second) return;
  INFO("from " << static_cast<int>(first) << " to " << static_cast<int>(second));
  auto x = testsig::vowel(48000, 150, 4.0);
  Params p;
  p.retuneMs = 0;
  p.shiftMode = first;
  Engine e = makeEngine(48000, p, TargetSource::Fixed);
  e.target().setFixedNote(57);
  const int lat = e.latencySamples();
  x.resize((x.size() + lat) / 512 * 512, 0.f);
  long allocs = 0;
  {
    const AllocGuard g;
    for (size_t i = 0; i < x.size(); i += 512) {
      if (i == 512 * 150) { p.shiftMode = second; e.setParams(p); }
      float* ch[1] = {x.data() + i};
      e.process(ch, 1, 512);
    }
    allocs = g.count();
  }
  CHECK(allocs == 0);
  // 20 ms ごとの大きさと、目標の 1 周期だけずらした自分自身との一致度
  const int lag = static_cast<int>(std::lround(48000 / midiToHz(57)));
  double quiet = 1e9, loud = 0, worst = 1;
  for (size_t a = lat + 24000; a + 1200 < x.size() - 24000; a += 480) {
    double xy = 0, xx = 1e-12, yy = 1e-12;
    for (int i = 0; i < 960; ++i) { xy += x[a + i] * x[a + i + lag]; xx += x[a + i] * x[a + i]; yy += x[a + i + lag] * x[a + i + lag]; }
    quiet = std::min(quiet, xx); loud = std::max(loud, xx); worst = std::min(worst, xy / std::sqrt(xx * yy));
  }
  INFO("level range dB " << 10 * std::log10(loud / quiet) << " worst " << worst);
  CHECK(10 * std::log10(loud / quiet) < 9.0);
  CHECK(worst > 0.8);
}
