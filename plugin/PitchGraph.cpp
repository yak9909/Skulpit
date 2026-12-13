#include "PitchGraph.h"

#include <cmath>

#include "Style.h"
#include "skulpit/Types.h"

void PitchGraph::setSampleRate(double sr) {
  const auto n = static_cast<size_t>(juce::jmax(16.0, std::ceil(kSeconds * sr / skulpit::kHop)));
  if (n == ring_.size()) return;
  ring_.assign(n, {});
  next_ = 0;
  repaint();
}

void PitchGraph::add(const skulpit::HistoryPoint* points, int count) {
  if (ring_.empty() || count == 0) return;
  for (int i = 0; i < count; ++i) {
    ring_[next_] = points[i];
    next_ = (next_ + 1) % ring_.size();
  }
  repaint();
}

void PitchGraph::paint(juce::Graphics& g) {
  const auto area = getLocalBounds().toFloat();
  g.setColour(style::graphBack);
  g.fillRoundedRectangle(area, 6.f);
  const float left = 34.f, width = area.getWidth() - left - 8.f, top = 8.f, height = area.getHeight() - 16.f;
  auto y = [&](float note) { return top + height * (kHighNote - note) / (kHighNote - kLowNote); };
  for (int n = static_cast<int>(kLowNote); n <= static_cast<int>(kHighNote); ++n) {
    const bool c = n % 12 == 0;
    g.setColour(c ? style::gridStrong : style::grid);
    g.fillRect(left, y(static_cast<float>(n)) - 0.5f, width, 1.f);
    if (c) {
      g.setColour(style::dim);
      g.setFont(style::font(12.f));
      g.drawText("C" + juce::String(n / 12 - 1), juce::Rectangle<float>(0.f, y(static_cast<float>(n)) - 8.f, left - 6.f, 16.f),
                 juce::Justification::centredRight);
    }
  }
  if (ring_.empty()) return;

  g.reduceClipRegion(juce::Rectangle<float>(left, top, width, height).toNearestInt());
  // 途切れたり大きく飛んだりした所では線をつながない
  auto draw = [&](auto value, juce::Colour colour, float thickness, bool dashed) {
    juce::Path path;
    float before = 0.f;
    for (size_t i = 0; i < ring_.size(); ++i) {
      const float hz = value(ring_[(next_ + i) % ring_.size()]);
      if (hz <= 0.f) { before = 0.f; continue; }
      const float note = skulpit::hzToMidi(hz), x = left + width * static_cast<float>(i) / static_cast<float>(ring_.size() - 1);
      if (before > 0.f && std::abs(note - before) < 4.f) path.lineTo(x, y(note));
      else path.startNewSubPath(x, y(note));
      before = note;
    }
    g.setColour(colour);
    const juce::PathStrokeType stroke(thickness, juce::PathStrokeType::curved, juce::PathStrokeType::rounded);
    if (dashed && !path.isEmpty()) {
      const float dash[] = {5.f, 4.f};
      stroke.createDashedStroke(path, path, dash, 2);
      g.fillPath(path);
    } else {
      g.strokePath(path, stroke);
    }
  };
  using P = skulpit::HistoryPoint;
  draw([](const P& p) { return p.srcHz; }, style::source, 1.8f, false);
  draw([](const P& p) { return p.voiced && !p.lowOnly ? p.targetHz : 0.f; }, style::accent, 2.4f, false);
  for (size_t v = 0; v < P{}.more.size(); ++v) draw([v](const P& p) { return p.voiced ? p.more[v] : 0.f; }, style::accent, 2.4f, false);
  draw([](const P& p) { return p.voiced && p.lowOnly ? p.targetHz : 0.f; }, style::accent, 2.0f, true);
}
