#include "skulpit/YinDetector.h"

#include <algorithm>
#include <cmath>

namespace skulpit {

void YinDetector::prepare(double sr, float minHz, float maxHz) {
  sr_ = sr;
  tauMin_ = std::max(2, static_cast<int>(std::floor(sr / maxHz)));
  tauMax_ = static_cast<int>(std::ceil(sr / minHz));
  frameLen_ = 2 * tauMax_;
  int n = 1;
  while (n < frameLen_ + tauMax_) n <<= 1;
  fft_ = std::make_unique<Fft>(n);
  a_.assign(n, 0.f);
  b_.assign(n, 0.f);
  r_.assign(n, 0.f);
  A_.assign(n / 2 + 1, {});
  B_.assign(n / 2 + 1, {});
  d_.assign(tauMax_ + 2, 0.0);
  cm_.assign(tauMax_ + 2, 1.0);
}

void YinDetector::analyze(const float* x, PitchCandidate* out, int maxCandidates, int& count,
                          float& aperiodicity) {
  const int W = tauMax_;  // 積分の窓
  const int n = fft_->size();
  // r(tau) = sum_{j<W} x[j] x[j+tau] を FFT で求める
  std::fill(a_.begin(), a_.end(), 0.f);
  std::fill(b_.begin(), b_.end(), 0.f);
  std::copy(x, x + W, a_.begin());
  std::copy(x, x + frameLen_, b_.begin());
  fft_->forward(a_.data(), A_.data());
  fft_->forward(b_.data(), B_.data());
  for (int k = 0; k <= n / 2; ++k) A_[k] = std::conj(A_[k]) * B_[k];
  fft_->inverse(A_.data(), r_.data());

  // 差分関数 d(tau) = e0 + e(tau) - 2 r(tau)
  double e0 = 0.0;
  for (int j = 0; j < W; ++j) e0 += static_cast<double>(x[j]) * x[j];
  double et = e0;
  d_[0] = 0.0;
  for (int tau = 1; tau <= tauMax_ + 1 && tau + W <= frameLen_; ++tau) {
    et += static_cast<double>(x[tau + W - 1]) * x[tau + W - 1] -
          static_cast<double>(x[tau - 1]) * x[tau - 1];
    d_[tau] = std::max(0.0, e0 + et - 2.0 * r_[tau]);
  }
  // 累積平均で正規化（CMNDF）
  double sum = 0.0;
  cm_[0] = 1.0;
  const int last = std::min(tauMax_ + 1, frameLen_ - W);
  for (int tau = 1; tau <= last; ++tau) {
    sum += d_[tau];
    cm_[tau] = sum > 1e-12 ? d_[tau] * tau / sum : 1.0;
  }

  // 谷を集める。並べる順は「しきい値を下回る最初の谷」（YIN の決め方）を先頭にし、
  // 残りは深い順。2 周期目の谷（オクターブ下）は候補として残す。
  constexpr int kMaxDips = 64;
  PitchCandidate dips[kMaxDips];
  double keys[kMaxDips];
  int nd = 0;
  bool firstTaken = false;
  aperiodicity = 1.f;
  for (int tau = std::max(tauMin_, 2); tau < last && nd < kMaxDips; ++tau) {
    if (!(cm_[tau] < cm_[tau - 1] && cm_[tau] <= cm_[tau + 1])) continue;
    if (cm_[tau] > 0.6) continue;
    const double a = cm_[tau - 1], b = cm_[tau], c = cm_[tau + 1];
    const double den = a - 2.0 * b + c;
    const double off = std::abs(den) > 1e-12 ? std::clamp(0.5 * (a - c) / den, -0.5, 0.5) : 0.0;
    const double depth = std::clamp(b - 0.25 * (a - c) * off, 0.0, 1.0);
    dips[nd] = {static_cast<float>(sr_ / (tau + off)), static_cast<float>(1.0 - depth)};
    keys[nd] = 1.0 - depth;
    if (!firstTaken && depth < 0.15) { keys[nd] += 1.0; firstTaken = true; }
    aperiodicity = std::min(aperiodicity, static_cast<float>(depth));
    ++nd;
  }
  count = 0;
  for (int k = 0; k < maxCandidates && k < nd; ++k) {
    int best = -1;
    for (int i = 0; i < nd; ++i)
      if (keys[i] > -1.0 && (best < 0 || keys[i] > keys[best])) best = i;
    out[count++] = dips[best];
    keys[best] = -2.0;
  }
}

} // namespace skulpit
