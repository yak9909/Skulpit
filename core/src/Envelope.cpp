#include "skulpit/Envelope.h"

#include <algorithm>
#include <cmath>

namespace skulpit {

namespace {
constexpr int kTrueEnvelopeIterations = 8;  // 反復の上限（重さとの兼ね合い）
} // namespace

void EnvelopeEstimator::prepare(int fftSize, double sr) {
  n_ = fftSize;
  bins_ = n_ / 2 + 1;
  sr_ = sr;
  fft_ = std::make_unique<Fft>(n_);
  spec_.assign(bins_, {});
  time_.assign(n_, 0.f);
  work_.assign(bins_, 0.f);
  const int maxOrder = static_cast<int>(std::lround(sr / 1000.0)) + 2;
  r_.assign(maxOrder + 1, 0.0);
  a_.assign(maxOrder + 1, 0.0);
  tmp_.assign(maxOrder + 1, 0.0);
}

// ケプストラムを order 次で切って、なめらかな対数包絡に戻す
void EnvelopeEstimator::cepstralSmooth(const float* logMag, int order, float* out) {
  for (int k = 0; k < bins_; ++k) spec_[k] = {logMag[k], 0.f};
  fft_->inverse(spec_.data(), time_.data());
  order = std::clamp(order, 1, n_ / 2 - 1);
  for (int i = order; i <= n_ - order; ++i) time_[i] = 0.f;
  fft_->forward(time_.data(), spec_.data());
  for (int k = 0; k < bins_; ++k) out[k] = spec_[k].real();
}

// 自己相関法の LPC。パワースペクトルから自己相関を作り、Levinson-Durbin で係数を出す。
void EnvelopeEstimator::lpc(const float* logMag, float* out) {
  const int p = static_cast<int>(r_.size()) - 1;
  for (int k = 0; k < bins_; ++k) spec_[k] = {std::exp(2.f * logMag[k]), 0.f};
  fft_->inverse(spec_.data(), time_.data());
  // ガウスの lag 窓（帯域 60 Hz）で倍音の細かい山をならし、-50 dB 相当の白色雑音を足して安定させる
  const double bw = 2.0 * 3.14159265358979 * 60.0 / sr_;
  for (int i = 0; i <= p; ++i) r_[i] = time_[i] * std::exp(-0.5 * (bw * i) * (bw * i));
  r_[0] *= 1.0 + 1e-5;
  std::fill(a_.begin(), a_.end(), 0.0);
  a_[0] = 1.0;
  double err = r_[0];
  for (int i = 1; i <= p && err > 0.0; ++i) {
    double acc = r_[i];
    for (int j = 1; j < i; ++j) acc += a_[j] * r_[i - j];
    const double k = -acc / err;
    for (int j = 0; j <= i; ++j) tmp_[j] = a_[j];
    for (int j = 1; j < i; ++j) a_[j] = tmp_[j] + k * tmp_[i - j];
    a_[i] = k;
    err *= (1.0 - k * k);
  }
  std::fill(time_.begin(), time_.end(), 0.f);
  for (int i = 0; i <= p; ++i) time_[i] = static_cast<float>(a_[i]);
  fft_->forward(time_.data(), spec_.data());
  const double logErr = std::log(std::max(err, 1e-30));
  for (int k = 0; k < bins_; ++k)
    out[k] = static_cast<float>(0.5 * (logErr - std::log(std::max(1e-30, static_cast<double>(std::norm(spec_[k]))))));
}

void EnvelopeEstimator::estimate(FormantMode mode, const float* logMag, float f0Hz, float* envOut) {
  const int order = f0Hz > 0.f ? static_cast<int>(0.5 * sr_ / f0Hz) : 30;
  switch (mode) {
    case FormantMode::None:
      std::copy(logMag, logMag + bins_, envOut);
      break;
    case FormantMode::Cepstrum:
      cepstralSmooth(logMag, order, envOut);
      break;
    case FormantMode::Lpc:
      lpc(logMag, envOut);
      break;
    case FormantMode::TrueEnvelope: {
      // Röbel & Rodet 2005：元の振幅を下回らないよう持ち上げながら、ケプストラムでなめらかにする
      const float thresh = 0.1f * std::log(10.f) / 20.f;
      std::copy(logMag, logMag + bins_, work_.begin());
      for (int it = 0; it < kTrueEnvelopeIterations; ++it) {
        cepstralSmooth(work_.data(), order, envOut);
        float worst = 0.f;
        for (int k = 0; k < bins_; ++k) {
          worst = std::max(worst, logMag[k] - envOut[k]);
          // 過緩和（係数 2）で収束を早める
          work_[k] = envOut[k] + 2.f * (std::max(logMag[k], envOut[k]) - envOut[k]);
        }
        if (worst < thresh) break;
      }
      break;
    }
  }
}

} // namespace skulpit
