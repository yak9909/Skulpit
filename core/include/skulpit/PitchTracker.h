#pragma once
#include <vector>

#include "skulpit/Types.h"

namespace skulpit {

// 先読みの窓の中で Viterbi をとり、オクターブの跳びを直す。
class PitchTracker {
public:
  void prepare(int lookaheadFrames, int maxCandidates);
  void reset();
  // 1 フレームの候補を入れ、lookaheadFrames 前のフレームの決定を返す。先読みがたまるまでは f0Hz = 0。
  PitchFrame push(const PitchCandidate* c, int count, float aperiodicity);
  int latencyFrames() const { return L_; }

private:
  int L_ = 0, M_ = 0, filled_ = 0, head_ = 0;
  std::vector<PitchCandidate> cand_;  // (L_+1) * M_
  std::vector<int> count_;
  std::vector<float> aper_;
  std::vector<double> cost_, prevCost_;
  std::vector<int> back_;             // (L_+1) * (M_+1)
  float lastF0_ = 0.f;                // 直前に確定したフレームの F0（0 は無声）
  bool hasLast_ = false;
  float voicedSmooth_ = 0.f;
};

} // namespace skulpit
