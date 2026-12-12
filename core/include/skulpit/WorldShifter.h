#pragma once
#include <complex>
#include <cstdint>
#include <memory>
#include <vector>

#include "skulpit/Fft.h"
#include "skulpit/Types.h"

namespace skulpit {

// 音の高さの移動（声を作り直す方式）。
// 声を「高さ・音色の輪郭・ざらつき」に分けて測り、目標の高さで新しく合成する。
// WORLD（M. Morise、修正 BSD ライセンス）の CheapTrick・D4C・合成の式を、
// 順次処理とメモリ確保なしに合わせて書き直したもの。著作権表示は THIRD_PARTY.md。
// 元の WORLD との違い：
//   - 声かどうかは渡された voiced に従う（D4C Love Train の判定は使わない）。声でない区間では無音を返す
//   - ざらつきは L/R の平均から 1 回だけ測り、雑音も L/R で同じものを使う
//   - 測った値の間は、パワーではなく対数でつなぐ（測るごとに 1 回の変換で済み、軽い）
class WorldShifter {
public:
  static constexpr float kMinHz = 60.f, kMaxHz = 1000.f;

  // latency：出力の遅れ（サンプル）。minLatency(sr) より小さければ、そちらを使う
  void prepare(double sr, int numChannels, int latency);
  void reset();
  // ちょうど kHop サンプル。control は in の時刻のもの
  void process(const float* const* in, float* const* out, const ShiftControl& control);
  int latencySamples() const { return latency_; }
  static int minLatency(double sr);

private:
  using Cplx = std::complex<float>;
  struct Hop { float f0 = 0.f, ratio = 1.f, stretch = 1.f; bool voiced = false; };
  struct Frame {
    bool valid = false;
    // 振幅の対数の、最小位相になるよう折り返したケプストラム。足し算が、音では掛け合わせになる
    std::vector<std::vector<float>> env;   // チャンネルごとの音色の輪郭
    std::vector<float> periodic, noise;    // 周期的な成分と、ざらつき（雑音）の割合
  };
  static constexpr int kHops = 1024, kFrames = 128;

  Hop& hop(int64_t h) { return hops_[static_cast<size_t>(h & (kHops - 1))]; }
  Frame& frame(int64_t k) { return frames_[static_cast<size_t>(k & (kFrames - 1))]; }
  const Hop* voicedNear(int64_t h);  // h から extend_ hop 以内で、最も近い声の hop
  // x の時刻 centre のまわりを、長さ（周期の ratio 倍）の窓で切り出して buf_ に入れる。戻り値は入れた長さ
  int window(const std::vector<float>& x, double centre, double f0, double ratio, bool blackman, bool unitPower);
  void dcCorrection(std::vector<float>& s, double f0, int n) ;
  void smooth(const std::vector<float>& in, double width, int n, std::vector<float>& out);
  void envelope(const std::vector<float>& x, double centre, double f0, float stretch, std::vector<float>& out);
  void centroid(double centre, double f0, bool add);
  void groupDelay(double centre, double f0);                  // D4C の前半 → delay_
  void aperiodicity(double f0, float stretch, Frame& out);    // D4C の後半
  void foldedCepstrum(const std::vector<float>& logAmp, std::vector<float>& out);
  // 2 つのケプストラムを混ぜて、最小位相のスペクトルの実部 re と虚部 im にする。turn は位相の傾き（時刻のずらし）
  void minimumPhase(const std::vector<float>& a, const std::vector<float>& b, float mix, float turn, float gain,
                    std::vector<float>& re, std::vector<float>& im);
  void addPulse(double t, double period);
  float randn();

  double sr_ = 48000;
  int channels_ = 1, latency_ = 0, step_ = 2, extend_ = 6, need_ = 0;
  int n_ = 0, nd_ = 0;  // FFT の長さ（輪郭・合成用と、ざらつき用）
  size_t mask_ = 0;
  std::unique_ptr<Fft> fft_, fftD_;
  std::vector<std::vector<float>> in_, out_;
  std::vector<float> mid_;
  std::vector<Hop> hops_;
  std::vector<Frame> frames_;
  // 作業用
  std::vector<float> buf_, win_, pow_, tmp_, centroid_, delay_, nuttall_, guard_, logSpec_, logNoise_, noise_, dcRemover_;
  std::vector<float> re_, im_, srcRe_, srcIm_, noiseRe_, noiseIm_;
  std::vector<double> cum_, coarse_;
  std::vector<Cplx> spec_, spec2_, noiseSpec_;
  uint32_t rng_[4]{};
  int64_t hopCount_ = 0, nextFrame_ = 0;
  int stage_ = 0;  // nextFrame_ の測定の段階（0 = 輪郭、1 = 群遅延、2 = ざらつき）
  double next_ = 0.0;
};

} // namespace skulpit
