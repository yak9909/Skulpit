#include "skulpit/PitchRefiner.h"

#include <algorithm>
#include <cmath>

namespace skulpit {

void PitchRefiner::prepare(double sr, float minHz, float maxHz) {
  sr_ = sr;
  minHz_ = minHz;
  maxHz_ = maxHz;
  // 窓は最も低い声の 2 周期。探す範囲の最大の遅れ（周期の 1.06 倍）を足しても収まる長さにする
  window_ = static_cast<int>(std::ceil(2.0 * sr / minHz));
  frameLen_ = window_ + static_cast<int>(std::ceil(1.07 * sr / minHz)) + 2;
  d_.assign(static_cast<size_t>(std::ceil(sr / minHz * 1.07)) + 8, 0.0);
}

float PitchRefiner::refine(const float* frame, float coarseHz, float* mismatch) {
  if (mismatch) *mismatch = 1.f;
  if (coarseHz <= 0.f) return coarseHz;
  const double c = std::clamp(static_cast<double>(coarseHz), static_cast<double>(minHz_), static_cast<double>(maxHz_));
  const int lo = std::max(2, static_cast<int>(std::floor(sr_ / (c * 1.06))));
  const int hi = std::min(frameLen_ - window_ - 2, static_cast<int>(std::ceil(sr_ / (c / 1.06))));
  if (lo + 2 > hi) return coarseHz;
  // 窓は中心にそろえる：遅れ tau のとき、[mid - W/2 - tau/2, mid + W/2 - tau/2) と tau 先を比べる
  // （遅れの半分だけ前へずらし、比べる 2 区間の中心がフレームの中心に来るようにする）
  const int W = std::min(window_, std::max(4 * hi, 1));
  const int mid = frameLen_ / 2;
  double best = 1e300;
  int bestTau = -1;
  double* d = d_.data();  // d[tau - (lo - 1)]
  for (int tau = lo - 1; tau <= hi + 1; ++tau) {
    const int s = mid - W / 2 - tau / 2;
    double acc = 0, e = 0;
    for (int j = 0; j < W; ++j) {
      const double a = frame[s + j], b = frame[s + j + tau];
      acc += (a - b) * (a - b);
      e += a * a + b * b;
    }
    d[tau - (lo - 1)] = e > 1e-20 ? acc / e : 1.0;
  }
  for (int tau = lo; tau <= hi; ++tau) {
    const double v = d[tau - (lo - 1)];
    if (v < best && v <= d[tau - lo] && v <= d[tau - lo + 2]) { best = v; bestTau = tau; }
  }
  if (mismatch && bestTau >= 0) *mismatch = static_cast<float>(std::min(best, 1.0));
  if (bestTau < 0 || best > 0.5) return coarseHz;
  const double a = d[bestTau - lo], b = d[bestTau - lo + 1], cc = d[bestTau - lo + 2];
  const double den = a - 2 * b + cc;
  const double off = std::abs(den) > 1e-12 ? std::clamp(0.5 * (a - cc) / den, -0.5, 0.5) : 0.0;
  return static_cast<float>(sr_ / (bestTau + off));
}

} // namespace skulpit
