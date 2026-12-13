#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

#include "skulpit/TimelineCache.h"

// キャッシュの様子を、曲の流れに沿った帯で見せる。
// 緑＝使える、青＝作っている途中、赤＝元の音かノートが変わった、暗い色＝録音していない
class CacheStrip : public juce::Component, public juce::SettableTooltipClient {
public:
  explicit CacheStrip(const skulpit::TimelineCache& cache) : cache_(cache) {}
  void paint(juce::Graphics&) override;
  juce::String summary() const;  // 「使える 0:42 ／ 変更あり 0:03」のような短い説明

private:
  const skulpit::TimelineCache& cache_;
};
