#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "skulpit/PitchTracker.h"

using namespace skulpit;

namespace {
constexpr int L = 8;
// hz の並びを入れ、出力（遅れを除いた分）を返す。wrongAt のフレームだけ 2 倍を 1 位にする。
std::vector<float> feed(const std::vector<float>& hz, int wrongAt = -1) {
  PitchTracker t;
  t.prepare(L, 5);
  std::vector<float> out;
  for (size_t i = 0; i < hz.size() + L; ++i) {
    PitchCandidate c[2];
    int n = 0;
    float aper = 1.f;
    if (i < hz.size()) {
      const float f = hz[i];
      if (static_cast<int>(i) == wrongAt) {
        c[0] = {2 * f, 1.0f}; c[1] = {f, 0.9f}; n = 2;
      } else {
        c[0] = {f, 0.98f}; c[1] = {f / 2, 0.9f}; n = 2;
      }
      aper = 0.02f;
    }
    PitchFrame fr = t.push(c, n, aper);
    if (i >= static_cast<size_t>(L)) out.push_back(fr.f0Hz);
  }
  return out;
}
} // namespace

TEST_CASE("tracker_fixes_single_octave_error") {
  std::vector<float> hz(30, 200.f);
  auto out = feed(hz, 15);
  REQUIRE(out.size() >= 30);
  for (int i = 0; i < 30; ++i) {
    INFO("frame " << i << " = " << out[i]);
    REQUIRE(std::abs(out[i] - 200.f) <= 1.f);
  }
}

TEST_CASE("tracker_follows_real_jump") {
  std::vector<float> hz(30, 200.f);
  hz.insert(hz.end(), 30, 300.f);
  auto out = feed(hz);
  for (int i = 32; i < 60; ++i) {
    INFO("frame " << i << " = " << out[i]);
    REQUIRE(std::abs(out[i] - 300.f) <= 1.f);
  }
  for (int i = 0; i < 28; ++i) REQUIRE(std::abs(out[i] - 200.f) <= 1.f);
}

TEST_CASE("tracker_latency") {
  PitchTracker t;
  t.prepare(L, 5);
  REQUIRE(t.latencyFrames() == L);
}

TEST_CASE("tracker_reset") {
  PitchTracker t;
  t.prepare(L, 5);
  PitchCandidate c{200.f, 0.98f};
  for (int i = 0; i < 20; ++i) t.push(&c, 1, 0.02f);
  t.reset();
  for (int i = 0; i < L; ++i) REQUIRE(t.push(&c, 1, 0.02f).f0Hz == 0.f);
  REQUIRE(t.push(&c, 1, 0.02f).f0Hz > 0.f);
}
