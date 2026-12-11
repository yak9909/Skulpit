#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "TestSignals.h"
#include "skulpit/NoiseBlender.h"
#include "skulpit/Types.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;
std::vector<float> blend(const std::vector<float>& x, float f0, float voiced, float amount) {
  NoiseBlender b;
  b.prepare(kSr, kHop);
  std::vector<float> y(x.size());
  for (size_t i = 0; i + kHop <= x.size(); i += kHop) b.process(x.data() + i, f0, voiced, amount, y.data() + i);
  return y;
}
} // namespace

TEST_CASE("blend_amount_zero_is_identity") {
  auto x = testsig::whiteNoise(48000, 0.3f, 1);
  auto y = blend(x, 200, 1, 0);
  for (size_t i = 0; i < 47872; ++i) REQUIRE(y[i] == x[i]);
}

TEST_CASE("blend_energy_preserved") {
  auto x = testsig::whiteNoise(48000, 0.3f, 2);
  auto y = blend(x, 200, 1, 1);
  double ex = 0, ey = 0;
  for (size_t i = 0; i < 47872; ++i) { ex += x[i] * x[i]; ey += y[i] * y[i]; }
  const double r = std::sqrt(ey / ex);
  REQUIRE(r >= 0.95);
  REQUIRE(r <= 1.05);
}

TEST_CASE("blend_is_periodic") {
  auto x = testsig::whiteNoise(48000, 0.3f, 3);
  auto y = blend(x, 200, 1, 1);
  std::vector<float> e(y.size());
  for (size_t i = 0; i < y.size(); ++i) e[i] = y[i] * y[i];
  // 二乗（包絡）の自己相関：周期 240 サンプルで、半周期 120 より大きい
  auto ac = [&](int lag) {
    double s = 0;
    for (size_t i = 0; i + lag < 47000; ++i) s += (e[i] - 0.045) * (e[i + lag] - 0.045);
    return s;
  };
  REQUIRE(ac(240) > ac(120));
  REQUIRE(ac(240) > 0);
}

TEST_CASE("blend_unvoiced_is_identity") {
  auto x = testsig::whiteNoise(48000, 0.3f, 4);
  auto y = blend(x, 200, 0, 1);
  for (size_t i = 0; i < 47872; ++i) REQUIRE(y[i] == x[i]);
}
