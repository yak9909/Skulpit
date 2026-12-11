#pragma once

namespace skulpit {

// 声以外の成分に、動かした後の F0 の周期に同期した時間包絡を掛けてなじませる（Pantazis 2008）。
// エネルギーは保つ。
class NoiseBlender {
public:
  void prepare(double sr, int hop);
  void reset() { phase_ = 0.0; depth_ = 0.f; }
  void process(const float* residualIn, float outF0Hz, float voicedProb, float amount, float* out);

private:
  double sr_ = 48000, phase_ = 0.0;
  int hop_ = 128;
  float depth_ = 0.f;  // 前の hop の深さ（hop の中でなめらかにつなぐ）
};

} // namespace skulpit
