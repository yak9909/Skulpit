#pragma once
#include <vector>

#include "skulpit/Types.h"

namespace skulpit {

// 検出した F0 の揺れをならし、有声・無声の判定を安定させる（先読みあり）。
// 判定：入る基準 confidence >= 0.5、出る基準 < 0.35（高さが続く消え際は 0.15）。
// 4 フレーム未満の有声は無声に、
// 24 フレーム未満の無声の途切れは有声として前後の F0 を対数で補間する。
// F0：対数で 5 フレームの中央値のあと前後 3 フレームの平均。4 半音を超える跳びはならさない。
class PitchSmoother {
public:
  // maxGap：これ未満の無声の途切れを補う。minVoiced：これ未満の有声は無声にする。
  // 先読みが短いと、途切れを補えるのは先読みの中に続きが見えたときだけになる
  void prepare(int lookaheadFrames = 28, int maxGap = 24, int minVoiced = 4);
  void reset();
  PitchFrame push(const PitchFrame& raw);  // lookaheadFrames 前のフレームを返す
  int latencyFrames() const { return L_; }
  bool lastBridged() const { return bridged_; }  // 直前に返したのが、途切れを補ったフレームか
  float upcomingF0(int maxAhead);  // 直前に返したフレームより後の、最も近い有声の F0（無ければ 0）

private:
  static constexpr int kRing = 128;
  struct Slot { float logF0 = 0.f; float conf = 0.f; bool v = false; float med = 0.f; };
  Slot& at(long i) { return ring_[static_cast<size_t>(((i % kRing) + kRing) % kRing)]; }
  bool voicedFinal(long t);
  int L_ = 28, maxGap_ = 24, minVoiced_ = 4;
  long n_ = 0;  // 入ったフレームの数
  bool state_ = false, bridged_ = false;
  std::vector<Slot> ring_;
};

} // namespace skulpit
