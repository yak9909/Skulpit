#include <catch2/catch_test_macros.hpp>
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

Params bypassParams() {
  Params p;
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
  for (double sr : {44100.0, 48000.0, 96000.0}) {
    Engine e = makeEngine(sr, bypassParams(), TargetSource::Midi);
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
  auto x = testsig::vowel(48000, 160, 1.5);
  Params p;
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
  auto x = testsig::vowel(48000, 150, 2.0);
  Params p;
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
  auto x = testsig::vowel(48000, 150, 4.0);
  Params p;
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
  auto x = testsig::vowel(48000, 170, 1.0);
  Engine e;
  e.prepare(48000, 512, 2, SKULPIT_MODEL_PATH);
  e.target().setSource(TargetSource::Fixed);
  e.target().setFixedNote(64);
  auto l = x, r = x;
  for (size_t i = 0; i + 512 <= x.size(); i += 512) {
    float* ch[2] = {l.data() + i, r.data() + i};
    e.process(ch, 2, 512);
  }
  for (size_t i = 0; i < x.size(); ++i) REQUIRE(l[i] == r[i]);
}

TEST_CASE("engine_no_alloc_in_process") {
  Engine e;
  e.prepare(48000, 512, 2, SKULPIT_MODEL_PATH);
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
  std::vector<std::vector<float>> inputs = {std::vector<float>(48000, 0.f),
                                            testsig::whiteNoise(48000, 3e-5f, 5),
                                            std::vector<float>(48000, 0.5f)};
  for (auto& x : inputs) {
    Engine e = makeEngine(48000, Params{}, TargetSource::Fixed);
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
  Engine e = makeEngine(48000, Params{}, TargetSource::Fixed);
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
  Engine e;
  e.prepare(48000, 512, 2, SKULPIT_MODEL_PATH);
  e.target().setSource(TargetSource::Fixed);
  e.target().setFixedNote(64);
  auto x = testsig::vowel(48000, 170, 10.0);
  auto l = x, r = x;
  const auto t0 = std::chrono::steady_clock::now();
  for (size_t i = 0; i + 512 <= x.size(); i += 512) {
    float* ch[2] = {l.data() + i, r.data() + i};
    e.process(ch, 2, 512);
  }
  const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  INFO("10 s stereo took " << sec << " s");
  REQUIRE(sec < 2.5);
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
