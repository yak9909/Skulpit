#include "CacheStrip.h"

#include "Style.h"

namespace {
using Cache = skulpit::TimelineCache;
juce::String u8(const char* s) { return juce::String::fromUTF8(s); }
juce::Colour colourOf(Cache::State s) {
  switch (s) {
    case Cache::State::Ready: return style::ready;
    case Cache::State::Waiting: return style::waiting;
    default: return style::graphBack;
  }
}
// 帯に出す範囲（ページ）。曲の頭から、録音した所の終わりまで。短すぎないよう、最低 30 秒
juce::int64 spanOf(const Cache& c) {
  return juce::jmax<juce::int64>(c.lastPage() + 1, static_cast<juce::int64>(30.0 * c.sampleRate() / Cache::kPage) + 1);
}
} // namespace

void CacheStrip::paint(juce::Graphics& g) {
  const auto area = getLocalBounds().toFloat();
  g.setColour(style::graphBack);
  g.fillRoundedRectangle(area, 4.f);
  if (cache_.sampleRate() <= 0) return;
  const double span = static_cast<double>(spanOf(cache_));
  const int width = getWidth() - 4;
  // 1 画素に何ページも重なるときは、レンダリング中を優先して出す
  for (int x = 0; x < width && cache_.lastPage() >= 0; ++x) {
    const auto from = static_cast<juce::int64>(x * span / width), to = juce::jmax(from + 1, static_cast<juce::int64>((x + 1) * span / width));
    auto worst = Cache::State::Empty;
    const auto rank = [](Cache::State s) { return s == Cache::State::Waiting ? 2 : s == Cache::State::Ready ? 1 : 0; };
    for (auto i = from; i < to; ++i)
      if (const auto s = cache_.state(i); rank(s) > rank(worst)) worst = s;
    if (worst == Cache::State::Empty) continue;
    g.setColour(colourOf(worst));
    g.fillRect(x + 2, 2, 1, getHeight() - 4);
  }
  if (const auto at = cache_.playhead(); at >= 0) {
    const float x = 2.f + static_cast<float>(static_cast<double>(at) / Cache::kPage / span * width);
    if (x < area.getRight() - 1.f) {
      g.setColour(style::text);
      g.fillRect(x, 0.f, 2.f, area.getHeight());
    }
  }
}

juce::String CacheStrip::summary() const {
  if (cache_.lastPage() < 0) return u8("未録音");
  int counts[3] = {};
  for (auto i = cache_.firstPage(); i <= cache_.lastPage(); ++i) ++counts[static_cast<int>(cache_.state(i))];
  auto time = [&](int pages) {
    const int sec = juce::roundToInt(pages * Cache::kPage / cache_.sampleRate());
    return juce::String(sec / 60) + ":" + juce::String(sec % 60).paddedLeft('0', 2);
  };
  auto text = u8("再生可 ") + time(counts[2]);
  if (counts[1] > 0) text += u8("　レンダリング中 ") + time(counts[1]);
  if (cache_.full()) text += u8("　容量いっぱい（最大 15 分）");
  return text;
}
