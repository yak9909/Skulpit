#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <complex>
#include <vector>

#include "TestSignals.h"
#include "skulpit/Envelope.h"
#include "skulpit/Fft.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;
constexpr int kN = 2048;

std::vector<float> logMagOfVowel() {
  auto x = testsig::vowel(kSr, 150, 0.5);
  auto w = hann(kN);
  std::vector<float> fr(kN);
  for (int i = 0; i < kN; ++i) fr[i] = x[8000 + i] * w[i];
  std::vector<std::complex<float>> X(kN / 2 + 1);
  Fft fft(kN);
  fft.forward(fr.data(), X.data());
  std::vector<float> lm(kN / 2 + 1);
  for (size_t k = 0; k < lm.size(); ++k) lm[k] = std::log(std::abs(X[k]) + 1e-9f);
  return lm;
}

bool hasPeakNear(const std::vector<float>& env, double hz) {
  const double binHz = kSr / kN;
  const int lo = static_cast<int>(0.9 * hz / binHz), hi = static_cast<int>(1.1 * hz / binHz) + 1;
  for (int k = lo; k <= hi; ++k)
    if (env[k] >= env[k - 1] && env[k] >= env[k + 1] && env[k] > env[k - 3] && env[k] > env[k + 3]) return true;
  return false;
}

void checkFormants(FormantMode mode) {
  auto lm = logMagOfVowel();
  EnvelopeEstimator e;
  e.prepare(kN, kSr);
  std::vector<float> env(lm.size());
  e.estimate(mode, lm.data(), 150.f, env.data());
  for (double f : {700.0, 1220.0, 2600.0}) {
    INFO("formant " << f);
    REQUIRE(hasPeakNear(env, f));
  }
}
} // namespace

TEST_CASE("env_finds_formants_cepstrum") { checkFormants(FormantMode::Cepstrum); }
TEST_CASE("env_finds_formants_lpc") { checkFormants(FormantMode::Lpc); }
TEST_CASE("env_finds_formants_true_envelope") { checkFormants(FormantMode::TrueEnvelope); }

TEST_CASE("env_true_envelope_above_peaks") {
  auto lm = logMagOfVowel();
  EnvelopeEstimator e;
  e.prepare(kN, kSr);
  std::vector<float> env(lm.size());
  e.estimate(FormantMode::TrueEnvelope, lm.data(), 150.f, env.data());
  const double binHz = kSr / kN;
  const float oneDb = std::log(10.f) / 20.f;
  for (int m = 1; m * 150 < 5000; ++m) {
    const int c = static_cast<int>(std::lround(m * 150 / binHz));
    int k = c;
    for (int j = c - 2; j <= c + 2; ++j) if (lm[j] > lm[k]) k = j;
    INFO("harmonic " << m << " env " << env[k] << " mag " << lm[k]);
    REQUIRE(env[k] >= lm[k] - oneDb);
  }
}
