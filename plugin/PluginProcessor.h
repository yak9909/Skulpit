#pragma once
#include <atomic>

#include <juce_audio_utils/juce_audio_utils.h>

// 試作：DAW から MIDI ノートが届くかを確かめるためだけの形。
// 音は素通しし、ノートが押されている間だけ音量を 1/4 に下げる。
class SkulpitProcessor : public juce::AudioProcessor {
public:
  SkulpitProcessor();

  void prepareToPlay(double, int) override {}
  void releaseResources() override {}
  bool isBusesLayoutSupported(const BusesLayout& layouts) const override;
  void processBlock(juce::AudioBuffer<float>&, juce::MidiBuffer&) override;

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
  void getStateInformation(juce::MemoryBlock&) override {}
  void setStateInformation(const void*, int) override {}

  std::atomic<int> noteCount{0}, lastNote{-1};

private:
  std::array<bool, 128> held_{};
  float gain_ = 1.f;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SkulpitProcessor)
};
