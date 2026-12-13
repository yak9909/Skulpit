#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <chrono>
#include <cmath>
#include <functional>
#include <memory>
#include <thread>
#include <vector>

#include "AllocGuard.h"
#include "TestSignals.h"
#include "skulpit/Engine.h"
#include "skulpit/TimelineCache.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;
using State = TimelineCache::State;
using Type = NoteEvent::Type;
struct Ev { int at; NoteEvent e; };
struct Out { std::vector<float> y; std::vector<char> ok; };
void rest(int ms) { std::this_thread::sleep_for(std::chrono::milliseconds(ms)); }

struct Rig {
  std::unique_ptr<TimelineCache> c = std::make_unique<TimelineCache>();
  Params p;
  std::vector<Ev> notes{{0, {Type::On, 60}}};
  std::function<int64_t(int64_t)> report = [](int64_t t) { return t; };  // DAW が報告する位置
  Rig() {
    p.retuneMs = 0;
    p.noMidiMode = NoMidiMode::Bypass;
    c->prepare(kSr, 1, SKULPIT_MODEL_PATH);
    c->setActive(true);
    rest(80);
  }
  void stop() {
    const float z = 0;
    const float* in[1] = {&z};
    c->event(0, {Type::AllOff});
    c->process(in, 1, false, 0, false);
  }
  // x の from 〜 to を再生する。録音のときは、空のページの用意が間に合うよう少し待ちながら
  Out play(const std::vector<float>& x, bool record, int from = 0, int to = -1, int block = 480) {
    if (to < 0) to = static_cast<int>(x.size());
    Out o;
    auto ok = std::make_unique<bool[]>(static_cast<size_t>(block));
    std::vector<float> buf(static_cast<size_t>(block));
    stop();
    for (int t = from; t < to; t += block) {
      const int n = std::min(block, to - t);
      c->setParams(p);
      for (const Ev& v : notes) if (v.at >= t && v.at < t + n) c->event(v.at - t, v.e);
      const float* in[1] = {x.data() + t};
      const int64_t pos = c->process(in, n, true, report(t), record);
      float* out[1] = {buf.data()};
      c->read(out, pos, n, ok.get());
      o.y.insert(o.y.end(), buf.begin(), buf.begin() + n);
      o.ok.insert(o.ok.end(), ok.get(), ok.get() + n);
      if (record && t / block % 20 == 0) rest(8);
    }
    return o;
  }
  void finish() {
    rest(500);
    for (int i = 0; i < 3000 && !c->idle(); ++i) rest(10);
    REQUIRE(c->idle());
  }
  int count(State s) const {
    int n = 0;
    for (int64_t i = c->firstPage(); i <= c->lastPage(); ++i) n += c->state(i) == s;
    return n;
  }
  State at(double sec) const { return c->state(static_cast<int64_t>(sec * kSr) / TimelineCache::kPage); }
};
// 使えた標本の割合
double share(const std::vector<char>& ok, double from, double to) {
  const auto a = ok.begin() + std::lround(from * kSr), b = ok.begin() + std::lround(to * kSr);
  return static_cast<double>(std::count(a, b, 1)) / static_cast<double>(b - a);
}
std::vector<float> song(double sec) {
  std::vector<float> f0;
  for (int ms = 0; ms < static_cast<int>(sec * 1000); ++ms) f0.push_back(static_cast<float>(170 + 30 * std::sin(ms * 0.003)));
  return testsig::vowelContour(kSr, f0);
}
double pitch(const std::vector<float>& y, double sec) { return testsig::estimateF0(y, kSr, static_cast<int>(sec * kSr), 9600); }
bool near(double f, double hz) { return std::abs(f - hz) <= 0.02 * hz; }
} // namespace

TEST_CASE("cache_plays_finished_sound") {
  // 録音したあと再生すると、高品質の仕上がりが遅れなしで出る
  Rig r;
  const auto x = song(6.0);
  r.play(x, true);
  r.finish();
  const auto o = r.play(x, false);
  CHECK(share(o.ok, 0, 5.99) == 1.0);
  for (double t : {0.5, 2.0, 3.5, 5.5}) {
    INFO("at " << t << " got " << pitch(o.y, t));
    CHECK(near(pitch(o.y, t), 261.63));
  }
  // 高品質の Engine に直接通した音と合う
  Engine e;
  e.setParams(r.p);
  e.prepare(kSr, 512, 1, SKULPIT_MODEL_PATH);
  e.target().setSource(TargetSource::Midi);
  e.addEvent(0, {Type::On, 60});
  auto y = x;
  y.resize(y.size() + static_cast<size_t>(e.latencySamples()), 0.f);
  float* ch[1] = {y.data()};
  e.process(ch, 1, static_cast<int>(y.size()));
  double d = 0, s = 0;
  for (size_t i = 0; i < 48000; ++i) {
    const double a = o.y[i], b = y[i + static_cast<size_t>(e.latencySamples())];
    d += (a - b) * (a - b);
    s += b * b;
  }
  INFO("difference " << 10 * std::log10(d / s + 1e-12) << " dB");
  CHECK(d < 0.01 * s);
}

TEST_CASE("cache_marks_small_change_and_never_overwrites") {
  Rig r;
  const auto x = song(8.0);
  r.play(x, true);
  r.finish();
  auto edited = x;
  for (size_t i = 4 * 48000; i < 4 * 48000 + 9600; ++i) edited[i] *= 1.02f;  // 0.17 dB だけ
  auto o = r.play(edited, false);
  CHECK(share(o.ok, 0, 3.9) == 1.0);
  CHECK(share(o.ok, 4.02, 5.0) == 0.0);  // 変わった所と、その直後は使わない
  CHECK(share(o.ok, 5.6, 7.9) == 1.0);
  CHECK(r.at(4.1) == State::Changed);
  CHECK(r.at(3.5) == State::Changed);  // 手前も影響を受ける
  CHECK(r.at(2.0) == State::Ready);
  CHECK(r.at(7.0) == State::Ready);
  r.finish();
  o = r.play(edited, false);
  CHECK(share(o.ok, 3.5, 5.0) == 0.0);  // 再生しただけでは直らない
  r.play(x, false);                     // 元の内容に戻せば、また使える
  o = r.play(x, false);
  CHECK(share(o.ok, 0, 7.9) == 1.0);
}

TEST_CASE("cache_record_again_fixes_changed_part") {
  Rig r;
  const auto x = song(8.0);
  r.play(x, true);
  r.finish();
  auto edited = x;
  for (size_t i = 4 * 48000; i < 5 * 48000; ++i) edited[i] *= 0.5f;
  r.play(edited, false);
  CHECK(r.count(State::Changed) > 0);
  r.play(edited, true);
  r.finish();
  CHECK(r.count(State::Changed) == 0);
  const auto o = r.play(edited, false);
  CHECK(share(o.ok, 0, 7.9) == 1.0);
  double loud = 0, soft = 0;
  for (size_t i = 0; i < 24000; ++i) {
    loud += o.y[2 * 48000 + i] * o.y[2 * 48000 + i];
    soft += o.y[4 * 48000 + 12000 + i] * o.y[4 * 48000 + 12000 + i];
  }
  INFO("level " << 10 * std::log10(soft / loud));
  CHECK(std::abs(10 * std::log10(soft / loud) + 6.0) < 1.5);
  double at = 0;
  float step = 0, normal = 0;  // 作り直した所とのつなぎ目で、プチッと鳴らない
  for (size_t i = 1; i < o.y.size(); ++i) {
    const float d = std::abs(o.y[i] - o.y[i - 1]);
    if (i > 48000 && i < 96000) normal = std::max(normal, d);
    if (d > step) at = static_cast<double>(i) / kSr;
    step = std::max(step, d);
  }
  INFO("at " << at << " step " << step << " normal " << normal);
  CHECK(step <= 1.4f * normal);
}

TEST_CASE("cache_notices_midi_change") {
  Rig r;
  const auto x = song(8.0);
  r.notes = {{0, {Type::On, 60}}, {3 * 48000, {Type::Off, 60}}, {3 * 48000, {Type::On, 64}}, {4 * 48000, {Type::Off, 64}}, {4 * 48000, {Type::On, 60}}};
  r.play(x, true);
  r.finish();
  auto o = r.play(x, false);
  CHECK(share(o.ok, 0, 7.9) == 1.0);
  CHECK(near(pitch(o.y, 3.25), 329.63));
  r.notes[2].e.note = r.notes[3].e.note = 65;
  o = r.play(x, false);
  CHECK(share(o.ok, 3.05, 4.0) == 0.0);
  CHECK(share(o.ok, 6.0, 7.9) == 1.0);
  CHECK(r.at(3.5) == State::Changed);
  r.notes[2].e.note = r.notes[3].e.note = 64;
  r.play(x, false);
  CHECK(r.count(State::Changed) == 0);
}

TEST_CASE("cache_start_inside_note") {
  // ノートの途中から再生しても、変わったとは見なさない。DAW が離す合図を送るかどうかにもよらない
  Rig r;
  const auto x = song(6.0);
  r.notes = {{48000, {Type::On, 60}}, {4 * 48000, {Type::Off, 60}}};
  r.play(x, true);
  r.finish();
  CHECK(share(r.play(x, false, 2 * 48000).ok, 0, 3.9) == 1.0);
  r.notes = {{2 * 48000, {Type::AllOff}}};  // 始めに「全部離す」を送り、途中のノートの終わりは送らない DAW
  CHECK(share(r.play(x, false, 2 * 48000).ok, 0, 3.9) == 1.0);
  CHECK(r.count(State::Changed) == 0);
}

TEST_CASE("cache_tolerates_position_jitter_and_offset") {
  // 位置の報告が数サンプル揺れたり、始まりがずれたりしても、同じ音なら使える
  Rig r;
  const auto x = song(5.0);
  r.play(x, true);
  r.finish();
  r.report = [](int64_t t) { return t + (t / 480) % 3; };
  CHECK(share(r.play(x, false).ok, 0.05, 4.9) > 0.999);
  r.report = [](int64_t t) { return t + 37; };
  CHECK(share(r.play(x, false).ok, 0.05, 4.9) > 0.999);
  CHECK(r.count(State::Changed) == 0);
}

TEST_CASE("cache_remakes_after_knob_change") {
  Rig r;
  const auto x = song(4.0);
  r.play(x, true);
  r.finish();
  r.p.octaveShift = -1;
  auto o = r.play(x, false, 0, 48000);
  CHECK(share(o.ok, 0, 1) == 0.0);  // 古い設定の音は使わない
  r.finish();                       // 再生し直さなくても、裏で作り直される
  o = r.play(x, false);
  CHECK(share(o.ok, 0, 3.9) == 1.0);
  CHECK(near(pitch(o.y, 2.0), 130.81));
}

TEST_CASE("cache_gaps_loops_and_clear") {
  Rig r;
  const auto x = song(10.0);
  r.notes.clear();  // ノートは使わず、音階に合わせる
  r.p.noMidiMode = NoMidiMode::Scale;
  r.play(x, true, 48000, 3 * 48000);
  r.play(x, true, 6 * 48000, 8 * 48000 + 100);
  r.finish();
  const auto o = r.play(x, false);
  CHECK(share(o.ok, 0, 1) == 0.0);
  CHECK(share(o.ok, 1, 3) == 1.0);
  CHECK(share(o.ok, 3.1, 5.9) == 0.0);
  CHECK(share(o.ok, 6, 8) == 1.0);
  CHECK(r.at(4.5) == State::Empty);
  for (int k = 0; k < 3; ++k) CHECK(share(r.play(x, false, 6 * 48000, 7 * 48000).ok, 0, 1) == 1.0);
  r.c->clear();
  CHECK(r.c->lastPage() == -1);
  CHECK(share(r.play(x, false).ok, 0, 10) == 0.0);
}

TEST_CASE("cache_audio_thread_safe") {
  // 音声スレッドでは確保しない。裏で作っている最中でも同じ
  Rig r;
  const auto x = song(4.0);
  std::vector<float> buf(480);
  bool ok[480];
  long allocs = 0;
  for (int pass = 0; pass < 3; ++pass) {
    r.stop();
    for (int t = 0; t + 480 <= static_cast<int>(x.size()); t += 480) {
      const float* in[1] = {x.data() + t};
      float* out[1] = {buf.data()};
      {
        const AllocGuard g(true);
        r.p.voiceGainDb = static_cast<float>(t / 48000);
        r.c->setParams(r.p);
        r.c->event(0, {t % 960 ? Type::On : Type::Off, 60});
        r.c->read(out, r.c->process(in, 480, true, t, pass != 1), 480, ok);
        allocs += g.count();
      }
      rest(1);
    }
  }
  CHECK(allocs == 0);
}
