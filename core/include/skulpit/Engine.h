#pragma once
#include <filesystem>
#include <vector>

#include "skulpit/OnnxDetector.h"
#include "skulpit/PitchRefiner.h"
#include "skulpit/PitchSmoother.h"
#include "skulpit/PitchTracker.h"
#include "skulpit/StretchShifter.h"
#include "skulpit/TargetPitch.h"
#include "skulpit/Types.h"
#include "skulpit/YinDetector.h"

namespace skulpit {

// 検出 → 測り直し → ならし → 目標 → 全帯域をシフト →
// 有声の度合いで「シフトした音」と「元の音」を時間方向になめらかに切り替える。
// 任意のブロック長で処理し、遅れは prepare 後は固定。
class Engine {
public:
  void prepare(double sr, int maxBlock, int numChannels, const std::filesystem::path& modelPath = {});
  void reset();
  void setParams(const Params& p) { params_ = p; }
  TargetPitch& target() { return target_; }
  void process(float* const* channels, int numChannels, int numSamples);
  int latencySamples() const { return latency_; }
  int pitchLatencySamples() const { return pitchLatency_; }
  bool usingModel() const { return useOnnx_; }
  PitchFrame lastDetected() const { return lastFrame_; }
  float lastTargetHz() const { return lastTarget_; }

private:
  struct Delay {
    std::vector<float> buf;
    int pos = 0;
    void init(int len) { buf.assign(std::max(1, len), 0.f); pos = 0; }
    void clear() { std::fill(buf.begin(), buf.end(), 0.f); pos = 0; }
    float push(float x, int len) {
      if (len == 0) return x;
      const float y = buf[pos];
      buf[pos] = x;
      pos = (pos + 1) % len;
      return y;
    }
  };
  struct HopInfo { float srcHz = 0.f, targetHz = 0.f, ratio = 1.f; bool voiced = false; };
  static constexpr int kRing = 512;  // hops_ の長さ（シフトの出力の遅れ / kHop より長いこと）

  void processHop();
  const HopInfo& hopAt(long k) const;

  double sr_ = 48000;
  int numCh_ = 1;
  Params params_;
  bool useOnnx_ = false;
  OnnxDetector onnx_;
  YinDetector yin_;
  PitchTracker tracker_;
  PitchRefiner refiner_;
  PitchSmoother smoother_;
  TargetPitch target_;
  StretchShifter shifter_;
  // 遅れ（サンプル）
  int detLatency_ = 0, pitchLatency_ = 0, latency_ = 0;
  long hopCount_ = 0;
  // バッファ
  int fifoPos_ = 0;
  std::vector<std::vector<float>> inFifo_, outFifo_, delayed_, shifted_;
  std::vector<float> mono_, yinHist_, monoRing_, refineFrame_;
  long monoCount_ = 0;
  std::vector<Delay> audioDelay_d_, dryDelay_d_;
  std::vector<HopInfo> hops_;
  HopInfo empty_{};
  float gate_ = 0.f, gateStep_ = 0.f;
  float heldRatio_ = 1.f, heldHz_ = 0.f;  // 直前の有声の値
  float powCoef_ = 0.f, dryPow_ = 0.f, shiftPow_ = 0.f, peakRelease_ = 0.f, dryPeak_ = 0.f, shiftPeak_ = 0.f;
  PitchFrame lastFrame_{};
  float lastTarget_ = 0.f;
};

} // namespace skulpit
