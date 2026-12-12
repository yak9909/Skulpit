#pragma once
#include <array>

namespace skulpit {

// 学習済みモデルが出す「高さの分布」を 16 ms ごとに受け取り、前後のつながりが最も自然な
// 高さの道筋（と、声の有無）を選ぶ。kLatency フレーム先まで見てから決める（固定遅れの Viterbi）。
class PitchPath {
public:
  static constexpr int kBins = 95;       // モデルの分布の段数（46.875〜2093.75 Hz、対数で等間隔）
  static constexpr int kLook = 8;        // 道筋を決める先読みの最大（フレーム）
  static constexpr int kLatency = kLook + 1;  // 声の端を広げるため、もう 1 フレーム待つ

  static float hzOf(float bin);
  static float binOf(float hz);

  // 先読みのフレーム数（kLook 以下）と、声の端を 1 フレーム広げるか。reset の前に呼ぶ
  void setLook(int look, bool widen) { look_ = look; widen_ = widen; }
  int latencyFrames() const { return look_ + (widen_ ? 1 : 0); }
  void reset();
  // 声として扱う強さ（0..1）。0.5 が標準で、大きいほど多くを声とみなす。reset では変わらない
  void setVoicing(float strength) { strength_ = strength; }
  // logits：kBins 個。confidence：モデルの確信度。levelDb：音の大きさ（dBFS）。
  // highShare：3 kHz より上の電力の割合。latencyFrames() フレーム前の F0（Hz、声でなければ 0）を返す。
  float push(const float* logits, float confidence, float levelDb, float highShare);

private:
  static constexpr int kLo = 8, kHi = 74;         // 使う段（約 65〜930 Hz）
  static constexpr int kStates = kHi - kLo + 1;   // 最後に「声でない」の状態を 1 つ足す
  static constexpr int kRing = 32;
  struct Frame {
    std::array<float, kStates> lp{};
    std::array<short, kStates + 1> back{};
    bool nearVoice = false;  // 声の端なら広げてよいフレーム
  };
  Frame& at(long t) { return ring_[static_cast<size_t>(t & (kRing - 1))]; }
  float hzAt(long t, int state);

  std::array<Frame, kRing> ring_{};
  std::array<float, kStates + 1> score_{}, next_{};
  int look_ = kLook;
  bool widen_ = true;
  float strength_ = 0.5f;
  long n_ = 0;
  float peakDb_ = -60.f;
  float out1_ = 0.f, out2_ = 0.f;  // 広げる前の、1 つ前・2 つ前の結果
};

} // namespace skulpit
