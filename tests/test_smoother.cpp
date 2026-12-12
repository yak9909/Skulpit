#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <random>
#include <vector>

#include "skulpit/PitchSmoother.h"

using namespace skulpit;

namespace {
std::vector<PitchFrame> run(const std::vector<PitchFrame>& in) {
  PitchSmoother s;
  s.prepare(28);
  std::vector<PitchFrame> out;
  for (size_t i = 0; i < in.size() + 28; ++i) {
    PitchFrame f = i < in.size() ? in[i] : PitchFrame{};
    PitchFrame o = s.push(f);
    if (i >= 28) out.push_back(o);
  }
  return out;
}
std::vector<PitchFrame> steady(int n, float hz) { return std::vector<PitchFrame>(n, PitchFrame{hz, 0.95f, 0.95f}); }
} // namespace

TEST_CASE("smoother_single_dip_stays_voiced") {
  auto in = steady(60, 200);
  in[30].confidence = 0.4f;
  auto out = run(in);
  for (int i = 5; i < 55; ++i) REQUIRE(out[i].f0Hz > 0.f);
}

TEST_CASE("smoother_bridges_short_gap") {
  auto in = steady(30, 200);
  for (int i = 0; i < 16; ++i) in.push_back(PitchFrame{0.f, 0.f, 0.f});
  auto b = steady(30, 250);
  in.insert(in.end(), b.begin(), b.end());
  auto out = run(in);
  for (int i = 30; i < 46; ++i) {
    INFO("frame " << i << " f0 " << out[i].f0Hz);
    REQUIRE(out[i].f0Hz >= 199.f);
    REQUIRE(out[i].f0Hz <= 251.f);
  }
}

TEST_CASE("smoother_keeps_real_jump") {
  auto in = steady(40, 200);
  auto b = steady(40, 300);
  in.insert(in.end(), b.begin(), b.end());
  auto out = run(in);
  for (int i = 42; i < 75; ++i) REQUIRE(std::abs(out[i].f0Hz - 300.f) < 1.f);
  for (int i = 5; i < 38; ++i) REQUIRE(std::abs(out[i].f0Hz - 200.f) < 1.f);
}

TEST_CASE("smoother_reduces_jitter") {
  std::mt19937 rng(3);
  std::normal_distribution<float> d(0.f, 30.f);
  std::vector<PitchFrame> in;
  for (int i = 0; i < 400; ++i) in.push_back(PitchFrame{200.f * std::exp2(d(rng) / 1200.f), 0.95f, 0.95f});
  auto out = run(in);
  auto sd = [](const std::vector<PitchFrame>& v, int a, int b) {
    double m = 0, s = 0;
    for (int i = a; i < b; ++i) m += 1200 * std::log2(v[i].f0Hz / 200.0);
    m /= (b - a);
    for (int i = a; i < b; ++i) { const double c = 1200 * std::log2(v[i].f0Hz / 200.0) - m; s += c * c; }
    return std::sqrt(s / (b - a));
  };
  REQUIRE(sd(out, 10, 390) <= 0.5 * sd(in, 10, 390));
}

TEST_CASE("smoother_short_blip_is_unvoiced") {
  std::vector<PitchFrame> in(30, PitchFrame{});
  for (int i = 0; i < 3; ++i) in.push_back(PitchFrame{200.f, 0.9f, 0.9f});
  for (int i = 0; i < 30; ++i) in.push_back(PitchFrame{});
  auto out = run(in);
  for (auto& f : out) REQUIRE(f.f0Hz == 0.f);
}

TEST_CASE("smoother_keeps_fading_tail") {
  // 声の消え際は確信度が下がっていくが、高さが続いている間は声のままにする（素材 test_A の 2.04〜2.07 秒の値）
  auto in = steady(40, 200);
  for (float c : {0.65f, 0.52f, 0.37f, 0.30f, 0.20f}) for (int k = 0; k < 4; ++k) in.push_back(PitchFrame{150.f, c, c});
  for (int i = 0; i < 60; ++i) in.push_back(PitchFrame{});
  auto out = run(in);
  for (int i = 40; i < 60; ++i) { INFO("frame " << i); REQUIRE(out[i].f0Hz > 0.f); }
  REQUIRE(out[62].f0Hz == 0.f);
}

TEST_CASE("smoother_drops_unrelated_low_confidence") {
  // 確信度が低く、高さも飛んでいるフレーム（子音など）は、消え際として扱わない
  auto in = steady(40, 200);
  for (float c : {0.30f, 0.25f, 0.20f}) for (int k = 0; k < 10; ++k) in.push_back(PitchFrame{1242.f, c, c});
  for (int i = 0; i < 40; ++i) in.push_back(PitchFrame{});
  auto out = run(in);
  for (int i = 41; i < 70; ++i) { INFO("frame " << i); REQUIRE(out[i].f0Hz == 0.f); }
}
