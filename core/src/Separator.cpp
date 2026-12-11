#include "skulpit/Separator.h"

#include <algorithm>
#include <cmath>

namespace skulpit {

void Separator::prepare(double sr, int fftSize, int hop, int numChannels) {
  sr_ = sr;
  n_ = fftSize;
  hop_ = hop;
  bins_ = n_ / 2 + 1;
  fft_ = std::make_unique<Fft>(n_);
  win_ = hann(n_);
  double s = 0.0;
  for (float w : win_) s += static_cast<double>(w) * w;
  olaNorm_ = static_cast<float>(s / hop_);
  frame_.assign(n_, 0.f);
  power_.assign(bins_, 0.f);
  mask_.assign(bins_, 0.f);
  rawMask_.assign(bins_, 0.f);
  spec_.assign(bins_, {});
  monoHist_.assign(n_, 0.f);
  ch_.assign(numChannels, Channel{std::vector<float>(n_, 0.f), std::vector<float>(n_, 0.f)});
  reset();
}

void Separator::reset() {
  std::fill(monoHist_.begin(), monoHist_.end(), 0.f);
  std::fill(mask_.begin(), mask_.end(), 0.f);
  for (auto& c : ch_) {
    std::fill(c.hist.begin(), c.hist.end(), 0.f);
    std::fill(c.ola.begin(), c.ola.end(), 0.f);
  }
}

void Separator::analyze(const float* monoIn, const PitchFrame& f, float strength) {
  std::copy(monoHist_.begin() + hop_, monoHist_.end(), monoHist_.begin());
  std::copy(monoIn, monoIn + hop_, monoHist_.end() - hop_);

  std::fill(rawMask_.begin(), rawMask_.end(), 0.f);
  const float voicing = std::clamp((f.voicedProb - 0.3f) / 0.4f, 0.f, 1.f);
  if (strength > 0.f && f.f0Hz > 0.f && voicing > 0.f) {
    for (int i = 0; i < n_; ++i) frame_[i] = monoHist_[i] * win_[i];
    fft_->forward(frame_.data(), spec_.data());
    for (int k = 0; k < bins_; ++k) power_[k] = std::norm(spec_[k]);

    const double binHz = sr_ / n_;
    const double f0 = f.f0Hz;
    const double lobeHz = std::min(2.0 * binHz, 0.3 * f0);
    // 強さ 0.5 で床の 2 倍を差し引く。強いほど差し引きが小さく、多くを声とする。
    const float alpha = 0.5f + 6.f * (1.f - strength) * (1.f - strength);
    const double nyq = sr_ / 2.0;
    for (int m = 1; (m - 0.5) * f0 < nyq; ++m) {
      const int lo = std::max(1, static_cast<int>(std::ceil((m - 0.5) * f0 / binHz)));
      const int hi = std::min(bins_ - 1, static_cast<int>(std::floor((m + 0.5) * f0 / binHz)));
      if (lo > hi) continue;
      double floorSum = 0.0, floorMin = 1e30;
      int floorN = 0;
      for (int k = lo; k <= hi; ++k) {
        floorMin = std::min(floorMin, static_cast<double>(power_[k]));
        if (std::abs(k * binHz - m * f0) > lobeHz) { floorSum += power_[k]; ++floorN; }
      }
      const double floorP = floorN > 0 ? floorSum / floorN : floorMin;
      for (int k = lo; k <= hi; ++k) {
        if (std::abs(k * binHz - m * f0) > lobeHz) continue;
        const double p = power_[k];
        if (p <= 1e-20) continue;
        rawMask_[k] = static_cast<float>(std::max(0.0, p - alpha * floorP) / p) * voicing;
      }
    }
  }
  for (int k = 0; k < bins_; ++k) mask_[k] = 0.7f * rawMask_[k] + 0.3f * mask_[k];
  if (strength <= 0.f) std::fill(mask_.begin(), mask_.end(), 0.f);
}

void Separator::apply(int ch, const float* in, float* voiceOut, float* residualOut) {
  Channel& c = ch_[ch];
  std::copy(c.hist.begin() + hop_, c.hist.end(), c.hist.begin());
  std::copy(in, in + hop_, c.hist.end() - hop_);

  for (int i = 0; i < n_; ++i) frame_[i] = c.hist[i] * win_[i];
  fft_->forward(frame_.data(), spec_.data());
  for (int k = 0; k < bins_; ++k) spec_[k] *= mask_[k];
  fft_->inverse(spec_.data(), frame_.data());
  const float g = 1.f / olaNorm_;
  for (int i = 0; i < n_; ++i) c.ola[i] += frame_[i] * win_[i] * g;

  for (int i = 0; i < hop_; ++i) {
    voiceOut[i] = c.ola[i];
    residualOut[i] = c.hist[i] - c.ola[i];
  }
  std::copy(c.ola.begin() + hop_, c.ola.end(), c.ola.begin());
  std::fill(c.ola.end() - hop_, c.ola.end(), 0.f);
}

} // namespace skulpit
