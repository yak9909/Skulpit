#include <catch2/catch_test_macros.hpp>
#include <cmath>

#include "TestSignals.h"
#include "skulpit/YinDetector.h"

using namespace skulpit;

namespace {
struct Result { PitchCandidate c[5]; int count = 0; float aper = 1.f; };
Result run(const std::vector<float>& x, double sr, int offset = 10000) {
  YinDetector y;
  y.prepare(sr);
  Result r;
  y.analyze(x.data() + offset, r.c, 5, r.count, r.aper);
  return r;
}
} // namespace

TEST_CASE("yin_sine_220") {
  auto r = run(testsig::sine(48000, 220, 1.0), 48000);
  REQUIRE(r.count >= 1);
  REQUIRE(std::abs(r.c[0].f0Hz - 220.f) <= 0.5f);
  REQUIRE(r.c[0].score > 0.9f);
}

TEST_CASE("yin_vowel_range") {
  for (double f : {80.0, 150.0, 300.0, 600.0}) {
    auto r = run(testsig::vowel(48000, f, 1.0), 48000);
    REQUIRE(r.count >= 1);
    INFO("f0 = " << f << " got " << r.c[0].f0Hz);
    REQUIRE(std::abs(r.c[0].f0Hz - f) <= 0.01 * f);
  }
}

TEST_CASE("yin_noise_unvoiced") {
  auto r = run(testsig::whiteNoise(48000, 0.5f, 7), 48000);
  REQUIRE(r.aper > 0.5f);
}

TEST_CASE("yin_has_octave_candidate") {
  auto r = run(testsig::vowel(48000, 150, 1.0), 48000);
  bool found = false;
  for (int i = 0; i < r.count; ++i)
    if (std::abs(r.c[i].f0Hz - 75.f) < 3.f || std::abs(r.c[i].f0Hz - 300.f) < 6.f) found = true;
  REQUIRE(found);
}
