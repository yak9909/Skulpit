#include <catch2/catch_test_macros.hpp>
#include <algorithm>
#include <cmath>
#include <random>
#include <thread>
#include <vector>

#include "AllocGuard.h"
#include "Parameters.h"
#include "PluginEditor.h"
#include "PluginProcessor.h"
#include "TestSignals.h"
#include "skulpit/OnnxRuntime.h"

namespace {
constexpr double kSr = 48000;

struct FakeHead : juce::AudioPlayHead {
  bool playing = true;
  juce::int64 sample = 0;
  juce::Optional<PositionInfo> getPosition() const override {
    PositionInfo p;
    p.setIsPlaying(playing);
    p.setTimeInSamples(sample);
    return p;
  }
};

struct Rig {
  juce::ScopedJuceInitialiser_GUI gui;
  FakeHead head;
  SkulpitProcessor p;
  int block;
  explicit Rig(int blockSize = 512, int channels = 1) : block(blockSize) {
    const auto set = channels == 1 ? juce::AudioChannelSet::mono() : juce::AudioChannelSet::stereo();
    juce::AudioProcessor::BusesLayout l;
    l.inputBuses.add(set);
    l.outputBuses.add(set);
    REQUIRE(p.setBusesLayout(l));
    p.setPlayHead(&head);
    p.setNonRealtime(true);  // いつも同じ結果になるよう、検出を待つ
    p.prepareToPlay(kSr, block);
    p.state.getParameter(ids::noMidi)->setValueNotifyingHost(0.f);  // 試験では、ノートが無くてもスケールに合わせて動かす（既定はスルー）
  }
  // 画面のスレッドの仕事（準備のやり直しなど）を進める
  void pump(int ms = 50) { juce::MessageManager::getInstance()->runDispatchLoopUntil(ms); }
  bool waitForCache() {
    std::this_thread::sleep_for(std::chrono::milliseconds(500));
    for (int i = 0; i < 2000 && !p.cache().idle(); ++i) std::this_thread::sleep_for(std::chrono::milliseconds(10));
    return p.cache().idle() && p.cache().lastPage() >= 0;
  }
  void set(const char* id, float value) {
    auto* q = p.state.getParameter(id);
    q->setValueNotifyingHost(q->convertTo0to1(value));
  }
  // x を 1 チャンネルとして通す。notes は（サンプル位置、メッセージ）。step ごとに区切って渡す
  std::vector<float> play(std::vector<float> x, const std::vector<std::pair<int, juce::MidiMessage>>& notes = {}, int step = 0) {
    if (step == 0) step = block;
    for (int i = 0; i < static_cast<int>(x.size()); i += step) {
      const int n = std::min(step, static_cast<int>(x.size()) - i);
      float* ch[1] = {x.data() + i};
      juce::AudioBuffer<float> b(ch, 1, n);
      juce::MidiBuffer m;
      for (const auto& [at, msg] : notes) if (at >= i && at < i + n) m.addEvent(msg, at - i);
      p.processBlock(b, m);
      head.sample += n;
    }
    return x;
  }
};

std::vector<float> voice(double sec) { return testsig::vowel(kSr, 150, sec); }
} // namespace

TEST_CASE("plugin_matches_engine") {
  // プラグインを通した結果は、Engine に直接渡した結果と完全に同じ
  Rig r;
  r.set(ids::retune, 0);
  r.set(ids::formantFollow, 50);
  r.set(ids::octave, -1);
  const auto x = voice(2.5);
  const auto y = r.play(x, {{24000, juce::MidiMessage::noteOn(1, 72, 0.8f)},
                            {60000, juce::MidiMessage::pitchWheel(1, 12288)},
                            {72000, juce::MidiMessage::noteOff(1, 72)}});
  CHECK(r.p.usingModel());

  skulpit::Engine e;
  e.prepare(kSr, 512, 1, skulpit::moduleFolder() / "swift_f0.onnx");
  skulpit::Params p;
  p.retuneMs = 0;
  p.formantFollow = 0.5f;
  p.octaveShift = -1;
  p.limiter = false;  // プラグインの既定はオフ
  e.setParams(p);
  e.target().setSource(skulpit::TargetSource::Midi);
  using T = skulpit::NoteEvent::Type;
  e.addEvent(24000, {T::On, 72});
  e.addEvent(60000, {T::Bend, 0, 0.5f});
  e.addEvent(72000, {T::Off, 72});
  auto z = x;
  float* ch[1] = {z.data()};
  e.process(ch, 1, static_cast<int>(z.size()));
  CHECK(y == z);
  CHECK(r.p.getLatencySamples() == e.latencySamples());
}

TEST_CASE("plugin_loop_keeps_tail") {
  // 再生中に位置が飛んでも（ループ）、出力は途切れない
  Rig a, b;
  const auto x = voice(4.0);
  const auto y = a.play(x);
  auto first = b.play({x.begin(), x.begin() + 512 * 200});
  b.head.sample = 0;
  const auto second = b.play({x.begin() + 512 * 200, x.end()});
  first.insert(first.end(), second.begin(), second.end());
  CHECK(y == first);
}

TEST_CASE("plugin_restart_clears_old_audio") {
  // 止めてから再生し直したとき、前の音の残りが出ない。プチッという音も出ない
  for (const bool viaHost : {false, true}) {
    Rig r;
    const auto y = r.play(voice(2.0));
    float peak = 0.f;
    for (size_t i = y.size() - 9600; i < y.size(); ++i) peak = std::max(peak, std::abs(y[i]));
    REQUIRE(peak > 0.01f);
    if (viaHost) {
      r.p.reset();
    } else {
      r.head.playing = false;
      const auto stopped = r.play(std::vector<float>(512, 0.f));
      r.head.playing = true;
      CHECK(std::any_of(stopped.begin(), stopped.end(), [](float v) { return v != 0.f; }));  // 止めただけなら消さない
    }
    const auto z = r.play(std::vector<float>(static_cast<size_t>(kSr), 0.f));
    float step = 0.f;
    for (size_t i = 1; i < 480; ++i) step = std::max(step, std::abs(z[i] - z[i - 1]));
    INFO("via host " << viaHost << " step " << step << " peak " << peak);
    CHECK(step <= 0.05f * peak);
    CHECK(std::all_of(z.begin() + 240, z.end(), [](float v) { return v == 0.f; }));
  }
}

TEST_CASE("plugin_start_after_idle_matches_fresh") {
  // 止まっている間に無音が流れていても（REAPER の動き）、再生を始めれば、開いた直後と同じ結果になる
  const auto x = voice(2.0);
  Rig fresh(1024);
  const auto y = fresh.play(x);
  for (const bool prepareAgain : {false, true}) {
    Rig r(1024);
    r.p.setNonRealtime(false);
    r.head.playing = false;
    r.play(std::vector<float>(1024 * 75, 0.f));
    r.p.setNonRealtime(true);
    if (prepareAgain) r.p.prepareToPlay(kSr, 1024);
    r.head.playing = true;
    INFO("prepared again " << prepareAgain);
    CHECK(r.play(x) == y);
  }
}

TEST_CASE("plugin_bypass_is_delayed_input") {
  Rig r;
  const auto x = voice(3.0);
  const int lat = r.p.getLatencySamples(), half = 512 * 150;
  auto y = r.play({x.begin(), x.begin() + half});
  r.set(ids::bypass, 1);
  const auto z = r.play({x.begin() + half, x.end()});
  y.insert(y.end(), z.begin(), z.end());
  CHECK(!std::equal(y.begin() + lat + 9600, y.begin() + half, x.begin() + 9600));  // 切り替える前は補正されている
  CHECK(std::equal(y.begin() + half + 481, y.end(), x.begin() + half + 481 - lat));
}

TEST_CASE("plugin_state_roundtrip") {
  Rig a, b;
  int k = 0;
  for (auto* q : a.p.getParameters()) {
    const bool on = q->getDefaultValue() > 0.5f, two = dynamic_cast<juce::AudioParameterBool*>(q) != nullptr;
    q->setValueNotifyingHost(on ? 0.f : two || ++k % 2 ? 1.f : 0.75f);
  }
  juce::MemoryBlock data;
  a.p.getStateInformation(data);
  b.p.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
  REQUIRE(a.p.getParameters().size() == 24);
  for (int i = 0; i < a.p.getParameters().size(); ++i) {
    auto *p = a.p.getParameters()[i], *q = b.p.getParameters()[i];
    INFO(p->getName(64));
    CHECK(std::abs(p->getValue() - q->getValue()) < 1e-6f);
    CHECK(p->getValue() != p->getDefaultValue());
  }
}

TEST_CASE("plugin_bad_state_safe") {
  Rig r;
  auto sane = [&] {
    for (auto* q : r.p.getParameters()) {
      INFO(q->getName(64) << " " << q->getValue());
      CHECK((q->getValue() >= 0.f && q->getValue() <= 1.f));
    }
    r.play(voice(0.1));
  };
  r.p.setStateInformation(nullptr, 0);
  sane();
  std::mt19937 rng(3);
  std::vector<unsigned char> junk(1024);
  for (auto& b : junk) b = static_cast<unsigned char>(rng());
  r.p.setStateInformation(junk.data(), 1024);
  sane();
  juce::XmlElement xml("Skulpit");
  auto add = [&](const char* id, const char* value) {
    auto* e = xml.createNewChildElement("PARAM");
    e->setAttribute("id", id);
    e->setAttribute("value", value);
  };
  add("somethingNew", "3");
  add(ids::retune, "nan");
  add(ids::voiceGain, "1e30");
  add(ids::shiftMode, "-7");
  add(ids::octave, "abc");
  juce::MemoryBlock data;
  juce::AudioProcessor::copyXmlToBinary(xml, data);
  r.p.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
  sane();
  CHECK(*r.p.state.getRawParameterValue(ids::voiceGain) == 12.f);
  CHECK(*r.p.state.getRawParameterValue(ids::shiftMode) == 0.f);
  CHECK(std::abs(*r.p.state.getRawParameterValue(ids::retune) - 20.f) < 0.5f);
}

TEST_CASE("plugin_no_allocation") {
  Rig r(512, 2);
  r.p.setNonRealtime(false);
  const auto x = voice(2.0);
  juce::AudioBuffer<float> b(2, 512);
  std::vector<juce::MidiBuffer> midi(x.size() / 512);
  const unsigned char sysex[] = {0xF0, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 0xF7};
  for (size_t i = 0; i < midi.size(); ++i) {
    midi[i].addEvent(juce::MidiMessage::noteOn(1, 60 + static_cast<int>(i % 12), 0.8f), 10);
    midi[i].addEvent(sysex, sizeof sysex, 20);
  }
  auto* gain = r.p.state.getParameter(ids::voiceGain);
  auto* mode = r.p.state.getParameter(ids::shiftMode);
  long count = 0;
  {
    const AllocGuard g;
    for (size_t i = 0; i < midi.size(); ++i) {
      b.copyFrom(0, 0, x.data() + i * 512, 512);
      b.copyFrom(1, 0, x.data() + i * 512, 512);
      if (i % 8 == 0) gain->setValueNotifyingHost(static_cast<float>(i % 16) / 16.f);
      if (i == 60 || i == 120) mode->setValueNotifyingHost(i == 60 ? 0.f : 1.f);
      if (i == 90) r.p.reset();
      r.p.processBlock(b, midi[i]);
    }
    count = g.count();
  }
  CHECK(count == 0);
}

TEST_CASE("plugin_big_block_safe") {
  // 告げられた長さより大きいブロックが来ても、結果は同じ
  Rig a, b;
  const auto x = voice(2.0);
  const std::vector<std::pair<int, juce::MidiMessage>> notes = {{30000, juce::MidiMessage::noteOn(1, 60, 0.8f)}};
  CHECK(a.play(x, notes) == b.play(x, notes, 8192));
}

TEST_CASE("plugin_latency_mode_switch") {
  // 反応の速さを変えると、報告する遅れも変わり、音もその遅れで出る。保存と読み込みでも戻る
  Rig r;
  r.set(ids::noMidi, 1);
  const int slow = r.p.getLatencySamples();
  r.play(voice(0.5));
  r.set(ids::latencyMode, 2);
  juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
  const int fast = r.p.getLatencySamples();
  INFO("slow " << slow << " fast " << fast);
  CHECK(fast < 0.05 * kSr);
  CHECK(slow > 0.8 * kSr);
  const auto x = voice(1.0);
  const auto y = r.play(x);
  CHECK(std::equal(y.begin() + fast + 480, y.end(), x.begin() + 480));
  juce::MemoryBlock data;
  r.p.getStateInformation(data);
  Rig q;
  q.p.setStateInformation(data.getData(), static_cast<int>(data.getSize()));
  juce::MessageManager::getInstance()->runDispatchLoopUntil(50);
  CHECK(q.p.getLatencySamples() == fast);
}

TEST_CASE("plugin_defaults") {
  // ノートが無い所は原音のまま、リミッターはオフ、ポリ
  juce::ScopedJuceInitialiser_GUI gui;
  SkulpitProcessor p;
  CHECK(*p.state.getRawParameterValue(ids::noMidi) == 1.f);
  CHECK(*p.state.getRawParameterValue(ids::limiter) == 0.f);
  CHECK(*p.state.getRawParameterValue(ids::overlap) == 0.f);
  const auto q = readParams(p.state);
  CHECK(q.noMidiMode == skulpit::NoMidiMode::Bypass);
  CHECK(!q.limiter);
  CHECK(q.chords);
}

TEST_CASE("plugin_voice_mode") {
  juce::ScopedJuceInitialiser_GUI gui;
  SkulpitProcessor p;
  auto pick = [&](int i) {
    auto* q = p.state.getParameter(ids::overlap);
    q->setValueNotifyingHost(q->convertTo0to1(static_cast<float>(i)));
    return readParams(p.state);
  };
  CHECK((pick(0).chords && !pick(0).legato));
  CHECK((!pick(1).chords && !pick(1).legato));
  CHECK((!pick(2).chords && pick(2).legato));
}

TEST_CASE("plugin_cache_record_and_play") {
  const auto x = voice(4.0);
  const std::vector<std::pair<int, juce::MidiMessage>> notes = {{0, juce::MidiMessage::noteOn(1, 60, 0.8f)}};
  auto pitch = [](const std::vector<float>& y, int at) { return testsig::estimateF0(y, kSr, at, 9600); };
  auto replay = [&](Rig& r, const std::vector<float>& in, juce::int64 from = 0, bool withNotes = true) {
    r.head.playing = false;
    r.play(std::vector<float>(512, 0.f), {{0, juce::MidiMessage::allNotesOff(1)}});
    r.head.playing = true;
    r.head.sample = from;
    return r.play(in, withNotes ? notes : std::vector<std::pair<int, juce::MidiMessage>>{});
  };
  auto level = [](const std::vector<float>& y, size_t from, size_t to) {
    double e = 0;
    for (size_t i = from; i < to; ++i) e += y[i] * y[i];
    return 10 * std::log10(e / static_cast<double>(to - from) + 1e-30);
  };
  Rig r;
  r.set(ids::retune, 0);
  r.set(ids::noMidi, 1);
  const int slow = r.p.getLatencySamples();
  r.set(ids::cacheMode, 1);
  r.pump(120);
  CHECK(r.p.getLatencySamples() == slow);  // 録音中は、選んだレイテンシーのまま
  replay(r, x);
  REQUIRE(r.waitForCache());

  r.set(ids::cacheMode, 2);
  r.pump();
  CHECK(r.p.getLatencySamples() == 0);
  auto y = replay(r, x);
  CHECK(std::abs(pitch(y, 48000) - 261.63) < 5);
  size_t first = 0;  // 声の頭から、すぐに鳴り始める
  while (first < y.size() && std::abs(y[first]) < 1e-3f) ++first;
  CHECK(first <= 1500);

  // 再生では入力と比べない。途中から再生しても、入力が違っても（無音でも）、キャッシュの音が出る
  y = replay(r, std::vector<float>(x.size() / 2, 0.f), 96000, false);
  CHECK(std::abs(pitch(y, 24000) - 261.63) < 5);
  CHECK(r.p.cache().state(108000 / skulpit::TimelineCache::kPage) == skulpit::TimelineCache::State::Ready);
  // 録音していない所は無音
  y = replay(r, x, 5 * 48000);
  CHECK(std::all_of(y.begin() + 480, y.end(), [](float v) { return v == 0.f; }));

  // 録音し直すと上書きされる
  auto quiet = x;
  for (size_t i = 96000; i < 144000; ++i) quiet[i] *= 0.5f;
  r.set(ids::cacheMode, 1);
  r.pump();
  replay(r, quiet);
  REQUIRE(r.waitForCache());
  r.set(ids::cacheMode, 2);
  r.pump();
  y = replay(r, x);
  const double drop = level(y, 110000, 140000) - level(y, 40000, 70000);
  INFO("drop " << drop << " dB");
  CHECK(std::abs(drop + 6.0) < 1.5);

  r.p.clearCache();
  CHECK(r.p.cache().lastPage() == -1);
  y = replay(r, x);
  CHECK(std::all_of(y.begin() + 512, y.end(), [](float v) { return v == 0.f; }));
}

TEST_CASE("plugin_cache_uses_quality_shift") {
  // リアルタイムでは使えない方式（Stretch）でも、キャッシュの再生では使える
  Rig r;
  r.set(ids::shiftMode, 0);
  r.set(ids::latencyMode, 2);
  r.set(ids::cacheMode, 1);
  r.pump(120);
  const auto x = voice(2.0);
  r.play(x);
  REQUIRE(r.waitForCache());
  r.set(ids::cacheMode, 2);
  r.pump();
  r.head.playing = false;
  r.play(std::vector<float>(512, 0.f));
  r.head.playing = true;
  r.head.sample = 0;
  const auto y = r.play(x);
  CHECK(std::abs(y[60000]) + std::abs(y[60050]) + std::abs(y[60100]) > 0.f);
}

TEST_CASE("plugin_editor_snapshot") {
  // 画面を描いて PNG に残す（目で確かめるため）。100% と 150% の大きさで
  Rig r;
  r.set(ids::retune, 60);
  r.set(ids::formantShift, -3);
  // 帯に状態が出るよう、録音してから、つまみを変えて作り直しの途中にする
  r.set(ids::cacheMode, 1);
  r.pump(120);
  const auto song = voice(12.0);
  for (size_t i = 0; i < song.size(); i += 48000) {
    r.play({song.begin() + static_cast<long>(i), song.begin() + static_cast<long>(std::min(song.size(), i + 48000))});
    std::this_thread::sleep_for(std::chrono::milliseconds(60));
  }
  REQUIRE(r.waitForCache());
  r.set(ids::cacheMode, 2);
  r.pump();
  r.head.playing = false;
  r.play(std::vector<float>(512, 0.f));
  r.head.playing = true;
  r.head.sample = 0;
  r.play({song.begin(), song.begin() + 8 * 48000});
  std::unique_ptr<juce::AudioProcessorEditor> e(r.p.createEditor());
  auto* editor = dynamic_cast<SkulpitEditor*>(e.get());
  REQUIRE(editor != nullptr);
  std::vector<float> contour;
  for (int ms = 0; ms < 4500; ++ms) contour.push_back(ms % 1500 > 1250 ? 0.f : static_cast<float>(190 + 50 * std::sin(ms * 0.004)));
  std::vector<skulpit::HistoryPoint> points;
  for (int i = 0; i < 1500; ++i) {
    const float hz = contour[static_cast<size_t>(i * 128 / 48)];
    const float target = hz > 0 ? skulpit::midiToHz(static_cast<float>(60 + 4 * (i / 350 % 3))) : 0.f;
    points.push_back({hz, target, hz > 0, i % 500 < 40});
    if (i > 1000) points.back().more[0] = target * 1.26f;
  }
  editor->graph().setSampleRate(kSr);
  editor->graph().add(points.data(), static_cast<int>(points.size()));
  for (const float scale : {1.f, 1.5f}) {
    const auto image = editor->createComponentSnapshot(editor->getLocalBounds(), true, scale);
    const auto file = juce::File::getCurrentWorkingDirectory().getChildFile("editor_" + juce::String(juce::roundToInt(scale * 100)) + ".png");
    file.deleteFile();
    juce::FileOutputStream out(file);
    REQUIRE(out.openedOk());
    CHECK(juce::PNGImageFormat().writeImageToStream(image, out));
    CHECK(image.getWidth() == juce::roundToInt(720 * scale));
  }
}
