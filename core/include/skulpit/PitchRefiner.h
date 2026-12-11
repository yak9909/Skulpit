#pragma once
#include <vector>

namespace skulpit {

// 大まかな F0（AI の検出）の近く（±6%）だけを差分関数で探し、細かい F0 を返す。
class PitchRefiner {
public:
  void prepare(double sr, float minHz = 65.f, float maxHz = 1000.f);
  int frameLength() const { return frameLen_; }
  // frame: frameLength() 個。中心が検出フレームの中心。見つからなければ coarseHz を返す。
  float refine(const float* frame, float coarseHz);

private:
  double sr_ = 48000;
  int frameLen_ = 0, window_ = 0;
  float minHz_ = 65.f, maxHz_ = 1000.f;
  std::vector<double> d_;  // 差分関数（prepare で確保）
};

} // namespace skulpit
