#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

#include "AllocGuard.h"
#include "TestSignals.h"
#include "skulpit/WorldShifter.h"
#include "skulpit/StretchShifter.h"
#include "skulpit/Types.h"

using namespace skulpit;

namespace {
constexpr int kLat = 14400;
// f0（kHop ごと）と比率を与えて通し、遅れを除いた出力を返す
template <class F0, class Ratio>
std::vector<float> run(const std::vector<float>& x, F0 f0, Ratio ratio, float follow, double sr = 48000) {
  WorldShifter s;
  s.prepare(sr, 1, kLat);
  std::vector<float> in = x;
  in.resize((x.size() + kLat) / kHop * kHop + kHop, 0.f);
  std::vector<float> out(in.size(), 0.f);
  for (size_t i = 0; i + kHop <= in.size(); i += kHop) {
    const double t = (i + kHop / 2) / sr;
    const float f = i < x.size() ? static_cast<float>(f0(t)) : 0.f;
    const float* ip[1] = {in.data() + i};
    float* op[1] = {out.data() + i};
    s.process(ip, op, {static_cast<float>(ratio(t)), f, f > 0.f, follow, 0.f});
  }
  return {out.begin() + kLat, out.end()};
}
double corr(const std::vector<float>& a, const std::vector<float>& b, size_t from, size_t to) {
  double xy = 0, xx = 0, yy = 0;
  for (size_t i = from; i < to; ++i) { xy += a[i] * b[i]; xx += a[i] * a[i]; yy += b[i] * b[i]; }
  return xy / std::sqrt(xx * yy + 1e-20);
}
double tone(const std::vector<float>& y, double hz) {
  double re = 0, im = 0;
  for (int i = 0; i < 24000; ++i) {
    const double w = 0.5 - 0.5 * std::cos(2 * 3.14159265358979 * i / 24000), p = 2 * 3.14159265358979 * hz * i / 48000;
    re += w * y[24000 + i] * std::cos(p);
    im += w * y[24000 + i] * std::sin(p);
  }
  return re * re + im * im;
}
} // namespace

TEST_CASE("world_keeps_level_and_timbre") {
  // 比率 1 で作り直した音は、倍音ごとの大きさが元とほぼ同じになる（位相は変わるので波形は比べない）
  const auto x = testsig::vowel(48000, 150, 1.5);
  const auto y = run(x, [](double) { return 150.0; }, [](double) { return 1.0; }, 0.f);
  double worst = 0;
  for (int k = 1; k <= 20; ++k) {
    const double d = 10 * std::log10(tone(y, 150.0 * k) / tone(x, 150.0 * k));
    UNSCOPED_INFO("harmonic " << k << " dB " << d);
    worst = std::max(worst, std::abs(d));
  }
  REQUIRE(worst < 3.0);
}

TEST_CASE("world_ratio_accuracy") {
  const auto x = testsig::vowel(48000, 200, 1.5);
  for (double r : {0.5, 0.75, 1.5, 2.0}) for (float follow : {0.f, 1.f}) {
    const auto y = run(x, [](double) { return 200.0; }, [r](double) { return r; }, follow);
    const double f = testsig::estimateF0(y, 48000, 30000, 9600);
    INFO("ratio " << r << " follow " << follow << " got " << f);
    REQUIRE(std::abs(f - 200 * r) <= 0.01 * 200 * r);
  }
}

TEST_CASE("world_follow_moves_formants") {
  // 追従 0 なら最も強い倍音は元の共振（700 Hz 付近）のまま、追従 1 なら比率どおり 1050 Hz 付近へ動く
  const auto x = testsig::vowel(48000, 120, 1.5, {700, 2400, 3500});
  for (float follow : {0.f, 1.f}) {
    const auto y = run(x, [](double) { return 120.0; }, [](double) { return 1.5; }, follow);
    double best = 0, at = 0;
    for (int k = 1; k <= 20; ++k) { const double e = tone(y, 180.0 * k); if (e > best) { best = e; at = 180.0 * k; } }
    INFO("follow " << follow << " strongest " << at);
    if (follow == 0.f) CHECK(std::abs(at - 700) <= 100);
    else CHECK(std::abs(at - 1050) <= 100);
  }
}

TEST_CASE("world_fast_glide_hits_target") {
  // 215 → 135 Hz に 0.12 秒で下がる声を、一定の 277 Hz に
  std::vector<float> c;
  for (int ms = 0; ms < 1200; ++ms) c.push_back(static_cast<float>(215 * std::pow(135.0 / 215, std::clamp((ms - 500) / 120.0, 0.0, 1.0))));
  const auto x = testsig::vowelContour(48000, c);
  auto f0 = [&](double t) { return static_cast<double>(c[std::min<size_t>(c.size() - 1, static_cast<size_t>(t * 1000))]); };
  const auto y = run(x, f0, [&](double t) { return 277.0 / f0(t); }, 0.f);
  const int lag = static_cast<int>(std::lround(48000 / 277.0));
  double worst = 1;
  for (double t = 0.45; t < 0.7; t += 0.01) {
    const int a = static_cast<int>(t * 48000);
    double xy = 0, xx = 0, yy = 0;
    for (int i = 0; i < 1440; ++i) { xy += y[a + i] * y[a + i + lag]; xx += y[a + i] * y[a + i]; yy += y[a + i + lag] * y[a + i + lag]; }
    worst = std::min(worst, xy / std::sqrt(xx * yy + 1e-20));
  }
  INFO("worst " << worst);
  REQUIRE(worst > 0.85);
}

TEST_CASE("world_fits_stretch_latency") {
  // 方式を替えても遅れを同じにできること（WORLD 型に要る長さが Stretch の遅れに収まる）
  for (double sr : {22050.0, 44100.0, 48000.0, 96000.0, 192000.0}) {
    StretchShifter s;
    s.prepare(sr, 1);
    INFO("sr " << sr << " psola " << WorldShifter::minLatency(sr) << " stretch " << s.latencySamples());
    CHECK(WorldShifter::minLatency(sr) <= s.latencySamples());
  }
}

TEST_CASE("world_survives_odd_input") {
  // 声の有無が細かく切り替わる、F0 が飛ぶ、無音、比率の端：落ちず、有限で、確保もしない
  WorldShifter s;
  for (double sr : {44100.0, 48000.0, 96000.0}) {
    s.prepare(sr, 2, static_cast<int>(0.3 * sr));
    const auto n = testsig::whiteNoise(static_cast<int>(sr) / kHop * kHop, 0.5f, 3);
    std::vector<float> l(kHop), r(kHop);
    float peak = 0;
    const AllocGuard g;
    for (size_t i = 0, h = 0; i + kHop <= n.size(); i += kHop, ++h) {
      const float* in[2] = {n.data() + i, n.data() + i};
      float* out[2] = {l.data(), r.data()};
      const bool v = (h / 3) % 4 != 0 && h % 200 < 150;
      s.process(in, out, {h % 7 == 0 ? 4.f : 0.25f, v ? (h % 5 ? 900.f : 61.f) : 0.f, v, 0.5f, h % 2 ? 12.f : -12.f});
      for (int k = 0; k < kHop; ++k) { if (!std::isfinite(l[k]) || l[k] != r[k]) peak = 1e9f; peak = std::max(peak, std::abs(l[k])); }
    }
    const long allocs = g.count();  // 下の表示文の確保を数えないよう、先に控える
    INFO("sr " << sr << " peak " << peak);
    CHECK(allocs == 0);
    CHECK(peak < 30.f);  // 高さがでたらめな雑音の作り直し。本体では元の音の +6 dB までに抑える
  }
}

TEST_CASE("world_stereo_same_as_mono_and_shared_voices") {
  // L/R が同じ音なら、ステレオで作っても 1 チャンネルで作ったのと同じ。
  // 同じ条件の 2 つ目の声は、1 つ目の測定を使い回しても、単独で作ったのと同じ
  const auto x = testsig::vowel(48000, 150, 1.0);
  const auto mono = run(x, [](double) { return 150.0; }, [](double) { return 1.26; }, 0.f);
  WorldShifter a, b;
  a.prepare(48000, 2, kLat);
  b.prepare(48000, 2, kLat);
  const WorldShifter* donors[1] = {&a};
  b.setDonors(donors, 1);
  std::vector<float> in = x;
  in.resize((x.size() + kLat) / kHop * kHop + kHop, 0.f);
  std::vector<float> l(in.size()), r(in.size()), l2(in.size()), r2(in.size());
  for (size_t i = 0; i + kHop <= in.size(); i += kHop) {
    const float f = i < x.size() ? 150.f : 0.f;
    const float* ip[2] = {in.data() + i, in.data() + i};
    float* op[2] = {l.data() + i, r.data() + i};
    float* op2[2] = {l2.data() + i, r2.data() + i};
    a.process(ip, op, {1.26f, f, f > 0.f, 0.f, 0.f});
    b.process(ip, op2, {1.26f, f, f > 0.f, 0.f, 0.f});
  }
  double worst = 0;
  for (size_t i = 0; i < mono.size(); ++i) {
    worst = std::max<double>(worst, std::abs(l[i + kLat] - mono[i]));
    worst = std::max<double>(worst, std::abs(r[i + kLat] - mono[i]));
    worst = std::max<double>(worst, std::abs(l2[i + kLat] - mono[i]));
  }
  INFO("worst " << worst);
  CHECK(worst < 1e-4);
}
