#include "Parameters.h"

namespace {
juce::String u8(const char* s) { return juce::String::fromUTF8(s); }
constexpr uint16_t kScales[] = {0x0FFF, 0x0AB5, 0x05AD, 0x0295, 0x04A9};
} // namespace

juce::AudioProcessorValueTreeState::ParameterLayout createLayout() {
  using Range = juce::NormalisableRange<float>;
  juce::AudioProcessorValueTreeState::ParameterLayout l;
  auto add = [&](const char* id, const char* name, Range range, float def, const char* unit) {
    l.add(std::make_unique<juce::AudioParameterFloat>(juce::ParameterID{id, 1}, u8(name), range, def,
                                                      juce::AudioParameterFloatAttributes().withLabel(u8(unit))));
  };
  auto choice = [&](const char* id, const char* name, juce::StringArray items, int def) {
    l.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id, 1}, u8(name), items, def));
  };
  // 並びは skulpit::ShiftMode と同じ
  choice(ids::shiftMode, "アルゴリズム", {"Stretch", "PSOLA", "WORLD"}, 1);
  add(ids::formantFollow, "フォルマント追従", {0.f, 100.f, 1.f}, 0.f, "%");
  add(ids::formantShift, "フォルマントシフト", {-12.f, 12.f, 0.1f}, 0.f, "半音");
  add(ids::voiceStrength, "有声判定の感度", {0.f, 100.f, 1.f}, 50.f, "%");
  add(ids::keepInflection, "ピッチモジュレーション", {0.f, 100.f, 1.f}, 0.f, "%");
  add(ids::retune, "リチューンスピード", {0.f, 500.f, 1.f, 0.5f}, 20.f, "ms");
  l.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{ids::octave, 1}, u8("オクターブ"), -2, 2, 0));
  choice(ids::noMidi, "ノートなし時", {u8("スケール補正"), u8("スルー")}, 1);
  choice(ids::scaleRoot, "キー", {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}, 0);
  choice(ids::scaleType, "スケール", {u8("クロマチック"), u8("メジャー"), u8("マイナー"), u8("メジャーペンタトニック"), u8("マイナーペンタトニック")}, 0);
  add(ids::bendRange, "ピッチベンドレンジ", {0.f, 24.f, 1.f}, 2.f, "半音");
  add(ids::voiceGain, "有声部ゲイン", {-24.f, 12.f, 0.1f}, 0.f, "dB");
  add(ids::residualGain, "無声部ゲイン", {-24.f, 12.f, 0.1f}, 0.f, "dB");
  l.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ids::limiter, 1}, u8("リミッター"), false));
  l.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ids::bypass, 1}, u8("バイパス"), false));
  // 並びは readParams と同じ。保存済みの 1（旧「最後の音だけ」）はモノになる
  choice(ids::overlap, "ボイスモード", {u8("ポリ（16 ボイス）"), u8("モノ"), u8("レガート")}, 0);
  add(ids::vibrato, "ビブラート デプス", {0.f, 2.f, 0.01f}, 0.f, "半音");
  add(ids::vibratoRate, "ビブラート レート", {2.f, 10.f, 0.1f}, 5.5f, "Hz");
  add(ids::vibratoDelay, "ビブラート ディレイ", {0.f, 2000.f, 10.f, 0.5f}, 300.f, "ms");
  add(ids::scoop, "しゃくり デプス", {0.f, 12.f, 0.1f}, 0.f, "半音");
  add(ids::scoopTime, "しゃくり タイム", {20.f, 1000.f, 5.f, 0.5f}, 120.f, "ms");
  add(ids::sibilance, "歯擦音ゲイン", {-24.f, 12.f, 0.1f}, 0.f, "dB");
  // 変えると準備をやり直すので、オートメーションはできない。並びは skulpit::LatencyMode と同じ
  auto fixed = [&](const char* id, const char* name, juce::StringArray items) {
    l.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id, 1}, u8(name), items, 0,
                                                       juce::AudioParameterChoiceAttributes().withAutomatable(false)));
  };
  fixed(ids::latencyMode, "レイテンシー", {u8("高品質（約 900 ms）"), u8("低レイテンシー（約 300 ms）"), u8("リアルタイム（約 40 ms）")});
  // キャッシュ。再生にするとレイテンシーが 0 になるので、これもオートメーションはできない
  fixed(ids::cacheMode, "キャッシュ", {u8("使わない"), u8("録音"), u8("再生")});
  return l;
}

skulpit::LatencyMode readLatencyMode(const juce::AudioProcessorValueTreeState& s) {
  return static_cast<skulpit::LatencyMode>(juce::jlimit(0, 2, juce::roundToInt(s.getRawParameterValue(ids::latencyMode)->load())));
}

CacheMode readCacheMode(const juce::AudioProcessorValueTreeState& s) {
  return static_cast<CacheMode>(juce::jlimit(0, 2, juce::roundToInt(s.getRawParameterValue(ids::cacheMode)->load())));
}

skulpit::Params readParams(const juce::AudioProcessorValueTreeState& s) {
  auto v = [&](const char* id) { return s.getRawParameterValue(id)->load(std::memory_order_relaxed); };
  auto index = [&](const char* id, int count) { return juce::jlimit(0, count - 1, juce::roundToInt(v(id))); };
  skulpit::Params p;
  p.shiftMode = static_cast<skulpit::ShiftMode>(index(ids::shiftMode, 3));
  p.formantFollow = v(ids::formantFollow) / 100.f;
  p.formantShiftSemis = v(ids::formantShift);
  p.voiceStrength = v(ids::voiceStrength) / 100.f;
  p.keepInflection = v(ids::keepInflection) / 100.f;
  p.retuneMs = v(ids::retune);
  p.octaveShift = juce::roundToInt(v(ids::octave));
  p.noMidiMode = index(ids::noMidi, 2) == 0 ? skulpit::NoMidiMode::Scale : skulpit::NoMidiMode::Bypass;
  p.scaleRoot = index(ids::scaleRoot, 12);
  p.scaleMask = kScales[index(ids::scaleType, 5)];
  p.pitchBendRangeSemis = v(ids::bendRange);
  p.voiceGainDb = v(ids::voiceGain);
  p.residualGainDb = v(ids::residualGain);
  p.limiter = v(ids::limiter) > 0.5f;
  p.vibratoSemis = v(ids::vibrato);
  p.vibratoHz = v(ids::vibratoRate);
  p.vibratoDelayMs = v(ids::vibratoDelay);
  p.scoopSemis = v(ids::scoop);
  p.scoopMs = v(ids::scoopTime);
  p.sibilanceGainDb = v(ids::sibilance);
  const int voices = index(ids::overlap, 3);
  p.chords = voices == 0;
  p.legato = voices == 2;
  return p;
}
