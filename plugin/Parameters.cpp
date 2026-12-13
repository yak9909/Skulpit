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
  choice(ids::shiftMode, "動かし方", {u8("周波数で動かす（Stretch）"), u8("波を並べ直す（PSOLA）"), u8("声を作り直す（World）")}, 1);
  add(ids::formantFollow, "声の質感の追従", {0.f, 100.f, 1.f}, 0.f, "%");
  add(ids::formantShift, "声の質感のずらし", {-12.f, 12.f, 0.1f}, 0.f, "半音");
  add(ids::voiceStrength, "声として扱う強さ", {0.f, 100.f, 1.f}, 50.f, "%");
  add(ids::keepInflection, "抑揚を残す量", {0.f, 100.f, 1.f}, 0.f, "%");
  add(ids::retune, "移る速さ", {0.f, 500.f, 1.f, 0.5f}, 20.f, "ms");
  l.add(std::make_unique<juce::AudioParameterInt>(juce::ParameterID{ids::octave, 1}, u8("オクターブ移動"), -2, 2, 0));
  choice(ids::noMidi, "ノートがないとき", {u8("音階に合わせる"), u8("そのまま通す")}, 0);
  choice(ids::scaleRoot, "キー", {"C", "C#", "D", "D#", "E", "F", "F#", "G", "G#", "A", "A#", "B"}, 0);
  choice(ids::scaleType, "音階", {u8("クロマチック"), u8("メジャー"), u8("マイナー"), u8("メジャーペンタ"), u8("マイナーペンタ")}, 0);
  add(ids::bendRange, "ベンドの幅", {0.f, 24.f, 1.f}, 2.f, "半音");
  add(ids::voiceGain, "声の音量", {-24.f, 12.f, 0.1f}, 0.f, "dB");
  add(ids::residualGain, "声以外の音量", {-24.f, 12.f, 0.1f}, 0.f, "dB");
  l.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ids::limiter, 1}, u8("音割れ防止"), true));
  l.add(std::make_unique<juce::AudioParameterBool>(juce::ParameterID{ids::bypass, 1}, u8("バイパス"), false));
  choice(ids::overlap, "重なったノート", {u8("和音で鳴らす"), u8("最後の音だけ")}, 0);
  add(ids::vibrato, "ビブラートの深さ", {0.f, 2.f, 0.01f}, 0.f, "半音");
  add(ids::vibratoRate, "ビブラートの速さ", {2.f, 10.f, 0.1f}, 5.5f, "Hz");
  add(ids::vibratoDelay, "揺れ始めるまで", {0.f, 2000.f, 10.f, 0.5f}, 300.f, "ms");
  add(ids::scoop, "しゃくりの深さ", {0.f, 12.f, 0.1f}, 0.f, "半音");
  add(ids::scoopTime, "しゃくりの長さ", {20.f, 1000.f, 5.f, 0.5f}, 120.f, "ms");
  add(ids::sibilance, "サ行の音量", {-24.f, 12.f, 0.1f}, 0.f, "dB");
  // 変えると準備をやり直すので、オートメーションはできない。並びは skulpit::LatencyMode と同じ
  l.add(std::make_unique<juce::AudioParameterChoice>(
      juce::ParameterID{ids::latencyMode, 1}, u8("反応の速さ"),
      juce::StringArray{u8("高品質（約 0.9 秒）"), u8("低遅延（約 0.3 秒）"), u8("リアルタイム（約 0.04 秒）")}, 0,
      juce::AudioParameterChoiceAttributes().withAutomatable(false)));
  // キャッシュ。再生に切り替えると遅れが変わるので、これもオートメーションはできない
  auto fixed = [&](const char* id, const char* name, juce::StringArray items) {
    l.add(std::make_unique<juce::AudioParameterChoice>(juce::ParameterID{id, 1}, u8(name), items, 0,
                                                       juce::AudioParameterChoiceAttributes().withAutomatable(false)));
  };
  fixed(ids::cacheMode, "キャッシュ", {u8("使わない"), u8("録音する"), u8("キャッシュを再生")});
  fixed(ids::cacheGap, "キャッシュがない所", {u8("リアルタイムの音"), u8("無音")});
  return l;
}

skulpit::LatencyMode readLatencyMode(const juce::AudioProcessorValueTreeState& s) {
  return static_cast<skulpit::LatencyMode>(juce::jlimit(0, 2, juce::roundToInt(s.getRawParameterValue(ids::latencyMode)->load())));
}

CacheMode readCacheMode(const juce::AudioProcessorValueTreeState& s) {
  return static_cast<CacheMode>(juce::jlimit(0, 2, juce::roundToInt(s.getRawParameterValue(ids::cacheMode)->load())));
}
bool readGapSilent(const juce::AudioProcessorValueTreeState& s) { return s.getRawParameterValue(ids::cacheGap)->load() > 0.5f; }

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
  p.chords = index(ids::overlap, 2) == 0;
  return p;
}
