#pragma once
#include <memory>
#include <vector>

#include <juce_audio_utils/juce_audio_utils.h>

#include "CacheStrip.h"
#include "PitchGraph.h"
#include "PluginProcessor.h"

class SkulpitEditor : public juce::AudioProcessorEditor, private juce::Timer {
public:
  explicit SkulpitEditor(SkulpitProcessor&);
  ~SkulpitEditor() override;
  void paint(juce::Graphics&) override;
  void resized() override;
  PitchGraph& graph() { return graph_; }

private:
  struct Look : juce::LookAndFeel_V4 {
    Look();
    juce::Font getLabelFont(juce::Label&) override;
    juce::Font getComboBoxFont(juce::ComboBox&) override;
    juce::Font getTextButtonFont(juce::TextButton&, int) override;
    juce::Font getPopupMenuFont() override;
    void drawRotarySlider(juce::Graphics&, int x, int y, int w, int h, float pos, float from, float to, juce::Slider&) override;
    void drawToggleButton(juce::Graphics&, juce::ToggleButton&, bool over, bool down) override;
  };
  // 1 つのパラメータの、名前と操作する部品
  struct Control {
    juce::Label name;
    std::unique_ptr<juce::Component> part;
    std::unique_ptr<juce::AudioProcessorValueTreeState::SliderAttachment> slider;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ComboBoxAttachment> combo;
    std::unique_ptr<juce::AudioProcessorValueTreeState::ButtonAttachment> button;
  };
  Control& knob(const char* id, const char* help);
  Control& combo(const char* id, const char* help);
  Control& toggle(const char* id, const char* help);
  Control& make(const char* id, bool named);
  void timerCallback() override;

  SkulpitProcessor& proc_;
  Look look_;
  juce::TooltipWindow tips_{this, 400};
  PitchGraph graph_;
  CacheStrip strip_;
  juce::TextButton clear_;
  juce::Label cacheText_;
  std::vector<std::unique_ptr<Control>> controls_;
  Control *octave_, *retune_, *inflection_, *bend_, *noMidi_, *root_, *scale_, *mode_, *follow_, *shift_, *strength_, *voice_, *rest_,
      *limiter_, *bypass_, *latency_, *overlap_, *vibrato_, *vibratoRate_, *vibratoDelay_, *scoop_,
      *scoopTime_, *sibilance_, *cacheMode_;
  int tick_ = 0;
  juce::Label title_, warning_;
  struct Panel { juce::String name; juce::Rectangle<int> area; };
  std::vector<Panel> panels_;

  JUCE_DECLARE_NON_COPYABLE_WITH_LEAK_DETECTOR(SkulpitEditor)
};
