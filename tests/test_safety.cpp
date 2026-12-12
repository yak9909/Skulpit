#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <intrin.h>

#include <catch2/catch_test_macros.hpp>
#include <catch2/generators/catch_generators.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <fstream>
#include <limits>
#include <vector>

#include "AllocGuard.h"
#include "MidiFile.h"
#include "TestSignals.h"
#include "skulpit/Engine.h"

using namespace skulpit;

namespace {
void start(Engine& e, int channels, ShiftMode mode = ShiftMode::Psola, float note = 60.f) {
  e.prepare(48000, 512, channels, SKULPIT_MODEL_PATH);
  Params p;
  p.retuneMs = 0;
  p.shiftMode = mode;
  e.setParams(p);
  e.target().setSource(TargetSource::Fixed);
  e.target().setFixedNote(note);
}
// このスレッドが実際に使った CPU の時間（ミリ秒）。ほかのプログラムに割り込まれた時間は入らない
double threadMs() {
  static const double perMs = [] {
    const auto t0 = std::chrono::steady_clock::now();
    const unsigned long long c0 = __rdtsc();
    double ms = 0;
    while (ms < 50) ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    return static_cast<double>(__rdtsc() - c0) / ms;
  }();
  ULONG64 c = 0;
  QueryThreadCycleTime(GetCurrentThread(), &c);
  return static_cast<double>(c) / perMs;
}
} // namespace

TEST_CASE("engine_worst_case_call_time") {
#ifdef NDEBUG
  // 64 サンプルずつの細かい呼び出しでも、重い計算が 1 回に集中しない。
  // ほかのプログラムの割り込みを除くため、上から 0.5% は見ない（推論の集中なら全体の約 2% に出る）
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  Engine e;
  start(e, 2, mode, 64.f);
  e.setWaitForDetector(false);
  const double limit = (mode == ShiftMode::World ? 1.0 : 0.5) * 64 / 48.0;  // 作り直しの方式は計算が多い
  double p995 = 1e9, median = 0;
  for (int attempt = 0; attempt < 3 && p995 >= limit; ++attempt) {  // PC が混んでいる時のために 3 回まで
  auto l = testsig::vowel(48000, 170, 5.0), r = l;
  std::vector<double> t;
  t.reserve(l.size() / 64);
  for (size_t i = 0; i + 64 <= l.size(); i += 64) {
    float* ch[2] = {l.data() + i, r.data() + i};
    const auto t0 = std::chrono::steady_clock::now();
    const double c0 = threadMs();
    e.process(ch, 2, 64);
    t.push_back(threadMs() - c0);
    // 実時間と同じ速さで呼ぶと長くかかるので、4 倍速にとどめる
    while (std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count() < 64 / 48.0 / 4) {}
  }
  std::sort(t.begin(), t.end());
  p995 = std::min(p995, t[static_cast<size_t>(0.995 * t.size())]);
  median = t[t.size() / 2];
  }
  INFO("mode " << static_cast<int>(mode) << " median " << median << " ms, 99.5% " << p995 << " ms");
  CHECK(p995 < limit);
#endif
}

TEST_CASE("engine_output_level_bounded") {
  // 0 dBFS 近くまで詰めた声を動かしても、0 dBFS を超えない
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  auto x = testsig::vowel(48000, 150, 2.0);
  for (float& v : x) v = std::clamp(12.f * v, -0.98f, 0.98f);
  Engine e;
  start(e, 1, mode, 64.f);
  x.resize(x.size() + e.latencySamples(), 0.f);
  float* ch[1] = {x.data()};
  e.process(ch, 1, static_cast<int>(x.size()));
  float peak = 0.f;
  for (float v : x) peak = std::max(peak, std::abs(v));
  INFO("mode " << static_cast<int>(mode) << " peak " << peak);
  CHECK(peak <= 1.f);
  CHECK(peak > 0.5f);
}

TEST_CASE("engine_limiter_leaves_dry_alone") {
  // 元から 0 dBFS を超えている音（雑音）は、動かさないのでそのまま通る
  auto x = testsig::whiteNoise(48000, 2.f, 8);
  const auto in = x;
  Engine e;
  start(e, 1);
  const int lat = e.latencySamples();
  x.resize(x.size() + lat, 0.f);
  float* ch[1] = {x.data()};
  e.process(ch, 1, static_cast<int>(x.size()));
  float diff = 0.f;
  for (size_t i = 4800; i < in.size(); ++i) diff = std::max(diff, std::abs(x[i + lat] - in[i]));
  CHECK(diff < 1e-4f);
}

TEST_CASE("engine_zero_channels_safe") {
  Engine e;
  start(e, 2);
  e.process(nullptr, 0, 512);
  float* none[1] = {nullptr};
  e.process(none, 0, 512);
  SUCCEED();
}

TEST_CASE("engine_more_channels_than_prepared") {
  Engine e;
  start(e, 1);
  std::vector<float> a(48000, 0.1f), b(48000, 0.1f);
  float* ch[2] = {a.data(), b.data()};
  e.process(ch, 2, 48000);
  CHECK(std::all_of(b.begin(), b.end(), [](float v) { return v == 0.f; }));
}

TEST_CASE("engine_fewer_channels_than_prepared") {
  // 2 チャンネルで準備した後に 1 チャンネルだけ渡されても、L/R に同じ音を入れたときと同じ結果になる
  Engine one, two;
  start(one, 2);
  start(two, 2);
  auto x = testsig::vowel(48000, 150, 1.5), l = x, r = x;
  float* a[1] = {x.data()};
  float* b[2] = {l.data(), r.data()};
  one.process(a, 1, static_cast<int>(x.size()));
  two.process(b, 2, static_cast<int>(l.size()));
  CHECK(x == l);
}

TEST_CASE("engine_bypass_leaves_voice_untouched") {
  // 「MIDI が無ければ動かさない」設定では、声も 1 サンプルも変えずに通す。ノートがある間だけ動かす
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  Engine e;
  start(e, 1, mode);
  Params p;
  p.shiftMode = mode;
  p.retuneMs = 0;
  p.noMidiMode = NoMidiMode::Bypass;
  e.setParams(p);
  e.target().setSource(TargetSource::Midi);
  const auto in = testsig::vowel(48000, 150, 4.0);
  auto x = in;
  const size_t lat = static_cast<size_t>(e.latencySamples()), block = 480;
  x.resize((x.size() + lat) / block * block, 0.f);
  const size_t on = 72000, off = 120000;
  for (size_t i = 0; i < x.size(); i += block) {
    if (i == on) e.target().noteOn(60);
    if (i == off) e.target().noteOff(60);
    float* ch[1] = {x.data() + i};
    e.process(ch, 1, static_cast<int>(block));
  }
  // ノートの時刻は、検出の遅れの分だけ前の音に効く
  const size_t from = on - static_cast<size_t>(e.pitchLatencySamples()), to = off - static_cast<size_t>(e.pitchLatencySamples());
  auto same = [&](size_t a, size_t b) {
    for (size_t i = a; i < b; ++i) if (x[i + lat] != in[i]) return false;
    return true;
  };
  INFO("mode " << static_cast<int>(mode));
  CHECK(same(0, from - 1000));
  CHECK(same(to + 2000, in.size() - 1000));
  const double f = testsig::estimateF0(x, 48000, static_cast<int>(lat + (from + to) / 2), 9600);
  INFO("got " << f);
  CHECK(std::abs(f - 261.63) <= 0.02 * 261.63);
}

TEST_CASE("engine_nan_input_safe") {
  const ShiftMode mode = GENERATE(ShiftMode::Stretch, ShiftMode::Psola, ShiftMode::World);
  Engine e;
  start(e, 1, mode);
  auto x = testsig::vowel(48000, 150, 3.0);
  for (size_t i = 20000; i < 20100; ++i) x[i] = i % 2 ? std::numeric_limits<float>::quiet_NaN() : std::numeric_limits<float>::infinity();
  float* ch[1] = {x.data()};
  e.process(ch, 1, static_cast<int>(x.size()));
  CHECK(std::all_of(x.begin(), x.end(), [](float v) { return std::isfinite(v); }));
  CHECK(testsig::estimateF0(x, 48000, 130000, 9600) > 0.0);
}

TEST_CASE("engine_onnx_failure_falls_back") {
  // 途中で推論が失敗しても、遅れは同じまま、別の検出で目標の高さに合わせ続ける
  Engine e;
  start(e, 1);
  auto x = testsig::vowel(48000, 150, 4.0);
  const int lat = e.latencySamples();
  x.resize(x.size() + lat, 0.f);
  long allocs = 0;
  {
    const AllocGuard g;
    for (size_t i = 0; i + 512 <= x.size(); i += 512) {
      if (i == 512 * 100) e.simulateModelFailure();
      float* ch[1] = {x.data() + i};
      e.process(ch, 1, 512);
    }
    allocs = g.count();
  }
  INFO("allocs " << allocs);
  CHECK(!e.usingModel());
  CHECK(e.latencySamples() == lat);
  for (int at : {48000, 120000, 160000}) {
    const double f = testsig::estimateF0(x, 48000, lat + at, 9600);
    INFO("at " << at << " got " << f);
    CHECK(std::abs(f - 261.63) <= 0.02 * 261.63);
  }
}

TEST_CASE("engine_broken_model_falls_back") {
  const auto path = std::filesystem::temp_directory_path() / "skulpit_broken.onnx";
  { std::ofstream f(path, std::ios::binary); f << "not a model"; }
  Engine e;
  e.prepare(48000, 512, 1, path);
  CHECK(!e.usingModel());
}

TEST_CASE("midi_truncated_safe") {
  const std::vector<uint8_t> d = {
      'M', 'T', 'h', 'd', 0, 0, 0, 6, 0, 1, 0, 1, 0x01, 0xE0, 'M', 'T', 'r', 'k', 0, 0, 0, 30,
      0x00, 0xFF, 0x51, 0x03, 0x07, 0xA1, 0x20, 0x00, 0x90, 60, 100, 0x83, 0x60, 0xF0, 0x03, 1, 2, 3,
      0x00, 0x80, 60, 0, 0x00, 0xFF, 0x51, 0x03};
  const auto path = std::filesystem::temp_directory_path() / "skulpit_trunc.mid";
  auto read = [&](std::vector<uint8_t> v) {
    { std::ofstream f(path, std::ios::binary); f.write(reinterpret_cast<const char*>(v.data()), static_cast<std::streamsize>(v.size())); }
    return readMidiFile(path);
  };
  for (size_t n = 0; n <= d.size(); ++n) CHECK(read({d.begin(), d.begin() + static_cast<long>(n)}).size() <= 2);  // どこで切れても落ちない
  CHECK(read(d).size() == 2);
  auto zero = d;
  zero[12] = zero[13] = 0;  // 時間の単位が 0
  CHECK(read(zero).empty());
  auto badHeader = d;
  badHeader[4] = badHeader[5] = badHeader[6] = badHeader[7] = 0xFF;  // ヘッダの長さがでたらめ
  CHECK(read(badHeader).empty());
}
