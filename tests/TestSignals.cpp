#include "TestSignals.h"

#include <algorithm>
#include <cmath>
#include <numbers>
#include <random>

namespace testsig {

std::vector<float> sine(double sr, double hz, double sec, float amp) {
  std::vector<float> x(static_cast<size_t>(sr * sec));
  for (size_t i = 0; i < x.size(); ++i)
    x[i] = amp * static_cast<float>(std::sin(2.0 * std::numbers::pi * hz * i / sr));
  return x;
}

namespace {
template <class F0At>
std::vector<float> makeVowel(double sr, size_t n, F0At f0At, std::array<double, 3> formantsHz) {
  std::vector<double> y(n, 0.0);
  // 帯域制限のないパルス列（位相を積分してつなぐ）
  double phase = 0.0;
  for (size_t i = 0; i < n; ++i) {
    phase += f0At(i) / sr;
    if (phase >= 1.0) { phase -= 1.0; y[i] = 1.0; }
  }
  const std::array<double, 3> bw = {80, 90, 120};
  for (int f = 0; f < 3; ++f) {
    const double r = std::exp(-std::numbers::pi * bw[f] / sr);
    const double c = 2.0 * r * std::cos(2.0 * std::numbers::pi * formantsHz[f] / sr);
    double y1 = 0, y2 = 0;
    for (size_t i = 0; i < n; ++i) {
      const double v = y[i] + c * y1 - r * r * y2;
      y2 = y1; y1 = v; y[i] = v;
    }
  }
  double peak = 1e-12;
  for (double v : y) peak = std::max(peak, std::abs(v));
  std::vector<float> x(n);
  for (size_t i = 0; i < n; ++i) x[i] = static_cast<float>(0.5 * y[i] / peak);
  return x;
}
} // namespace

std::vector<float> vowel(double sr, double f0Hz, double sec, std::array<double, 3> formantsHz) {
  return makeVowel(sr, static_cast<size_t>(sr * sec), [=](size_t) { return f0Hz; }, formantsHz);
}

std::vector<float> vowelContour(double sr, const std::vector<float>& f0PerMs, std::array<double, 3> formantsHz) {
  const size_t n = static_cast<size_t>(sr * f0PerMs.size() / 1000.0);
  return makeVowel(sr, n, [&](size_t i) {
    const double ms = i * 1000.0 / sr;
    const size_t k = std::min(static_cast<size_t>(ms), f0PerMs.size() - 1), k1 = std::min(k + 1, f0PerMs.size() - 1);
    return f0PerMs[k] + (ms - static_cast<double>(k)) * (f0PerMs[k1] - f0PerMs[k]);
  }, formantsHz);
}

std::vector<float> glide(double sr, double hz0, double hz1, double sec) {
  std::vector<float> x(static_cast<size_t>(sr * sec));
  double phase = 0.0;
  for (size_t i = 0; i < x.size(); ++i) {
    const double t = static_cast<double>(i) / x.size();
    const double hz = hz0 * std::pow(hz1 / hz0, t);
    phase += 2.0 * std::numbers::pi * hz / sr;
    x[i] = 0.5f * static_cast<float>(std::sin(phase));
  }
  return x;
}

std::vector<float> whiteNoise(int n, float amp, uint32_t seed) {
  std::mt19937 rng(seed);
  std::uniform_real_distribution<float> d(-1.f, 1.f);
  std::vector<float> x(n);
  for (auto& v : x) v = amp * d(rng);
  return x;
}

double estimateF0(const std::vector<float>& x, double sr, int start, int len) {
  const int minLag = static_cast<int>(sr / 1000.0), maxLag = static_cast<int>(sr / 40.0);
  if (start + len + maxLag > static_cast<int>(x.size())) len = static_cast<int>(x.size()) - start - maxLag;
  if (len <= 0) return 0.0;
  std::vector<double> r(maxLag + 2, 0.0);
  for (int lag = minLag; lag <= maxLag + 1; ++lag) {
    double num = 0, e0 = 0, e1 = 0;
    for (int i = start; i < start + len; ++i) {
      num += static_cast<double>(x[i]) * x[i + lag];
      e0 += static_cast<double>(x[i]) * x[i];
      e1 += static_cast<double>(x[i + lag]) * x[i + lag];
    }
    r[lag] = num / std::sqrt(e0 * e1 + 1e-20);
  }
  double best = -1;
  for (int lag = minLag; lag <= maxLag; ++lag) best = std::max(best, r[lag]);
  if (best <= 0.1) return 0.0;
  // 最大値の 0.9 倍を超える最初の山（オクターブ下を選ばないため）
  for (int lag = minLag + 1; lag <= maxLag; ++lag) {
    if (r[lag] >= 0.9 * best && r[lag] >= r[lag - 1] && r[lag] >= r[lag + 1]) {
      const double a = r[lag - 1], b = r[lag], c = r[lag + 1];
      const double den = a - 2 * b + c;
      const double off = std::abs(den) > 1e-12 ? 0.5 * (a - c) / den : 0.0;
      return sr / (lag + off);
    }
  }
  return 0.0;
}

} // namespace testsig
