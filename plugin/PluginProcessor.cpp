#include "PluginProcessor.h"

#include <cmath>

#include "Parameters.h"
#include "PluginEditor.h"
#include "skulpit/OnnxRuntime.h"

namespace {
// MIDI の 1 つの出来事を Engine に渡す。生のバイト列を読む（MidiMessage を作ると、長いものではメモリを確保するため）
void pass(skulpit::Engine& engine, const juce::MidiMessageMetadata& m) {
  using Type = skulpit::NoteEvent::Type;
  if (m.numBytes < 3) return;
  const int kind = m.data[0] & 0xF0, a = m.data[1], b = m.data[2];
  if (kind == 0x90 && b > 0) engine.addEvent(m.samplePosition, {Type::On, a});
  else if (kind == 0x80 || kind == 0x90) engine.addEvent(m.samplePosition, {Type::Off, a});
  else if (kind == 0xE0) engine.addEvent(m.samplePosition, {Type::Bend, 0, static_cast<float>((b << 7 | a) - 8192) / 8192.f});
  else if (kind == 0xB0 && (a == 120 || a == 123)) engine.addEvent(m.samplePosition, {Type::AllOff});
}
} // namespace

SkulpitProcessor::SkulpitProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)),
      state(*this, nullptr, "Skulpit", createLayout()) {
  bypass_ = dynamic_cast<juce::AudioParameterBool*>(state.getParameter(ids::bypass));
  state.addParameterListener(ids::latencyMode, this);
}

SkulpitProcessor::~SkulpitProcessor() {
  state.removeParameterListener(ids::latencyMode, this);
  cancelPendingUpdate();
}

void SkulpitProcessor::handleAsyncUpdate() {
  if (channels_ == 0 || readLatencyMode(state) == latencyMode_) return;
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
  latencyMode_ = readLatencyMode(state);
  engine_.setProfile(skulpit::profileFor(latencyMode_));
  engine_.prepare(sampleRate, maximumBlock, channels_, skulpit::moduleFolder() / "swift_f0.onnx");
  engine_.target().setSource(skulpit::TargetSource::Midi);
  usingModel_ = engine_.usingModel();
  setLatencySamples(engine_.latencySamples());
  for (auto& d : dry_) d.assign(static_cast<size_t>(engine_.latencySamples()), 0.f);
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
  if (auto* head = getPlayHead())
    if (const auto position = head->getPosition()) playing = position->getIsPlaying();
  engine_.setWaitForDetector(isNonRealtime());  // 消す処理も、この設定に従う
  if (resetWanted_.exchange(false) || (playing && !wasPlaying_)) restart();
  wasPlaying_ = playing;

  engine_.setParams(readParams(state));
  for (const auto m : midi) pass(engine_, m);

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
        if (++k == ring.size()) k = 0;
      }
    }
    dryPos_ = (dryPos_ + static_cast<size_t>(len)) % dry_[0].size();

    engine_.process(part, channels, len);

    for (int i = 0; i < len; ++i) {
      bypassMix_ += juce::jlimit(-bypassStep_, bypassStep_, bypassTo - bypassMix_);
      const float fade = fadeLeft_ > 0 ? static_cast<float>(fadeLeft_--) / static_cast<float>(fadeLength_) : 0.f;
      for (size_t c = 0; c < static_cast<size_t>(channels); ++c) {
        const float d = delayed_[c][static_cast<size_t>(i)];
        float& y = part[c][i];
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
