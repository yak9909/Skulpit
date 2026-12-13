#pragma once
#include <cstdint>
#include <array>
#include <filesystem>
#include <memory>
#include <vector>

#include "skulpit/HistoryFifo.h"
#include "skulpit/LatencyProfile.h"
#include "skulpit/LiveTracker.h"
#include "skulpit/OnnxDetector.h"
#include "skulpit/PitchRefiner.h"
#include "skulpit/PitchSmoother.h"
#include "skulpit/PitchTracker.h"
#include "skulpit/PsolaShifter.h"
#include "skulpit/StretchShifter.h"
#include "skulpit/TargetPitch.h"
#include "skulpit/Types.h"
#include "skulpit/WorldShifter.h"
#include "skulpit/YinDetector.h"

namespace skulpit {

// 検出 → 測り直し → ならし → 目標 → 全帯域をシフト →
// 有声の度合いで「シフトした音」と「元の音」を時間方向になめらかに切り替える。
// 任意のブロック長で処理し、遅れは prepare 後は固定。
class Engine {
public:
  void setProfile(const LatencyProfile& p) { profile_ = p; }  // 次の prepare から効く
  void setBackground(bool on) { onnx_.setBackground(on); }    // 次の prepare から効く。検出のスレッドの優先度を最も低くする
  const LatencyProfile& profile() const { return profile_; }
  void prepare(double sr, int maxBlock, int numChannels, const std::filesystem::path& modelPath = {});
  void reset();
  void setParams(const Params& p) { params_ = p; }
  TargetPitch& target() { return target_; }
  // 次の process の先頭から sampleOffset サンプル目の出来事を渡す。process の前に、時刻の順に呼ぶ。
  // 音のその位置に効くよう、検出の遅れに合わせて中で待たせる
  void addEvent(int sampleOffset, const NoteEvent& e);
  void process(float* const* channels, int numChannels, int numSamples);
  int latencySamples() const { return latency_; }
  int pitchLatencySamples() const { return pitchLatency_; }
  bool usingModel() const { return useOnnx_; }
  int modelLoads() const { return onnx_.loadCount(); }  // 試験用
  // 検出が間に合わないときに待つか。書き出しでは待ち（いつも同じ結果になる）、再生中は待たずに直前の高さを保つ
  void setWaitForDetector(bool wait) { onnx_.setWait(wait); }
  void simulateModelFailure() { onnx_.simulateFailure(); }  // 試験用
  PitchFrame lastDetected() const { return lastFrame_; }
  float lastTargetHz() const { return lastTarget_; }
  HistoryFifo& history() { return *history_; }  // 1 hop に 1 点。時刻は、その hop で出る音のもの
  bool lastLowOnly() const { return lastLowOnly_; }  // 低域だけを動かすフレームか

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
  // ratio：声ごとの高さの比率（0 は鳴らさない）。targetHz：最初に鳴っている声の目標
  struct HopInfo { float srcHz = 0.f, targetHz = 0.f; std::array<float, kVoices> ratio{}; bool voiced = false, lowOnly = false, hiss = false; };  // hiss：サ行などの高い雑音が主。voiced：動かす声の区間。lowOnly：低域だけ動かす
  static constexpr int kRing = 1024;  // hops_ の長さ（シフトの出力の遅れ / kHop より長いこと）

  // 2 次の IIR フィルタ
  struct Biquad {
    float b0 = 1, b1 = 0, b2 = 0, a1 = 0, a2 = 0, z1 = 0, z2 = 0;
    void design(double hz, double sr, bool high);
    void clear() { z1 = z2 = 0.f; }
    float push(float x) {
      const float y = b0 * x + z1;
      z1 = b1 * x - a1 * y + z2;
      z2 = b2 * x - a2 * y;
      return y;
    }
  };
  struct HopPower { float all = 0.f, low = 0.f, high = 0.f; };

  void processHop();
  void applyEvent(const NoteEvent& e);
  void shiftHop(const HopInfo& now, int64_t jo);
  void mixGains(int64_t jo);  // この hop で出す音の、声ごとの音量
  void resetShifter(ShiftMode mode);
  void runShifter(ShiftMode mode, float* const* out, const HopInfo& now);
  PitchFrame extendEdge(PitchFrame pf, int64_t j, bool& lowOnly);
  const HopInfo& hopAt(int64_t k) const;

  double sr_ = 48000;
  int numCh_ = 1;
  Params params_;
  LatencyProfile profile_;
  ShiftMode wantedMode() const;  // 選ばれた方式。いまの遅れの設定で使えなければ PSOLA
  bool useOnnx_ = false;
  bool detectorStale_ = false;  // 検出器をまだ消せていない（推論の最中だった）。消せるまで、声は無いとみなす
  OnnxDetector onnx_;
  YinDetector yin_;
  PitchTracker tracker_;
  PitchRefiner refiner_;
  PitchSmoother smoother_;
  LiveTracker live_;
  bool useLive_ = false;
  std::vector<float> lowHop_;  // いまの hop の、低域だけの音
  TargetPitch target_;
  StretchShifter stretch_;
  std::array<PsolaShifter, kVoices> psola_;  // 和音の声ごと。Stretch のときは、2 声目からを PSOLA で動かす
  PsolaShifter::Memo psolaMemo_;              // 声どうしで、周期の位置を探した結果を共有する
  std::array<WorldShifter, kVoices> world_;
  ShiftMode mode_ = ShiftMode::Psola, nextMode_ = ShiftMode::Psola;  // 使用中の方式と、準備中の方式
  int warmHops_ = 0;       // 準備中の方式に音を入れた回数。0 は準備中のものが無い
  float modeFade_ = 0.f;   // 準備中の方式へ移った割合
  // 遅れ（サンプル）
  int yinDelay_ = 0;  // YIN に渡す音を遅らせる量（AI の検出と遅れをそろえるため）
  int detLatency_ = 0, pitchLatency_ = 0, shiftLatency_ = 0, latency_ = 0;  // shiftLatency_ はどの方式でも同じ
  int64_t hopCount_ = 0;
  // 目標を決める時刻を待っている MIDI の出来事（時刻は入力のサンプル番号）
  struct TimedEvent { int64_t time = 0; NoteEvent event; };
  static constexpr int kEvents = 2048;
  std::array<TimedEvent, kEvents> events_{};
  int64_t eventHead_ = 0, eventTail_ = 0;  // 次に適用する番号と、次に入れる番号
  // バッファ
  int fifoPos_ = 0;
  std::vector<std::vector<float>> inFifo_, outFifo_, delayed_, shifted_, shiftedNext_;
  std::vector<float> mono_, yinHist_, monoRing_, refineFrame_;
  int64_t monoCount_ = 0;
  // 声の端とサ行が重なる所の扱い
  Biquad lowA_, lowB_, highF_, envLow_, envHigh_;
  std::vector<float> lowRing_, envRing_;  // 低域の音と、高域の音の大きさの動き
  std::vector<HopPower> power_;
  float lowPeak_ = 0.f, edgeHz_ = 0.f;
  int edgeRun_ = 0;
  bool lastLowOnly_ = false;
  int firHalf_ = 0;                 // 低域だけを取り出す直線位相フィルタの片側の長さ
  std::vector<float> fir_;
  std::vector<std::vector<float>> mixDry_, mixDiff_;
  std::vector<float> gateRing_, lowGateRing_, restRing_;
  size_t mixPos_ = 0;
  float lowGate_ = 0.f;
  float restGain_ = 1.f;    // 動かさない音の倍率
  float voiceGain_ = -1.f;  // 直前の hop の、声の倍率。負ならまだ無い
  Delay yinDelay_d_;
  std::vector<Delay> audioDelay_d_, dryDelay_d_;
  std::vector<HopInfo> hops_;
  HopInfo empty_{};
  std::unique_ptr<HistoryFifo> history_ = std::make_unique<HistoryFifo>();
  float gate_ = 0.f, gateStep_ = 0.f;
  std::array<std::array<float, kHop>, kVoices> voiceMix_{};  // 声ごとの音量（サンプルごと）
  std::array<float, kVoices> voiceLevel_{};
  int idle_ = 1 << 30;  // どの声も鳴っていない時間（サンプル）
  std::array<std::vector<float>, 2> voiceOut_;
  float heldRatio_ = 1.f, heldHz_ = 0.f;  // 直前の有声の値
  float powCoef_ = 0.f, dryPow_ = 0.f, shiftPow_ = 0.f, peakRelease_ = 0.f, dryPeak_ = 0.f, shiftPeak_ = 0.f;
  PitchFrame lastFrame_{};
  float lastTarget_ = 0.f;
  float livePeak_ = 0.f;
  float ceil_ = 0.f, limit_ = 1.f, ceilRelease_ = 0.f, limitRelease_ = 0.f;  // 出力の上限と、いまの下げ幅
};

} // namespace skulpit
