#pragma once
#include <juce_audio_utils/juce_audio_utils.h>

#include "skulpit/TimelineCache.h"

// キャッシュの様子を、曲の流れに沿った帯で見せる。
// 緑＝再生できる、青＝レンダリング中、暗い色＝未録音
class CacheStrip : public juce::Component, public juce::SettableTooltipClient {
public:
  explicit CacheStrip(const skulpit::TimelineCache& cache) : cache_(cache) {}
  void paint(juce::Graphics&) override;
  juce::String summary() const;  // 「再生可 0:42　レンダリング中 0:03」のような短い説明

private:
  const skulpit::TimelineCache& cache_;
};
