#include "skulpit/LiveTracker.h"

#include <algorithm>
#include <cmath>

namespace skulpit {

namespace {
constexpr float kMinHz = 70.f, kMaxHz = 800.f;
// 以下は、高品質の設定での検出（test_A・test_B）に最も近くなるように決めた値
constexpr float kWindow = 2.0f;                 // 比べる長さ（周期の何倍か）
constexpr float kStart = 0.16f, kStay = 0.25f;  // 声が始まる・続くとみなす、波の食い違いの上限
constexpr float kUsualPull = 0.4f;              // いつもの高さから 1 オクターブ離れることへの罰
constexpr float kGuidePull = 0.5f;              // AI の答えから 1 オクターブ離れることへの罰
constexpr float kLastPull = 0.2f;               // 直前の高さから 1 オクターブ離れることへの罰
constexpr float kFar = 0.6f;                    // AI の答えからこれ以上（オクターブ）離れた高さは選ばない
constexpr float kHold = 0.7f;                   // AI が声と言っていれば、食い違いがこれ未満なら高さを保つ
constexpr float kWrong = 0.35f;                 // AI の答えとこれ以上（オクターブ）違えば、読み間違いとみなす
} // namespace

void LiveTracker::prepare(double sr) {
  step_ = std::max(1, static_cast<int>(std::lround(sr / 12000.0)));
  rate_ = sr / step_;
  size_t n = 1;
  while (n < static_cast<size_t>(rate_ * 0.1)) n <<= 1;
  ring_.assign(n, 0.f);
  miss_.assign(static_cast<size_t>(rate_ / kMinHz) + 4, 1.f);
  reset();
}

void LiveTracker::reset() {
  std::fill(ring_.begin(), ring_.end(), 0.f);
  past_.fill(0.f);
  phase_ = 0;
  count_ = hops_ = 0;
  usual_ = last_ = 0.f;
  guideVoiced_ = guideSilent_ = 0;
}

// 最も新しい window 個と、その tau 前との食い違い（0 = 同じ、1 = 無関係）
float LiveTracker::mismatch(int tau, int window) const {
  const size_t mask = ring_.size() - 1;
  float d = 0.f, e = 1e-12f;
  for (int i = 1; i <= window; ++i) {
    const float a = ring_[static_cast<size_t>(count_ - i) & mask], b = ring_[static_cast<size_t>(count_ - i - tau) & mask];
    d += (a - b) * (a - b);
    e += a * a + b * b;
  }
  return d / e;
}

PitchFrame LiveTracker::push(const float* low, bool loud, bool guideReady, float guideHz, int guideAge, float strength) {
  const size_t mask = ring_.size() - 1;
  for (int i = 0; i < kHop; ++i)
    if (++phase_ >= step_) { phase_ = 0; ring_[static_cast<size_t>(count_++) & mask] = low[i]; }

  if (guideReady) {
    if (guideHz > 0.f) {
      ++guideVoiced_;
      guideSilent_ = 0;
      const float g = std::log2(guideHz);
      usual_ = usual_ == 0.f ? g : usual_ + 0.004f * (g - usual_);
      // そのとき自分が出した答えと大きく違っていたら、いまの答えも同じだけ正す
      const float mine = guideAge < static_cast<int>(past_.size()) && hops_ >= guideAge
                             ? past_[static_cast<size_t>((hops_ - guideAge) & 511)] : 0.f;
      if (last_ > 0.f && mine > 0.f && guideVoiced_ >= 3) {
        const float off = std::log2(last_ / mine), wrong = std::log2(mine / guideHz);
        if (std::abs(wrong) > kWrong && std::abs(off) < 0.5f) last_ = std::clamp(guideHz * std::exp2(off), kMinHz, kMaxHz);
      }
    } else {
      ++guideSilent_;
      guideVoiced_ = 0;
    }
  }

  float out = 0.f, best = 1.f;
  if (loud && count_ > static_cast<int64_t>(rate_ * 0.04)) {
    const float anchor = last_ > 0.f ? last_ : usual_ > 0.f ? std::exp2(usual_) : 180.f;
    const int lo = std::max(2, static_cast<int>(rate_ / kMaxHz)), hi = static_cast<int>(rate_ / kMinHz);
    const int window = std::clamp(static_cast<int>(kWindow * rate_ / anchor), static_cast<int>(0.007 * rate_), static_cast<int>(0.018 * rate_));
    for (int t = lo - 1; t <= hi + 1; ++t) miss_[static_cast<size_t>(t)] = mismatch(t, window);
    const bool recent = guideReady && guideHz > 0.f;
    float score = 1e9f;
    int at = 0;
    for (int t = lo; t <= hi; ++t) {
      const float m = miss_[static_cast<size_t>(t)];
      if (m > miss_[static_cast<size_t>(t - 1)] || m > miss_[static_cast<size_t>(t + 1)]) continue;
      const float f = static_cast<float>(rate_ / t);
      if (recent && std::abs(std::log2(f / guideHz)) > kFar) continue;  // AI の答えから離れすぎた高さは除く
      float s = m;
      if (recent) s += kGuidePull * std::max(0.f, std::abs(std::log2(f / guideHz)) - 0.25f);
      else if (usual_ > 0.f) s += kUsualPull * std::abs(std::log2(f) - usual_);
      else s += 0.03f * std::log2(static_cast<float>(t) / static_cast<float>(lo));  // 手がかりが無ければ、短い周期を選ぶ
      if (last_ > 0.f) s += kLastPull * std::abs(std::log2(f / last_));
      if (s < score) { score = s; at = t; }
    }
    if (recent) best = *std::min_element(miss_.begin() + lo, miss_.begin() + hi + 1);
    if (at > 0) {
      best = miss_[static_cast<size_t>(at)];
      float limit = last_ > 0.f ? kStay : kStart;
      if (guideVoiced_ > 3) limit += 0.08f;                    // AI が声と言っている間は続きやすく
      if (guideSilent_ > 3) limit *= last_ > 0.f ? 0.45f : 0.75f;  // 声でないと言っている間は厳しく
      limit *= 0.5f + strength;
      if (best < limit) {
        const float a = miss_[static_cast<size_t>(at - 1)], c = miss_[static_cast<size_t>(at + 1)], den = a - 2 * best + c;
        const float off = std::abs(den) > 1e-9f ? std::clamp(0.5f * (a - c) / den, -0.5f, 0.5f) : 0.f;
        out = static_cast<float>(rate_ / (at + off));
      }
    }
  }
  // AI が声と言っているのに波が乱れて測れないときは、直前の高さ（無ければ AI の答え）を保つ
  if (out == 0.f && loud && guideReady && guideHz > 0.f && best < kHold)
    out = last_ > 0.f && std::abs(std::log2(last_ / guideHz)) <= kFar ? last_ : guideHz;
  last_ = out;
  past_[static_cast<size_t>(hops_ & 511)] = out;
  ++hops_;
  return {out, out > 0.f ? 1.f : 0.f, 1.f - best};
}

} // namespace skulpit
