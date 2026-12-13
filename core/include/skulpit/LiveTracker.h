#pragma once
#include <array>
#include <cstdint>
#include <vector>

#include "skulpit/Types.h"

namespace skulpit {

// 遅れをごく短くするための検出。直近の短い音だけで高さを測り、後から届く AI の答え（guide）を使って
//   ・いつもの声の高さを覚え、オクターブの読み間違いを避ける
//   ・続いている声の読み間違いを途中で正す
//   ・声かどうかの境目を動かす
class LiveTracker {
public:
  void prepare(double sr);
  void reset();
  // 1 hop を入れる。low：1 kHz より上を落とした音（kHop 個）。loud：声がありうる大きさか。
  // guide：AI の答えと、それが何 hop 前のものか（guideAge）。guideReady が false なら使わない
  // strength：声として扱う強さ（0..1、標準 0.5）
  PitchFrame push(const float* low, bool loud, bool guideReady, float guideHz, int guideAge, float strength);

private:
  float mismatch(int tau, int window) const;
  double rate_ = 12000;  // 間引いた後のサンプルレート
  int step_ = 4, phase_ = 0;
  std::vector<float> ring_;  // 間引いた音（2 の冪）
  int64_t count_ = 0, hops_ = 0;
  std::vector<float> miss_;
  std::array<float, 512> past_{};  // 自分の答えの履歴
  float usual_ = 0.f;              // いつもの声の高さ（log2 Hz）。0 は未知
  float last_ = 0.f;               // 直前の答え（Hz）。0 は声でない
  int guideVoiced_ = 0, guideSilent_ = 0;
};

} // namespace skulpit
