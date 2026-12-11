#pragma once
#include <filesystem>
#include <memory>

#include "skulpit/Types.h"

namespace skulpit {

// 学習済みモデル（SwiftF0、16 kHz・256 サンプル刻み）での検出。
// 入力を kHop ずつ流し込み、latencySamples() だけ前の時刻の候補を受け取る。
class OnnxDetector {
public:
  OnnxDetector();
  ~OnnxDetector();
  OnnxDetector(const OnnxDetector&) = delete;
  OnnxDetector& operator=(const OnnxDetector&) = delete;
  OnnxDetector(OnnxDetector&&) noexcept;
  OnnxDetector& operator=(OnnxDetector&&) noexcept;

  bool load(const std::filesystem::path& model);  // 失敗なら false
  bool loaded() const;
  void prepare(double sr);                        // load の後に呼ぶ。ここで全部を確保する
  void reset();
  int latencySamples() const;                     // 入力のサンプルレートでの遅れ
  // hop: kHop 個の入力。out[0] に候補を 1 つ返す（count = 0 または 1）。
  void push(const float* hop, PitchCandidate* out, int maxCandidates, int& count, float& aperiodicity);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace skulpit
