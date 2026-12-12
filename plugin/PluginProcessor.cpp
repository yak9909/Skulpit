#include "PluginProcessor.h"

namespace {
class ProbeEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
  explicit ProbeEditor(SkulpitProcessor& p) : AudioProcessorEditor(p), proc_(p) {
    setSize(420, 160);
    startTimerHz(15);
  }
  void paint(juce::Graphics& g) override {
    const int count = proc_.noteCount.load(), note = proc_.lastNote.load();
    g.fillAll(count > 0 ? juce::Colour(0xff1f5c3a) : juce::Colour(0xff2b2b2b));
    g.setColour(juce::Colours::white);
    g.setFont(juce::FontOptions(20.f));
    g.drawText(juce::String::fromUTF8("Skulpit 試作（MIDI の確認用）"), 16, 14, 400, 28, juce::Justification::left);
    g.drawText(juce::String::fromUTF8("受け取ったノートの数： ") + juce::String(count), 16, 60, 400, 28, juce::Justification::left);
    g.drawText(juce::String::fromUTF8("最後のノート番号： ") + (note < 0 ? juce::String::fromUTF8("なし") : juce::String(note)),
               16, 96, 400, 28, juce::Justification::left);
  }

private:
  void timerCallback() override { repaint(); }
  SkulpitProcessor& proc_;
};
} // namespace

SkulpitProcessor::SkulpitProcessor()
    : AudioProcessor(BusesProperties()
                         .withInput("Input", juce::AudioChannelSet::stereo(), true)
                         .withOutput("Output", juce::AudioChannelSet::stereo(), true)) {}

bool SkulpitProcessor::isBusesLayoutSupported(const BusesLayout& layouts) const {
  const auto& in = layouts.getMainInputChannelSet();
  return in == layouts.getMainOutputChannelSet() &&
         (in == juce::AudioChannelSet::mono() || in == juce::AudioChannelSet::stereo());
}

void SkulpitProcessor::processBlock(juce::AudioBuffer<float>& audio, juce::MidiBuffer& midi) {
  for (const auto meta : midi) {
    const auto m = meta.getMessage();
    if (m.isNoteOn()) {
      held_[static_cast<size_t>(m.getNoteNumber())] = true;
      ++noteCount;
      lastNote = m.getNoteNumber();
    } else if (m.isNoteOff()) {
      held_[static_cast<size_t>(m.getNoteNumber())] = false;
    } else if (m.isAllNotesOff() || m.isAllSoundOff()) {
      held_.fill(false);
    }
  }
  const float target = std::any_of(held_.begin(), held_.end(), [](bool b) { return b; }) ? 0.25f : 1.f;
  audio.applyGainRamp(0, audio.getNumSamples(), gain_, target);
  gain_ = target;
}

juce::AudioProcessorEditor* SkulpitProcessor::createEditor() { return new ProbeEditor(*this); }

juce::AudioProcessor* JUCE_CALLTYPE createPluginFilter() { return new SkulpitProcessor(); }
