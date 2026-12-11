#include "skulpit/Shifter.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace skulpit {

namespace {
constexpr float kTwoPi = 2.f * std::numbers::pi_v<float>;
float princarg(float p) { return p - kTwoPi * std::round(p / kTwoPi); }
constexpr int kEnvEvery = 2;  // 包絡を測り直す間隔（hop 単位）
} // namespace

void Shifter::prepare(double sr, int fftSize, int hop) {
  sr_ = sr;
  n_ = fftSize;
  hop_ = hop;
  bins_ = n_ / 2 + 1;
  fft_ = std::make_unique<Fft>(n_);
  envEst_.prepare(n_, sr);
  win_ = hann(n_);
  double s = 0.0;
  for (float w : win_) s += static_cast<double>(w) * w;
  olaNorm_ = static_cast<float>(s / hop_);
  hist_.assign(n_, 0.f);
  frame_.assign(n_, 0.f);
  ola_.assign(n_, 0.f);
  spec_.assign(bins_, {});
  out_.assign(bins_, {});
  mag_.assign(bins_, 0.f);
  phase_.assign(bins_, 0.f);
  prevAnaPhase_.assign(bins_, 0.f);
  logMag_.assign(bins_, 0.f);
  env_.assign(bins_, 0.f);
  peaks_.assign(bins_, 0);
  regLo_.assign(bins_, 0);
  regHi_.assign(bins_, 0);
  owner_.assign(bins_, -1);
  prevOwner_.assign(bins_, -1);
  peakSynPhase_.assign(bins_, 0.f);
  prevPeakSynPhase_.assign(bins_, 0.f);
  reset();
}

void Shifter::reset() {
  std::fill(hist_.begin(), hist_.end(), 0.f);
  std::fill(ola_.begin(), ola_.end(), 0.f);
  std::fill(prevAnaPhase_.begin(), prevAnaPhase_.end(), 0.f);
  std::fill(prevOwner_.begin(), prevOwner_.end(), -1);
  std::fill(env_.begin(), env_.end(), 0.f);
  envCounter_ = 0;
  first_ = true;
}

void Shifter::process(const float* in, float ratio, FormantMode mode, float formantRatio, float srcF0Hz, float* out) {
  std::copy(hist_.begin() + hop_, hist_.end(), hist_.begin());
  std::copy(in, in + hop_, hist_.end() - hop_);
  for (int i = 0; i < n_; ++i) frame_[i] = hist_[i] * win_[i];
  fft_->forward(frame_.data(), spec_.data());
  for (int k = 0; k < bins_; ++k) {
    mag_[k] = std::abs(spec_[k]);
    phase_[k] = std::arg(spec_[k]);
  }
  ratio = std::clamp(ratio, 0.125f, 8.f);
  const bool identity = std::abs(ratio - 1.f) < 1e-6f && (mode == FormantMode::None || std::abs(formantRatio - 1.f) < 1e-6f);

  // 包絡で平らにする
  const bool useEnv = mode != FormantMode::None;
  if (useEnv) {
    if (envCounter_ == 0) {
      for (int k = 0; k < bins_; ++k) logMag_[k] = std::log(mag_[k] + 1e-9f);
      envEst_.estimate(mode, logMag_.data(), srcF0Hz, env_.data());
    }
    envCounter_ = (envCounter_ + 1) % kEnvEvery;
  }

  std::fill(out_.begin(), out_.end(), std::complex<float>{});
  std::fill(owner_.begin(), owner_.end(), -1);
  if (identity) {
    std::copy(spec_.begin(), spec_.end(), out_.begin());
    for (int k = 0; k < bins_; ++k) { owner_[k] = k; peakSynPhase_[k] = phase_[k]; }
  } else {
    // 山を探す（両隣 2 つより大きい bin）
    int np = 0;
    for (int k = 2; k < bins_ - 2; ++k)
      if (mag_[k] > mag_[k - 1] && mag_[k] >= mag_[k + 1] && mag_[k] > mag_[k - 2] && mag_[k] >= mag_[k + 2])
        peaks_[np++] = k;
    // 各 bin を、いちばん近い山の領域に割り当てる（境目は山と山の間の最小値）
    for (int p = 0; p < np; ++p) {
      const int kp = peaks_[p];
      int lo = p == 0 ? 0 : peaks_[p - 1];
      if (p > 0) for (int k = peaks_[p - 1]; k <= kp; ++k) if (mag_[k] < mag_[lo]) lo = k;
      int hi = bins_ - 1;
      if (p + 1 < np) { hi = kp; for (int k = kp; k <= peaks_[p + 1]; ++k) if (mag_[k] < mag_[hi]) hi = k; }
      regLo_[p] = p == 0 ? 0 : lo + 1;
      regHi_[p] = hi;
      for (int k = regLo_[p]; k <= hi; ++k) owner_[k] = kp;
    }
    const float omegaScale = kTwoPi / static_cast<float>(n_);
    for (int p = 0; p < np; ++p) {
      const int kp = peaks_[p];
      // 山の本当の周波数（前のフレームとの位相差から）
      const float omegaBin = omegaScale * kp;
      const float dphi = first_ ? 0.f : princarg(phase_[kp] - prevAnaPhase_[kp] - omegaBin * hop_);
      const float omegaTrue = omegaBin + dphi / hop_;
      const float kTrue = omegaTrue / omegaScale;
      const int delta = static_cast<int>(std::lround(kTrue * ratio - kTrue));
      // 前のフレームで同じ領域にいた山の合成位相を引き継ぐ
      const int prev = prevOwner_[kp];
      float syn;
      if (first_ || prev < 0) syn = phase_[kp];
      else syn = prevPeakSynPhase_[prev] + omegaTrue * ratio * hop_;
      syn = princarg(syn);
      peakSynPhase_[kp] = syn;
      for (int k = regLo_[p]; k <= regHi_[p]; ++k) {
        const int kd = k + delta;
        if (kd < 0 || kd >= bins_) continue;
        float m = mag_[k];
        if (useEnv) {
          // 元の包絡を外し、formantRatio だけずらした元の包絡を掛ける
          const float src = static_cast<float>(kd) / formantRatio;
          const int s0 = std::clamp(static_cast<int>(src), 0, bins_ - 2);
          const float fr = std::clamp(src - s0, 0.f, 1.f);
          const float envDst = env_[s0] + fr * (env_[s0 + 1] - env_[s0]);
          // 包絡の比で直す。ただし、包絡が古い（2 hop ごとの見積もり）・谷が深いなどで比が暴れないよう、
          // 上げ幅は +17 dB まで、直した後の大きさは行き先の包絡の 2 倍（+6 dB）までにする。
          m *= std::exp(std::clamp(envDst - env_[k], -12.f, 2.f));
          m = std::min(m, 2.f * std::exp(envDst));
        }
        const float ph = syn + (phase_[k] - phase_[kp]);
        out_[kd] += std::polar(m, ph);
      }
    }
  }
  // 次のフレームのために、山の領域と合成位相を覚える
  std::swap(prevOwner_, owner_);
  std::swap(prevPeakSynPhase_, peakSynPhase_);
  std::copy(phase_.begin(), phase_.end(), prevAnaPhase_.begin());
  first_ = false;

  fft_->inverse(out_.data(), frame_.data());
  const float g = 1.f / olaNorm_;
  for (int i = 0; i < n_; ++i) ola_[i] += frame_[i] * win_[i] * g;
  std::copy(ola_.begin(), ola_.begin() + hop_, out);
  std::copy(ola_.begin() + hop_, ola_.end(), ola_.begin());
  std::fill(ola_.end() - hop_, ola_.end(), 0.f);
}

} // namespace skulpit
