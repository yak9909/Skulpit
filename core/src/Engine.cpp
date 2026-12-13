#include "skulpit/Engine.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace skulpit {

namespace {
float dbToGain(float db) { return std::pow(10.f, db / 20.f); }
constexpr float kMaxRise = 2.f;  // 動かした音の電力の上限（元の音の 2 倍 = +3 dB）
constexpr float kMaxPeakRise = 2.f;  // 動かした音の山の高さの上限（元の音の 2 倍 = +6 dB）
constexpr float kCeiling = 0.891f;    // 出力の上限（-1 dBFS）
constexpr int kVoteHops = 6;           // 多数決の範囲（前後それぞれ約 16 ms）
constexpr int kEdgeHops = 24;          // 声の端を探す長さ（約 64 ms）
constexpr float kEdgeMismatch = 0.8f, kEdgeMismatchMax = 0.6f;  // 「声として扱う強さ」との積（と、その上限）。低域の周期の食い違いがこれ未満なら、声が続いている
constexpr float kEdgeFloor = 0.0063f;  // 声の低域の大きさの目安より 22 dB 以上小さければ、声とみなさない
constexpr float kHissShare = 0.5f;     // 3 kHz より上の割合がこれを超えたら、高域はサ行などとみなして動かさない
constexpr float kHissMismatch = 0.65f, kHissStrength = 0.5f;  // 強さ 0.5 のときの値と、強さによる動き。 高域の大きさの動きに、声の周期がこれ以上合わなければサ行などの雑音
constexpr float kHissFloor = 1e-6f;    // これ（-60 dBFS）より小さい雑音は、サ行とみなさない
constexpr double kSplitHz = 3000.0;    // 低域だけ動かすときの境目
constexpr int kWarmLatencies = 2;       // 方式を替えるとき、新しいほうを裏で動かす長さ（シフトの遅れの何倍か）
} // namespace

void Engine::Biquad::design(double hz, double sr, bool high) {
  const double w = std::tan(std::numbers::pi * hz / sr), q = std::numbers::sqrt2, g = 1.0 / (1.0 + q * w + w * w);
  b0 = b2 = static_cast<float>(high ? g : w * w * g);
  b1 = (high ? -2.f : 2.f) * b0;
  a1 = static_cast<float>(2.0 * (w * w - 1.0) * g);
  a2 = static_cast<float>((1.0 - q * w + w * w) * g);
}

const Engine::HopInfo& Engine::hopAt(int64_t k) const {
  const int64_t newest = hopCount_ - 1 - pitchLatency_ / kHop;
  if (k < 0 || k > newest || k <= newest - kRing) return empty_;
  return hops_[static_cast<size_t>(k % kRing)];
}

void Engine::prepare(double sr, int maxBlock, int numChannels, const std::filesystem::path& modelPath) {
  sr_ = sr;
  numCh_ = std::clamp(numChannels, 1, 2);
  useOnnx_ = profile_.model && !modelPath.empty() && onnx_.load(modelPath);
  yin_.prepare(sr);
  refiner_.prepare(sr);
  // YIN は、モデルが無いときと、推論が途中で失敗したときに使う
  const double d = (yin_.frameLength() / 2.0 - kHop / 2.0) / kHop;
  const int lookahead = static_cast<int>(std::ceil(profile_.yinLookSec * sr / kHop));
  tracker_.prepare(lookahead, 5);
  detLatency_ = (std::max(0, static_cast<int>(std::lround(d))) + lookahead) * kHop;
  yinDelay_ = 0;
  if (useOnnx_) {
    onnx_.setProfile(profile_);
    onnx_.prepare(sr);
    useOnnx_ = onnx_.loaded();
  }
  if (useOnnx_) {
    yinDelay_ = std::max(0, onnx_.latencySamples() - detLatency_);
    detLatency_ = onnx_.latencySamples();
  }
  yinDelay_d_.init(yinDelay_);
  smoother_.prepare(profile_.smootherLook, profile_.maxGap, profile_.minVoiced);
  pitchLatency_ = detLatency_ + smoother_.latencyFrames() * kHop;
  useLive_ = profile_.liveSec > 0.0;
  if (useLive_) {
    live_.prepare(sr);
    pitchLatency_ = std::max(1, static_cast<int>(std::lround(profile_.liveSec * sr / kHop))) * kHop;
  }
  lowHop_.assign(kHop, 0.f);
  target_.prepare(sr, kHop);

  // 遅れは、使える方式の中で最も長いものにそろえる。方式を切り替えても遅れは変わらない
  shiftLatency_ = static_cast<int>(std::ceil(profile_.shiftSec * sr / kHop)) * kHop;
  if (profile_.stretch) {
    stretch_.prepare(sr, numCh_);
    shiftLatency_ = std::max(shiftLatency_, stretch_.latencySamples());
  }
  if (profile_.world) shiftLatency_ = std::max(shiftLatency_, WorldShifter::minLatency(sr));
  for (auto& s : psola_) {
    s.prepare(sr, numCh_, shiftLatency_, profile_.anchorSec);
    s.setMemo(&psolaMemo_);
  }
  if (profile_.world) {
    std::array<const WorldShifter*, kVoices> earlier{};
    for (size_t v = 0; v < world_.size(); ++v) {
      world_[v].prepare(sr, numCh_, shiftLatency_);
      world_[v].setDonors(earlier.data(), static_cast<int>(v));  // 先に処理する声の測定を使い回す
      earlier[v] = &world_[v];
    }
  }
  shiftLatency_ = psola_[0].latencySamples();
  for (auto& b : voiceOut_) b.assign(kHop, 0.f);
  // シフトには、F0 が分かっている時刻の音を、その時刻の比率と一緒に入れる
  firHalf_ = static_cast<int>(std::lround(sr * 1.5e-3));
  fir_.resize(2 * firHalf_ + 1);
  double firSum = 0;
  for (int i = -firHalf_; i <= firHalf_; ++i) {
    const double x = 2.0 * kSplitHz / sr * i * std::numbers::pi;
    const double h = (i == 0 ? 1.0 : std::sin(x) / x) * (0.5 + 0.5 * std::cos(std::numbers::pi * i / (firHalf_ + 1)));
    fir_[i + firHalf_] = static_cast<float>(h);
    firSum += h;
  }
  for (float& h : fir_) h = static_cast<float>(h / firSum);
  latency_ = kHop + pitchLatency_ + shiftLatency_ + firHalf_;

  inFifo_.assign(numCh_, std::vector<float>(kHop, 0.f));
  outFifo_.assign(numCh_, std::vector<float>(kHop, 0.f));
  delayed_.assign(numCh_, std::vector<float>(kHop, 0.f));
  shifted_.assign(numCh_, std::vector<float>(kHop, 0.f));
  shiftedNext_ = shifted_;
  mono_.assign(kHop, 0.f);
  yinHist_.assign(yin_.frameLength(), 0.f);
  size_t ring = 1;
  while (ring < static_cast<size_t>(std::max(pitchLatency_, detLatency_) + refiner_.frameLength() + 4 * kHop)) ring <<= 1;
  monoRing_.assign(ring, 0.f);
  lowRing_.assign(ring, 0.f);
  envRing_.assign(ring, 0.f);
  power_.assign(ring / kHop, HopPower{});
  lowA_.design(1000.0, sr, false);
  lowB_.design(1000.0, sr, false);
  highF_.design(3000.0, sr, true);
  envLow_.design(1000.0, sr, false);
  envHigh_.design(60.0, sr, true);
  size_t mix = 1;
  while (mix < fir_.size()) mix <<= 1;
  mixDry_.assign(numCh_, std::vector<float>(mix, 0.f));
  mixDiff_.assign(numCh_, std::vector<float>(mix, 0.f));
  gateRing_.assign(mix, 0.f);
  lowGateRing_.assign(mix, 0.f);
  restRing_.assign(mix, 1.f);
  refineFrame_.assign(refiner_.frameLength(), 0.f);
  audioDelay_d_.resize(numCh_);
  dryDelay_d_.resize(numCh_);
  for (int c = 0; c < numCh_; ++c) {
    audioDelay_d_[c].init(pitchLatency_);
    dryDelay_d_[c].init(shiftLatency_);
  }
  hops_.assign(kRing, HopInfo{});
  gateStep_ = static_cast<float>(1.0 / (0.010 * sr));  // 10 ms で切り替える
  powCoef_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.010 * sr)));  // 大きさを測る時定数 10 ms
  peakRelease_ = static_cast<float>(std::exp(-1.0 / (0.030 * sr)));
  ceilRelease_ = static_cast<float>(std::exp(-1.0 / (0.200 * sr)));
  limitRelease_ = static_cast<float>(1.0 - std::exp(-1.0 / (0.050 * sr)));
  (void)maxBlock;
  reset();
}

void Engine::reset() {
  detectorStale_ = false;
  if (useOnnx_) {
    if (onnx_.waits()) onnx_.reset();
    else detectorStale_ = !onnx_.tryReset();
  }
  yinDelay_d_.clear();
  ceil_ = livePeak_ = 0.f;
  limit_ = 1.f;
  tracker_.reset();
  smoother_.reset();
  if (useLive_) live_.reset();
  target_.reset();
  // 使う方式だけを消す（ほかの方式は動かしておらず、切り替えるときに shiftHop が消す）。16 ボイス分を全部消すと重いため
  mode_ = wantedMode();
  resetShifter(mode_);
  warmHops_ = 0;
  modeFade_ = 0.f;
  for (auto& d : audioDelay_d_) d.clear();
  for (auto& d : dryDelay_d_) d.clear();
  for (auto& f : inFifo_) std::fill(f.begin(), f.end(), 0.f);
  for (auto& f : outFifo_) std::fill(f.begin(), f.end(), 0.f);
  std::fill(yinHist_.begin(), yinHist_.end(), 0.f);
  std::fill(monoRing_.begin(), monoRing_.end(), 0.f);
  std::fill(hops_.begin(), hops_.end(), HopInfo{});
  std::fill(lowRing_.begin(), lowRing_.end(), 0.f);
  std::fill(power_.begin(), power_.end(), HopPower{});
  std::fill(envRing_.begin(), envRing_.end(), 0.f);
  for (auto* f : {&lowA_, &lowB_, &highF_, &envLow_, &envHigh_}) f->clear();
  lastLowOnly_ = false;
  for (auto& m : mixDry_) std::fill(m.begin(), m.end(), 0.f);
  for (auto& m : mixDiff_) std::fill(m.begin(), m.end(), 0.f);
  std::fill(gateRing_.begin(), gateRing_.end(), 0.f);
  std::fill(lowGateRing_.begin(), lowGateRing_.end(), 0.f);
  std::fill(restRing_.begin(), restRing_.end(), 1.f);
  restGain_ = 1.f;
  voiceGain_ = -1.f;
  voiceLevel_.fill(0.f);
  idle_ = 1 << 30;
  mixPos_ = 0;
  lowPeak_ = edgeHz_ = lowGate_ = 0.f;
  edgeRun_ = 0;
  monoCount_ = 0;
  fifoPos_ = 0;
  hopCount_ = 0;
  eventHead_ = eventTail_ = 0;
  gate_ = 0.f;
  heldRatio_ = 1.f;
  heldHz_ = 0.f;
  dryPow_ = shiftPow_ = dryPeak_ = shiftPeak_ = 0.f;
  lastFrame_ = {};
  lastTarget_ = 0.f;
}

void Engine::applyEvent(const NoteEvent& e) {
  switch (e.type) {
    case NoteEvent::Type::On: target_.noteOn(e.note); break;
    case NoteEvent::Type::Off: target_.noteOff(e.note); break;
    case NoteEvent::Type::AllOff: target_.allNotesOff(); break;
    case NoteEvent::Type::Bend: target_.pitchBend(std::clamp(e.value, -1.f, 1.f)); break;
  }
}

void Engine::addEvent(int sampleOffset, const NoteEvent& e) {
  // いっぱいなら、いちばん古いものを早めに適用して空ける（捨てるとノートが鳴りっぱなしになる）
  if (eventTail_ - eventHead_ == kEvents) applyEvent(events_[static_cast<size_t>(eventHead_++ % kEvents)].event);
  events_[static_cast<size_t>(eventTail_++ % kEvents)] = {hopCount_ * kHop + fifoPos_ + sampleOffset, e};
}

void Engine::process(float* const* channels, int numChannels, int numSamples) {
  if (numChannels <= 0 || !channels) return;
  const int nc = std::min(numChannels, numCh_);
  for (int i = 0; i < numSamples; ++i) {
    // 入力と出力は同じ場所なので、全チャンネルを読み終えてから書く
    for (int c = 0; c < numCh_; ++c) {
      const float x = channels[std::min(c, nc - 1)][i];
      inFifo_[c][fifoPos_] = std::isfinite(x) ? x : 0.f;
    }
    for (int c = 0; c < nc; ++c) channels[c][i] = outFifo_[c][fifoPos_];
    for (int c = numCh_; c < numChannels; ++c) channels[c][i] = 0.f;
    if (++fifoPos_ == kHop) {
      fifoPos_ = 0;
      processHop();
    }
  }
}

// 声の端を、低域の周期がはっきりしている間だけ延ばす。サ行が重なる所は lowOnly にする。
PitchFrame Engine::extendEdge(PitchFrame pf, int64_t j, bool& lowOnly) {
  lowOnly = false;
  if (j < 4) return pf;
  const size_t mask = power_.size() - 1;
  HopPower w;
  for (int64_t k = j - 3; k <= std::min(j + 3, hopCount_ - 1); ++k) {
    const HopPower& q = power_[static_cast<size_t>(k) & mask];
    w.all += q.all; w.low += q.low; w.high += q.high;
  }
  // フレームの中心に合わせる。遅れが短くて先の音がまだ無いときは、届いている所まで前にずらす
  const int64_t start = std::min<int64_t>(j * kHop + kHop / 2 - refiner_.frameLength() / 2, monoCount_ - refiner_.frameLength());
  // ring の、フレームの中心に合わせた所を、hz の近くの周期で調べる
  auto periodic = [&](const std::vector<float>& ring, float hz, float& miss) {
    for (int k = 0; k < refiner_.frameLength(); ++k)
      refineFrame_[k] = ring[static_cast<size_t>(start + k) & (ring.size() - 1)];
    return refiner_.refine(refineFrame_.data(), hz, &miss);
  };
  const bool high = w.high > kHissShare * w.all;
  lowPeak_ = std::max(w.low, lowPeak_ * static_cast<float>(std::pow(10.0, -0.8 * kHop / sr_)));  // 8 dB/秒で下がる
  if (pf.f0Hz > 0.f) {
    if (high && start >= 0) {
      // 高域が主でも、声の倍音なら声の周期で大きさが揺れる。揺れなければサ行などの雑音
      float miss = 1.f;
      periodic(envRing_, pf.f0Hz, miss);
      lowOnly = smoother_.lastBridged() || miss > kHissMismatch + kHissStrength * (params_.voiceStrength - 0.5f);
    }
    edgeHz_ = pf.f0Hz;
    edgeRun_ = 0;
    return pf;
  }
  const bool loud = w.low > kEdgeFloor * lowPeak_ && w.low > 1e-6f;
  const float ahead = smoother_.upcomingF0(kEdgeHops);
  if (loud && start >= 0 && (ahead > 0.f || (edgeHz_ > 0.f && edgeRun_ < kEdgeHops))) {
    float best = std::min(kEdgeMismatch * params_.voiceStrength, kEdgeMismatchMax), hz = 0.f;
    auto tryHz = [&](float coarse) {
      float miss = 1.f;
      const float f = periodic(lowRing_, coarse, miss);
      if (miss < best) { best = miss; hz = f; }
    };
    if (edgeHz_ > 0.f && edgeRun_ < kEdgeHops) tryHz(edgeHz_);
    if (ahead > 0.f) tryHz(ahead);
    if (hz > 0.f) {
      edgeHz_ = hz;
      ++edgeRun_;
      lowOnly = high;
      return PitchFrame{hz, 1.f, 1.f - best};
    }
  }
  edgeHz_ = 0.f;
  return pf;
}

ShiftMode Engine::wantedMode() const {
  const ShiftMode m = params_.shiftMode;
  if ((m == ShiftMode::Stretch && !profile_.stretch) || (m == ShiftMode::World && !profile_.world)) return ShiftMode::Psola;
  return m;
}

void Engine::resetShifter(ShiftMode mode) {
  switch (mode) {
    case ShiftMode::Stretch:
      stretch_.reset();
      for (size_t v = 1; v < psola_.size(); ++v) psola_[v].reset();
      psolaMemo_.clear();
      break;
    case ShiftMode::Psola:
      for (auto& s : psola_) s.reset();
      psolaMemo_.clear();
      break;
    case ShiftMode::World: for (auto& s : world_) s.reset(); break;
  }
}

// 声の数が変わるときは 10 ms でなめらかに移し、大きさは 1/√(声の数) でそろえる。
// 声の区間の頭では、全体の切り替え（gate_）がなめらかにするので、すぐに目標の音量にする
void Engine::mixGains(int64_t jo) {
  const int turn = shiftLatency_ % kHop, ramp = static_cast<int>(1.f / gateStep_) + 1;
  std::array<float, kVoices> to{};
  bool any = false;
  auto aim = [&](int64_t frame) {
    const HopInfo& h = hopAt(frame);
    const auto n = std::count_if(h.ratio.begin(), h.ratio.end(), [](float r) { return r > 0.f; });
    any = h.voiced;
    const float level = n > 1 ? 1.f / std::sqrt(static_cast<float>(n)) : 1.f;
    for (size_t v = 0; v < to.size(); ++v) to[v] = h.ratio[v] > 0.f ? level : 0.f;
  };
  aim(jo - 1);
  for (int i = 0; i < kHop; ++i) {
    if (i == turn) aim(jo);
    if (any) {
      for (size_t v = 0; v < to.size(); ++v)
        voiceLevel_[v] = idle_ >= ramp ? to[v] : voiceLevel_[v] + std::clamp(to[v] - voiceLevel_[v], -gateStep_, gateStep_);
      idle_ = 0;
    } else if (idle_ < ramp) {
      ++idle_;
    }
    for (size_t v = 0; v < to.size(); ++v) voiceMix_[v][static_cast<size_t>(i)] = voiceLevel_[v];
  }
}

void Engine::runShifter(ShiftMode mode, float* const* out, const HopInfo& now) {
  const float* in[2] = {delayed_[0].data(), delayed_[numCh_ - 1].data()};
  float* part[2] = {voiceOut_[0].data(), voiceOut_[numCh_ - 1].data()};
  ShiftControl k;
  k.formantFollow = params_.formantMode == FormantMode::None ? 1.f : params_.formantFollow;
  k.formantSemis = params_.formantShiftSemis;
  for (int c = 0; c < numCh_; ++c) std::fill(out[c], out[c] + kHop, 0.f);
  for (size_t v = 0; v < static_cast<size_t>(kVoices); ++v) {
    // 鳴らしていない声にも音は渡しておく（途中から鳴らすとき、直前の音が要るため）
    k.voiced = now.voiced && now.ratio[v] > 0.f;
    k.ratio = k.voiced ? now.ratio[v] : 1.f;
    k.f0Hz = now.srcHz;
    if (mode == ShiftMode::Stretch && v == 0) {
      // 声の切れ目では直前の比率を保ち、余韻が元の高さに戻らないようにする
      k.voiced = now.voiced;
      k.ratio = heldRatio_;
      k.f0Hz = heldHz_;
      stretch_.process(in, part, k);
    } else if (mode == ShiftMode::World) {
      world_[v].process(in, part, k);
    } else {
      psola_[v].process(in, part, k);
    }
    const auto& level = voiceMix_[v];
    if (std::all_of(level.begin(), level.end(), [](float g) { return g == 0.f; })) continue;
    for (int c = 0; c < numCh_; ++c)
      for (int i = 0; i < kHop; ++i) out[c][i] += level[static_cast<size_t>(i)] * part[c][i];
  }
}

// 選ばれた方式だけを動かす。途中で方式が変わったら、新しいほうに遅れの分の音がたまるまで裏で動かし、
// それから 10 ms で移る（声が途切れないように）
void Engine::shiftHop(const HopInfo& now, int64_t jo) {
  mixGains(jo);
  float* out[2] = {shifted_[0].data(), shifted_[numCh_ - 1].data()};
  const ShiftMode wanted = wantedMode();
  if (hopCount_ == 1 && wanted != mode_) {  // 最初の音の前なら、そのまま替える
    mode_ = wanted;
    resetShifter(mode_);
  }
  runShifter(mode_, out, now);
  if (modeFade_ <= 0.f && wanted != (warmHops_ > 0 ? nextMode_ : mode_)) {
    warmHops_ = 0;
    if (wanted != mode_) {
      nextMode_ = wanted;
      resetShifter(nextMode_);
      warmHops_ = 1;
    }
  }
  if (warmHops_ == 0) return;
  float* next[2] = {shiftedNext_[0].data(), shiftedNext_[numCh_ - 1].data()};
  runShifter(nextMode_, next, now);
  if (++warmHops_ <= kWarmLatencies * shiftLatency_ / kHop) return;
  for (int i = 0; i < kHop; ++i) {
    modeFade_ = std::min(1.f, modeFade_ + gateStep_);
    for (int c = 0; c < numCh_; ++c) shifted_[c][i] += modeFade_ * (shiftedNext_[c][i] - shifted_[c][i]);
  }
  if (modeFade_ >= 1.f) {
    mode_ = nextMode_;
    warmHops_ = 0;
    modeFade_ = 0.f;
  }
}

void Engine::processHop() {
  const Params& p = params_;
  HopPower pw;
  for (int i = 0; i < kHop; ++i) {
    float s = 0.f;
    for (int c = 0; c < numCh_; ++c) s += inFifo_[c][i];
    mono_[i] = s / static_cast<float>(numCh_);
    const float lo = lowB_.push(lowA_.push(mono_[i])), hi = highF_.push(mono_[i]);
    lowHop_[i] = lo;
    pw.all += mono_[i] * mono_[i];
    pw.low += lo * lo;
    pw.high += hi * hi;
    envRing_[static_cast<size_t>(monoCount_) & (envRing_.size() - 1)] = envHigh_.push(envLow_.push(std::abs(hi)));
    lowRing_[static_cast<size_t>(monoCount_) & (lowRing_.size() - 1)] = lo;
    monoRing_[static_cast<size_t>(monoCount_++) & (monoRing_.size() - 1)] = mono_[i];
  }
  power_[static_cast<size_t>(hopCount_) & (power_.size() - 1)] = pw;

  // 1. 検出（AI → 測り直し、または YIN → 追跡）
  PitchFrame raw{};
  PitchCandidate cand[5];
  int n = 0;
  float aper = 1.f;
  // YIN 用の履歴は、いつでも切り替えられるよう続けておく
  std::copy(yinHist_.begin() + kHop, yinHist_.end(), yinHist_.begin());
  for (int i = 0; i < kHop; ++i) yinHist_[yinHist_.size() - kHop + i] = yinDelay_d_.push(mono_[i], yinDelay_);
  if (useOnnx_) onnx_.setVoicing(p.voiceStrength);
  if (useOnnx_ && detectorStale_) detectorStale_ = !onnx_.tryReset();
  if (useOnnx_ && !detectorStale_) {
    onnx_.push(mono_.data(), cand, 1, n, aper);
    if (onnx_.failed()) useOnnx_ = false;
  }
  if (useOnnx_) {
    raw.confidence = 1.f - aper;
    raw.voicedProb = raw.confidence;
    raw.f0Hz = n > 0 ? cand[0].f0Hz : 0.f;
    if (raw.f0Hz > 0.f) {
      // 検出したフレーム（detLatency 前の hop）の中心に合わせた音で、近くだけを細かく測り直す
      const int64_t center = monoCount_ - detLatency_ - kHop / 2;
      const int64_t start = std::min<int64_t>(center - refiner_.frameLength() / 2, monoCount_ - refiner_.frameLength());
      if (start >= 0) {
        for (int k = 0; k < refiner_.frameLength(); ++k)
          refineFrame_[k] = monoRing_[static_cast<size_t>(start + k) & (monoRing_.size() - 1)];
        raw.f0Hz = refiner_.refine(refineFrame_.data(), raw.f0Hz);
      }
    }
  } else {
    n = 0;
    yin_.analyze(yinHist_.data(), cand, 5, n, aper);
    raw = tracker_.push(cand, n, aper);
    raw.confidence = raw.f0Hz > 0.f ? std::max(raw.voicedProb, raw.confidence) : 0.f;
  }
  PitchFrame pf;
  if (useLive_) {
    // 声の低域の大きさが目安よりずっと小さければ、声を探さない
    livePeak_ = std::max(pw.low, livePeak_ * static_cast<float>(std::pow(10.0, -0.8 * kHop / sr_)));
    const bool told = raw.confidence >= 0.5f && raw.f0Hz > 0.f;  // AI が（少し前の音を）声と言っている
    const bool loud = pw.low > 1e-6f / 7.f && pw.low > (told ? 0.25f : 1.f) * kEdgeFloor * livePeak_;
    const int age = detLatency_ / kHop;
    const bool hiss = pw.high > 2.f * pw.low;
    pf = live_.push(lowHop_.data(), loud && (told || !hiss), hopCount_ >= age && !detectorStale_, told ? raw.f0Hz : 0.f, age, p.voiceStrength);
  } else {
    pf = smoother_.push(raw);
  }

  // 2. 目標（hop j の時刻で計算する）
  const int64_t j = hopCount_ - pitchLatency_ / kHop;
  ++hopCount_;
  if (j >= 0) {
    HopInfo h;
    pf = extendEdge(pf, j, h.lowOnly);
    while (eventHead_ < eventTail_) {  // この hop の中心までに起きた出来事
      const TimedEvent& t = events_[static_cast<size_t>(eventHead_ % kEvents)];
      if (t.time > j * kHop + kHop / 2) break;
      applyEvent(t.event);
      ++eventHead_;
    }
    h.srcHz = pf.f0Hz;
    std::array<float, kVoices> targets;
    target_.next(pf.f0Hz, p, targets);
    for (size_t v = 0; v < targets.size(); ++v) {
      if (pf.f0Hz <= 0.f || targets[v] <= 0.f) continue;
      h.ratio[v] = targets[v] / pf.f0Hz;
      if (!h.voiced) h.targetHz = targets[v];
      h.voiced = true;  // 目標が 1 つも無い（Bypass）声は、元の音のまま通す
    }
    HopPower w;
    for (int64_t k = std::max<int64_t>(0, j - 3); k <= std::min(j + 3, hopCount_ - 1); ++k) {
      const HopPower& q = power_[static_cast<size_t>(k) & (power_.size() - 1)];
      w.all += q.all; w.high += q.high;
    }
    h.hiss = w.high > kHissShare * w.all && w.all > kHissFloor * 7 * kHop;
    hops_[static_cast<size_t>(j % kRing)] = h;
    lastFrame_ = pf;
    lastLowOnly_ = h.lowOnly;
    lastTarget_ = h.targetHz;
  }

  // 3. 全帯域をシフト
  const HopInfo& hs = hopAt(j);
  if (hs.voiced) {
    if (hs.ratio[0] > 0.f) heldRatio_ = hs.ratio[0];
    heldHz_ = hs.srcHz;
  }
  for (int c = 0; c < numCh_; ++c)
    for (int i = 0; i < kHop; ++i) delayed_[c][i] = audioDelay_d_[c].push(inFifo_[c][i], pitchLatency_);
  const int64_t jo = j - shiftLatency_ / kHop;
  shiftHop(hs, jo);

  // 4. 有声の度合いで、シフトした音と元の音（シフトの遅れに合わせたもの）を切り替える。
  //    いま出る音の時刻は、シフトに入れた音からシフトの遅れだけ前。
  //    遅れは kHop の倍数とは限らないので、最初の turn サンプルはもう 1 つ前のフレームに当たる
  const int turn = shiftLatency_ % kHop;
  // gate_ は全帯域、lowGate_ は低域の切り替え。サ行に声が重なる所では低域だけを動かす
  float gateTarget = 0.f, lowTarget = 0.f, restTarget = 1.f;
  const float rest = dbToGain(p.residualGainDb), hiss = dbToGain(p.sibilanceGainDb);
  auto aim = [&](int64_t frame) {
    // 低域だけにするかは、前後の有声フレームの多数決で決める（細かい切り替わりを防ぐ）
    int lowVotes = 0, votes = 0;
    for (int64_t k = frame - kVoteHops; k <= frame + kVoteHops; ++k) {
      const HopInfo& h = hopAt(k);
      votes += h.srcHz > 0.f;
      lowVotes += h.srcHz > 0.f && h.lowOnly;
    }
    const bool full = 2 * lowVotes <= votes;
    const HopInfo& h = hopAt(frame);
    gateTarget = h.voiced && full ? 1.f : 0.f;
    lowTarget = h.voiced ? 1.f : 0.f;
    int hissVotes = 0;
    for (int64_t k = frame - 2; k <= frame + 2; ++k) hissVotes += hopAt(k).hiss;
    restTarget = h.srcHz > 0.f && full ? 1.f : hissVotes >= 3 ? rest * hiss : rest;  // 目標が無くてそのまま通す声は、声以外に数えない
  };
  aim(jo - 1);
  {
    const HopInfo& h = hopAt(jo);
    HistoryPoint q{h.srcHz, h.targetHz, h.voiced, h.lowOnly};
    size_t n = 0;
    bool first = true;
    for (float ratio : h.ratio) {
      if (ratio <= 0.f) continue;
      if (!first) q.more[n++] = ratio * h.srcHz;
      first = false;
    }
    history_->push(q);
  }
  const size_t mask = gateRing_.size() - 1;
  const float gvTo = dbToGain(p.voiceGainDb), gvFrom = voiceGain_ < 0.f ? gvTo : voiceGain_;
  voiceGain_ = gvTo;
  for (int i = 0; i < kHop; ++i) {
    if (i == turn) aim(jo);
    const float gv = gvFrom + (gvTo - gvFrom) * static_cast<float>(i + 1) / kHop;
    restGain_ += std::clamp(restTarget - restGain_, -gateStep_, gateStep_);
    gate_ += std::clamp(gateTarget - gate_, -gateStep_, gateStep_);
    lowGate_ += std::clamp(lowTarget - lowGate_, -gateStep_, gateStep_);
    float dry[2] = {0.f, 0.f}, pd = 0.f, ps = 0.f, kd = 0.f, ks = 0.f;
    for (int c = 0; c < numCh_; ++c) {
      dry[c] = dryDelay_d_[c].push(delayed_[c][i], shiftLatency_);
      pd += dry[c] * dry[c];
      ps += shifted_[c][i] * shifted_[c][i];
      kd = std::max(kd, std::abs(dry[c]));
      ks = std::max(ks, std::abs(shifted_[c][i]));
    }
    // 動かした音が、その瞬間の元の音より大きく膨らまないよう、電力と山の高さに上限をかける（L/R 共通）
    dryPow_ += powCoef_ * (pd - dryPow_);
    shiftPow_ += powCoef_ * (ps - shiftPow_);
    dryPeak_ = std::max(kd, dryPeak_ * peakRelease_);
    shiftPeak_ = std::max(ks, shiftPeak_ * peakRelease_);
    float cap = shiftPow_ > kMaxRise * dryPow_ ? std::sqrt(kMaxRise * dryPow_ / shiftPow_) : 1.f;
    if (cap * shiftPeak_ > kMaxPeakRise * dryPeak_) cap = kMaxPeakRise * dryPeak_ / shiftPeak_;
    const size_t w = mixPos_ & mask, r = (mixPos_ - static_cast<size_t>(firHalf_)) & mask;  // r：フィルタの中心の時刻
    gateRing_[w] = gate_;
    lowGateRing_[w] = lowGate_;
    restRing_[w] = restGain_;
    const float g = gateRing_[r], extra = lowGateRing_[r] - g;
    const float boost = std::max(1.f, restRing_[r]);  // 動かさない音を大きくした分
    float y[2] = {0.f, 0.f}, peak = 0.f;
    for (int c = 0; c < numCh_; ++c) {
      const float d = restGain_ * dry[c];
      mixDry_[c][w] = d;
      mixDiff_[c][w] = gv * cap * shifted_[c][i] - d;
      y[c] = mixDry_[c][r] + g * mixDiff_[c][r];
      ceil_ = std::max(ceil_, std::abs(mixDry_[c][r]) / boost);
      if (std::abs(extra) > 1e-4f) {
        float low = 0.f;
        for (size_t k = 0; k < fir_.size(); ++k) low += fir_[k] * mixDiff_[c][(mixPos_ - k) & mask];
        y[c] += extra * low;
      }
      peak = std::max(peak, std::abs(y[c]));
    }
    // 上限は -1 dBFS か、元の音の山の高さの大きいほう。元の音そのものは決して変えない
    const float top = std::max(kCeiling, ceil_);
    limit_ += limitRelease_ * (1.f - limit_);
    if (limit_ * peak > top) limit_ = top / peak;
    const float lim = p.limiter && (g + std::abs(extra) > 1e-4f || boost > 1.f) ? limit_ : 1.f;
    for (int c = 0; c < numCh_; ++c) outFifo_[c][i] = lim * y[c];
    ceil_ *= ceilRelease_;
    ++mixPos_;
  }
}

} // namespace skulpit
