#include "skulpit/StretchShifter.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <cmath>

namespace skulpit {

struct StretchShifter::Impl {
  signalsmith::stretch::SignalsmithStretch<float> stretch;
  double sr = 48000;
  int channels = 1;
  float lastRatio = -1.f, lastFormant = 1e9f;
  bool lastComp = false;
};

StretchShifter::StretchShifter() : impl_(std::make_unique<Impl>()) {}
StretchShifter::~StretchShifter() = default;
StretchShifter::StretchShifter(StretchShifter&&) noexcept = default;
StretchShifter& StretchShifter::operator=(StretchShifter&&) noexcept = default;

void StretchShifter::prepare(double sr, int numChannels, int /*maxBlock*/) {
  impl_->sr = sr;
  impl_->channels = numChannels;
  impl_->stretch.presetDefault(numChannels, static_cast<float>(sr));
  reset();
}

void StretchShifter::reset() {
  impl_->stretch.reset();
  impl_->lastRatio = -1.f;
  impl_->lastFormant = 1e9f;
}

int StretchShifter::latencySamples() const {
  return impl_->stretch.inputLatency() + impl_->stretch.outputLatency();
}

int StretchShifter::inputLatencySamples() const { return impl_->stretch.inputLatency(); }

void StretchShifter::process(float* const* in, float* const* out, int numChannels, int n, float ratio,
                             bool formantCompensate, float formantSemis, float f0Hz) {
  Impl& m = *impl_;
  ratio = std::clamp(ratio, 0.125f, 8.f);
  if (ratio != m.lastRatio) {
    // tonalityLimit = 8 kHz（付属コマンドの既定）：それより上は音色を保ったまま動かす
    m.stretch.setTransposeFactor(ratio, static_cast<float>(8000.0 / m.sr));
    m.lastRatio = ratio;
  }
  if (formantSemis != m.lastFormant || formantCompensate != m.lastComp) {
    m.stretch.setFormantSemitones(formantSemis, formantCompensate);
    m.lastFormant = formantSemis;
    m.lastComp = formantCompensate;
  }
  m.stretch.setFormantBase(static_cast<float>(f0Hz / m.sr));  // サンプルレートに対する比で渡す
  (void)numChannels;
  m.stretch.process(in, n, out, n);
}

} // namespace skulpit
