#include <catch2/catch_test_macros.hpp>
#include <cmath>
#include <vector>

#include "TestSignals.h"
#include "skulpit/OnnxDetector.h"
#include "skulpit/PitchRefiner.h"
#include "skulpit/Types.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;
double cents(double a, double b) { return 1200.0 * std::log2(a / b); }
float refineAt(const std::vector<float>& x, double truth, double coarseErr) {
  PitchRefiner r;
  r.prepare(kSr);
  const int start = 24000 - r.frameLength() / 2;
  return r.refine(x.data() + start, static_cast<float>(truth * (1.0 + coarseErr)));
}
} // namespace

TEST_CASE("refine_precision") {
  for (double f : {150.0, 220.0, 330.0})
    for (double e : {-0.04, 0.0, 0.04}) {
      auto x = testsig::vowel(kSr, f, 1.0);
      const float got = refineAt(x, f, e);
      INFO("f0 " << f << " coarse err " << e << " got " << got);
      REQUIRE(std::abs(cents(got, f)) <= 5.0);
    }
}

TEST_CASE("refine_low_voice") {
  auto x = testsig::vowel(kSr, 95, 1.0);
  REQUIRE(std::abs(cents(refineAt(x, 95, 0.03), 95)) <= 5.0);
}

TEST_CASE("refine_noisy") {
  auto x = testsig::vowel(kSr, 180, 1.0);
  double p = 0;
  for (float v : x) p += v * v;
  auto n = testsig::whiteNoise(static_cast<int>(x.size()), static_cast<float>(std::sqrt(3.0 * p / x.size() / 10.0)), 4);
  for (size_t i = 0; i < x.size(); ++i) x[i] += n[i];
  REQUIRE(std::abs(cents(refineAt(x, 180, -0.03), 180)) <= 10.0);
}

TEST_CASE("onnx_step_alignment") {
  // 200 Hz の母音から 300 Hz の母音へ 1.0 秒で切り替える
  auto a = testsig::vowel(kSr, 200, 1.0), b = testsig::vowel(kSr, 300, 1.0);
  std::vector<float> x = a;
  x.insert(x.end(), b.begin(), b.end());
  OnnxDetector d;
  REQUIRE(d.load(SKULPIT_MODEL_PATH));
  d.prepare(kSr);
  const int lat = d.latencySamples();
  x.resize(x.size() + lat + kHop, 0.f);
  int switchHop = -1;
  for (size_t i = 0, h = 0; i + kHop <= x.size(); i += kHop, ++h) {
    PitchCandidate c[1]; int n = 0; float aper = 1.f;
    d.push(x.data() + i, c, 1, n, aper);
    const long frame = static_cast<long>(h) - lat / kHop;
    if (frame > 300 && switchHop < 0 && n > 0 && c[0].f0Hz > 250.f) switchHop = static_cast<int>(frame);
  }
  // 真の切り替わりは 48000 サンプル = hop 375。中心が 250 Hz を超えるのはその付近
  INFO("switch detected at hop " << switchHop);
  REQUIRE(std::abs(switchHop - 375) <= 1);
}
