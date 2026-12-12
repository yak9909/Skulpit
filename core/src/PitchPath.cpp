#include "skulpit/PitchPath.h"

#include <algorithm>
#include <cmath>

namespace skulpit {

namespace {
constexpr float kMinHz = 46.875f, kMaxHz = 2093.75f;
// 以下は、test_A・test_B のスペクトルに道筋を重ねて決めた値
constexpr float kMove = 0.12f, kMoveMax = 60.f;  // 1 フレームの動き（段）の 2 乗にかける罰と、その頭打ち
constexpr float kSwitch = 5.f;                   // 声の有無が切り替わる罰
constexpr float kUnvoiced = -1.f, kConf = 8.f;   // 「声でない」の得点。確信度が高いほど下がる
constexpr float kPeakFall = 8.f * 0.016f;        // 声の大きさの目安が下がる速さ（8 dB/秒）
constexpr float kSilenceDb = -55.f;
} // namespace

float PitchPath::hzOf(float bin) { return kMinHz * std::pow(kMaxHz / kMinHz, bin / (kBins - 1)); }
float PitchPath::binOf(float hz) { return (kBins - 1) * std::log(hz / kMinHz) / std::log(kMaxHz / kMinHz); }

void PitchPath::reset() {
  ring_.fill({});
  score_.fill(0.f);
  n_ = 0;
  peakDb_ = -60.f;
  out1_ = out2_ = 0.f;
}

float PitchPath::hzAt(long t, int state) {
  if (state >= kStates) return 0.f;
  // 選んだ段のまわり ±2 段の重み付き平均で、段より細かい高さを出す
  const Frame& f = at(t);
  float w = 0.f, b = 0.f;
  for (int s = std::max(0, state - 2); s <= std::min(kStates - 1, state + 2); ++s) {
    const float p = std::exp(f.lp[s]);
    w += p;
    b += p * static_cast<float>(s + kLo);
  }
  return hzOf(b / std::max(w, 1e-20f));
}

float PitchPath::push(const float* logits, float confidence, float levelDb, float highShare) {
  Frame& f = at(n_);
  float m = logits[0];
  for (int i = 1; i < kBins; ++i) m = std::max(m, logits[i]);
  float sum = 0.f;
  for (int i = 0; i < kBins; ++i) sum += std::exp(logits[i] - m);
  const float norm = m + std::log(sum);
  for (int s = 0; s < kStates; ++s) f.lp[s] = logits[s + kLo] - norm;

  // 「声でない」の得点。直前までの声よりずっと小さい所と、高域が主な所（サ行など）は声でないほうに寄せる
  peakDb_ = std::max(levelDb, peakDb_ - kPeakFall);
  const float below = peakDb_ - levelDb;
  float uv = kUnvoiced - kConf * std::clamp(confidence, 0.f, 0.6f) + 3.f * std::clamp((below - 15.f) / 7.f, 0.f, 2.f) +
             3.f * std::clamp((highShare - 0.35f) / 0.2f, 0.f, 1.f);
  if (levelDb < kSilenceDb) uv = 20.f;
  f.nearVoice = below < 20.f && highShare < 0.35f && levelDb >= kSilenceDb;

  // 道筋の得点を 1 フレーム進める
  const int U = kStates;
  int bestVoiced = 0;
  for (int s = 1; s < kStates; ++s) if (score_[s] > score_[bestVoiced]) bestVoiced = s;
  const float fromU = score_[U] - kSwitch, toU = score_[bestVoiced] - kSwitch;
  for (int s = 0; s < kStates; ++s) {
    float best = fromU;
    int arg = U;
    for (int p = 0; p < kStates; ++p) {
      const float d = static_cast<float>(p - s);
      const float v = score_[p] - kMove * std::min(d * d, kMoveMax);
      if (v >= best) { best = v; arg = p; }
    }
    next_[s] = best + f.lp[s];
    f.back[s] = static_cast<short>(arg);
  }
  next_[U] = std::max(score_[U], toU) + uv;
  f.back[U] = static_cast<short>(score_[U] >= toU ? U : bestVoiced);
  int state = 0;
  for (int s = 1; s <= U; ++s) if (next_[s] > next_[state]) state = s;
  const float top = next_[state];
  for (int s = 0; s <= U; ++s) score_[s] = next_[s] - top;

  // kLook フレーム前までさかのぼって確定する
  const long t = n_ - kLook;
  ++n_;
  float cur = 0.f;
  if (t >= 0) {
    for (long k = n_ - 1; k > t; --k) state = at(k).back[state];
    cur = hzAt(t, state);
  }
  // 1 つ前のフレームを返す。声の端では、音量があってサ行でなければ 1 フレーム広げる
  float out = out1_;
  if (out == 0.f && t >= 1 && at(t - 1).nearVoice) out = out2_ > 0.f ? out2_ : cur;
  out2_ = out1_;
  out1_ = cur;
  return out;
}

} // namespace skulpit
