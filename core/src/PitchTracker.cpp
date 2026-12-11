#include "skulpit/PitchTracker.h"

#include <algorithm>
#include <cmath>
#include <limits>

namespace skulpit {

namespace {
constexpr double kEmit = 2.0;      // 候補の score の重み
constexpr double kUnvoiced = 2.0;  // 無声の重み（周期性が強いほど無声は高くつく）
constexpr double kMove = 3.0;      // 1 オクターブあたりの移動の罰
constexpr double kOctave = 4.0;    // 0.8 オクターブを超える跳びへの追加の罰
constexpr double kVoicing = 1.0;   // 有声と無声の切り替わりの罰

double moveCost(float f0, float f1) {
  if (f0 <= 0.f && f1 <= 0.f) return 0.0;
  if (f0 <= 0.f || f1 <= 0.f) return kVoicing;
  const double oct = std::abs(std::log2(static_cast<double>(f1) / f0));
  return kMove * oct + (oct > 0.8 ? kOctave : 0.0);
}
} // namespace

void PitchTracker::prepare(int lookaheadFrames, int maxCandidates) {
  L_ = lookaheadFrames;
  M_ = maxCandidates;
  const int N = L_ + 1;
  cand_.assign(static_cast<size_t>(N) * M_, {});
  count_.assign(N, 0);
  aper_.assign(N, 1.f);
  cost_.assign(M_ + 1, 0.0);
  prevCost_.assign(M_ + 1, 0.0);
  back_.assign(static_cast<size_t>(N) * (M_ + 1), 0);
  reset();
}

void PitchTracker::reset() {
  filled_ = 0;
  head_ = 0;
  lastF0_ = 0.f;
  hasLast_ = false;
  voicedSmooth_ = 0.f;
}

PitchFrame PitchTracker::push(const PitchCandidate* c, int count, float aperiodicity) {
  const int N = L_ + 1;
  count = std::min(count, M_);
  std::copy(c, c + count, cand_.begin() + static_cast<size_t>(head_) * M_);
  count_[head_] = count;
  aper_[head_] = aperiodicity;
  head_ = (head_ + 1) % N;
  if (filled_ < N) ++filled_;
  if (filled_ < N) return {};

  auto idx = [&](int k) { return (head_ + k) % N; };  // k = 0 が最も古いフレーム
  auto f0Of = [&](int k, int s) -> float {
    const int i = idx(k);
    return s < count_[i] ? cand_[static_cast<size_t>(i) * M_ + s].f0Hz : 0.f;
  };
  auto emit = [&](int k, int s) -> double {
    const int i = idx(k);
    if (s < count_[i]) return kEmit * (1.0 - cand_[static_cast<size_t>(i) * M_ + s].score);
    return kUnvoiced * (1.0 - aper_[i]);
  };

  const double inf = std::numeric_limits<double>::infinity();
  // 最初のフレーム（前の確定からの移動を含む）
  for (int s = 0; s <= M_; ++s) {
    if (s < M_ && s >= count_[idx(0)]) { prevCost_[s] = inf; continue; }
    const int ss = s == M_ ? count_[idx(0)] : s;
    prevCost_[s] = emit(0, ss) + (hasLast_ ? moveCost(lastF0_, f0Of(0, ss)) : 0.0);
  }
  for (int k = 1; k < N; ++k) {
    const int ck = count_[idx(k)], cp = count_[idx(k - 1)];
    for (int s = 0; s <= M_; ++s) {
      if (s < M_ && s >= ck) { cost_[s] = inf; continue; }
      const int ss = s == M_ ? ck : s;
      const float f = f0Of(k, ss);
      double best = inf;
      int arg = M_;
      for (int p = 0; p <= M_; ++p) {
        if (prevCost_[p] == inf) continue;
        const int pp = p == M_ ? cp : p;
        const double v = prevCost_[p] + moveCost(f0Of(k - 1, pp), f);
        if (v < best) { best = v; arg = p; }
      }
      cost_[s] = best + emit(k, ss);
      back_[static_cast<size_t>(k) * (M_ + 1) + s] = arg;
    }
    std::swap(cost_, prevCost_);
  }
  int s = 0;
  for (int i = 1; i <= M_; ++i)
    if (prevCost_[i] < prevCost_[s]) s = i;
  for (int k = N - 1; k >= 1; --k) s = back_[static_cast<size_t>(k) * (M_ + 1) + s];

  const int i0 = idx(0);
  const int ss = s == M_ ? count_[i0] : s;
  PitchFrame out;
  out.f0Hz = f0Of(0, ss);
  out.confidence = ss < count_[i0] ? cand_[static_cast<size_t>(i0) * M_ + ss].score : 0.f;
  voicedSmooth_ = 0.5f * voicedSmooth_ + 0.5f * (1.f - aper_[i0]);
  out.voicedProb = out.f0Hz > 0.f ? voicedSmooth_ : std::min(voicedSmooth_, 0.5f);
  lastF0_ = out.f0Hz;
  hasLast_ = true;
  return out;
}

} // namespace skulpit
