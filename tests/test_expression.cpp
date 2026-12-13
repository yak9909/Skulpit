#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <vector>

#include "TestSignals.h"
#include "skulpit/Engine.h"
#include "skulpit/TargetPitch.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;
int hops(double sec) { return static_cast<int>(sec * kSr / kHop); }
TargetPitch make() {
  TargetPitch t;
  t.prepare(kSr, kHop);
  t.setSource(TargetSource::Midi);
  return t;
}
// 目標の高さ（半音）を sec 秒ぶん進めて集める
std::vector<float> advance(TargetPitch& t, const Params& p, double sec, float src = 200.f) {
  std::vector<float> v;
  for (int i = 0; i < hops(sec); ++i) { const float hz = t.next(src, p); v.push_back(hz > 0 ? hzToMidi(hz) : 0.f); }
  return v;
}
} // namespace

TEST_CASE("vibrato_starts_after_delay") {
  auto t = make();
  Params p;
  p.retuneMs = 0;
  p.vibratoSemis = 0.5f;
  p.vibratoHz = 5.f;
  p.vibratoDelayMs = 400;
  t.noteOn(60);
  const auto v = advance(t, p, 2.0);
  for (int i = 0; i < hops(0.39); ++i) REQUIRE(std::abs(v[i] - 60.f) < 1e-3f);
  const auto [lo, hi] = std::minmax_element(v.begin() + hops(1.0), v.end());
  INFO("range " << *lo << " to " << *hi);
  CHECK(std::abs(*lo - 59.5f) < 0.02f);
  CHECK(std::abs(*hi - 60.5f) < 0.02f);
  int up = 0;  // 1 秒に 5 回揺れる
  for (int i = hops(1.0) + 1; i < hops(2.0); ++i) up += v[i - 1] < 60.f && v[i] >= 60.f;
  CHECK(std::abs(up - 5) <= 1);
  for (size_t i = 1; i < v.size(); ++i) REQUIRE(std::abs(v[i] - v[i - 1]) < 0.06f);  // 急に動かない
}

TEST_CASE("vibrato_survives_consonant_and_restarts_per_note") {
  auto t = make();
  Params p;
  p.retuneMs = 0;
  p.vibratoSemis = 0.5f;
  p.vibratoDelayMs = 300;
  t.noteOn(60);
  advance(t, p, 1.0);
  advance(t, p, 0.1, 0.f);  // 子音で声が途切れても、同じノートなら揺れは続く
  auto v = advance(t, p, 0.2);
  CHECK(*std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end()) > 0.5f);
  t.noteOff(60);
  t.noteOn(60);  // 同じ高さでも、弾き直せば始めから
  v = advance(t, p, 0.29);
  for (float n : v) REQUIRE(std::abs(n - 60.f) < 1e-3f);
}

TEST_CASE("legato_keeps_expression_across_overlapping_notes") {
  // モノはノートが変わるたびにビブラートをかけ直す。レガートは、重なって移ったときは続ける
  for (const bool legato : {false, true}) {
    auto t = make();
    Params p;
    p.retuneMs = 0;
    p.vibratoSemis = 0.5f;
    p.vibratoDelayMs = 300;
    p.legato = legato;
    t.noteOn(60);
    advance(t, p, 1.0);
    t.noteOn(64);  // 60 を押したまま
    advance(t, p, 0.01);
    t.noteOff(60);
    const auto v = advance(t, p, 0.25);
    const float range = *std::max_element(v.begin(), v.end()) - *std::min_element(v.begin(), v.end());
    INFO("legato " << legato << " range " << range);
    CHECK((legato ? range > 0.5f : range < 1e-3f));
    CHECK(std::abs(v.front() - 64.f) < 0.6f);
  }
}

TEST_CASE("scoop_rises_into_each_note") {
  auto t = make();
  Params p;
  p.retuneMs = 0;
  p.scoopSemis = 3.f;
  p.scoopMs = 200;
  t.noteOn(60);
  advance(t, p, 0.1, 0.f);  // 声が始まる前は数えない
  auto v = advance(t, p, 0.5);
  CHECK(std::abs(v[0] - 57.f) < 0.1f);
  CHECK(v[hops(0.1)] > 58.f);
  CHECK(v[hops(0.1)] < 59.5f);
  CHECK(std::abs(v[hops(0.21)] - 60.f) < 1e-3f);
  for (size_t i = 1; i < v.size(); ++i) REQUIRE(v[i] >= v[i - 1] - 1e-4f);
  advance(t, p, 0.05, 0.f);
  CHECK(std::abs(advance(t, p, 0.01)[0] - 60.f) < 1e-3f);  // 同じノートの中では繰り返さない
  t.noteOff(60);
  t.noteOn(64);
  CHECK(std::abs(advance(t, p, 0.01)[0] - 61.f) < 0.1f);
}

TEST_CASE("expression_applies_to_chords_and_sound") {
  // 和音の全部の音に付き、出てくる音も実際に揺れる
  auto t = make();
  Params p;
  p.retuneMs = 0;
  p.vibratoSemis = 1.f;
  p.vibratoDelayMs = 0;
  t.noteOn(60);
  t.noteOn(67);
  std::array<float, kVoices> out;
  float lo[2] = {999, 999}, hi[2] = {0, 0};
  for (int i = 0; i < hops(1.5); ++i) {
    t.next(200.f, p, out);
    if (i < hops(0.8)) continue;
    int k = 0;
    for (float f : out) if (f > 0.f && k < 2) { lo[k] = std::min(lo[k], hzToMidi(f)); hi[k] = std::max(hi[k], hzToMidi(f)); ++k; }
    REQUIRE(k == 2);
  }
  for (int k = 0; k < 2; ++k) CHECK(std::abs(hi[k] - lo[k] - 2.f) < 0.05f);

  Engine e;
  e.setParams(p);
  e.prepare(kSr, 512, 1, SKULPIT_MODEL_PATH);
  e.target().setSource(TargetSource::Fixed);
  e.target().setFixedNote(57);
  auto x = testsig::vowel(kSr, 150, 2.5);
  const int lat = e.latencySamples();
  x.resize(x.size() + static_cast<size_t>(lat), 0.f);
  float* ch[1] = {x.data()};
  e.process(ch, 1, static_cast<int>(x.size()));
  double least = 1e9, most = 0;
  for (double at = 1.0; at < 2.0; at += 0.01) {
    const double f = testsig::estimateF0(x, kSr, lat + static_cast<int>(at * kSr), 1600);
    least = std::min(least, f);
    most = std::max(most, f);
  }
  INFO("from " << least << " to " << most);
  CHECK(least < 212);  // 220 Hz ± 1 半音 = 207.7〜233.1
  CHECK(most > 228);
}

TEST_CASE("sibilance_gain_only_touches_hiss") {
  // 母音 → サ行のような高い雑音 → 母音 → 低い雑音
  auto v = testsig::vowel(kSr, 150, 0.8);
  auto hiss = testsig::whiteNoise(38400, 0.2f, 4), rumble = testsig::whiteNoise(38400, 0.4f, 5);
  for (int pass = 0; pass < 3; ++pass) for (size_t i = hiss.size() - 1; i > 0; --i) hiss[i] = 0.5f * (hiss[i] - hiss[i - 1]);
  for (int pass = 0; pass < 12; ++pass) for (size_t i = rumble.size() - 1; i > 0; --i) rumble[i] = 0.5f * (rumble[i] + rumble[i - 1]);
  std::vector<float> x = v;
  for (const auto* s : {&hiss, &v, &rumble}) x.insert(x.end(), s->begin(), s->end());
  auto render = [&](float db) {
    Params p;
    p.retuneMs = 0;
    p.sibilanceGainDb = db;
    Engine e;
    e.setParams(p);
    e.prepare(kSr, 512, 1, SKULPIT_MODEL_PATH);
    e.target().setSource(TargetSource::Fixed);
    e.target().setFixedNote(57);
    auto y = x;
    y.resize(y.size() + static_cast<size_t>(e.latencySamples()), 0.f);
    float* ch[1] = {y.data()};
    e.process(ch, 1, static_cast<int>(y.size()));
    return std::vector<float>(y.begin() + e.latencySamples(), y.end());
  };
  auto level = [](const std::vector<float>& y, double sec) {
    double e = 0;
    for (int i = static_cast<int>((sec - 0.15) * kSr); i < static_cast<int>((sec + 0.15) * kSr); ++i) e += y[i] * y[i];
    return 10 * std::log10(e + 1e-12);
  };
  const auto base = render(0);
  for (float db : {-12.f, 6.f}) {
    const auto y = render(db);
    INFO("gain " << db << " hiss " << level(y, 1.2) - level(base, 1.2) << " vowel " << level(y, 2.0) - level(base, 2.0) << " rumble " << level(y, 2.8) - level(base, 2.8));
    CHECK(std::abs(level(y, 1.2) - level(base, 1.2) - db) < 0.5);
    CHECK(std::abs(level(y, 0.4) - level(base, 0.4)) < 0.1);
    CHECK(std::abs(level(y, 2.0) - level(base, 2.0)) < 0.1);
    CHECK(std::abs(level(y, 2.8) - level(base, 2.8)) < 0.1);
  }
}
