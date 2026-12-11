#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <complex>
#include <vector>

#include "TestSignals.h"
#include "skulpit/Envelope.h"
#include "skulpit/Fft.h"
#include "skulpit/Shifter.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;
constexpr int kN = 2048;

std::vector<float> shift(const std::vector<float>& x, float ratio, FormantMode mode, float srcF0,
                         int switchAt = -1, float ratio2 = 1.f) {
  Shifter s;
  s.prepare(kSr, kN, kHop);
  std::vector<float> y(x.size(), 0.f);
  for (size_t i = 0; i + kHop <= x.size(); i += kHop) {
    const float r = (switchAt >= 0 && static_cast<int>(i) >= switchAt) ? ratio2 : ratio;
    s.process(x.data() + i, r, mode, 1.f, srcF0, y.data() + i);
  }
  return y;
}

// 2 秒の信号の中ほど、cepstrum（30 次）で測った対数包絡（300〜4000 Hz）
std::vector<float> envelopeOf(const std::vector<float>& x, size_t at) {
  auto w = hann(kN);
  std::vector<float> fr(kN);
  for (int i = 0; i < kN; ++i) fr[i] = x[at + i] * w[i];
  std::vector<std::complex<float>> X(kN / 2 + 1);
  Fft fft(kN);
  fft.forward(fr.data(), X.data());
  std::vector<float> lm(kN / 2 + 1), env(kN / 2 + 1);
  for (size_t k = 0; k < lm.size(); ++k) lm[k] = std::log(std::abs(X[k]) + 1e-9f);
  EnvelopeEstimator e;
  e.prepare(kN, kSr);
  e.estimate(FormantMode::TrueEnvelope, lm.data(), 0.f, env.data());
  return env;
}

// 平均を引いた対数包絡どうしの距離（300〜4000 Hz）。warp > 1 なら b を周波数方向に引き伸ばして比べる。
double envDistance(const std::vector<float>& a, const std::vector<float>& b, double warp) {
  const double binHz = kSr / kN;
  const int lo = static_cast<int>(300 / binHz), hi = static_cast<int>(4000 / binHz);
  std::vector<double> d;
  for (int k = lo; k <= hi; ++k) {
    const double src = k / warp;
    const int k0 = static_cast<int>(src);
    const double f = src - k0;
    d.push_back(a[k] - ((1 - f) * b[k0] + f * b[k0 + 1]));
  }
  double mean = 0;
  for (double v : d) mean += v;
  mean /= d.size();
  double s = 0;
  for (double v : d) s += (v - mean) * (v - mean);
  return std::sqrt(s / d.size());
}
} // namespace

TEST_CASE("shifter_ratio_accuracy") {
  auto x = testsig::vowel(kSr, 200, 1.0);
  for (float r : {0.5f, 0.75f, 1.5f, 2.0f}) {
    auto y = shift(x, r, FormantMode::TrueEnvelope, 200.f);
    const double f0 = testsig::estimateF0(y, kSr, 20000, 9600);
    INFO("ratio " << r << " got " << f0);
    REQUIRE(std::abs(f0 - 200.0 * r) <= 0.01 * 200.0 * r);
  }
}

TEST_CASE("shifter_unity_is_transparent") {
  auto x = testsig::vowel(kSr, 170, 1.0);
  Shifter s;
  s.prepare(kSr, kN, kHop);
  std::vector<float> y(x.size(), 0.f);
  for (size_t i = 0; i + kHop <= x.size(); i += kHop) s.process(x.data() + i, 1.f, FormantMode::None, 1.f, 170.f, y.data() + i);
  const int lat = s.latencySamples();
  double xy = 0, xx = 0, yy = 0;
  for (size_t i = 10000; i < 40000; ++i) {
    xy += static_cast<double>(x[i - lat]) * y[i];
    xx += static_cast<double>(x[i - lat]) * x[i - lat];
    yy += static_cast<double>(y[i]) * y[i];
  }
  REQUIRE(xy / std::sqrt(xx * yy) > 0.99);
}

TEST_CASE("shifter_formant_preserved") {
  auto x = testsig::vowel(kSr, 150, 1.0);
  auto ein = envelopeOf(x, 20000);
  auto te = envelopeOf(shift(x, 2.f, FormantMode::TrueEnvelope, 150.f), 20000);
  auto none = envelopeOf(shift(x, 2.f, FormantMode::None, 150.f), 20000);
  INFO("TE: same " << envDistance(te, ein, 1) << " warped " << envDistance(te, ein, 2));
  INFO("None: same " << envDistance(none, ein, 1) << " warped " << envDistance(none, ein, 2));
  REQUIRE(envDistance(te, ein, 1.0) < envDistance(te, ein, 2.0));
  REQUIRE(envDistance(none, ein, 2.0) < envDistance(none, ein, 1.0));
}

TEST_CASE("shifter_extreme_ratio_is_bounded") {
  auto x = testsig::vowel(kSr, 200, 1.0);
  float inPeak = 0;
  for (float v : x) inPeak = std::max(inPeak, std::abs(v));
  for (float r : {0.25f, 4.0f}) {
    auto y = shift(x, r, FormantMode::TrueEnvelope, 200.f);
    float peak = 0;
    for (float v : y) {
      REQUIRE(std::isfinite(v));
      peak = std::max(peak, std::abs(v));
    }
    INFO("ratio " << r << " peak " << peak);
    REQUIRE(peak <= inPeak * 2.0f);
  }
}

TEST_CASE("shifter_ratio_change_no_click") {
  auto x = testsig::vowel(kSr, 200, 1.0);
  auto y = shift(x, 1.f, FormantMode::TrueEnvelope, 200.f, 24000, 1.5f);
  float dx = 0, dy = 0;
  for (size_t i = 1; i < x.size(); ++i) {
    dx = std::max(dx, std::abs(x[i] - x[i - 1]));
    dy = std::max(dy, std::abs(y[i] - y[i - 1]));
  }
  REQUIRE(dy <= 4.f * dx);
}
