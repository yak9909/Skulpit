#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

#include "TestSignals.h"
#include "skulpit/Engine.h"

using namespace skulpit;

namespace {
struct Score { double voiced = 0, median = 0, p95 = 0; int octave = 0; };

// f0PerMs の声を Engine に通し、検出した高さの誤差（セント）をまとめる。両端 0.1 秒は除く
Score detect(const std::vector<float>& x, const std::vector<float>& f0PerMs) {
  Engine e;
  e.prepare(48000, 128, 1, SKULPIT_MODEL_PATH);
  std::vector<float> y = x;
  y.resize(x.size() + e.pitchLatencySamples() + 1024, 0.f);
  std::vector<double> err;
  int total = 0;
  Score s;
  for (size_t i = 0; i + 128 <= y.size(); i += 128) {
    float* ch[1] = {y.data() + i};
    e.process(ch, 1, 128);
    const double ms = (static_cast<double>(i + 64) - e.pitchLatencySamples()) / 48.0;
    if (ms < 100 || ms > static_cast<double>(f0PerMs.size()) - 100) continue;
    ++total;
    const float f = e.lastDetected().f0Hz;
    if (f <= 0.f) continue;
    const size_t k = static_cast<size_t>(ms);
    const double truth = f0PerMs[k] + (ms - k) * (f0PerMs[k + 1] - f0PerMs[k]);
    const double cents = std::abs(1200 * std::log2(f / truth));
    err.push_back(cents);
    s.octave += cents > 600;
  }
  s.voiced = static_cast<double>(err.size()) / total;
  if (err.empty()) return s;
  std::sort(err.begin(), err.end());
  s.median = err[err.size() / 2];
  s.p95 = err[static_cast<size_t>(0.95 * err.size())];
  return s;
}

void addNoise(std::vector<float>& x, double snrDb) {
  const auto n = testsig::whiteNoise(static_cast<int>(x.size()), 1.f, 11);
  double ex = 0, en = 0;
  for (size_t i = 0; i < x.size(); ++i) { ex += x[i] * x[i]; en += n[i] * n[i]; }
  const float g = static_cast<float>(std::sqrt(ex / en * std::pow(10.0, -snrDb / 10)));
  for (size_t i = 0; i < x.size(); ++i) x[i] += g * n[i];
}

// 120 → 300 Hz に上がっていく、揺れ（5 Hz、±50 セント）つきの声
std::vector<float> vibrato() {
  std::vector<float> f;
  for (int ms = 0; ms < 4000; ++ms)
    f.push_back(static_cast<float>(120 * std::pow(2.5, ms / 4000.0) * std::exp2(50.0 / 1200 * std::sin(2 * 3.14159265 * 5 * ms / 1000))));
  return f;
}
} // namespace

TEST_CASE("detect_contour_accuracy") {
  const auto f = vibrato();
  auto x = testsig::vowelContour(48000, f);
  addNoise(x, 20);
  const Score s = detect(x, f);
  INFO("voiced " << s.voiced << " median " << s.median << " p95 " << s.p95 << " octave " << s.octave);
  CHECK(s.voiced > 0.98);
  CHECK(s.median < 5);
  CHECK(s.p95 < 20);
  CHECK(s.octave == 0);
}

TEST_CASE("detect_low_quality") {
  // 電話のような狭い帯域（300〜3400 Hz）と雑音（SNR 5 dB）
  const auto f = vibrato();
  auto x = testsig::vowelContour(48000, f);
  const double pi = 3.14159265358979;
  for (int pass = 0; pass < 2; ++pass) {
    const double ah = std::exp(-2 * pi * 300 / 48000), al = 1 - std::exp(-2 * pi * 3400 / 48000);
    double px = 0, hp = 0, lp = 0;
    for (float& v : x) { hp = ah * (hp + v - px); px = v; lp += al * (hp - lp); v = static_cast<float>(lp); }
  }
  addNoise(x, 5);
  const Score s = detect(x, f);
  INFO("voiced " << s.voiced << " median " << s.median << " p95 " << s.p95 << " octave " << s.octave);
  CHECK(s.voiced > 0.9);
  CHECK(s.p95 < 40);
  CHECK(s.octave == 0);
}

TEST_CASE("detect_low_voice") {
  const std::vector<float> f(2000, 95.f);
  const Score s = detect(testsig::vowelContour(48000, f), f);
  INFO("voiced " << s.voiced << " median " << s.median << " p95 " << s.p95 << " octave " << s.octave);
  CHECK(s.voiced > 0.95);
  CHECK(s.octave == 0);
}
