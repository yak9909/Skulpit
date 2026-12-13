#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>
#include <vector>

#include "AllocGuard.h"
#include "TestSignals.h"
#include "skulpit/Engine.h"

using namespace skulpit;

namespace {
using Type = NoteEvent::Type;
struct Ev { int at; NoteEvent e; };
std::vector<float> render(const std::vector<float>& in, const std::vector<Ev>& evs, Params p, LatencyMode mode = LatencyMode::Quality,
                          long* allocs = nullptr) {
  Engine e;
  e.setProfile(profileFor(mode));
  p.retuneMs = 0;
  p.noMidiMode = NoMidiMode::Bypass;
  e.setParams(p);
  e.prepare(48000, 512, 1, SKULPIT_MODEL_PATH);
  e.target().setSource(TargetSource::Midi);
  auto x = in;
  x.resize(x.size() + static_cast<size_t>(e.latencySamples()), 0.f);
  for (const auto& v : evs) e.addEvent(v.at, v.e);
  float* ch[1] = {x.data()};
  {
    const AllocGuard g;
    e.process(ch, 1, static_cast<int>(x.size()));
    if (allocs) *allocs = g.count();
  }
  return {x.begin() + e.latencySamples(), x.end()};
}
// 0.4 秒の窓での、周波数 hz の成分の大きさ（dB）
double tone(const std::vector<float>& y, double atSec, double hz) {
  const int n = 19200, a = static_cast<int>(atSec * 48000) - n / 2;
  double re = 0, im = 0;
  for (int i = 0; i < n; ++i) {
    const double w = 0.5 - 0.5 * std::cos(2 * std::numbers::pi * i / n), p = 2 * std::numbers::pi * hz * i / 48000;
    re += w * y[static_cast<size_t>(a + i)] * std::cos(p);
    im += w * y[static_cast<size_t>(a + i)] * std::sin(p);
  }
  return 10 * std::log10(re * re + im * im + 1e-12);
}
// 高さ note の倍音（1〜4 倍）のうち、最も大きいもの
double strength(const std::vector<float>& y, double atSec, double note) {
  double m = -200;
  for (int k = 1; k <= 4; ++k) m = std::max(m, tone(y, atSec, k * 440 * std::exp2((note - 69) / 12)));
  return m;
}
double level(const std::vector<float>& y, double from, double to) {
  double e = 0;
  const size_t a = static_cast<size_t>(from * 48000), b = static_cast<size_t>(to * 48000);
  for (size_t i = a; i < b; ++i) e += y[i] * y[i];
  return 10 * std::log10(e / static_cast<double>(b - a) + 1e-12);
}
} // namespace

TEST_CASE("chord_plays_every_note") {
  const ShiftMode shift = GENERATE(ShiftMode::Psola, ShiftMode::World, ShiftMode::Stretch);
  Params p;
  p.shiftMode = shift;
  const auto x = testsig::vowel(48000, 150, 2.5);
  const auto one = render(x, {{0, {Type::On, 60}}}, p);
  long allocs = -1;
  const auto y = render(x, {{0, {Type::On, 60}}, {0, {Type::On, 64}}, {0, {Type::On, 67}}, {72000, {Type::Off, 64}}}, p, LatencyMode::Quality, &allocs);
  INFO("shift " << static_cast<int>(shift));
  for (int note : {60, 64, 67}) {
    INFO("note " << note << " " << strength(y, 1.0, note) << " dB, single " << strength(one, 1.0, 60));
    CHECK(strength(y, 1.0, note) > strength(one, 1.0, 60) - 14);
  }
  CHECK(strength(y, 1.0, 61.5) < strength(y, 1.0, 60) - 20);  // 押していない高さは鳴らない（倍音が重ならない 61.5 で見る）
  CHECK(strength(y, 2.0, 64) < strength(y, 2.0, 60) - 20);  // 離した音は消える
  CHECK(strength(y, 2.0, 67) > strength(one, 1.0, 60) - 14);
  CHECK(std::abs(level(y, 0.5, 1.4) - level(one, 0.5, 1.4)) < 4);  // 全体の大きさは大きく変わらない
  CHECK(allocs == 0);
}

TEST_CASE("chord_works_in_fast_modes") {
  const LatencyMode mode = GENERATE(LatencyMode::Low, LatencyMode::Live);
  const auto y = render(testsig::vowel(48000, 150, 2.0), {{0, {Type::On, 57}}, {0, {Type::On, 64}}}, Params{}, mode);
  INFO("mode " << static_cast<int>(mode) << " " << strength(y, 1.0, 57) << " " << strength(y, 1.0, 64) << " " << strength(y, 1.0, 60));
  CHECK(strength(y, 1.0, 57) > strength(y, 1.0, 60) + 15);
  CHECK(strength(y, 1.0, 64) > strength(y, 1.0, 60) + 15);
}

TEST_CASE("chord_off_keeps_last_note") {
  Params p;
  p.chords = false;
  const auto x = testsig::vowel(48000, 150, 2.0);
  const auto y = render(x, {{0, {Type::On, 60}}, {0, {Type::On, 64}}}, p);
  CHECK(y == render(x, {{0, {Type::On, 64}}}, p));
}

TEST_CASE("chord_single_note_is_unchanged") {
  // 1 音ずつの旋律なら、和音の設定でも「最後の音だけ」と同じ結果になる
  Params a, b;
  b.chords = false;
  const std::vector<Ev> melody = {{0, {Type::On, 60}}, {48000, {Type::Off, 60}}, {48000, {Type::On, 64}}, {72000, {Type::Off, 64}}};
  const auto x = testsig::vowel(48000, 150, 2.0);
  CHECK(render(x, melody, a) == render(x, melody, b));
}

TEST_CASE("chord_changes_do_not_click") {
  const auto x = testsig::vowel(48000, 150, 2.5);
  const auto y = render(x, {{0, {Type::On, 60}}, {48000, {Type::On, 64}}, {60000, {Type::On, 67}}, {84000, {Type::Off, 67}}}, Params{});
  auto step = [&](size_t a, size_t b) { float m = 0; for (size_t i = a; i < b; ++i) m = std::max(m, std::abs(y[i] - y[i - 1])); return m; };
  const float calm = std::max({step(24000, 46000), step(50000, 58000), step(64000, 82000)});
  for (size_t at : {48000, 60000, 84000}) { INFO("at " << at << " step " << step(at - 1500, at + 1500) << " calm " << calm); CHECK(step(at - 1500, at + 1500) <= 1.25f * calm); }
}

TEST_CASE("chord_plays_every_note_in_world") {
  // WORLD の和音（声どうしで測定を使い回す）でも、全部の音が鳴る
  Params p;
  p.shiftMode = ShiftMode::World;
  const auto y = render(testsig::vowel(48000, 150, 1.5), {{0, {Type::On, 57}}, {0, {Type::On, 64}}, {0, {Type::On, 69}}}, p);
  for (int note : {57, 64, 69}) {
    INFO("note " << note << " " << strength(y, 1.0, note) << " vs 60.5: " << strength(y, 1.0, 60.5));
    CHECK(strength(y, 1.0, note) > strength(y, 1.0, 60.5) + 15);
  }
}

TEST_CASE("chord_sixteen_voices") {
  // 16 音を同時に鳴らせる
  std::vector<Ev> evs;
  for (int k = 0; k < kVoices; ++k) evs.push_back({0, {Type::On, 48 + 2 * k}});
  Params p;
  p.retuneMs = 0;
  const auto y = render(testsig::vowel(48000, 150, 1.5), evs, p);
  // 基音だけで見る。比べる高さは、ほかの音の倍音が重ならない所を選んだ
  auto hz = [](double note) { return 440 * std::exp2((note - 69) / 12); };
  for (auto [note, off] : {std::pair{48.0, 49.0}, {62.0, 62.5}, {78.0, 78.5}}) {
    INFO("note " << note << " " << tone(y, 1.0, hz(note)) << " off " << tone(y, 1.0, hz(off)));
    CHECK(tone(y, 1.0, hz(note)) > tone(y, 1.0, hz(off)) + 10);
  }
}

TEST_CASE("chord_more_notes_than_voices_safe") {
  std::vector<Ev> evs;
  static_assert(kVoices == 16);
  for (int n = 40; n < 40 + 2 * kVoices + 4; ++n) evs.push_back({0, {Type::On, n}});
  evs.push_back({48000, {Type::AllOff}});
  const auto x = testsig::vowel(48000, 150, 2.0);
  const auto y = render(x, evs, Params{});
  CHECK(std::all_of(y.begin(), y.end(), [](float v) { return std::isfinite(v) && std::abs(v) <= 1.f; }));
  CHECK(std::equal(x.begin() + 50000, x.end(), y.begin() + 50000));
}

TEST_CASE("bend_reaches_24_semitones") {
  // 幅 24 半音なら、いっぱいに曲げて 2 オクターブ動く。和音の全部の音に効く
  Params p;
  p.pitchBendRangeSemis = 24;
  const auto x = testsig::vowel(48000, 150, 2.0);
  for (auto [bend, hz] : {std::pair{-1.f, 65.41}, {0.5f, 523.25}, {-7.f / 24, 174.61}}) {
    const auto y = render(x, {{0, {Type::On, 60}}, {0, {Type::Bend, 0, bend}}}, p);
    const double f = testsig::estimateF0(y, 48000, 40000, 9600);
    INFO("bend " << bend << " expected " << hz << " got " << f);
    CHECK(std::abs(f - hz) <= 0.02 * hz);
  }
  // 2 オクターブ上（1046.5 Hz）では、1 オクターブ上の成分が残らない
  const auto up = render(x, {{0, {Type::On, 60}}, {0, {Type::Bend, 0, 1.f}}}, p);
  INFO("up " << tone(up, 1.0, 1046.5) << " half " << tone(up, 1.0, 523.25));
  CHECK(tone(up, 1.0, 1046.5) > tone(up, 1.0, 523.25) + 20);
  const auto y = render(x, {{0, {Type::On, 60}}, {0, {Type::On, 67}}, {0, {Type::Bend, 0, -5.f / 24}}}, p);
  CHECK(strength(y, 1.0, 55) > strength(y, 1.0, 57.5) + 15);
  CHECK(strength(y, 1.0, 62) > strength(y, 1.0, 57.5) + 15);
}
