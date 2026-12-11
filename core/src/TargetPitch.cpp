#include "skulpit/TargetPitch.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace skulpit {

float snapToScale(float midiNote, int root, uint16_t mask) {
  if ((mask & 0x0FFF) == 0) return midiNote;
  const int base = static_cast<int>(std::floor(midiNote));
  float best = midiNote;
  float bestDist = 1e9f;
  for (int n = base - 12; n <= base + 13; ++n) {
    const int pc = ((n - root) % 12 + 12) % 12;
    if (!(mask & (1u << pc))) continue;
    const float d = std::abs(static_cast<float>(n) - midiNote);
    if (d < bestDist - 1e-6f) { bestDist = d; best = static_cast<float>(n); }
  }
  return best;
}

void TargetPitch::prepare(double sr, int hop) {
  frameSec_ = hop / sr;
  reset();
}

void TargetPitch::reset() {
  time_ = 0.0;
  held_ = 0;
  bend_ = 0.f;
  voicedPrev_ = false;
}

void TargetPitch::setSine(float centerNote, float depthSemis, float periodSec) {
  sineCenter_ = centerNote;
  sineDepth_ = depthSemis;
  sinePeriod_ = std::max(0.01f, periodSec);
}

void TargetPitch::noteOn(int note) {
  noteOff(note);
  if (held_ == static_cast<int>(stack_.size())) {
    std::copy(stack_.begin() + 1, stack_.end(), stack_.begin());
    --held_;
  }
  stack_[held_++] = note;
}

void TargetPitch::noteOff(int note) {
  int w = 0;
  for (int i = 0; i < held_; ++i)
    if (stack_[i] != note) stack_[w++] = stack_[i];
  held_ = w;
}

float TargetPitch::next(float srcHz, const Params& p) {
  const double t = time_;
  time_ += frameSec_;
  if (srcHz <= 0.f) { voicedPrev_ = false; return 0.f; }

  const float src = hzToMidi(srcHz);
  // src の中心（約 150 ms のなめらかさ）
  const float a = static_cast<float>(1.0 - std::exp(-frameSec_ / 0.15));
  center_ = voicedPrev_ ? center_ + a * (src - center_) : src;

  float base;
  bool useBend = false;
  switch (source_) {
    case TargetSource::Fixed: base = fixedNote_; break;
    case TargetSource::Sine:
      base = sineCenter_ + sineDepth_ * static_cast<float>(std::sin(2.0 * std::numbers::pi * t / sinePeriod_));
      break;
    case TargetSource::Midi:
      if (held_ > 0) { base = static_cast<float>(stack_[held_ - 1]); useBend = true; break; }
      if (p.noMidiMode == NoMidiMode::Bypass) { voicedPrev_ = false; return 0.f; }
      [[fallthrough]];
    case TargetSource::Scale:
    default:
      base = snapToScale(p.keepInflection > 0.f ? center_ : src, p.scaleRoot, p.scaleMask);
      break;
  }
  if (useBend) base += bend_ * p.pitchBendRangeSemis;
  base += 12.f * static_cast<float>(p.octaveShift);

  if (!voicedPrev_ || p.retuneMs <= 0.f) {
    current_ = base;
  } else {
    const float r = static_cast<float>(1.0 - std::exp(-frameSec_ / (p.retuneMs / 1000.0)));
    current_ += r * (base - current_);
  }
  voicedPrev_ = true;
  return midiToHz(current_ + p.keepInflection * (src - center_));
}

} // namespace skulpit
