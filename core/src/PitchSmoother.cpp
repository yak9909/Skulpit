#include "skulpit/PitchSmoother.h"

#include <algorithm>
#include <cmath>

namespace skulpit {

namespace {
constexpr float kEnter = 0.5f, kExit = 0.35f;
constexpr float kTailExit = 0.15f;          // 声の消え際：高さが続いている間だけ、ここまで有声のままにする
constexpr float kTailStep = 1.f / 12.f;     // 続いているとみなす 1 フレームの動き（1 半音、log2 単位）
constexpr int kMinVoiced = 4;    // これ未満の有声は無声にする
constexpr int kMaxGap = 24;      // これ未満の無声の途切れは有声として補う
constexpr float kJump = 4.f / 12.f;  // 4 半音（log2 単位）を超える跳びはならさない
} // namespace

void PitchSmoother::prepare(int lookaheadFrames) {
  L_ = std::clamp(lookaheadFrames, kMaxGap + kMinVoiced, kRing / 2);
  ring_.assign(kRing, Slot{});
  reset();
}

void PitchSmoother::reset() {
  std::fill(ring_.begin(), ring_.end(), Slot{});
  n_ = 0;
  state_ = false;
  bridged_ = false;
}

bool PitchSmoother::voicedFinal(long t) {
  const long last = n_ - 1;
  if (at(t).v) {
    int run = 1;
    for (long k = t - 1; k >= 0 && k > t - kMinVoiced && at(k).v; --k) ++run;
    for (long k = t + 1; k <= last && k < t + kMinVoiced && at(k).v; ++k) ++run;
    return run >= kMinVoiced;
  }
  long p = -1, q = -1;
  for (long k = t - 1; k >= 0 && k >= t - kMaxGap; --k) if (at(k).v) { p = k; break; }
  if (p < 0) return false;
  for (long k = t + 1; k <= last && k - p - 1 < kMaxGap; ++k) if (at(k).v) { q = k; break; }
  return q >= 0;
}

PitchFrame PitchSmoother::push(const PitchFrame& raw) {
  const long i = n_;
  Slot& s = at(i);
  const bool has = raw.f0Hz > 0.f;
  s.logF0 = has ? std::log2(raw.f0Hz) : 0.f;
  s.conf = has ? raw.confidence : 0.f;
  const bool follows = has && i > 0 && at(i - 1).v && std::abs(s.logF0 - at(i - 1).logF0) <= kTailStep;
  state_ = state_ ? (s.conf >= kExit || (follows && s.conf >= kTailExit)) : s.conf >= kEnter;
  s.v = state_ && has;
  s.med = 0.f;
  ++n_;

  // 2 フレーム前の中央値（前後 2 フレーム、有声だけ）
  const long m = i - 2;
  if (m >= 0 && at(m).v) {
    float vals[5];
    int nv = 0;
    for (long k = m - 2; k <= m + 2; ++k)
      if (k >= 0 && at(k).v && std::abs(at(k).logF0 - at(m).logF0) <= kJump) vals[nv++] = at(k).logF0;
    std::sort(vals, vals + nv);
    at(m).med = vals[nv / 2];
  }

  const long t = n_ - 1 - L_;
  bridged_ = false;
  if (t < 0) return {};
  if (!voicedFinal(t)) return {};
  auto medOf = [&](long k) { return at(k).med != 0.f ? at(k).med : at(k).logF0; };
  float lf;
  float conf = at(t).conf;
  if (at(t).v) {
    const float c = medOf(t);
    float sum = c;
    int cnt = 1;
    for (long k : {t - 1, t + 1})
      if (k >= 0 && at(k).v && std::abs(medOf(k) - c) <= kJump) { sum += medOf(k); ++cnt; }
    lf = sum / static_cast<float>(cnt);
  } else {
    long p = t - 1, q = t + 1;
    while (!at(p).v) --p;
    while (!at(q).v) ++q;
    const float w = static_cast<float>(t - p) / static_cast<float>(q - p);
    lf = medOf(p) + w * (medOf(q) - medOf(p));
    conf = kEnter;
    bridged_ = true;
  }
  return PitchFrame{std::exp2(lf), 1.f, conf};
}

float PitchSmoother::upcomingF0(int maxAhead) {
  const long t = n_ - 1 - L_;
  for (long k = std::max(0L, t + 1); k <= n_ - 1 && k <= t + maxAhead; ++k)
    if (at(k).v && voicedFinal(k)) return std::exp2(at(k).med != 0.f ? at(k).med : at(k).logF0);
  return 0.f;
}

} // namespace skulpit
