#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "TestSignals.h"
#include "skulpit/Separator.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;

struct Split { std::vector<float> in, voice, resid; int latency = 0; };

Split run(const std::vector<float>& x, float f0, float voiced, float strength) {
  Separator s;
  s.prepare(kSr, 2048, kHop, 1);
  Split r;
  r.latency = s.latencySamples();
  r.in = x;
  r.voice.resize(x.size());
  r.resid.resize(x.size());
  PitchFrame f{f0, voiced, voiced};
  for (size_t i = 0; i + kHop <= x.size(); i += kHop) {
    s.analyze(x.data() + i, f, strength);
    s.apply(0, x.data() + i, r.voice.data() + i, r.resid.data() + i);
  }
  return r;
}

double energy(const std::vector<float>& x, size_t from, size_t to) {
  double e = 0;
  for (size_t i = from; i < to && i < x.size(); ++i) e += static_cast<double>(x[i]) * x[i];
  return e;
}

// 4 kHz を超える成分だけを取り出す（簡単な高域通過：一次差分を 4 回）
std::vector<float> highpass4k(const std::vector<float>& x) {
  std::vector<float> y = x;
  const double rc = 1.0 / (2 * 3.14159265 * 4000), dt = 1.0 / kSr, a = rc / (rc + dt);
  for (int pass = 0; pass < 4; ++pass) {
    float prevX = y[0], prevY = 0;
    for (size_t i = 0; i < y.size(); ++i) {
      const float cur = y[i];
      const float out = static_cast<float>(a * (prevY + cur - prevX));
      prevX = cur; prevY = out; y[i] = out;
    }
  }
  return y;
}
} // namespace

TEST_CASE("sep_reconstruction") {
  auto x = testsig::vowel(kSr, 180, 0.5);
  auto n = testsig::whiteNoise(static_cast<int>(x.size()), 0.1f, 5);
  for (size_t i = 0; i < x.size(); ++i) x[i] += n[i];
  auto r = run(x, 180, 0.9f, 0.5f);
  float maxErr = 0;
  for (size_t i = r.latency; i + kHop < x.size(); ++i)
    maxErr = std::max(maxErr, std::abs(r.voice[i] + r.resid[i] - x[i - r.latency]));
  REQUIRE(maxErr < 1e-4f);
}

TEST_CASE("sep_vowel_is_voice") {
  auto x = testsig::vowel(kSr, 150, 1.0);
  auto r = run(x, 150, 0.95f, 0.5f);
  const size_t a = 10000, b = 40000;
  const double ev = energy(r.voice, a, b), er = energy(r.resid, a, b);
  INFO("voice share " << ev / (ev + er));
  REQUIRE(ev / (ev + er) >= 0.9);
}

TEST_CASE("sep_noise_is_residual") {
  auto x = testsig::whiteNoise(48000, 0.3f, 9);
  auto r = run(x, 0.f, 0.f, 0.5f);
  const double ev = energy(r.voice, 10000, 40000), er = energy(r.resid, 10000, 40000);
  REQUIRE(er / (ev + er) >= 0.95);
}

TEST_CASE("sep_sibilant_is_residual") {
  auto v = testsig::vowel(kSr, 150, 1.0);
  auto n = highpass4k(testsig::whiteNoise(static_cast<int>(v.size()), 0.3f, 11));
  std::vector<float> x(v.size());
  for (size_t i = 0; i < x.size(); ++i) x[i] = v[i] + n[i];
  auto r = run(x, 150, 0.9f, 0.5f);
  auto rh = highpass4k(r.resid), xh = highpass4k(x);
  const double eResid = energy(rh, 10000 + r.latency, 40000 + r.latency);
  const double eAll = energy(xh, 10000, 40000);
  INFO("residual share above 4 kHz " << eResid / eAll);
  REQUIRE(eResid / eAll >= 0.8);
}

TEST_CASE("sep_strength_extremes") {
  auto x = testsig::vowel(kSr, 150, 0.5);
  auto r = run(x, 150, 0.95f, 0.f);
  REQUIRE(energy(r.voice, 0, x.size()) < 1e-6 * energy(x, 0, x.size()));
}
