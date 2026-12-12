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
constexpr float kStrength = 8.f;                 // 「声として扱う強さ」を 0 から 1 にしたときの、得点の動き
constexpr float kPeakFall = 8.f * 0.016f;        // 声の大きさの目安が下がる速さ（8 dB/秒）
constexpr float kSilenceDb = -55.f;
// 声の入っていない音でもモデルが出す、高さの偏り（tools/measure_idle_bias.py の出力）。分布から差し引く
constexpr float kIdleBias[PitchPath::kBins] = {
    0.37f, 0.90f, 0.69f, 0.59f, 0.76f, 0.63f, 0.54f, 0.71f, 0.77f, 0.69f,
    0.80f, 1.05f, 0.90f, 0.80f, 1.00f, 1.04f, 1.08f, 1.36f, 1.48f, 1.43f,
    1.31f, 1.29f, 1.10f, 1.00f, 0.90f, 0.83f, 0.68f, 0.68f, 0.64f, 0.73f,
    0.69f, 0.76f, 0.71f, 0.65f, 0.65f, 0.85f, 0.85f, 0.73f, 0.63f, 0.47f,
    0.31f, 0.48f, 0.45f, 0.41f, 0.47f, 0.76f, 0.65f, 0.29f, 0.26f, 0.18f,
    0.42f, 1.22f, 1.43f, 0.78f, 0.38f, 0.54f, 0.35f, 0.27f, 0.45f, 0.36f,
    0.36f, 0.33f, 0.28f, 0.34f, 0.10f, 0.07f, 0.15f, 0.05f, 0.00f, 0.06f,
    0.15f, 0.14f, 0.08f, 0.38f, 0.42f, 0.25f, 1.02f, 1.89f, 2.06f, 1.98f,
    1.92f, 2.36f, 1.72f, 1.80f, 2.21f, 1.96f, 1.88f, 1.97f, 2.04f, 1.71f,
    1.82f, 2.45f, 2.17f, 1.97f, 2.62f,
};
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
  std::array<float, kBins> z;
  for (int i = 0; i < kBins; ++i) z[i] = logits[i] - kIdleBias[i];
  const float m = *std::max_element(z.begin(), z.end());
  float sum = 0.f;
  for (int i = 0; i < kBins; ++i) sum += std::exp(z[i] - m);
  const float norm = m + std::log(sum);
  for (int s = 0; s < kStates; ++s) f.lp[s] = z[s + kLo] - norm;

  // 「声でない」の得点。直前までの声よりずっと小さい所と、高域が主な所（サ行など。モデルに自信があるときは除く）は声でないほうに寄せる
  peakDb_ = std::max(levelDb, peakDb_ - kPeakFall);
  const float below = peakDb_ - levelDb;
  float uv = kUnvoiced - kConf * std::clamp(confidence, 0.f, 0.6f) + 3.f * std::clamp((below - 15.f) / 7.f, 0.f, 2.f) +
             3.f * std::clamp((highShare - 0.35f) / 0.2f, 0.f, 1.f) * std::clamp(1.f - confidence / 0.4f, 0.f, 1.f);
  uv -= kStrength * (strength_ - 0.5f);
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

  // look_ フレーム前までさかのぼって確定する
  const long t = n_ - look_;
  ++n_;
  float cur = 0.f;
  if (t >= 0) {
    for (long k = n_ - 1; k > t; --k) state = at(k).back[state];
    cur = hzAt(t, state);
  }
  if (!widen_) return cur;
  // 1 つ前のフレームを返す。声の端では、音量があってサ行でなければ 1 フレーム広げる
  float out = out1_;
  if (out == 0.f && t >= 1 && at(t - 1).nearVoice) out = out2_ > 0.f ? out2_ : cur;
  out2_ = out1_;
  out1_ = cur;
  return out;
}

} // namespace skulpit
