#include "skulpit/NoiseBlender.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace skulpit {

void NoiseBlender::prepare(double sr, int hop) {
  sr_ = sr;
  hop_ = hop;
  reset();
}

void NoiseBlender::process(const float* in, float outF0Hz, float voicedProb, float amount, float* out) {
  const float target = outF0Hz > 0.f ? std::clamp(amount, 0.f, 1.f) * std::clamp(voicedProb, 0.f, 1.f) : 0.f;
  if (target <= 0.f && depth_ <= 0.f) {
    std::copy(in, in + hop_, out);
    if (outF0Hz > 0.f) phase_ = std::fmod(phase_ + outF0Hz * hop_ / sr_, 1.0);
    return;
  }
  const double inc = outF0Hz > 0.f ? outF0Hz / sr_ : 0.0;
  for (int i = 0; i < hop_; ++i) {
    const float d = depth_ + (target - depth_) * (i + 1) / static_cast<float>(hop_);
    const float env = (1.f + d * static_cast<float>(std::cos(2.0 * std::numbers::pi * phase_))) /
                      std::sqrt(1.f + 0.5f * d * d);
    out[i] = in[i] * env;
    phase_ += inc;
    if (phase_ >= 1.0) phase_ -= 1.0;
  }
  depth_ = target;
}

} // namespace skulpit
