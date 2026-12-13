#pragma once
#include <array>
#include <atomic>
#include <vector>

#include <juce_audio_utils/juce_audio_utils.h>

#include "skulpit/Engine.h"

// DAW と Engine の間をつなぐ。音の計算はすべて Engine が行う
class SkulpitProcessor : public juce::AudioProcessor,
                         private juce::AudioProcessorValueTreeState::Listener,
                         private juce::AsyncUpdater {
public:
  SkulpitProcessor();
  ~SkulpitProcessor() override;

  void prepareToPlay(double sampleRate, int maximumBlock) override;
  void releaseResources() override {}
  void reset() override { resetWanted_ = true; }  // 次の処理の頭で消す（どのスレッドから呼ばれてもよい）
  bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
  void processBlockBypassed(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;
  using AudioProcessor::processBlock;
  using AudioProcessor::processBlockBypassed;

  juce::AudioProcessorEditor* createEditor() override;
  bool hasEditor() const override { return true; }

  const juce::String getName() const override { return JucePlugin_Name; }
  bool acceptsMidi() const override { return true; }
  bool producesMidi() const override { return false; }
  double getTailLengthSeconds() const override { return 0.0; }
  int getNumPrograms() override { return 1; }
  int getCurrentProgram() override { return 0; }
  void setCurrentProgram(int) override {}
  const juce::String getProgramName(int) override { return {}; }
  void changeProgramName(int, const juce::String&) override {}
  juce::AudioProcessorParameter* getBypassParameter() const override { return bypass_; }
  void getStateInformation(juce::MemoryBlock&) override;
  void setStateInformation(const void*, int) override;

  bool usingModel() const { return usingModel_; }
  skulpit::HistoryFifo& history() { return engine_.history(); }  // 画面のスレッドだけが読む

  juce::AudioProcessorValueTreeState state;

private:
  void run(juce::AudioBuffer<float>&, const juce::MidiBuffer&, bool bypassed);
  void restart();
  void parameterChanged(const juce::String&, float) override { triggerAsyncUpdate(); }
  void handleAsyncUpdate() override;  // 反応の速さが変わったので、準備をやり直す

  skulpit::Engine engine_;
  juce::AudioParameterBool* bypass_ = nullptr;
  std::atomic<bool> resetWanted_{false}, usingModel_{false};
  bool wasPlaying_ = false;
  skulpit::LatencyMode latencyMode_ = skulpit::LatencyMode::Quality;  // いま準備してある設定
  double rate_ = 48000.0;  // 準備したときの値
  int block_ = 512;
  int channels_ = 0;  // 準備したチャンネル数。0 はまだ準備していない
  // バイパス用：遅れをそろえた元の音
  static constexpr int kChunk = 512;  // 中で区切って処理する長さ（遅れより十分短い）
  std::array<std::vector<float>, 2> dry_;
  std::array<std::array<float, kChunk>, 2> delayed_{};
  size_t dryPos_ = 0;
  float bypassMix_ = 0.f, bypassStep_ = 0.f;
  // 途中で状態を消したときに、直前の音から 0 へなめらかにつなぐ
  std::array<float, 2> last_{}, from_{};
  int fadeLeft_ = 0, fadeLength_ = 1;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SkulpitProcessor)
};
