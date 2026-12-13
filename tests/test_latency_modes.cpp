#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <vector>

#include "AllocGuard.h"
#include "TestSignals.h"
#include "skulpit/Engine.h"

using namespace skulpit;

namespace {
Engine make(LatencyMode mode, double sr, TargetSource src, const Params& p) {
  Engine e;
  e.setProfile(profileFor(mode));
  e.setParams(p);
  e.prepare(sr, 512, 1, SKULPIT_MODEL_PATH);
  e.target().setSource(src);
  e.target().setFixedNote(60);
  return e;
}
std::vector<float> run(Engine& e, std::vector<float> x, int block = 512) {
  x.resize(x.size() + static_cast<size_t>(e.latencySamples()), 0.f);
  for (size_t i = 0; i < x.size(); i += static_cast<size_t>(block)) {
    float* ch[1] = {x.data() + i};
    e.process(ch, 1, static_cast<int>(std::min(x.size() - i, static_cast<size_t>(block))));
  }
  return {x.begin() + e.latencySamples(), x.end()};
}
Params instant() {
  Params p;
  p.retuneMs = 0;
  return p;
}
} // namespace

TEST_CASE("latency_modes_are_short_and_exact") {
  // 遅れが決めた範囲に収まり、何もしないときは、報告した遅れちょうどで元の音が出る
  for (double sr : {44100.0, 48000.0, 96000.0}) {
    int last = 1 << 30;
    for (auto [mode, limit] : {std::pair{LatencyMode::Quality, 1.0}, {LatencyMode::Low, 0.34}, {LatencyMode::Live, 0.05}}) {
      Params p;
      p.noMidiMode = NoMidiMode::Bypass;
      Engine e = make(mode, sr, TargetSource::Midi, p);
      INFO("sr " << sr << " mode " << static_cast<int>(mode) << " latency " << e.latencySamples() / sr);
      CHECK(e.latencySamples() <= limit * sr);
      CHECK(e.latencySamples() < last);
      last = e.latencySamples();
      const auto x = testsig::vowel(sr, 150, 1.0);
      const auto y = run(e, x);
      CHECK(std::equal(x.begin(), x.end(), y.begin()));
    }
  }
}

TEST_CASE("latency_modes_hit_target") {
  const LatencyMode mode = GENERATE(LatencyMode::Low, LatencyMode::Live);
  for (double sr : {44100.0, 48000.0, 96000.0}) for (double f0 : {100.0, 180.0, 320.0}) {
    Engine e = make(mode, sr, TargetSource::Fixed, instant());
    const auto y = run(e, testsig::vowel(sr, f0, 1.5));
    for (double at : {0.5, 0.9}) {
      const double f = testsig::estimateF0(y, sr, static_cast<int>(at * sr), static_cast<int>(0.2 * sr));
      INFO("mode " << static_cast<int>(mode) << " sr " << sr << " f0 " << f0 << " at " << at << " got " << f);
      CHECK(std::abs(f - 261.63) <= 0.02 * 261.63);
    }
  }
}

TEST_CASE("latency_modes_follow_glide") {
  // 高さが動く声でも、目標の高さを保つ
  const LatencyMode mode = GENERATE(LatencyMode::Low, LatencyMode::Live);
  std::vector<float> f0;
  for (int ms = 0; ms < 2000; ++ms) f0.push_back(static_cast<float>(200 * std::exp2(0.5 * std::sin(ms * 0.005))));
  Engine e = make(mode, 48000, TargetSource::Fixed, instant());
  const auto y = run(e, testsig::vowelContour(48000, f0));
  int good = 0, all = 0;
  const int lag = static_cast<int>(std::lround(48000 / 261.63));
  for (int c = 24000; c < 84000; c += 480, ++all) {
    double xy = 0, xx = 0, yy = 0;
    for (int i = 0; i < 960; ++i) { xy += y[c + i] * y[c + i + lag]; xx += y[c + i] * y[c + i]; yy += y[c + i + lag] * y[c + i + lag]; }
    good += xy > 0.8 * std::sqrt(xx * yy);
  }
  INFO("mode " << static_cast<int>(mode) << " good " << good << " of " << all);
  CHECK(good >= 0.95 * all);
}

TEST_CASE("latency_modes_leave_noise_alone") {
  const LatencyMode mode = GENERATE(LatencyMode::Low, LatencyMode::Live);
  Engine e = make(mode, 48000, TargetSource::Fixed, instant());
  const auto x = testsig::whiteNoise(96000, 0.1f, 9);
  const auto y = run(e, x);
  double d = 0, s = 0;
  for (size_t i = 9600; i < x.size(); ++i) { d += (y[i] - x[i]) * (y[i] - x[i]); s += x[i] * x[i]; }
  INFO("mode " << static_cast<int>(mode) << " changed " << 10 * std::log10(d / s + 1e-12) << " dB");
  CHECK(d < 0.01 * s);
}

TEST_CASE("latency_modes_note_timing_and_blocks") {
  const LatencyMode mode = GENERATE(LatencyMode::Low, LatencyMode::Live);
  Params p = instant();
  p.noMidiMode = NoMidiMode::Bypass;
  const auto x = testsig::vowel(48000, 150, 2.0);
  auto render = [&](int block) {
    Engine e = make(mode, 48000, TargetSource::Midi, p);
    e.addEvent(48000, {NoteEvent::Type::On, 60});
    return run(e, x, block);
  };
  const auto y = render(512);
  CHECK(std::equal(x.begin(), x.begin() + 47000, y.begin()));
  const double f = testsig::estimateF0(y, 48000, 51000, 9600);
  INFO("mode " << static_cast<int>(mode) << " got " << f);
  CHECK(std::abs(f - 261.63) <= 0.02 * 261.63);
  CHECK(y == render(64));
}

TEST_CASE("latency_modes_unusable_shift_falls_back") {
  // その設定で使えない方式が選ばれていたら、PSOLA と同じ結果になる
  Params a = instant(), b = instant();
  a.shiftMode = ShiftMode::Stretch;
  const auto x = testsig::vowel(48000, 150, 1.0);
  for (auto mode : {LatencyMode::Low, LatencyMode::Live}) {
    Engine e = make(mode, 48000, TargetSource::Fixed, a), f = make(mode, 48000, TargetSource::Fixed, b);
    CHECK(run(e, x) == run(f, x));
  }
}

TEST_CASE("latency_modes_realtime_safe") {
#ifdef NDEBUG
  // 確保しない。重さは、同時に測った高品質の 3 倍まで（空いている PC での実測は、10 秒につき 0.8・1.5・1.6 秒）
  const auto x = testsig::vowel(48000, 170, 5.0);
  double best[3] = {1e9, 1e9, 1e9};
  long allocs = 0;
  for (int k = 0; k < 3; ++k) for (int m = 0; m < 3; ++m) {
    Engine e = make(static_cast<LatencyMode>(m), 48000, TargetSource::Fixed, instant());
    auto y = x;
    float* ch[1] = {y.data()};
    const auto t0 = std::chrono::steady_clock::now();
    {
      const AllocGuard g;
      e.process(ch, 1, static_cast<int>(y.size()));
      allocs += g.count();
    }
    best[m] = std::min(best[m], std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
  }
  INFO("5 s took " << best[0] << " " << best[1] << " " << best[2] << " s, allocs " << allocs);
  CHECK(allocs == 0);
  CHECK(best[1] < 3 * best[0]);
  CHECK(best[2] < 3 * best[0]);
#endif
}
