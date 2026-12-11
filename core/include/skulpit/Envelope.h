#pragma once
#include <complex>
#include <memory>
#include <vector>

#include "skulpit/Fft.h"
#include "skulpit/Types.h"

namespace skulpit {

// スペクトル包絡（声の質感＝フォルマントの形）を見積もる。
class EnvelopeEstimator {
public:
  void prepare(int fftSize, double sr);
  // logMag: fftSize/2+1 個の対数振幅（自然対数）。envOut に同じ長さの対数包絡。
  // f0Hz = 0 なら既定の次数を使う。mode = None のときは logMag をそのまま写す。
  void estimate(FormantMode mode, const float* logMag, float f0Hz, float* envOut);

private:
  void cepstralSmooth(const float* logMag, int order, float* out);
  void lpc(const float* logMag, float* out);

  int n_ = 2048, bins_ = 1025;
  double sr_ = 48000;
  std::unique_ptr<Fft> fft_;
  std::vector<std::complex<float>> spec_;
  std::vector<float> time_, work_;
  std::vector<double> r_, a_, tmp_;
};

} // namespace skulpit
