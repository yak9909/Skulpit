#pragma once
#include <filesystem>
#include <memory>
#include <vector>

#include "skulpit/NoiseBlender.h"
#include "skulpit/OnnxDetector.h"
#include "skulpit/PitchTracker.h"
#include "skulpit/Separator.h"
#include "skulpit/Shifter.h"
#include "skulpit/TargetPitch.h"
#include "skulpit/Types.h"
#include "skulpit/YinDetector.h"

namespace skulpit {

// 検出 → 追跡 → 分離 → 目標 → シフト → 声以外を戻す、をまとめる。
// 任意のブロック長で処理し、遅れは prepare 後は固定。
class Engine {
public:
  void prepare(double sr, int maxBlock, int numChannels, const std::filesystem::path& modelPath = {});
  void reset();
  void setParams(const Params& p) { params_ = p; }  // process と同じスレッドから呼ぶ
  TargetPitch& target() { return target_; }         // setSource / noteOn などを呼ぶ
  void process(float* const* channels, int numChannels, int numSamples);  // その場で書き換える
  int latencySamples() const { return latency_; }
  // 目標の計算が入力から何サンプル遅れているか（MIDI などをこの分だけ遅らせて渡すため）
  int pitchLatencySamples() const { return pitchLatency_; }
  bool usingModel() const { return useOnnx_; }
  // GUI 用（最新の 1 フレーム）
  PitchFrame lastDetected() const { return lastFrame_; }
  float lastTargetHz() const { return lastTarget_; }

private:
  struct Delay {
    std::vector<float> buf;
    int pos = 0;
    void init(int len) { buf.assign(std::max(1, len), 0.f); pos = 0; }
    void clear() { std::fill(buf.begin(), buf.end(), 0.f); pos = 0; }
    // len = 0 の遅延にも対応（buf の長さ = 遅延）
    float push(float x, int len) {
      if (len == 0) return x;
      const float y = buf[pos];
      buf[pos] = x;
      pos = (pos + 1) % len;
      return y;
    }
  };
  struct HopInfo { float srcHz = 0.f, targetHz = 0.f, ratio = 1.f, voiced = 0.f; };

  void processBlock();                       // stftHop_ 分をまとめて処理する
  PitchFrame detectHop(const float* mono);  // 検出の 1 刻み

  double sr_ = 48000;
  int numCh_ = 1, fftSize_ = 2048;
  Params params_;
  // 部品
  bool useOnnx_ = false;
  OnnxDetector onnx_;
  YinDetector yin_;
  PitchTracker tracker_;
  TargetPitch target_;
  Separator sep_;
  std::vector<Shifter> shift_;
  std::vector<NoiseBlender> blend_;
  // 遅れ
  int stftHop_ = 512, subHops_ = 4;  // 分離とシフトの刻み（= FFT の長さ / 4）と、その中の検出の刻みの数
  int detLatency_ = 0, pitchLatency_ = 0, alignDelay_ = 0, stageDelay_ = 0, latency_ = 0;
  int64_t hopCount_ = 0;
  // バッファ
  int fifoPos_ = 0;
  std::vector<std::vector<float>> inFifo_, outFifo_;
  std::vector<float> mono_, yinHist_, monoAligned_;
  PitchFrame lastPf_{};
  std::vector<std::vector<float>> aligned_, voice_, resid_, shifted_;
  std::vector<Delay> alignDelay_d_, residDelay_d_;
  Delay monoDelay_;
  std::vector<HopInfo> hops_;  // 環状（hop 番号で引く）
  PitchFrame lastFrame_{};
  float lastTarget_ = 0.f;
};

} // namespace skulpit
