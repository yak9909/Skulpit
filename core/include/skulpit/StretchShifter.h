#pragma once
#include <memory>

namespace skulpit {

// 音の高さの移動。L/R をまとめて処理する。
// 1. 読む速さを比率どおりに変えて、声の高さを目標にそろえる（元の声の急な上がり下がりはここで消える）
// 2. Signalsmith Stretch（MIT）で、長さだけを元に戻す
// 先に高さをそろえるので、長い窓の中で声が動いても、元の動きが出力に残らない。
class StretchShifter {
public:
  static constexpr float kMinRatio = 0.25f, kMaxRatio = 4.f;

  StretchShifter();
  ~StretchShifter();
  StretchShifter(StretchShifter&&) noexcept;
  StretchShifter& operator=(StretchShifter&&) noexcept;

  void prepare(double sr, int numChannels);
  void reset();
  // ちょうど kHop サンプルを処理する。ratio は、いま渡す in の時刻の比率。
  // formantCompensate なら声の質感を保つ（formantSemis だけずらす）。
  // f0Hz は in の F0。声の質感を読み取る細かさの基準になる（0 なら自動）。
  void process(const float* const* in, float* const* out, float ratio, bool formantCompensate, float formantSemis,
               float f0Hz = 0.f);
  int latencySamples() const;

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace skulpit
