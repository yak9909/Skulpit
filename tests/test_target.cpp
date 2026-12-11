#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <numbers>

#include "skulpit/TargetPitch.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;
TargetPitch make() {
  TargetPitch t;
  t.prepare(kSr, kHop);
  return t;
}
double frameSec() { return kHop / kSr; }
} // namespace

TEST_CASE("snap_major") {
  REQUIRE(snapToScale(61.4f, 0, 0x0AB5) == 62.f);
  REQUIRE(snapToScale(60.4f, 0, 0x0AB5) == 60.f);
  REQUIRE(snapToScale(61.0f, 0, 0x0AB5) == 60.f);  // 同じ距離なら下
}

TEST_CASE("target_fixed_flat") {
  auto t = make();
  Params p; p.keepInflection = 0; p.retuneMs = 0;
  t.setSource(TargetSource::Fixed);
  t.setFixedNote(69);
  for (int i = 0; i < 400; ++i) {
    const float src = 250.f + 50.f * std::sin(i * 0.1f);
    REQUIRE(std::abs(t.next(src, p) - 440.f) <= 0.01f);
  }
}

TEST_CASE("target_keep_inflection") {
  auto run = [](float keep) {
    auto t = make();
    Params p; p.keepInflection = keep; p.retuneMs = 0;
    t.setSource(TargetSource::Fixed);
    t.setFixedNote(69);
    float lo = 1e9f, hi = -1e9f;
    double sum = 0; int n = 0;
    const int frames = static_cast<int>(2.0 / frameSec());
    for (int i = 0; i < frames; ++i) {
      const double time = i * frameSec();
      const float srcNote = 57.f + 0.5f * static_cast<float>(std::sin(2 * std::numbers::pi * 5 * time));
      const float out = hzToMidi(t.next(midiToHz(srcNote), p));
      if (time > 1.0) { lo = std::min(lo, out); hi = std::max(hi, out); sum += out; ++n; }
    }
    return std::pair<float, double>(hi - lo, sum / n);
  };
  auto [p2pKeep, meanKeep] = run(1.f);
  REQUIRE(p2pKeep >= 0.7f);
  REQUIRE(std::abs(meanKeep - 69.0) <= 0.1);
  auto [p2pFlat, meanFlat] = run(0.f);
  REQUIRE(p2pFlat < 0.01f);
}

TEST_CASE("target_sine") {
  auto t = make();
  Params p; p.retuneMs = 0;
  t.setSource(TargetSource::Sine);
  t.setSine(60, 12, 4);
  const int frames = static_cast<int>(3.5 / frameSec());
  for (int i = 0; i < frames; ++i) {
    const double time = i * frameSec();
    const float note = hzToMidi(t.next(200.f, p));
    for (auto [at, expect] : {std::pair{0.0, 60.f}, {1.0, 72.f}, {3.0, 48.f}})
      if (std::abs(time - at) < 0.5 * frameSec()) REQUIRE(std::abs(note - expect) <= 0.05f);
  }
}

TEST_CASE("target_midi_last_note") {
  auto t = make();
  Params p; p.retuneMs = 0; p.noMidiMode = NoMidiMode::Scale; p.scaleMask = 0x0AB5;
  t.setSource(TargetSource::Midi);
  t.noteOn(60);
  t.noteOn(64);
  REQUIRE(std::abs(hzToMidi(t.next(200.f, p)) - 64.f) < 0.01f);
  t.noteOff(64);
  REQUIRE(std::abs(hzToMidi(t.next(200.f, p)) - 60.f) < 0.01f);
  t.noteOff(60);
  // 200 Hz は MIDI 55.35 → メジャーで 55（G）
  REQUIRE(std::abs(hzToMidi(t.next(200.f, p)) - 55.f) < 0.01f);
}

TEST_CASE("target_unvoiced_zero") {
  auto t = make();
  Params p;
  t.setSource(TargetSource::Fixed);
  t.setFixedNote(60);
  REQUIRE(t.next(0.f, p) == 0.f);
}

TEST_CASE("target_octave_shift") {
  auto t = make();
  Params p; p.retuneMs = 0; p.octaveShift = -1;
  t.setSource(TargetSource::Fixed);
  t.setFixedNote(69);
  REQUIRE(std::abs(t.next(300.f, p) - 220.f) < 0.01f);
}
