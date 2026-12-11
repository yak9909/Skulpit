#include "skulpit/Engine.h"

#include <algorithm>
#include <cmath>

namespace skulpit {

namespace {
float dbToGain(float db) { return std::pow(10.f, db / 20.f); }
constexpr int kSmootherLookahead = 28;  // 約 75 ms（48 kHz）
constexpr double kShiftAlignSec = 0.056;  // 比率が当たる時刻の補正（48 kHz の engine_sine_target で 21 hop と測った値）
} // namespace

const Engine::HopInfo& Engine::hopAt(long k) const {
  const long newest = hopCount_ - 1 - pitchLatency_ / kHop;
  if (k < 0 || k > newest || k <= newest - kRing) return empty_;
  return hops_[static_cast<size_t>(k % kRing)];
}

void Engine::prepare(double sr, int maxBlock, int numChannels, const std::filesystem::path& modelPath) {
  sr_ = sr;
  numCh_ = std::clamp(numChannels, 1, 2);
  useOnnx_ = !modelPath.empty() && onnx_.load(modelPath);
  yin_.prepare(sr);
  refiner_.prepare(sr);
  int trackerLatency = 0;
  if (useOnnx_) {
    onnx_.prepare(sr);
    detLatency_ = onnx_.latencySamples();
  } else {
    const double d = (yin_.frameLength() / 2.0 - kHop / 2.0) / kHop;
    const int lookahead = static_cast<int>(std::ceil(0.06 * sr / kHop));
    tracker_.prepare(lookahead, 5);
    trackerLatency = lookahead * kHop;
    detLatency_ = std::max(0, static_cast<int>(std::lround(d))) * kHop + trackerLatency;
  }
  smoother_.prepare(kSmootherLookahead);
  pitchLatency_ = detLatency_ + smoother_.latencyFrames() * kHop;
  target_.prepare(sr, kHop);

  shifter_.prepare(sr, numCh_, kHop);
  const int shiftLatency = shifter_.latencySamples();
  // Signalsmith は入力から inputLatency 遅れた時刻の音に比率を当てる。
  // その時刻の F0 が分かっているよう、シフトに入れる音を (pitchLatency - inputLatency) だけ遅らせる。
  shiftIn_ = shifter_.inputLatencySamples();
  shiftAlign_ = std::min(static_cast<int>(std::lround(kShiftAlignSec * sr / kHop)), shiftIn_ / kHop);
  shiftOut_ = shiftLatency - shiftIn_;
  audioDelay_ = std::max(0, pitchLatency_ - shiftIn_);
  latency_ = kHop + audioDelay_ + shiftLatency;

  inFifo_.assign(numCh_, std::vector<float>(kHop, 0.f));
  outFifo_.assign(numCh_, std::vector<float>(kHop, 0.f));
  delayed_.assign(numCh_, std::vector<float>(kHop, 0.f));
  shifted_.assign(numCh_, std::vector<float>(kHop, 0.f));
  mono_.assign(kHop, 0.f);
  yinHist_.assign(yin_.frameLength(), 0.f);
  size_t ring = 1;
  while (ring < static_cast<size_t>(detLatency_ + refiner_.frameLength() + 4 * kHop)) ring <<= 1;
  monoRing_.assign(ring, 0.f);
  refineFrame_.assign(refiner_.frameLength(), 0.f);
  audioDelay_d_.resize(numCh_);
  dryDelay_d_.resize(numCh_);
  for (int c = 0; c < numCh_; ++c) {
    audioDelay_d_[c].init(audioDelay_);
    dryDelay_d_[c].init(shiftLatency);
  }
  hops_.assign(kRing, HopInfo{});
  gateStep_ = static_cast<float>(1.0 / (0.010 * sr));  // 10 ms で切り替える
  (void)maxBlock;
  reset();
}

void Engine::reset() {
  if (useOnnx_) onnx_.reset();
  tracker_.reset();
  smoother_.reset();
  target_.reset();
  shifter_.reset();
  for (auto& d : audioDelay_d_) d.clear();
  for (auto& d : dryDelay_d_) d.clear();
  for (auto& f : inFifo_) std::fill(f.begin(), f.end(), 0.f);
  for (auto& f : outFifo_) std::fill(f.begin(), f.end(), 0.f);
  std::fill(yinHist_.begin(), yinHist_.end(), 0.f);
  std::fill(monoRing_.begin(), monoRing_.end(), 0.f);
  std::fill(hops_.begin(), hops_.end(), HopInfo{});
  monoCount_ = 0;
  fifoPos_ = 0;
  hopCount_ = 0;
  gate_ = 0.f;
  lastFrame_ = {};
  lastTarget_ = 0.f;
}

void Engine::process(float* const* channels, int numChannels, int numSamples) {
  if (numChannels <= 0 || !channels) return;
  const int nc = std::min(numChannels, numCh_);
  for (int i = 0; i < numSamples; ++i) {
    for (int c = 0; c < numCh_; ++c) {
      float x = channels[std::min(c, nc - 1)][i];
      if (!std::isfinite(x)) x = 0.f;
      inFifo_[c][fifoPos_] = x;
      if (c < nc) channels[c][i] = outFifo_[c][fifoPos_];
    }
    for (int c = numCh_; c < numChannels; ++c) channels[c][i] = 0.f;
    if (++fifoPos_ == kHop) {
      fifoPos_ = 0;
      processHop();
    }
  }
}

void Engine::processHop() {
  const Params& p = params_;
  for (int i = 0; i < kHop; ++i) {
    float s = 0.f;
    for (int c = 0; c < numCh_; ++c) s += inFifo_[c][i];
    mono_[i] = s / static_cast<float>(numCh_);
    monoRing_[static_cast<size_t>(monoCount_++) & (monoRing_.size() - 1)] = mono_[i];
  }

  // 1. 検出（AI → 測り直し、または YIN → 追跡）
  PitchFrame raw{};
  PitchCandidate cand[5];
  int n = 0;
  float aper = 1.f;
  if (useOnnx_) {
    onnx_.push(mono_.data(), cand, 1, n, aper);
    raw.confidence = 1.f - aper;
    raw.voicedProb = raw.confidence;
    raw.f0Hz = n > 0 ? cand[0].f0Hz : 0.f;
    if (raw.f0Hz > 0.f) {
      // 検出したフレーム（detLatency 前の hop）の中心に合わせた音で、近くだけを細かく測り直す
      const long center = monoCount_ - detLatency_ - kHop / 2;
      const long start = center - refiner_.frameLength() / 2;
      if (start >= 0) {
        for (int k = 0; k < refiner_.frameLength(); ++k)
          refineFrame_[k] = monoRing_[static_cast<size_t>(start + k) & (monoRing_.size() - 1)];
        raw.f0Hz = refiner_.refine(refineFrame_.data(), raw.f0Hz);
      }
    }
  } else {
    std::copy(yinHist_.begin() + kHop, yinHist_.end(), yinHist_.begin());
    std::copy(mono_.begin(), mono_.end(), yinHist_.end() - kHop);
    yin_.analyze(yinHist_.data(), cand, 5, n, aper);
    raw = tracker_.push(cand, n, aper);
    raw.confidence = raw.f0Hz > 0.f ? std::max(raw.voicedProb, raw.confidence) : 0.f;
  }
  const PitchFrame pf = smoother_.push(raw);

  // 2. 目標（hop j の時刻で計算する）
  const long j = hopCount_ - pitchLatency_ / kHop;
  ++hopCount_;
  if (j >= 0) {
    HopInfo h;
    h.srcHz = pf.f0Hz;
    h.voiced = pf.f0Hz > 0.f;
    h.targetHz = target_.next(pf.f0Hz, p);
    h.ratio = (h.targetHz > 0.f && pf.f0Hz > 0.f) ? h.targetHz / pf.f0Hz : 1.f;
    hops_[static_cast<size_t>(j % kRing)] = h;
    lastFrame_ = pf;
    lastTarget_ = h.targetHz;
  }

  // 3. 全帯域をシフト（シフトに入る音の時刻 = hop j - shiftIn/kHop。その時刻の比率を使う）
  const HopInfo& hs = hopAt(j - shiftIn_ / kHop + shiftAlign_);
  for (int c = 0; c < numCh_; ++c)
    for (int i = 0; i < kHop; ++i) delayed_[c][i] = audioDelay_d_[c].push(inFifo_[c][i], audioDelay_);
  float* in[2] = {delayed_[0].data(), delayed_[numCh_ - 1].data()};
  float* out[2] = {shifted_[0].data(), shifted_[numCh_ - 1].data()};
  shifter_.process(in, out, numCh_, kHop, hs.voiced ? hs.ratio : 1.f, p.formantMode != FormantMode::None,
                   p.formantShiftSemis);

  // 4. 有声の度合いで、シフトした音と元の音（シフトの遅れに合わせたもの）を切り替える
  const HopInfo& ho = hopAt(j - (shiftIn_ + shiftOut_) / kHop);
  const float gateTarget = ho.voiced ? 1.f : 0.f;
  const float gv = dbToGain(p.voiceGainDb);
  float g = gate_;
  for (int c = 0; c < numCh_; ++c) {
    g = gate_;
    for (int i = 0; i < kHop; ++i) {
      g += std::clamp(gateTarget - g, -gateStep_, gateStep_);
      const float dry = dryDelay_d_[c].push(delayed_[c][i], shifter_.latencySamples());
      outFifo_[c][i] = g * gv * shifted_[c][i] + (1.f - g) * dry;
    }
  }
  gate_ = g;
}

} // namespace skulpit
