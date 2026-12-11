#include "skulpit/Engine.h"

#include <algorithm>
#include <cmath>

namespace skulpit {

namespace {
constexpr int kRing = 64;  // hops_ の長さ（2 * (N - hop) / hop より長いこと）
float dbToGain(float db) { return std::pow(10.f, db / 20.f); }
} // namespace

void Engine::prepare(double sr, int /*maxBlock*/, int numChannels, const std::filesystem::path& modelPath) {
  sr_ = sr;
  numCh_ = std::clamp(numChannels, 1, 2);
  // FFT の長さ：48 kHz で 2048、サンプルレートに比例させて 2 の冪に丸める
  fftSize_ = 1;
  while (fftSize_ < static_cast<int>(2048.0 * sr / 48000.0 * 0.75)) fftSize_ <<= 1;
  fftSize_ = std::max(fftSize_, 1024);

  useOnnx_ = !modelPath.empty() && onnx_.load(modelPath);
  yin_.prepare(sr);
  if (useOnnx_) {
    onnx_.prepare(sr);
    detLatency_ = onnx_.latencySamples();
  } else {
    const double d = (yin_.frameLength() / 2.0 - kHop / 2.0) / kHop;
    detLatency_ = std::max(0, static_cast<int>(std::lround(d))) * kHop;
  }
  const int lookahead = static_cast<int>(std::ceil(0.06 * sr / kHop));
  tracker_.prepare(lookahead, 5);
  pitchLatency_ = detLatency_ + lookahead * kHop;
  target_.prepare(sr, kHop);

  // 分離とシフトは FFT の長さの 1/4 刻み（4 倍の重なり）で動かす
  stftHop_ = fftSize_ / 4;
  subHops_ = stftHop_ / kHop;
  sep_.prepare(sr, fftSize_, stftHop_, numCh_);
  shift_.resize(numCh_);
  blend_.resize(numCh_);
  for (int c = 0; c < numCh_; ++c) {
    shift_[c].prepare(sr, fftSize_, stftHop_);
    blend_[c].prepare(sr, kHop);
  }
  // 分離の解析フレームの中心を、検出したフレームの中心に合わせる遅れ
  alignDelay_ = pitchLatency_ + kHop / 2 - fftSize_ / 2;
  stageDelay_ = fftSize_ - stftHop_;  // シフトの遅れ（声以外もこの分だけ遅らせる）
  latency_ = stftHop_ + alignDelay_ + 2 * stageDelay_;

  const int B = stftHop_;
  inFifo_.assign(numCh_, std::vector<float>(B, 0.f));
  outFifo_.assign(numCh_, std::vector<float>(B, 0.f));
  mono_.assign(B, 0.f);
  monoAligned_.assign(B, 0.f);
  yinHist_.assign(yin_.frameLength(), 0.f);
  aligned_.assign(numCh_, std::vector<float>(B, 0.f));
  voice_.assign(numCh_, std::vector<float>(B, 0.f));
  resid_.assign(numCh_, std::vector<float>(B, 0.f));
  shifted_.assign(numCh_, std::vector<float>(B, 0.f));
  alignDelay_d_.resize(numCh_);
  residDelay_d_.resize(numCh_);
  for (int c = 0; c < numCh_; ++c) {
    alignDelay_d_[c].init(alignDelay_);
    residDelay_d_[c].init(stageDelay_);
  }
  monoDelay_.init(alignDelay_);
  hops_.assign(kRing, HopInfo{});
  reset();
}

void Engine::reset() {
  if (useOnnx_) onnx_.reset();
  tracker_.reset();
  target_.reset();
  sep_.reset();
  for (auto& s : shift_) s.reset();
  for (auto& b : blend_) b.reset();
  for (auto& d : alignDelay_d_) d.clear();
  for (auto& d : residDelay_d_) d.clear();
  monoDelay_.clear();
  for (auto& f : inFifo_) std::fill(f.begin(), f.end(), 0.f);
  for (auto& f : outFifo_) std::fill(f.begin(), f.end(), 0.f);
  std::fill(yinHist_.begin(), yinHist_.end(), 0.f);
  std::fill(hops_.begin(), hops_.end(), HopInfo{});
  fifoPos_ = 0;
  hopCount_ = 0;
  lastFrame_ = {};
  lastTarget_ = 0.f;
  lastPf_ = {};
}

void Engine::process(float* const* channels, int numChannels, int numSamples) {
  const int nc = std::min(numChannels, numCh_);
  for (int i = 0; i < numSamples; ++i) {
    for (int c = 0; c < numCh_; ++c) {
      const float x = channels[std::min(c, nc - 1)][i];
      inFifo_[c][fifoPos_] = x;
      if (c < nc) channels[c][i] = outFifo_[c][fifoPos_];
    }
    if (++fifoPos_ == stftHop_) {
      fifoPos_ = 0;
      processBlock();
    }
  }
}

PitchFrame Engine::detectHop(const float* mono) {
  PitchCandidate cand[5];
  int n = 0;
  float aper = 1.f;
  if (useOnnx_) {
    onnx_.push(mono, cand, 5, n, aper);
  } else {
    std::copy(yinHist_.begin() + kHop, yinHist_.end(), yinHist_.begin());
    std::copy(mono, mono + kHop, yinHist_.end() - kHop);
    yin_.analyze(yinHist_.data(), cand, 5, n, aper);
  }
  return tracker_.push(cand, n, aper);
}

void Engine::processBlock() {
  const Params& p = params_;
  const int B = stftHop_;
  // L/R を混ぜる
  for (int i = 0; i < B; ++i) {
    float s = 0.f;
    for (int c = 0; c < numCh_; ++c) s += inFifo_[c][i];
    mono_[i] = s / static_cast<float>(numCh_);
  }

  // 1. 検出・追跡・目標（kHop ごと。目標は検出したフレームの時刻 j で計算する）
  int64_t j = -1;
  for (int r = 0; r < subHops_; ++r) {
    const PitchFrame pf = detectHop(mono_.data() + r * kHop);
    j = hopCount_ - pitchLatency_ / kHop;
    if (j >= 0) {
      HopInfo h;
      h.srcHz = pf.f0Hz;
      h.voiced = pf.voicedProb;
      h.targetHz = target_.next(pf.f0Hz, p);
      h.ratio = (h.targetHz > 0.f && pf.f0Hz > 0.f) ? h.targetHz / pf.f0Hz : 1.f;
      hops_[static_cast<size_t>(j % kRing)] = h;
      lastFrame_ = pf;
      lastTarget_ = h.targetHz;
    }
    lastPf_ = pf;
    ++hopCount_;
  }
  const int S = stageDelay_ / kHop;
  auto hopAt = [&](int64_t k) { return k >= 0 && k > j - kRing ? hops_[static_cast<size_t>(k % kRing)] : HopInfo{}; };
  const HopInfo hs = hopAt(j - S);  // シフトの解析フレームの時刻

  // 2. 分離（検出のフレームと中心をそろえる）
  for (int i = 0; i < B; ++i) monoAligned_[i] = monoDelay_.push(mono_[i], alignDelay_);
  sep_.analyze(monoAligned_.data(), lastPf_, p.voiceStrength);

  const float formantRatio = std::exp2(p.formantShiftSemis / 12.f) * std::pow(hs.ratio, p.formantFollow);
  const float gv = dbToGain(p.voiceGainDb), gr = dbToGain(p.residualGainDb);
  for (int c = 0; c < numCh_; ++c) {
    for (int i = 0; i < B; ++i) aligned_[c][i] = alignDelay_d_[c].push(inFifo_[c][i], alignDelay_);
    sep_.apply(c, aligned_[c].data(), voice_[c].data(), resid_[c].data());
    // 3. 声を動かす
    shift_[c].process(voice_[c].data(), hs.ratio, p.formantMode, formantRatio, hs.srcHz, shifted_[c].data());
    // 4. 声以外を、シフトの遅れに合わせて遅らせ、出力の時刻の周期になじませて戻す
    for (int i = 0; i < B; ++i) resid_[c][i] = residDelay_d_[c].push(resid_[c][i], stageDelay_);
    for (int r = 0; r < subHops_; ++r) {
      const HopInfo hb = hopAt(j - 2 * S - (subHops_ - 1) + r);
      float* seg = resid_[c].data() + r * kHop;
      blend_[c].process(seg, hb.targetHz, hb.voiced, p.noiseSync, seg);
    }
    for (int i = 0; i < B; ++i) outFifo_[c][i] = gv * shifted_[c][i] + gr * resid_[c][i];
  }
}

} // namespace skulpit
