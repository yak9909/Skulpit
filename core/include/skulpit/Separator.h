#pragma once
#include <complex>
#include <memory>
#include <vector>

#include "skulpit/Fft.h"
#include "skulpit/Types.h"

namespace skulpit {

// 声（F0 の倍音）と、声以外（歯擦音・息・雑音）に分ける。
// 倍音の近くの bin について、倍音のあいだの bin から雑音の床を見積もり、
// 床を超えた分だけを声とする（強さで床の掛け目を変える）。
class Separator {
public:
  void prepare(double sr, int fftSize, int hop, int numChannels);
  void reset();
  // L/R を混ぜた 1 hop 分からマスクを作る
  void analyze(const float* monoIn, const PitchFrame& f, float strength);
  // 直前の analyze のマスクをチャンネル ch の 1 hop 分に掛ける。
  // voice + residual は入力を latencySamples() 遅らせたものと一致する。
  void apply(int ch, const float* in, float* voiceOut, float* residualOut);
  int latencySamples() const { return n_ - hop_; }
  int fftSize() const { return n_; }
  const float* lastMask() const { return mask_.data(); }  // bin ごとの声らしさ 0..1

private:
  struct Channel {
    std::vector<float> hist;   // 直近 n_ 個の入力
    std::vector<float> ola;    // 重ね合わせの途中
  };
  double sr_ = 48000;
  int n_ = 2048, hop_ = kHop, bins_ = 1025;
  float olaNorm_ = 1.f;
  std::unique_ptr<Fft> fft_;
  std::vector<float> win_, frame_, power_, mask_, rawMask_;
  std::vector<std::complex<float>> spec_;
  std::vector<float> monoHist_;
  std::vector<Channel> ch_;
};

} // namespace skulpit
