#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <complex>
#include <random>
#include <vector>

#include "TestSignals.h"
#include "skulpit/Fft.h"

using skulpit::Fft;

TEST_CASE("fft_roundtrip") {
  const int n = 1024;
  std::mt19937 rng(1);
  std::uniform_real_distribution<float> d(-1.f, 1.f);
  std::vector<float> x(n), y(n);
  for (auto& v : x) v = d(rng);
  std::vector<std::complex<float>> X(n / 2 + 1);
  Fft fft(n);
  fft.forward(x.data(), X.data());
  fft.inverse(X.data(), y.data());
  float maxErr = 0;
  for (int i = 0; i < n; ++i) maxErr = std::max(maxErr, std::abs(x[i] - y[i]));
  REQUIRE(maxErr < 1e-5f);
}

TEST_CASE("fft_sine_peak") {
  const int n = 4096;
  auto x = testsig::sine(48000, 1000, 0.1);
  std::vector<std::complex<float>> X(n / 2 + 1);
  Fft fft(n);
  fft.forward(x.data(), X.data());
  int best = 0;
  for (int k = 1; k <= n / 2; ++k)
    if (std::abs(X[k]) > std::abs(X[best])) best = k;
  REQUIRE(best == static_cast<int>(std::lround(1000.0 * n / 48000.0)));
}

#include <chrono>
TEST_CASE("fft_debug_speed", "[.debug]") {
  Fft fft(2048);
  std::vector<float> x(2048, 0.1f);
  std::vector<std::complex<float>> X(1025);
  const auto t0 = std::chrono::steady_clock::now();
  for (int i = 0; i < 10000; ++i) { fft.forward(x.data(), X.data()); fft.inverse(X.data(), x.data()); }
  printf("us per fft: %.2f\n", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() / 20000 * 1e6);
}
