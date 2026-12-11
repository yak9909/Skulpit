#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "TestSignals.h"
#include "skulpit/StretchShifter.h"
#include "skulpit/Types.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;
// mono を L=R のステレオとして通し、L を返す（rightOut があれば R も返す）
std::vector<float> run(const std::vector<float>& x, float ratio, int switchAt = -1, float ratio2 = 1.f,
                       std::vector<float>* rightOut = nullptr) {
  StretchShifter s;
  s.prepare(kSr, 2, kHop);
  std::vector<float> l(x.size(), 0.f), r(x.size(), 0.f);
  for (size_t i = 0; i + kHop <= x.size(); i += kHop) {
    const float rt = (switchAt >= 0 && static_cast<int>(i) >= switchAt) ? ratio2 : ratio;
    const float* in[2] = {x.data() + i, x.data() + i};
    float* out[2] = {l.data() + i, r.data() + i};
    s.process(const_cast<float* const*>(in), out, 2, kHop, rt, false, 0.f);
  }
  if (rightOut) *rightOut = r;
  return l;
}
} // namespace

TEST_CASE("stretch_ratio_accuracy") {
  auto x = testsig::vowel(kSr, 200, 1.5);
  for (float r : {0.5f, 0.75f, 1.5f, 2.0f}) {
    auto y = run(x, r);
    const double f0 = testsig::estimateF0(y, kSr, 36000, 9600);
    INFO("ratio " << r << " got " << f0);
    REQUIRE(std::abs(f0 - 200.0 * r) <= 0.01 * 200.0 * r);
  }
}

TEST_CASE("stretch_stereo_identical") {
  auto x = testsig::vowel(kSr, 170, 1.0);
  std::vector<float> r;
  auto l = run(x, 1.3f, -1, 1.f, &r);
  float d = 0;
  for (size_t i = 0; i < l.size(); ++i) d = std::max(d, std::abs(l[i] - r[i]));
  REQUIRE(d < 1e-3f);  // Signalsmith の内部の計算誤差（約 -78 dB）は許す
}

TEST_CASE("stretch_latency") {
  StretchShifter s;
  s.prepare(kSr, 1, kHop);
  const int lat = s.latencySamples();
  std::vector<float> x(lat + 48000, 0.f), y(x.size(), 0.f);
  x[5000] = 1.f;
  for (size_t i = 0; i + kHop <= x.size(); i += kHop) {
    const float* in[1] = {x.data() + i};
    float* out[1] = {y.data() + i};
    s.process(const_cast<float* const*>(in), out, 1, kHop, 1.f, false, 0.f);
  }
  size_t peak = 0;
  for (size_t i = 0; i < y.size(); ++i) if (std::abs(y[i]) > std::abs(y[peak])) peak = i;
  INFO("latency " << lat << " peak " << peak);
  REQUIRE(std::abs(static_cast<long>(peak) - (5000 + lat)) <= 2);
}

TEST_CASE("stretch_ratio_glide_no_click") {
  auto x = testsig::vowel(kSr, 200, 1.0);
  auto y = run(x, 1.f, 24000, 1.5f);
  float dx = 0, dy = 0;
  for (size_t i = 1; i < x.size(); ++i) {
    dx = std::max(dx, std::abs(x[i] - x[i - 1]));
    dy = std::max(dy, std::abs(y[i] - y[i - 1]));
  }
  REQUIRE(dy <= 4.f * dx);
}
