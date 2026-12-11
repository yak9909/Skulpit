#pragma once
#include <complex>
#include <memory>
#include <vector>

#include "skulpit/Fft.h"
#include "skulpit/Types.h"

namespace skulpit {

// 学習済みモデルを使わない検出（YIN）。比較の基準と、モデルを読めなかったときの予備。
class YinDetector {
public:
  void prepare(double sr, float minHz = 50.f, float maxHz = 1000.f);
  int frameLength() const { return frameLen_; }  // 2 周期分 = 2 * ceil(sr / minHz)
  // frame: frameLength() 個。谷の深い順に最大 maxCandidates 個の候補を返す。
  void analyze(const float* frame, PitchCandidate* out, int maxCandidates, int& count,
               float& aperiodicity);

private:
  double sr_ = 48000;
  int tauMin_ = 0, tauMax_ = 0, frameLen_ = 0;
  std::unique_ptr<Fft> fft_;
  std::vector<float> a_, b_, r_;
  std::vector<std::complex<float>> A_, B_;
  std::vector<double> d_, cm_;
};

} // namespace skulpit
