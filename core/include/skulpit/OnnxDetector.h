#pragma once
#include <filesystem>
#include <memory>

#include "skulpit/LatencyProfile.h"
#include "skulpit/Types.h"

namespace skulpit {

// 学習済みモデル（SwiftF0、16 kHz・256 サンプル刻み）での検出。
// 入力を kHop ずつ流し込み、latencySamples() だけ前の時刻の候補を受け取る。
// 推論は専用のスレッドで行う。遅れには、推論が終わるまでの余裕（kSlackSec）を含む。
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
  int runCount() const;                           // prepare の後に推論した回数（試験用）
  int loadCount() const;                          // モデルを読み込んだ回数（試験用）
  void setProfile(const LatencyProfile& p);       // prepare の前に呼ぶ
  void setBackground(bool on);                    // prepare の前に呼ぶ。推論スレッドの優先度を最も低くする
  void prepare(double sr);                        // load の後に呼ぶ。ここで全部を確保する
  void reset();       // 推論スレッドが動いていれば、終わるまで待つ
  bool tryReset();    // 待たない。動いていれば何もせず false
  // 推論が間に合わないとき：true なら待つ（いつも同じ結果になる。書き出し用）、false なら直前の値を返す（再生用）
  void setWait(bool wait);
  bool waits() const;
  void setVoicing(float strength);                // 声として扱う強さ（0..1、標準 0.5）
  bool failed() const;                            // 推論に失敗した。以後は候補を返さない
  void simulateFailure();                         // 次の推論で失敗させる（試験用）
  int latencySamples() const;                     // 入力のサンプルレートでの遅れ
  // hop: kHop 個の入力。out[0] に候補を 1 つ返す（count = 0 または 1）。
  void push(const float* hop, PitchCandidate* out, int maxCandidates, int& count, float& aperiodicity);

private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

} // namespace skulpit
