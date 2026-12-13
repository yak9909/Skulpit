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

void PitchGraph::resized() { grid_ = {}; }

// 目盛りは変わらないので、絵にしておいて貼るだけにする
void PitchGraph::drawGrid() {
  const auto area = getLocalBounds().toFloat();
  grid_ = juce::Image(juce::Image::ARGB, juce::jmax(1, getWidth()), juce::jmax(1, getHeight()), true);
  juce::Graphics g(grid_);
  g.setColour(style::graphBack);
  g.fillRoundedRectangle(area, 6.f);
  const float left = kLeft, width = area.getWidth() - kLeft - 8.f, top = 8.f, height = area.getHeight() - 16.f;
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
}

void PitchGraph::paint(juce::Graphics& g) {
  if (!grid_.isValid() || grid_.getWidth() != getWidth() || grid_.getHeight() != getHeight()) drawGrid();
  g.drawImageAt(grid_, 0, 0);
  if (ring_.empty()) return;
  const auto area = getLocalBounds().toFloat();
  const float left = kLeft, width = area.getWidth() - kLeft - 8.f, top = 8.f, height = area.getHeight() - 16.f;
  auto y = [&](float note) { return top + height * (kHighNote - note) / (kHighNote - kLowNote); };
  g.reduceClipRegion(juce::Rectangle<float>(left, top, width, height).toNearestInt());
  // 1 画素に 1 点だけ使う（点の数は画素より多いので、間引いても見た目は変わらない）
  const int columns = juce::jmax(2, juce::roundToInt(width));
  const size_t n = ring_.size();
  auto point = [&](int x) -> const skulpit::HistoryPoint& {
    const size_t i = static_cast<size_t>(static_cast<double>(x) * static_cast<double>(n - 1) / (columns - 1));
    return ring_[(next_ + i) % n];
  };
  // 途切れたり大きく飛んだりした所では線をつながない。戻り値は、線が 1 本でもあるか
  auto trace = [&](juce::Path& path, auto value) {
    float before = 0.f;
    bool any = false;
    for (int x = 0; x < columns; ++x) {
      const float hz = value(point(x));
      if (hz <= 0.f) { before = 0.f; continue; }
      const float note = skulpit::hzToMidi(hz), px = left + width * static_cast<float>(x) / static_cast<float>(columns - 1);
      if (before > 0.f && std::abs(note - before) < 4.f) path.lineTo(px, y(note));
      else path.startNewSubPath(px, y(note));
      before = note;
      any = true;
    }
    return any;
  };
  auto stroke = [&](const juce::Path& path, juce::Colour colour, float thickness) {
    g.setColour(colour);
    g.strokePath(path, juce::PathStrokeType(thickness, juce::PathStrokeType::beveled, juce::PathStrokeType::rounded));
  };
  using P = skulpit::HistoryPoint;
  juce::Path source, target, low;
  trace(source, [](const P& p) { return p.srcHz; });
  trace(target, [](const P& p) { return p.voiced && !p.lowOnly ? p.targetHz : 0.f; });
  // 和音のほかの声は、鳴っている声だけを同じ線にまとめて描く
  for (size_t v = 0; v < P{}.more.size(); ++v)
    if (!trace(target, [v](const P& p) { return p.voiced ? p.more[v] : 0.f; })) break;  // 声は前から順に埋まる
  stroke(source, style::source, 1.8f);
  stroke(target, style::accent, 2.4f);
  if (trace(low, [](const P& p) { return p.voiced && p.lowOnly ? p.targetHz : 0.f; })) {
    const float dash[] = {5.f, 4.f};
    juce::PathStrokeType(2.f).createDashedStroke(low, low, dash, 2);
    g.setColour(style::accent);
    g.fillPath(low);
  }
}
