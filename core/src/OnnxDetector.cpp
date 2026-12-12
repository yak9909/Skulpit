#include "skulpit/OnnxDetector.h"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>
#include <vector>

#include "skulpit/PitchPath.h"

namespace skulpit {

namespace {
constexpr double kModelSr = 16000.0;
constexpr int kModelHop = 256;
constexpr int kLeftFrames = 11;
constexpr int kRightFrames = 10;
constexpr int kBatch = 4;  // 1 回の推論で確定させるフレーム数（推論の回数を 1/4 にする）
constexpr int kWindowFrames = kLeftFrames + kBatch + kRightFrames;
constexpr int kWindow16 = kWindowFrames * kModelHop;
constexpr int kPhases = 512;  // 再標本化の表の細かさ
constexpr double kFrameCenter16 = 0.0;  // フレーム k の中心 = k*256 + これ（onnx_step_alignment で確かめた値）
constexpr float kFmin = 46.875f, kFmax = 2093.75f;
constexpr double kHighHz = 3000.0;  // これより上の電力の割合で、サ行などを見分ける
constexpr double kCutoffHz = 7000.0;
constexpr int kZeroCrossings = 8;
} // namespace

struct OnnxDetector::Impl {
  // ONNX Runtime
  std::optional<Ort::Env> env;
  std::optional<Ort::Session> session;
  Ort::MemoryInfo mem = Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault);
  std::vector<float> audio16, high16, ring16, pitchOut, confOut, logitsOut;
  float hb0 = 0, hb1 = 0, hb2 = 0, ha1 = 0, ha2 = 0;  // 高域だけを通すフィルタ
  PitchPath path;
  std::vector<double> pitchOutD, confOutD;  // モデルの出力が double の場合
  bool pitchD = false, confD = false;
  int w16 = 0;  // ring16 の次に書く位置（= 最も古い標本）
  float fmin = kFmin, fmax = kFmax;
  std::optional<Ort::Value> inAudio, inFmin, inFmax, outPitch, outConf, outLogits;
  int outFrames = 0;

  // 再標本化（入力 → 16 kHz）
  double sr = 48000, ratio = 3.0, fcn = 0.0;
  int half = 0;
  std::vector<float> ring;  // 入力の履歴（2 の冪）
  int64_t inCount = 0;      // これまでに入った入力の数
  int64_t out16 = 0;        // これまでに作った 16 kHz の数
  int newSinceRun = 0;
  int latency = 0;

  // 結果（中心の時刻は入力のサンプル単位）
  struct Result { double t; float f0; float conf; };
  std::array<Result, 16> results{};
  int nResults = 0;

  std::vector<float> table;  // (kPhases+1) * (2*half)

  static double kernel(double d, double fcn, int half) {
    if (std::abs(d) >= half) return 0.0;
    const double x = 2.0 * fcn * d;
    const double s = std::abs(x) < 1e-9 ? 1.0 : std::sin(std::numbers::pi * x) / (std::numbers::pi * x);
    const double w = 0.42 + 0.5 * std::cos(std::numbers::pi * d / half) + 0.08 * std::cos(2.0 * std::numbers::pi * d / half);
    return 2.0 * fcn * s * w;
  }

  void buildTable() {
    const int taps = 2 * half;
    table.assign(static_cast<size_t>(kPhases + 1) * taps, 0.f);
    for (int ph = 0; ph <= kPhases; ++ph) {
      const double frac = static_cast<double>(ph) / kPhases;
      for (int j = 0; j < taps; ++j)  // i = c - half + 1 + j、d = frac + half - 1 - j
        table[static_cast<size_t>(ph) * taps + j] = static_cast<float>(kernel(frac + half - 1 - j, fcn, half));
    }
  }

  float sample16(int64_t k) const {
    const double t = k * ratio;
    const int64_t c = static_cast<int64_t>(std::floor(t));
    const double fracPos = (t - static_cast<double>(c)) * kPhases;
    const int ph = static_cast<int>(fracPos);
    const float w = static_cast<float>(fracPos - ph);
    const int taps = 2 * half;
    const float* t0 = &table[static_cast<size_t>(ph) * taps];
    const float* t1 = t0 + taps;
    const int64_t mask = static_cast<int64_t>(ring.size()) - 1;
    float acc = 0.f;
    int64_t i = c - half + 1;
    for (int j = 0; j < taps; ++j, ++i) {
      if (i < 0) continue;
      acc += ring[static_cast<size_t>(i & mask)] * (t0[j] + w * (t1[j] - t0[j]));
    }
    return acc;
  }

  void runModel() {
    const char* inNames[] = {"audio", "fmin", "fmax"};
    const char* outNames[] = {"pitch", "confidence", "logits"};
    // 環状バッファを時刻順に並べ直してモデルへ渡す
    for (int i = 0; i < kWindow16; ++i) audio16[i] = ring16[(w16 + i) % kWindow16];
    float z1 = 0.f, z2 = 0.f;
    for (int i = 0; i < kWindow16; ++i) {
      const float x = audio16[i], y = hb0 * x + z1;
      z1 = hb1 * x - ha1 * y + z2;
      z2 = hb2 * x - ha2 * y;
      high16[i] = y;
    }
    const OrtValue* inPtrs[] = {*inAudio, *inFmin, *inFmax};
    OrtValue* outPtrs[] = {*outPitch, *outConf, *outLogits};
    Ort::ThrowOnError(Ort::GetApi().Run(*session, nullptr, inNames, inPtrs, 3, outNames, 3, outPtrs));

    const int64_t start16 = out16 - kWindow16;
    for (int k = kLeftFrames; k < kLeftFrames + kBatch; ++k) {
      double e = 1e-10, h = 1e-10;
      for (int i = (k - 1) * kModelHop; i < (k + 1) * kModelHop; ++i) {
        e += audio16[i] * audio16[i] / (2.0 * kModelHop);
        h += high16[i] * high16[i] / (2.0 * kModelHop);
      }
      const float c = confD ? static_cast<float>(confOutD[k]) : confOut[k];
      Result r;
      r.t = (static_cast<double>(start16) + (k - PitchPath::kLatency) * kModelHop + kFrameCenter16) * ratio;
      r.f0 = path.push(&logitsOut[static_cast<size_t>(k) * PitchPath::kBins], std::clamp(c, 0.f, 1.f),
                       static_cast<float>(10.0 * std::log10(e)), static_cast<float>(h / e));
      r.conf = r.f0 > 0.f ? 1.f : 0.f;  // 声かどうかは道筋を選ぶときに決めてある
      if (nResults == static_cast<int>(results.size())) {
        std::copy(results.begin() + 1, results.end(), results.begin());
        --nResults;
      }
      results[nResults++] = r;
    }
  }
};

OnnxDetector::OnnxDetector() : impl_(std::make_unique<Impl>()) {}
OnnxDetector::~OnnxDetector() = default;
OnnxDetector::OnnxDetector(OnnxDetector&&) noexcept = default;
OnnxDetector& OnnxDetector::operator=(OnnxDetector&&) noexcept = default;

bool OnnxDetector::load(const std::filesystem::path& model) {
  try {
    if (!impl_->env) impl_->env.emplace(ORT_LOGGING_LEVEL_WARNING, "skulpit");
    Ort::SessionOptions so;
    so.SetIntraOpNumThreads(1);
    so.SetInterOpNumThreads(1);
    so.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
    so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    impl_->session.emplace(*impl_->env, model.c_str(), so);
    return true;
  } catch (const Ort::Exception&) {
    impl_->session.reset();
    return false;
  }
}

bool OnnxDetector::loaded() const { return impl_->session.has_value(); }

void OnnxDetector::prepare(double sr) {
  Impl& m = *impl_;
  m.sr = sr;
  m.ratio = sr / kModelSr;
  m.fcn = kCutoffHz / sr;
  m.half = static_cast<int>(std::ceil(kZeroCrossings / (2.0 * m.fcn)));
  size_t n = 1;
  while (n < static_cast<size_t>(4 * m.half + 4 * kHop + 64)) n <<= 1;
  m.ring.assign(n, 0.f);
  m.audio16.assign(kWindow16, 0.f);
  m.high16.assign(kWindow16, 0.f);
  m.ring16.assign(kWindow16, 0.f);
  const double w = std::tan(std::numbers::pi * kHighHz / kModelSr), q = std::numbers::sqrt2, g = 1.0 / (1.0 + q * w + w * w);
  m.hb0 = m.hb2 = static_cast<float>(g);
  m.hb1 = static_cast<float>(-2.0 * g);
  m.ha1 = static_cast<float>(2.0 * (w * w - 1.0) * g);
  m.ha2 = static_cast<float>((1.0 - q * w + w * w) * g);

  // 遅れ：最新の結果の中心が、問い合わせる時刻より必ず新しくなる長さ（kHop の倍数に切り上げ）
  const double need = m.half + m.ratio +
      (kBatch * kModelHop - 1 + kWindow16 - ((kLeftFrames + kBatch - 1 - PitchPath::kLatency) * kModelHop + kFrameCenter16)) * m.ratio;
  m.buildTable();
  m.latency = static_cast<int>(std::ceil(need / kHop)) * kHop;

  if (m.session) {
    const std::array<int64_t, 2> shape = {1, kWindow16};
    m.inAudio.emplace(Ort::Value::CreateTensor<float>(m.mem, m.audio16.data(), m.audio16.size(), shape.data(), 2));
    m.inFmin.emplace(Ort::Value::CreateTensor<float>(m.mem, &m.fmin, 1, nullptr, 0));
    m.inFmax.emplace(Ort::Value::CreateTensor<float>(m.mem, &m.fmax, 1, nullptr, 0));
    // 出力の長さを一度だけ確かめ、その長さのバッファを用意する
    const char* inNames[] = {"audio", "fmin", "fmax"};
    const char* outNames[] = {"pitch", "confidence", "logits"};
    Ort::Value ins[] = {Ort::Value::CreateTensor<float>(m.mem, m.audio16.data(), m.audio16.size(), shape.data(), 2),
                        Ort::Value::CreateTensor<float>(m.mem, &m.fmin, 1, nullptr, 0),
                        Ort::Value::CreateTensor<float>(m.mem, &m.fmax, 1, nullptr, 0)};
    auto outs = m.session->Run(Ort::RunOptions{nullptr}, inNames, ins, 3, outNames, 3);
    auto oshape = outs[0].GetTensorTypeAndShapeInfo().GetShape();
    m.outFrames = static_cast<int>(oshape.back());
    auto bind = [&](const Ort::Value& probe, bool& isD, std::vector<float>& f, std::vector<double>& d,
                    std::optional<Ort::Value>& dst) {
      auto info = probe.GetTensorTypeAndShapeInfo();
      auto sh = info.GetShape();
      isD = info.GetElementType() == ONNX_TENSOR_ELEMENT_DATA_TYPE_DOUBLE;
      if (isD) {
        d.assign(m.outFrames, 0.0);
        dst.emplace(Ort::Value::CreateTensor<double>(m.mem, d.data(), d.size(), sh.data(), sh.size()));
      } else {
        f.assign(m.outFrames, 0.f);
        dst.emplace(Ort::Value::CreateTensor<float>(m.mem, f.data(), f.size(), sh.data(), sh.size()));
      }
    };
    bind(outs[0], m.pitchD, m.pitchOut, m.pitchOutD, m.outPitch);
    bind(outs[1], m.confD, m.confOut, m.confOutD, m.outConf);
    auto lshape = outs[2].GetTensorTypeAndShapeInfo().GetShape();
    if (m.outFrames < kLeftFrames + kBatch || lshape.back() != PitchPath::kBins) { m.session.reset(); reset(); return; }
    m.logitsOut.assign(static_cast<size_t>(m.outFrames) * PitchPath::kBins, 0.f);
    m.outLogits.emplace(Ort::Value::CreateTensor<float>(m.mem, m.logitsOut.data(), m.logitsOut.size(), lshape.data(), lshape.size()));
    m.runModel();  // 内部の作業領域を先に確保させる
  }
  reset();
}

void OnnxDetector::reset() {
  Impl& m = *impl_;
  std::fill(m.ring.begin(), m.ring.end(), 0.f);
  std::fill(m.audio16.begin(), m.audio16.end(), 0.f);
  std::fill(m.ring16.begin(), m.ring16.end(), 0.f);
  m.w16 = 0;
  m.inCount = 0;
  m.out16 = 0;
  m.newSinceRun = 0;
  m.nResults = 0;
  m.path.reset();
}

int OnnxDetector::latencySamples() const { return impl_->latency; }

void OnnxDetector::push(const float* hop, PitchCandidate* out, int maxCandidates, int& count,
                        float& aperiodicity) {
  Impl& m = *impl_;
  count = 0;
  aperiodicity = 1.f;
  if (!m.session) return;
  const int64_t mask = static_cast<int64_t>(m.ring.size()) - 1;
  for (int i = 0; i < kHop; ++i) m.ring[static_cast<size_t>((m.inCount + i) & mask)] = hop[i];
  m.inCount += kHop;

  // 作れるだけ 16 kHz の標本を作る
  while (static_cast<double>(m.out16) * m.ratio + m.half < static_cast<double>(m.inCount)) {
    m.ring16[m.w16] = m.sample16(m.out16);
    m.w16 = (m.w16 + 1) % kWindow16;
    ++m.out16;
    if (++m.newSinceRun == kBatch * kModelHop) {
      m.newSinceRun = 0;
      m.runModel();
    }
  }

  // 問い合わせる時刻（latency だけ前の hop の中心）で、結果を線形補間する
  const double tq = static_cast<double>(m.inCount) - kHop / 2.0 - m.latency;
  if (m.nResults == 0 || maxCandidates <= 0) return;
  const Impl::Result* a = nullptr;
  const Impl::Result* b = nullptr;
  for (int i = 0; i < m.nResults; ++i) {
    if (m.results[i].t <= tq) a = &m.results[i];
    if (m.results[i].t >= tq && !b) b = &m.results[i];
  }
  Impl::Result r;
  if (a && b && b->t > a->t) {
    const double w = (tq - a->t) / (b->t - a->t);
    // 4 半音を超える動きは、つながず近いほうの値を使う
    const bool bothVoiced = a->f0 > 0.f && b->f0 > 0.f && std::abs(std::log2(b->f0 / a->f0)) <= 4.0 / 12.0;
    r.f0 = bothVoiced ? static_cast<float>(a->f0 * std::pow(b->f0 / a->f0, w))
                      : (w < 0.5 ? a->f0 : b->f0);
    r.conf = r.f0 > 0.f ? 1.f : 0.f;
  } else {
    r = b ? *b : *a;
  }
  out[0] = {r.f0, r.conf};
  count = 1;
  aperiodicity = 1.f - r.conf;
}

} // namespace skulpit
