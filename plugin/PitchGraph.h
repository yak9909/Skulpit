#pragma once
#include <vector>

#include <juce_audio_utils/juce_audio_utils.h>

#include "skulpit/HistoryFifo.h"

// 元の声の高さ（灰色）と目標の高さ（橙色）を、直近 4 秒ぶん流して見せる
class PitchGraph : public juce::Component {
public:
  static constexpr double kSeconds = 4.0;
  static constexpr float kLowNote = 36.f, kHighNote = 84.f;  // C2〜C6

  void setSampleRate(double sr);
  void add(const skulpit::HistoryPoint* points, int count);
  void paint(juce::Graphics&) override;
  void resized() override;

private:
  static constexpr float kLeft = 34.f;  // 目盛りの文字の幅
  void drawGrid();
  juce::Image grid_;
  std::vector<skulpit::HistoryPoint> ring_;
  size_t next_ = 0;  // 次に書く所＝いちばん古い点
};
