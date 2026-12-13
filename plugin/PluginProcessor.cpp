#include "PluginProcessor.h"

#include <cmath>

#include "Parameters.h"
#include "PluginEditor.h"
#include "skulpit/OnnxRuntime.h"

namespace {
// MIDI を読み取る。生のバイト列を読む（MidiMessage を作ると、長いものではメモリを確保するため）
bool parse(const juce::MidiMessageMetadata& m, skulpit::NoteEvent& e) {
  using Type = skulpit::NoteEvent::Type;
  if (m.numBytes < 3) return false;
  const int kind = m.data[0] & 0xF0, a = m.data[1], b = m.data[2];
  if (kind == 0x90 && b > 0) e = {Type::On, a};
  else if (kind == 0x80 || kind == 0x90) e = {Type::Off, a};
  else if (kind == 0xE0) e = {Type::Bend, 0, static_cast<float>((b << 7 | a) - 8192) / 8192.f};
  else if (kind == 0xB0 && (a == 120 || a == 123)) e = {Type::AllOff};
  else return false;
  return true;
}
} // namespace

SkulpitProcessor::SkulpitProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "Skulpit", createLayout()) {
  bypass_ = dynamic_cast<juce::AudioParameterBool*>(state.getParameter(ids::bypass));
  for (const char* id : {ids::latencyMode, ids::cacheMode, ids::cacheGap}) state.addParameterListener(id, this);
}

SkulpitProcessor::~SkulpitProcessor() {
  for (const char* id : {ids::latencyMode, ids::cacheMode, ids::cacheGap}) state.removeParameterListener(id, this);
  cancelPendingUpdate();
}

SkulpitProcessor::Setup SkulpitProcessor::wantedSetup() const {
  Setup s;
  s.cached = readCacheMode(state) == CacheMode::Play;
  s.silent = s.cached && readGapSilent(state);
  s.latency = s.cached ? skulpit::LatencyMode::Live : readLatencyMode(state);  // 無い所の代わりの音は、いちばん速い設定で作る
  return s;
}

void SkulpitProcessor::clearCache() {
  suspendProcessing(true);
  cache_.clear();
  suspendProcessing(false);
}

void SkulpitProcessor::handleAsyncUpdate() {
  if (channels_ == 0) return;
  cache_.setActive(readCacheMode(state) != CacheMode::Off);
  if (wantedSetup() == setup_) return;
  suspendProcessing(true);
  prepareToPlay(rate_, block_);
  suspendProcessing(false);
}

bool SkulpitProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
  const auto& in = layouts.getMainInputChannelSet();
  return in == layouts.getMainOutputChannelSet() &&
         (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
}

void SkulpitProcessor::prepareToPlay(double sampleRate, int maximumBlock) {
  rate_ = sampleRate;
  block_ = maximumBlock;
  channels_ = juce::jlimit(1, 2, getMainBusNumInputChannels());
  engine_.setParams(readParams(state));
  setup_ = wantedSetup();
  engine_.setProfile(skulpit::profileFor(setup_.latency));
  engine_.prepare(sampleRate, maximumBlock, channels_, skulpit::moduleFolder() / "swift_f0.onnx");
  engine_.target().setSource(skulpit::TargetSource::Midi);
  usingModel_ = engine_.usingModel();
  // 無音で埋めるなら遅れは 0。リアルタイムの音で埋めるなら、その遅れにキャッシュの音もそろえる
  latency_ = setup_.silent ? 0 : engine_.latencySamples();
  setLatencySamples(latency_);
  for (auto& d : dry_) d.assign(static_cast<size_t>(juce::jmax(1, latency_)), 0.f);
  cache_.prepare(sampleRate, channels_, skulpit::moduleFolder() / "swift_f0.onnx");
  cache_.setActive(readCacheMode(state) != CacheMode::Off);
  cacheMix_ = 0.f;
  dryPos_ = 0;
  bypassStep_ = static_cast<float>(1.0 / (0.010 * sampleRate));
  bypassMix_ = bypass_->get() ? 1.f : 0.f;
  fadeLength_ = juce::jmax(1, juce::roundToInt(0.005 * sampleRate));
  fadeLeft_ = 0;
  last_.fill(0.f);
  wasPlaying_ = false;
  resetWanted_ = false;
}

void SkulpitProcessor::restart() {
  engine_.reset();
  for (auto& d : dry_) std::fill(d.begin(), d.end(), 0.f);
  from_ = last_;
  fadeLeft_ = fadeLength_;
}

void SkulpitProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) { run(audio, midi, bypass_->get()); }
void SkulpitProcessor::processBlockBypassed(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) { run(audio, midi, true); }

void SkulpitProcessor::run(juce::AudioBuffer<float>& audio, const juce::MidiBuffer& midi, bool bypassed) {
  const juce::ScopedNoDenormals noDenormals;
  const int n = audio.getNumSamples(), channels = juce::jmin(audio.getNumChannels(), channels_);
  if (channels == 0) return;

  // 状態を消すのは、DAW に頼まれたときと、停止から再生に変わったときだけ。
  // ループなどで位置が飛んでも消さない（消すと、まだ出していない遅れの分の音が欠けるため）
  bool playing = wasPlaying_;
  juce::int64 songAt = -1;  // このブロックの頭の、曲の中での位置（サンプル）
  if (auto* head = getPlayHead())
    if (const auto position = head->getPosition()) {
      playing = position->getIsPlaying();
      if (const auto t = position->getTimeInSamples()) songAt = *t;
      else if (const auto sec = position->getTimeInSeconds()) songAt = static_cast<juce::int64>(std::llround(*sec * rate_));
    }
  positionMissing_ = playing && songAt < 0;
  engine_.setWaitForDetector(isNonRealtime());  // 消す処理も、この設定に従う
  if (resetWanted_.exchange(false) || (playing && !wasPlaying_)) restart();
  wasPlaying_ = playing;

  const skulpit::Params params = readParams(state);
  engine_.setParams(params);
  const CacheMode cacheMode = cache_.active() ? readCacheMode(state) : CacheMode::Off;
  if (cacheMode != CacheMode::Off) cache_.setParams(params);
  for (const auto m : midi)
    if (skulpit::NoteEvent e; parse(m, e)) engine_.addEvent(m.samplePosition, e);
  auto nextMidi = midi.cbegin();

  const float bypassTo = bypassed ? 1.f : 0.f;
  for (int start = 0; start < n; start += kChunk) {
    const int len = juce::jmin(n - start, kChunk);
    float* part[2] = {audio.getWritePointer(0, start), audio.getWritePointer(channels - 1, start)};
    // 遅れと同じ長さの輪に元の音を入れ、遅れの分だけ前の音を取り出す
    for (size_t c = 0; c < static_cast<size_t>(channels); ++c) {
      auto& ring = dry_[c];
      for (size_t i = 0, k = dryPos_; i < static_cast<size_t>(len); ++i) {
        delayed_[c][i] = ring[k];
        ring[k] = part[c][i];
        if (latency_ == 0) delayed_[c][i] = part[c][i];
        if (++k == ring.size()) k = 0;
      }
    }
    if (cacheMode != CacheMode::Off) {
      for (; nextMidi != midi.cend() && (*nextMidi).samplePosition < start + len; ++nextMidi)
        if (skulpit::NoteEvent e; parse(*nextMidi, e)) cache_.event((*nextMidi).samplePosition - start, e);
      const juce::int64 at = cache_.process(part, len, playing && songAt >= 0, songAt + start, cacheMode == CacheMode::Record);
      float* to[2] = {cached_[0].data(), cached_[static_cast<size_t>(channels - 1)].data()};
      if (setup_.cached && at >= 0) cache_.read(to, at - latency_, len, cachedOk_.data());
      else cachedOk_.fill(false);
    }
    dryPos_ = (dryPos_ + static_cast<size_t>(len)) % dry_[0].size();

    engine_.process(part, channels, len);

    for (int i = 0; i < len; ++i) {
      if (setup_.cached) cacheMix_ += juce::jlimit(-bypassStep_, bypassStep_, (cachedOk_[static_cast<size_t>(i)] ? 1.f : 0.f) - cacheMix_);
      bypassMix_ += juce::jlimit(-bypassStep_, bypassStep_, bypassTo - bypassMix_);
      const float fade = fadeLeft_ > 0 ? static_cast<float>(fadeLeft_--) / static_cast<float>(fadeLength_) : 0.f;
      for (size_t c = 0; c < static_cast<size_t>(channels); ++c) {
        const float d = delayed_[c][static_cast<size_t>(i)];
        float& y = part[c][i];
        if (setup_.cached) {
          if (setup_.silent) y = 0.f;
          y += cacheMix_ * (cached_[c][static_cast<size_t>(i)] - y);
        }
        if (bypassMix_ >= 1.f) y = d;
        else if (bypassMix_ > 0.f) y += bypassMix_ * (d - y);
        if (fade > 0.f) y += fade * from_[c];
        last_[c] = y;
      }
    }
  }
}

void SkulpitProcessor::getStateInformation(juce::MemoryBlock& out) {
  if (const auto xml = state.copyState().createXml()) copyXmlToBinary(*xml, out);
}

void SkulpitProcessor::setStateInformation(const void* data, int size) {
  const auto xml = getXmlFromBinary(data, size);
  if (!xml || !xml->hasTagName(state.state.getType())) return;  // 壊れたデータなら、いまの値のまま
  // 知らない ID は無視し、無い値・おかしな値は初期値にする（版が違っても開けるように）
  for (auto* p : getParameters()) {
    auto* param = dynamic_cast<juce::RangedAudioParameter*>(p);
    if (!param) continue;
    float value = param->getDefaultValue();
    if (const auto* e = xml->getChildByAttribute("id", param->getParameterID())) {
      const double v = e->getDoubleAttribute("value", std::nan(""));
      const auto& range = param->getNormalisableRange();
      if (std::isfinite(v)) value = param->convertTo0to1(range.snapToLegalValue(static_cast<float>(juce::jlimit<double>(range.start, range.end, v))));
    }
    param->setValueNotifyingHost(value);
  }
}

juce::AudioProcessorEditor* SkulpitProcessor::createEditor() { return new SkulpitEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SkulpitProcessor(); }
