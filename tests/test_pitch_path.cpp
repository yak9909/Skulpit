#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

#include "skulpit/PitchPath.h"

using namespace skulpit;

namespace {
// 高さ hz に山（高さ peak）を持つ分布。hz2 にも山（peak2）を置ける
std::vector<float> dist(float hz, float peak, float hz2 = 0.f, float peak2 = 0.f) {
  std::vector<float> l(PitchPath::kBins, 0.f);
  for (int i = 0; i < PitchPath::kBins; ++i) {
    auto bump = [&](float h, float p) { const float d = (PitchPath::binOf(h) - i) / 0.8f; return p * std::exp(-0.5f * d * d); };
    if (hz > 0) l[i] += bump(hz, peak);
    if (hz2 > 0) l[i] += bump(hz2, peak2);
  }
  return l;
}
struct In { std::vector<float> l; float conf, db = -15.f, high = 0.05f; };
std::vector<float> run(std::vector<In> in, float strength = 0.5f) {
  PitchPath p;
  p.setVoicing(strength);
  p.reset();
  std::vector<float> out;
  const size_t n = in.size();
  for (size_t i = 0; i < n + PitchPath::kLatency; ++i) {
    const In f = i < n ? in[i] : In{std::vector<float>(PitchPath::kBins, 0.f), 0.f, -80.f, 0.f};
    const float hz = p.push(f.l.data(), f.conf, f.db, f.high);
    if (i >= static_cast<size_t>(PitchPath::kLatency)) out.push_back(hz);
  }
  return out;
}
double semis(double a, double b) { return 12 * std::log2(a / b); }
} // namespace

TEST_CASE("path_ignores_octave_flips") {
  // 215 → 130 Hz に下がる途中で、分布の一番高い山が 2 倍の高さと行き来する（test_A の 43.4 秒と同じ形）
  std::vector<In> in;
  std::vector<double> truth;
  for (int i = 0; i < 40; ++i) {
    const double f = 215 * std::pow(130.0 / 215, std::clamp((i - 14) / 10.0, 0.0, 1.0));
    const bool flip = i >= 16 && i < 22 && i % 2 == 0;
    in.push_back({dist(static_cast<float>(f), flip ? 6.f : 8.f, static_cast<float>(2 * f), flip ? 7.5f : 4.f), 0.65f});
    truth.push_back(f);
  }
  const auto out = run(in);
  for (size_t i = 1; i + 1 < out.size(); ++i) {
    INFO("frame " << i << " truth " << truth[i] << " got " << out[i]);
    REQUIRE(out[i] > 0.f);
    REQUIRE(std::abs(semis(out[i], truth[i])) < 1.0);
  }
}

TEST_CASE("path_keeps_low_confidence_voice") {
  // 音の悪い素材：確信度は 0.3 前後でも、高さがつながって動いていれば声
  std::vector<In> in;
  for (int i = 0; i < 40; ++i) in.push_back({dist(290.f - 3 * i, 7.f), i < 8 ? 0.7f : 0.3f});
  const auto out = run(in);
  for (size_t i = 0; i < out.size(); ++i) { INFO("frame " << i); REQUIRE(out[i] > 0.f); }
}

TEST_CASE("path_rejects_noise_sibilant_and_background") {
  std::vector<In> voice(20, In{dist(200, 8), 0.9f});
  auto after = [&](In f) {
    auto in = voice;
    for (int i = 0; i < 20; ++i) in.push_back(f);
    const auto out = run(in);
    int v = 0;
    for (int i = 23; i < 40; ++i) v += out[i] > 0.f;
    return v;
  };
  CHECK(after({std::vector<float>(PitchPath::kBins, 0.f), 0.03f}) == 0);       // 高さの手がかりが無い
  CHECK(after({dist(380, 4), 0.1f, -18.f, 0.8f}) == 0);                        // サ行（高域が主）
  CHECK(after({dist(82, 4), 0.2f, -42.f}) == 0);                               // 声よりずっと小さい背景のうなり
}

TEST_CASE("path_strength_monotonic") {
  // 「声として扱う強さ」を上げるほど、声とみなすコマが増える（減ることはない）
  std::vector<In> in;
  for (int i = 0; i < 60; ++i) in.push_back({dist(200, 2.f + 0.08f * i), 0.1f + 0.5f * i / 59});
  int last = -1, first = -1;
  for (float s : {0.f, 0.25f, 0.5f, 0.75f, 1.f}) {
    const auto out = run(in, s);
    const int voiced = static_cast<int>(std::count_if(out.begin(), out.end(), [](float f) { return f > 0.f; }));
    INFO("strength " << s << " voiced " << voiced << " before " << last);
    CHECK(voiced >= last);
    if (first < 0) first = voiced;
    last = voiced;
  }
  CHECK(last > first);
}

TEST_CASE("path_is_not_pulled_by_idle_bias") {
  // モデルは自信が無いと 370〜380 Hz 付近に山を出す。313 → 157 Hz に下がる声が、その山に引かれないこと（test_B の 9.75 秒と同じ形）
  std::vector<In> in;
  std::vector<double> truth;
  for (int i = 0; i < 12; ++i) { in.push_back({dist(330, 8), 0.8f}); truth.push_back(330); }
  const double fall[] = {313, 297, 278, 256, 236, 209, 193, 178, 171, 158};
  for (double f : fall) { in.push_back({dist(static_cast<float>(f), 6.f, 375, 7.f), 0.6f, -14.f, 0.7f}); truth.push_back(f); }
  const auto out = run(in);
  for (size_t i = 1; i + 1 < out.size(); ++i) {
    INFO("frame " << i << " truth " << truth[i] << " got " << out[i]);
    REQUIRE(out[i] > 0.f);
    REQUIRE(std::abs(semis(out[i], truth[i])) < 1.5);
  }
}
