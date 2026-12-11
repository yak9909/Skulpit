#pragma once
#include <memory>

namespace skulpit {

// Signalsmith Stretch（MIT）での音の高さの移動。L/R をまとめて処理する。
class StretchShifter {
public:
  StretchShifter();
  ~StretchShifter();
  StretchShifter(StretchShifter&&) noexcept;
  StretchShifter& operator=(StretchShifter&&) noexcept;

  void prepare(double sr, int numChannels, int maxBlock);
  void reset();
  // ratio は block 全体に使う。formantCompensate なら声の質感を保つ（formantSemis だけずらす）。
  void process(float* const* in, float* const* out, int numChannels, int n, float ratio, bool formantCompensate,
               float formantSemis);
  int latencySamples() const;
  int inputLatencySamples() const;  // 入力から、比率が当たる時刻までの遅れ

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace skulpit
