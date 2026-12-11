#pragma once
#include <complex>
#include <memory>
#include <vector>

#include "skulpit/Envelope.h"
#include "skulpit/Fft.h"
#include "skulpit/Types.h"

namespace skulpit {

// 位相ロックの位相ボコーダ（Laroche & Dolson）での音の高さの移動。
// スペクトルの山ごとに、その山の領域をまとめて動かし、山の位相を新しい周波数で進める。
// FormantMode が None 以外なら、包絡で平らにしてから動かし、formantRatio だけずらした包絡を掛け直す。
class Shifter {
public:
  void prepare(double sr, int fftSize, int hop);
  void reset();
  // 1 hop 分。ratio = 目標F0 / 元F0（無声なら 1）。
  void process(const float* voiceIn, float ratio, FormantMode mode, float formantRatio, float srcF0Hz, float* out);
  int latencySamples() const { return n_ - hop_; }

private:
  double sr_ = 48000;
  int n_ = 2048, hop_ = kHop, bins_ = 1025;
  float olaNorm_ = 1.f;
  int envCounter_ = 0;
  std::unique_ptr<Fft> fft_;
  EnvelopeEstimator envEst_;
  std::vector<float> win_, hist_, frame_, ola_;
  std::vector<std::complex<float>> spec_, out_;
  std::vector<float> mag_, phase_, prevAnaPhase_, logMag_, env_;
  std::vector<int> peaks_, regLo_, regHi_, owner_, prevOwner_;
  std::vector<float> peakSynPhase_, prevPeakSynPhase_;
  bool first_ = true;
};

} // namespace skulpit
