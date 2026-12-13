#include "skulpit/OnnxDetector.h"

#include <onnxruntime_cxx_api.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <cmath>
#include <numbers>
#include <optional>
#include <semaphore>
#include <stdexcept>
#include <thread>
#include <vector>

#include "skulpit/OnnxRuntime.h"
#include "skulpit/PitchPath.h"

namespace skulpit {

namespace {
constexpr double kModelSr = 16000.0;
constexpr int kModelHop = 256;
constexpr int kPhases = 512;  // 再標本化の表の細かさ
constexpr double kFrameCenter16 = 0.0;  // フレーム k の中心 = k*256 + これ（onnx_step_alignment で確かめた値）
constexpr float kFmin = 46.875f, kFmax = 2093.75f;
constexpr double kHighHz = 3000.0;  // これより上の電力の割合で、サ行などを見分ける
constexpr double kCutoffHz = 7000.0;
constexpr int kZeroCrossings = 8;
constexpr double kQuiet = 1e-7;  // 窓全体の平均の電力がこれ（-70 dBFS）未満なら、推論しない
constexpr int64_t kRing16 = 1 << 16;   // 16 kHz の音の置き場（約 4 秒）
constexpr int64_t kResults = 256;      // 結果の置き場
} // namespace

struct OnnxDetector::Impl {
  // 先読みの長さ（prepare で決まる）
  LatencyProfile profile;
  int left = 11;             // 確定させるフレームより前のフレーム数
  int batch = 8;             // 1 回の推論で確定させるフレーム数
  int window16 = 0;          // 1 回の推論に渡す 16 kHz の標本数
  int64_t run16 = 0;         // 1 回の推論ごとに進む標本数
  // 窓の終わりから見た、確定した最後の結果の時刻（標本数。負）
  double lastResult16() const { return (left + batch - 1 - path.latencyFrames()) * kModelHop + kFrameCenter16 - window16; }

  // ONNX Runtime
  std::optional<Ort::Env> env;
  std::optional<Ort::Session> session;
  std::optional<Ort::MemoryInfo> mem;  // DLL を読んだ後に作る
  std::filesystem::path modelPath;     // 読み込み済みのモデル
  int loads = 0;
  std::atomic<int> runs{0};
  std::vector<float> audio16, high16, ring16, pitchOut, confOut, logitsOut;
  float hb0 = 0, hb1 = 0, hb2 = 0, ha1 = 0, ha2 = 0;  // 高域だけを通すフィルタ
  PitchPath path;
  std::vector<double> pitchOutD, confOutD;  // モデルの出力が double の場合
  bool pitchD = false, confD = false;
  float fmin = kFmin, fmax = kFmax;
  std::optional<Ort::Value> inAudio, inFmin, inFmax, outPitch, outConf, outLogits;
  int outFrames = 0;

  // 再標本化（入力 → 16 kHz）
  double sr = 48000, ratio = 3.0, fcn = 0.0;
  int half = 0;
  std::vector<float> ring;  // 入力の履歴（2 の冪）
  int64_t inCount = 0;      // これまでに入った入力の数
  int64_t out16 = 0;        // これまでに作った 16 kHz の数
  int latency = 0;

  // 結果（中心の時刻は入力のサンプル単位）
  struct Result { double t; float f0; float conf; };
  std::array<Result, 32> results{};  // 音声スレッドが使う、最近の結果
  int nResults = 0;

  // 音声スレッド → 推論スレッド：ring16 と requested。推論スレッド → 音声スレッド：queue と queued、done
  std::atomic<int64_t> requested{0};  // 頼んだ推論の回数。n 回目は、標本 n * run16 までの窓を使う
  std::atomic<int64_t> done{0};       // 終わった推論の回数
  std::array<Result, kResults> queue{};
  std::atomic<int64_t> queued{0};
  int64_t taken = 0;
  std::atomic<bool> failed{false}, failNext{false}, quit{false};
  std::atomic<float> voicing{0.5f};
  std::atomic<bool> wait{true};  // 画面側のスレッドから変えられる
  bool background = false;       // 推論スレッドの優先度を下げる（裏で仕上がりを作る用）
  std::counting_semaphore<> wake{0};
  std::thread worker;

  ~Impl() { stopWorker(); }

  void startWorker() {
    quit = false;
    worker = std::thread([this] { work(); });
  }
  void stopWorker() {
    if (!worker.joinable()) return;
    quit = true;
    wake.release();
    worker.join();
  }
  void work() {
    setupWorkerThread(background);
    for (;;) {
      wake.acquire();
      if (quit) return;
      for (int64_t n = done.load(); n < requested.load(std::memory_order_acquire) && !quit;) {
        ++n;
        // 大きく遅れて、窓の音が上書きされていたら飛ばす
        const bool lost = requested.load(std::memory_order_acquire) * run16 - (n * run16 - window16) > kRing16 - 2 * run16;
        if (!failed && !lost) {
          try {
            if (failNext) throw std::runtime_error("simulated");
            runModel(n * run16);
          } catch (...) {
            failed = true;
          }
        }
        done.store(n, std::memory_order_release);
        done.notify_one();
      }
    }
  }
  void waitFor(int64_t n) {
    for (int64_t d = done.load(std::memory_order_acquire); d < n; d = done.load(std::memory_order_acquire)) done.wait(d);
  }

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

  // 標本 end16 までの窓で推論し、結果を queue に入れる
  // warmUp：無音でも推論する
  void runModel(int64_t end16, bool warmUp = false) {
    const char* inNames[] = {"audio", "fmin", "fmax"};
    const char* outNames[] = {"pitch", "confidence", "logits"};
    const int64_t start16 = end16 - window16;
    for (int i = 0; i < window16; ++i) audio16[i] = start16 + i < 0 ? 0.f : ring16[static_cast<size_t>((start16 + i) & (kRing16 - 1))];
    float z1 = 0.f, z2 = 0.f;
    for (int i = 0; i < window16; ++i) {
      const float x = audio16[i], y = hb0 * x + z1;
      z1 = hb1 * x - ha1 * y + z2;
      z2 = hb2 * x - ha2 * y;
      high16[i] = y;
    }
    double power = 0.0;
    for (float v : audio16) power += static_cast<double>(v) * v;
    const bool quiet = !warmUp && power < kQuiet * window16;
    if (quiet) {
      // 声が無いのは明らかなので、「声でない」結果だけを作って時刻を進める
      std::fill(logitsOut.begin(), logitsOut.end(), 0.f);
    } else {
      const OrtValue* inPtrs[] = {*inAudio, *inFmin, *inFmax};
      OrtValue* outPtrs[] = {*outPitch, *outConf, *outLogits};
      ++runs;
      Ort::ThrowOnError(Ort::GetApi().Run(*session, nullptr, inNames, inPtrs, 3, outNames, 3, outPtrs));
    }

    path.setVoicing(voicing.load(std::memory_order_relaxed));
    for (int k = left; k < left + batch; ++k) {
      double e = 1e-10, h = 1e-10;
      for (int i = (k - 1) * kModelHop; i < (k + 1) * kModelHop; ++i) {
        e += audio16[i] * audio16[i] / (2.0 * kModelHop);
        h += high16[i] * high16[i] / (2.0 * kModelHop);
      }
      const float c = quiet ? 0.f : confD ? static_cast<float>(confOutD[k]) : confOut[k];
      Result r;
      r.t = (static_cast<double>(start16) + (k - path.latencyFrames()) * kModelHop + kFrameCenter16) * ratio;
      r.f0 = path.push(&logitsOut[static_cast<size_t>(k) * PitchPath::kBins], std::clamp(c, 0.f, 1.f),
                       static_cast<float>(10.0 * std::log10(e)), static_cast<float>(h / e));
      r.conf = r.f0 > 0.f ? 1.f : 0.f;  // 声かどうかは道筋を選ぶときに決めてある
      const int64_t q = queued.load(std::memory_order_relaxed);
      queue[static_cast<size_t>(q % kResults)] = r;
      queued.store(q + 1, std::memory_order_release);
    }
  }

  // 届いた結果を results に移す（音声スレッド）
  void collect() {
    const int64_t q = queued.load(std::memory_order_acquire);
    for (taken = std::max(taken, q - static_cast<int64_t>(results.size())); taken < q; ++taken) {
      if (nResults == static_cast<int>(results.size())) {
        std::copy(results.begin() + 1, results.end(), results.begin());
        --nResults;
      }
      results[nResults++] = queue[static_cast<size_t>(taken % kResults)];
    }
  }
};

OnnxDetector::OnnxDetector() : impl_(std::make_unique<Impl>()) {}
OnnxDetector::~OnnxDetector() = default;
OnnxDetector::OnnxDetector(OnnxDetector&&) noexcept = default;
OnnxDetector& OnnxDetector::operator=(OnnxDetector&&) noexcept = default;

bool OnnxDetector::load(const std::filesystem::path& model) {
  if (impl_->session && impl_->modelPath == model) return true;
  impl_->stopWorker();
  impl_->session.reset();
  if (!initOnnxRuntime(moduleFolder() / "onnxruntime.dll")) return false;
  try {
    if (!impl_->mem) impl_->mem.emplace(Ort::MemoryInfo::CreateCpu(OrtArenaAllocator, OrtMemTypeDefault));
    if (!impl_->env) impl_->env.emplace(ORT_LOGGING_LEVEL_WARNING, "skulpit");
    Ort::SessionOptions so;
    so.SetIntraOpNumThreads(1);
    so.SetInterOpNumThreads(1);
    so.SetExecutionMode(ExecutionMode::ORT_SEQUENTIAL);
    so.SetGraphOptimizationLevel(GraphOptimizationLevel::ORT_ENABLE_ALL);
    so.AddConfigEntry("session.set_denormal_as_zero", "1");
    impl_->session.emplace(*impl_->env, model.c_str(), so);
    impl_->modelPath = model;
    ++impl_->loads;
    return true;
  } catch (const Ort::Exception&) {
    impl_->session.reset();
    return false;
  }
}

void OnnxDetector::setVoicing(float strength) { impl_->voicing = strength; }
void OnnxDetector::setBackground(bool on) { impl_->background = on; }
bool OnnxDetector::waits() const { return impl_->wait; }
int OnnxDetector::runCount() const { return impl_->runs; }
int OnnxDetector::loadCount() const { return impl_->loads; }
bool OnnxDetector::loaded() const { return impl_->session.has_value(); }

void OnnxDetector::setProfile(const LatencyProfile& p) { impl_->profile = p; }

void OnnxDetector::prepare(double sr) {
  Impl& m = *impl_;
  m.stopWorker();
  m.failed = m.failNext = false;
  m.sr = sr;
  m.batch = std::max(1, m.profile.batch);
  m.left = std::max(1, m.profile.left);
  m.window16 = (m.left + m.batch + std::max(0, m.profile.right)) * kModelHop;
  m.run16 = static_cast<int64_t>(m.batch) * kModelHop;
  m.path.setLook(std::clamp(m.profile.look, 0, PitchPath::kLook), m.profile.widen);
  m.ratio = sr / kModelSr;
  m.fcn = kCutoffHz / sr;
  m.half = static_cast<int>(std::ceil(kZeroCrossings / (2.0 * m.fcn)));
  size_t n = 1;
  while (n < static_cast<size_t>(4 * m.half + 4 * kHop + 64)) n <<= 1;
  m.ring.assign(n, 0.f);
  m.audio16.assign(m.window16, 0.f);
  m.high16.assign(m.window16, 0.f);
  m.ring16.assign(kRing16, 0.f);
  const double w = std::tan(std::numbers::pi * kHighHz / kModelSr), q = std::numbers::sqrt2, g = 1.0 / (1.0 + q * w + w * w);
  m.hb0 = m.hb2 = static_cast<float>(g);
  m.hb1 = static_cast<float>(-2.0 * g);
  m.ha1 = static_cast<float>(2.0 * (w * w - 1.0) * g);
  m.ha2 = static_cast<float>((1.0 - q * w + w * w) * g);

  // 遅れ：最新の結果の中心が、問い合わせる時刻より必ず新しくなる長さ（kHop の倍数に切り上げ）
  const double need = m.half + m.ratio +
      (static_cast<double>(m.run16) - 1 - m.lastResult16()) * m.ratio;
  m.buildTable();
  m.latency = static_cast<int>(std::ceil((need + m.profile.slackSec * sr) / kHop)) * kHop;

  if (m.session) try {
    const std::array<int64_t, 2> shape = {1, m.window16};
    m.inAudio.emplace(Ort::Value::CreateTensor<float>(*m.mem, m.audio16.data(), m.audio16.size(), shape.data(), 2));
    m.inFmin.emplace(Ort::Value::CreateTensor<float>(*m.mem, &m.fmin, 1, nullptr, 0));
    m.inFmax.emplace(Ort::Value::CreateTensor<float>(*m.mem, &m.fmax, 1, nullptr, 0));
    // 出力の長さを一度だけ確かめ、その長さのバッファを用意する
    const char* inNames[] = {"audio", "fmin", "fmax"};
    const char* outNames[] = {"pitch", "confidence", "logits"};
    Ort::Value ins[] = {Ort::Value::CreateTensor<float>(*m.mem, m.audio16.data(), m.audio16.size(), shape.data(), 2),
                        Ort::Value::CreateTensor<float>(*m.mem, &m.fmin, 1, nullptr, 0),
                        Ort::Value::CreateTensor<float>(*m.mem, &m.fmax, 1, nullptr, 0)};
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
        dst.emplace(Ort::Value::CreateTensor<double>(*m.mem, d.data(), d.size(), sh.data(), sh.size()));
      } else {
        f.assign(m.outFrames, 0.f);
        dst.emplace(Ort::Value::CreateTensor<float>(*m.mem, f.data(), f.size(), sh.data(), sh.size()));
      }
    };
    bind(outs[0], m.pitchD, m.pitchOut, m.pitchOutD, m.outPitch);
    bind(outs[1], m.confD, m.confOut, m.confOutD, m.outConf);
    auto lshape = outs[2].GetTensorTypeAndShapeInfo().GetShape();
    if (m.outFrames < m.left + m.batch || lshape.back() != PitchPath::kBins) { m.session.reset(); reset(); return; }
    m.logitsOut.assign(static_cast<size_t>(m.outFrames) * PitchPath::kBins, 0.f);
    m.outLogits.emplace(Ort::Value::CreateTensor<float>(*m.mem, m.logitsOut.data(), m.logitsOut.size(), lshape.data(), lshape.size()));
    m.runModel(0, true);  // 内部の作業領域を先に確保させる
  } catch (const Ort::Exception&) {
    m.session.reset();
  }
  m.runs = 0;
  reset();
  if (m.session) m.startWorker();
}

void OnnxDetector::reset() {
  Impl& m = *impl_;
  if (m.worker.joinable()) m.waitFor(m.requested.load());  // 推論スレッドが休んでから消す
  std::fill(m.ring.begin(), m.ring.end(), 0.f);
  std::fill(m.ring16.begin(), m.ring16.end(), 0.f);
  m.inCount = 0;
  m.out16 = 0;
  m.requested = 0;
  m.done = 0;
  m.queued = 0;
  m.taken = 0;
  m.nResults = 0;
  m.path.reset();
}

bool OnnxDetector::tryReset() {
  if (impl_->done.load(std::memory_order_acquire) < impl_->requested.load(std::memory_order_relaxed)) return false;
  reset();
  return true;
}

int OnnxDetector::latencySamples() const { return impl_->latency; }
void OnnxDetector::setWait(bool wait) { impl_->wait = wait; }
bool OnnxDetector::failed() const { return impl_->failed; }
void OnnxDetector::simulateFailure() { impl_->failNext = true; }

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
    m.ring16[static_cast<size_t>(m.out16 & (kRing16 - 1))] = m.sample16(m.out16);
    ++m.out16;
    if (m.out16 % m.run16 == 0) {
      m.requested.store(m.out16 / m.run16, std::memory_order_release);
      m.wake.release();
    }
  }

  // 問い合わせる時刻（latency だけ前の hop の中心）で、結果を線形補間する
  const double tq = static_cast<double>(m.inCount) - kHop / 2.0 - m.latency;
  if (m.wait) {
    // この時刻より後の結果まで出そろう推論の回数（最後のフレームの時刻が tq 以上になる n）
    const int64_t n = static_cast<int64_t>(std::ceil((tq / m.ratio - m.lastResult16()) / m.run16));
    m.waitFor(std::min(n, m.requested.load(std::memory_order_relaxed)));
  }
  m.collect();
  if (m.failed) return;
  if (m.nResults == 0 || maxCandidates <= 0) return;
  const Impl::Result* a = nullptr;
  const Impl::Result* b = nullptr;
  for (int i = 0; i < m.nResults; ++i) {
    if (m.results[i].t <= tq) a = &m.results[i];
    if (m.results[i].t >= tq && !b) b = &m.results[i];
  }
  if (!a) return;
  Impl::Result r;
  if (a && b && b->t > a->t) {
    const double w = (tq - a->t) / (b->t - a->t);
    // 4 半音を超える動きは、つながず近いほうの値を使う
    const bool bothVoiced = a->f0 > 0.f && b->f0 > 0.f && std::abs(std::log2(b->f0 / a->f0)) <= 4.0 / 12.0;
    r.f0 = bothVoiced ? static_cast<float>(a->f0 * std::pow(b->f0 / a->f0, w))
                      : (w < 0.5 ? a->f0 : b->f0);
    r.conf = r.f0 > 0.f ? 1.f : 0.f;
  } else {
    r = *a;
  }
  out[0] = {r.f0, r.conf};
  count = 1;
  aperiodicity = 1.f - r.conf;
}

} // namespace skulpit
