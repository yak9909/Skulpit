// CheapTrick・D4C・合成の計算は WORLD（https://github.com/mmorise/World）による。
// Copyright (c) 2010 M. Morise. All rights reserved. 修正 BSD ライセンス（全文は THIRD_PARTY.md）
#include "skulpit/WorldShifter.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace skulpit {

namespace {
constexpr double kPi = std::numbers::pi;
constexpr double kEnvFloorHz = 71.0;     // 輪郭を測る窓の長さを決める、最も低い高さ（WORLD の既定）
constexpr double kApFloorHz = 47.0;      // 同、ざらつき用
constexpr double kQ1 = -0.15;            // 輪郭の補正の強さ（WORLD の既定）
constexpr double kBandHz = 3000.0, kBandTop = 15000.0;  // ざらつきを測る帯域の刻みと上限
constexpr double kFrameSec = 0.005;      // 測る間隔
constexpr double kExtendSec = 0.015;     // 声の端の外まで合成し続ける長さ（切り替えの間に音が欠けないように）
constexpr float kMinRatio = 0.125f, kMaxRatio = 8.f;       // 高さの比率
constexpr float kMaxTargetHz = 2500.f;                     // 合成する高さの上限（高いほど計算が増える）
constexpr float kMinStretch = 0.25f, kMaxStretch = 4.f;    // 質感の伸び縮み

int fftSize(double sr, double periods, double floorHz) {
  return 1 << (1 + static_cast<int>(std::log2(periods * sr / floorHz + 1)));
}
int frameStep(double sr) { return std::max(1, static_cast<int>(std::lround(kFrameSec * sr / kHop))); }
int extendHops(double sr) { return static_cast<int>(std::ceil(kExtendSec * sr / kHop)); }
// 時刻 t の測定に要る、t より先の音の長さ
int lookahead(double sr) {
  return std::max(static_cast<int>(std::ceil(2.25 * sr / WorldShifter::kMinHz)) + 2, (extendHops(sr) + 1) * kHop);
}
} // namespace

int WorldShifter::minLatency(double sr) {
  return fftSize(sr, 3.0, kEnvFloorHz) / 2 + lookahead(sr) + (frameStep(sr) + 5) * kHop;
}

void WorldShifter::prepare(double sr, int numChannels, int latency) {
  sr_ = sr;
  channels_ = std::clamp(numChannels, 1, 2);
  latency_ = std::max(latency, minLatency(sr));
  step_ = frameStep(sr);
  extend_ = extendHops(sr);
  need_ = lookahead(sr);
  n_ = fftSize(sr, 3.0, kEnvFloorHz);
  nd_ = fftSize(sr, 4.0, kApFloorHz);
  fft_ = std::make_unique<Fft>(n_);
  fftD_ = std::make_unique<Fft>(nd_);
  size_t ring = 1;
  while (ring < static_cast<size_t>(latency_ + 2 * n_ + 4 * need_ + 4 * kHop)) ring <<= 1;
  mask_ = ring - 1;
  in_.assign(channels_, std::vector<float>(ring, 0.f));
  out_ = in_;
  mid_.assign(ring, 0.f);
  hops_.assign(kHops, Hop{});
  const size_t half = static_cast<size_t>(n_ / 2 + 1), halfD = static_cast<size_t>(nd_ / 2 + 1), big = static_cast<size_t>(std::max(n_, nd_));
  Frame blank;
  blank.env.assign(static_cast<size_t>(channels_), std::vector<float>(half, 0.f));
  blank.periodic.assign(half, 0.f);
  blank.noise.assign(half, 0.f);
  frames_.assign(kFrames, blank);
  for (auto* v : {&buf_, &win_, &pow_, &tmp_}) v->assign(big + 8, 0.f);
  centroid_.assign(halfD, 0.f);
  delay_.assign(halfD, 0.f);
  for (auto* v : {&logSpec_, &logNoise_, &re_, &im_, &srcRe_, &srcIm_, &noiseRe_, &noiseIm_}) v->assign(half, 0.f);
  noise_.assign(n_, 0.f);
  pulse_.assign(n_, 0.f);
  cum_.assign(2 * big, 0.0);
  spec_.assign(big / 2 + 1, Cplx{});
  spec2_ = noiseSpec_ = spec_;
  const int bands = std::max(0, static_cast<int>(std::min(kBandTop, sr / 2 - kBandHz) / kBandHz));
  coarse_.assign(static_cast<size_t>(bands) + 2, 0.0);
  const int w = static_cast<int>(kBandHz * nd_ / sr) * 2 + 1;
  nuttall_.resize(w);
  for (int i = 0; i < w; ++i) {
    const double p = 2 * kPi * i / (w - 1.0);
    nuttall_[i] = static_cast<float>(0.355768 - 0.487396 * std::cos(p) + 0.144232 * std::cos(2 * p) - 0.012604 * std::cos(3 * p));
  }
  // 無音でも 0 で割らないための、ごく小さい雑音（-120 dB。WORLD の kSafeGuardD4C と同じ大きさ）
  rng_[0] = 123456789; rng_[1] = 362436069; rng_[2] = 521288629; rng_[3] = 88675123;
  guard_.resize(big + 8);
  for (float& v : guard_) v = 1e-6f * randn();
  dcRemover_.assign(n_, 0.f);
  double sum = 0;
  for (int i = 0; i < n_; ++i) sum += dcRemover_[i] = static_cast<float>(0.5 - 0.5 * std::cos(2 * kPi * (i + 1.0) / (1.0 + n_)));
  for (float& v : dcRemover_) v = static_cast<float>(v / sum);
  reset();
}

void WorldShifter::reset() {
  for (auto* v : {&in_, &out_}) for (auto& c : *v) std::fill(c.begin(), c.end(), 0.f);
  std::fill(mid_.begin(), mid_.end(), 0.f);
  std::fill(hops_.begin(), hops_.end(), Hop{});
  for (auto& f : frames_) {
    f.valid = f.keyed = false;
    f.index = -1;
    f.donor = nullptr;
  }
  rng_[0] = 123456789; rng_[1] = 362436069; rng_[2] = 521288629; rng_[3] = 88675123;
  hopCount_ = nextFrame_ = 0;
  stage_ = 0;
  next_ = 0.0;
}

float WorldShifter::randn() {
  uint32_t sum = 0;
  for (int i = 0; i < 12; ++i) {
    const uint32_t t = rng_[0] ^ (rng_[0] << 11);
    rng_[0] = rng_[1]; rng_[1] = rng_[2]; rng_[2] = rng_[3];
    rng_[3] = (rng_[3] ^ (rng_[3] >> 19)) ^ (t ^ (t >> 8));
    sum += rng_[3] >> 4;
  }
  return static_cast<float>(sum / 268435456.0 - 6.0);
}

const WorldShifter::Hop* WorldShifter::voicedNear(int64_t h) {
  for (int d = 0; d <= extend_; ++d)
    for (int64_t k : {h + d, h - d})
      if (k >= 0 && k < hopCount_ && hop(k).voiced) return &hop(k);
  return nullptr;
}

int WorldShifter::window(const std::vector<float>& x, double centre, double f0, double ratio, bool blackman, bool unitPower) {
  const int half = static_cast<int>(std::lround(ratio * sr_ / f0 / 2.0)), len = 2 * half + 1;
  const int64_t origin = std::llround(centre);
  double wx = 0, ww = 0, e = 0;
  const float turn = static_cast<float>(kPi * 2.0 / ratio / sr_ * f0);
  const float w0 = blackman ? 0.34f : 0.5f, w2 = blackman ? 0.16f : 0.f;  // Blackman：cos 2p = 2 cos² p - 1
  for (int i = 0; i < len; ++i) win_[i] = std::cos(turn * static_cast<float>(i - half));
  for (int i = 0; i < len; ++i) win_[i] = w0 + win_[i] * (0.5f + w2 * win_[i]);
  for (int i = 0; i < len; ++i) e += win_[i] * win_[i];
  const float g = unitPower ? static_cast<float>(1.0 / std::sqrt(e)) : 1.f;
  for (int i = 0; i < len; ++i) {
    win_[i] *= g;
    buf_[i] = x[static_cast<size_t>(origin + i - half) & mask_] * win_[i] + guard_[i];
    wx += buf_[i];
    ww += win_[i];
  }
  const float dc = static_cast<float>(wx / ww);
  for (int i = 0; i < len; ++i) buf_[i] -= win_[i] * dc;
  return len;
}

// 0〜F0 の、窓で欠けた成分を補う
void WorldShifter::dcCorrection(std::vector<float>& s, double f0, int n) {
  const double pos = f0 * n / sr_;
  const int count = 1 + static_cast<int>(pos);
  for (int i = 0; i < count; ++i) {
    const double q = pos - i;
    const int k = static_cast<int>(q);
    tmp_[i] = s[k] + static_cast<float>(q - k) * (s[k + 1] - s[k]);
  }
  for (int i = 0; i < count; ++i) s[i] += tmp_[i];
}

// 幅 width（Hz）の平均でならす。端は折り返す
void WorldShifter::smooth(const std::vector<float>& in, double width, int n, std::vector<float>& out) {
  const int h = n / 2, b = static_cast<int>(width * n / sr_) + 1, total = h + 2 * b + 1;
  double acc = 0;
  for (int i = 0; i < total; ++i) {
    const int k = i - b;
    acc += in[k < 0 ? -k : k > h ? 2 * h - k : k];
    cum_[i] = acc;
  }
  cum_[total] = acc;
  const double w = width * n / sr_;
  auto at = [&](double p) { const int k = static_cast<int>(p); return cum_[k] + (p - k) * (cum_[k + 1] - cum_[k]); };
  for (int i = 0; i <= h; ++i) {
    const double lo = i - 0.5 * w + b - 0.5;
    out[i] = static_cast<float>((at(lo + w) - at(lo)) / w);
  }
}

// CheapTrick：声の周期に合わせた窓で測ったスペクトルをならし、倍音の山谷を取り除いた輪郭
void WorldShifter::envelope(const std::vector<float>& x, double centre, double f0, float stretch, std::vector<float>& out) {
  f0 = std::max(f0, kEnvFloorHz);
  const int len = window(x, centre, f0, 3.0, false, true), h = n_ / 2;
  std::fill(buf_.begin() + len, buf_.begin() + n_, 0.f);
  fft_->forward(buf_.data(), spec_.data());
  for (int i = 0; i <= h; ++i) pow_[i] = std::norm(spec_[i]);
  dcCorrection(pow_, f0, n_);
  smooth(pow_, f0 * 2.0 / 3.0, n_, pow_);
  for (int i = 0; i <= h; ++i) spec_[i] = {std::log(std::max(pow_[i], 0.f) + 1e-16f), 0.f};
  fft_->inverse(spec_.data(), buf_.data());
  // ここで buf_ は対数パワーのケプストラム。ならしと補正を掛け、振幅（半分）・最小位相（2 倍に折り返し）にする
  const float step = static_cast<float>(kPi * f0 / sr_), q1 = static_cast<float>(kQ1);
  out[0] = 0.5f * buf_[0];
  for (int i = 1; i <= h; ++i) {
    const float q = step * static_cast<float>(i);
    out[i] = buf_[i] * std::sin(q) / q * ((1.f - 2.f * q1) + 2.f * q1 * std::cos(2.f * q));
  }
  out[h] *= 0.5f;
  if (stretch == 1.f) return;
  // 声の質感を動かす：対数の輪郭に戻し、周波数の方向に伸び縮みさせる
  std::copy(out.begin(), out.begin() + h + 1, buf_.begin());
  std::fill(buf_.begin() + h + 1, buf_.begin() + n_, 0.f);
  fft_->forward(buf_.data(), spec_.data());
  for (int i = 0; i <= h; ++i) {
    const float p = static_cast<float>(i) / stretch;
    const int k = std::min(static_cast<int>(p), h - 1);
    const float f = std::min(p - static_cast<float>(k), 1.f);
    // 縮めたときに元の音が無い高域は、急いで小さくする
    const float over = std::max(0.f, p - static_cast<float>(h)) * static_cast<float>(sr_ / n_);
    logSpec_[i] = spec_[k].real() + f * (spec_[k + 1].real() - spec_[k].real()) - std::min(over * 0.005f, 7.f);
  }
  foldedCepstrum(logSpec_, out);
}

void WorldShifter::foldedCepstrum(const std::vector<float>& logAmp, std::vector<float>& out) {
  const int h = n_ / 2;
  for (int i = 0; i <= h; ++i) spec_[i] = {logAmp[i], 0.f};
  fft_->inverse(spec_.data(), buf_.data());
  out[0] = buf_[0];
  for (int i = 1; i < h; ++i) out[i] = 2.f * buf_[i];
  out[h] = buf_[h];
}

void WorldShifter::centroid(double centre, double f0, bool add) {
  const int len = window(mid_, centre, f0, 4.0, true, false), h = nd_ / 2;
  double e = 1e-30;
  for (int i = 0; i < len; ++i) e += static_cast<double>(buf_[i]) * buf_[i];
  const float g = static_cast<float>(1.0 / std::sqrt(e));
  for (int i = 0; i < len; ++i) buf_[i] *= g;
  std::fill(buf_.begin() + len, buf_.begin() + nd_, 0.f);
  fftD_->forward(buf_.data(), spec_.data());
  for (int i = 0; i < len; ++i) buf_[i] *= static_cast<float>(i + 1);
  fftD_->forward(buf_.data(), spec2_.data());
  for (int i = 0; i <= h; ++i) {
    const float c = spec_[i].real() * spec2_[i].real() + spec_[i].imag() * spec2_[i].imag();
    centroid_[i] = add ? centroid_[i] + c : c;
  }
}

// D4C の前半：周期の揺れを表す群遅延を求める
void WorldShifter::groupDelay(double centre, double f0) {
  const int h = nd_ / 2;
  centroid(centre - 0.25 * sr_ / f0, f0, false);
  centroid(centre + 0.25 * sr_ / f0, f0, true);
  dcCorrection(centroid_, f0, nd_);
  const int len = window(mid_, centre, f0, 4.0, false, false);
  std::fill(buf_.begin() + len, buf_.begin() + nd_, 0.f);
  fftD_->forward(buf_.data(), spec_.data());
  for (int i = 0; i <= h; ++i) pow_[i] = std::norm(spec_[i]);
  dcCorrection(pow_, f0, nd_);
  smooth(pow_, f0, nd_, pow_);
  for (int i = 0; i <= h; ++i) delay_[i] = centroid_[i] / std::max(pow_[i], 1e-30f);
  smooth(delay_, f0 / 2.0, nd_, delay_);
  smooth(delay_, f0, nd_, tmp_);
  for (int i = 0; i <= h; ++i) delay_[i] -= tmp_[i];
}

// D4C の後半：群遅延の揺れから、帯域ごとのざらつき（周期的でない成分の割合）を測る
void WorldShifter::aperiodicity(double f0, float stretch, Frame& out) {
  const int w = static_cast<int>(nuttall_.size()), boundary = static_cast<int>(std::lround(n_ * 8.0 / w));
  const int bands = static_cast<int>(coarse_.size()) - 2;
  coarse_.front() = -60.0;
  coarse_.back() = 0.0;
  // 帯域は短い（約 10 ms 分の幅）ので、短いほうの FFT で足りる
  const int hb = n_ / 2;
  for (int b = 0; b < bands; ++b) {
    const int c = static_cast<int>(kBandHz * (b + 1) * nd_ / sr_);
    for (int j = 0; j < w; ++j) buf_[j] = delay_[c - w / 2 + j] * nuttall_[j];
    std::fill(buf_.begin() + w, buf_.begin() + n_, 0.f);
    fft_->forward(buf_.data(), spec_.data());
    for (int i = 0; i <= hb; ++i) pow_[i] = std::norm(spec_[i]);
    // 大きいほうから boundary + 1 個を除いた合計が、全体に占める割合
    const auto cut = pow_.begin() + (hb - boundary);
    std::nth_element(pow_.begin(), cut, pow_.begin() + hb + 1);
    double low = 0, top = 0;
    for (auto it = pow_.begin(); it != cut; ++it) low += *it;
    for (auto it = cut; it != pow_.begin() + hb + 1; ++it) top += *it;
    coarse_[b + 1] = std::min(0.0, 10 * std::log10((low + 1e-30) / (low + top + 1e-30)) + (f0 - 100) / 50.0);
  }
  for (int i = 0; i <= n_ / 2; ++i) {
    const double hz = std::min(i / static_cast<double>(stretch), n_ / 2.0) * sr_ / n_;
    const int b = std::min(static_cast<int>(hz / kBandHz), bands);
    const double lo = b * kBandHz, hi = b == bands ? sr_ / 2 : lo + kBandHz, f = (hz - lo) / (hi - lo);
    const float db = static_cast<float>(coarse_[b] + f * (coarse_[b + 1] - coarse_[b]));
    const float amp = std::clamp(std::exp(db * 0.1151293f), 0.001f, 0.99999f);  // dB → 振幅
    logNoise_[i] = std::log(amp);
    logSpec_[i] = 0.5f * std::log(1.f - amp * amp);
  }
  foldedCepstrum(logSpec_, out.periodic);
  foldedCepstrum(logNoise_, out.noise);
}

void WorldShifter::minimumPhase(const std::vector<float>& a1, const std::vector<float>& a2, const std::vector<float>& b1,
                                const std::vector<float>& b2, float mix, float turn, float gain, std::vector<float>& re,
                                std::vector<float>& im) {
  const int h = n_ / 2;
  for (int i = 0; i <= h; ++i) {
    const float a = a1[i] + a2[i];
    buf_[i] = a + mix * (b1[i] + b2[i] - a);
  }
  std::fill(buf_.begin() + h + 1, buf_.begin() + n_, 0.f);
  fft_->forward(buf_.data(), spec_.data());
  const float* s = reinterpret_cast<const float*>(spec_.data());
  for (int i = 0; i <= h; ++i) {
    const float g = gain * std::exp(s[2 * i]), p = s[2 * i + 1] + turn * static_cast<float>(i);
    re[i] = g * std::cos(p);
    im[i] = g * std::sin(p);
  }
}

// 時刻 t に、声の 1 周期ぶんの音（周期的な成分と雑音）を置く
void WorldShifter::addPulse(double t, double period) {
  const double pos = (t - 0.5 * kHop) / (step_ * kHop);
  const int64_t k = static_cast<int64_t>(std::floor(pos));
  const Frame *b = &frame(std::max<int64_t>(k + 1, 0)), *a = k >= 0 ? &frame(k) : b;
  const float mix = static_cast<float>(pos - static_cast<double>(k));
  if (!a->valid) a = b;
  if (!b->valid) b = a;
  if (!a->valid) return;
  const int half = n_ / 2;
  const double start = std::floor(t);
  const float turn = static_cast<float>(-2.0 * kPi * (t - start) / n_);  // 1 サンプル未満のずらし
  const int noiseLen = std::clamp(static_cast<int>(std::floor(t + period) - start), 1, n_);
  float mean = 0.f;
  for (int i = 0; i < noiseLen; ++i) mean += noise_[i] = randn();
  mean /= static_cast<float>(noiseLen);
  for (int i = 0; i < noiseLen; ++i) noise_[i] -= mean;
  std::fill(noise_.begin() + noiseLen, noise_.end(), 0.f);
  fft_->forward(noise_.data(), noiseSpec_.data());

  // 輪郭×パルスと、輪郭×雑音の割合を、それぞれ 1 回の変換で作る（ケプストラムの和は、音では掛け合わせ）。
  // L/R の輪郭が同じなら 1 回だけ作って両方に足す
  const float* ns = reinterpret_cast<const float*>(noiseSpec_.data());
  const int64_t at = static_cast<int64_t>(start);
  const int made = a->envSame && b->envSame ? 1 : channels_;
  for (int c = 0; c < made; ++c) {
    minimumPhase(a->env[c], a->periodic, b->env[c], b->periodic, mix, turn, std::sqrt(static_cast<float>(period)), srcRe_, srcIm_);
    minimumPhase(a->env[c], a->noise, b->env[c], b->noise, mix, 0.f, 1.f, noiseRe_, noiseIm_);
    const float dc = srcRe_[0];
    float* s = reinterpret_cast<float*>(spec_.data());
    for (int i = 0; i <= half; ++i) {
      s[2 * i] = srcRe_[i] + noiseRe_[i] * ns[2 * i] - noiseIm_[i] * ns[2 * i + 1];
      s[2 * i + 1] = srcIm_[i] + noiseRe_[i] * ns[2 * i + 1] + noiseIm_[i] * ns[2 * i];
    }
    fft_->inverse(spec_.data(), buf_.data());
    // パルスの直流は、長くなだらかな窓で打ち消す
    for (int j = -half; j < half; ++j) pulse_[static_cast<size_t>(j + half)] = buf_[j >= 0 ? j : j + n_] - dc * dcRemover_[j + half];
    for (int to = c; to < (made == 1 ? channels_ : c + 1); ++to) {
      auto& y = out_[to];
      for (int j = -half; j < half; ++j) y[static_cast<size_t>(at + j) & mask_] += pulse_[static_cast<size_t>(j + half)];
    }
  }
}

bool WorldShifter::sameChannels(double centre, double f0) const {
  if (channels_ < 2) return true;
  const int half = static_cast<int>(std::lround(3.0 * sr_ / std::max(f0, kEnvFloorHz) / 2.0)) + 2;
  const int64_t origin = std::llround(centre);
  for (int64_t i = origin - half; i <= origin + half; ++i)
    if (in_[0][static_cast<size_t>(i) & mask_] != in_[1][static_cast<size_t>(i) & mask_]) return false;
  return true;
}

void WorldShifter::setDonors(const WorldShifter* const* donors, int count) {
  donorCount_ = std::clamp(count, 0, static_cast<int>(donors_.size()));
  for (int i = 0; i < donorCount_; ++i) donors_[static_cast<size_t>(i)] = donors[i];
}

void WorldShifter::process(const float* const* in, float* const* out, const ShiftControl& k) {
  const int64_t base = hopCount_ * kHop;
  for (int i = 0; i < kHop; ++i) {
    const size_t w = static_cast<size_t>(base + i) & mask_;
    float m = 0.f;
    for (int c = 0; c < channels_; ++c) { in_[c][w] = in[c][i]; m += in[c][i]; }
    mid_[w] = m / static_cast<float>(channels_);
  }
  Hop& h = hop(hopCount_);
  h.voiced = k.voiced && k.f0Hz > 0.f;
  h.f0 = std::clamp(k.f0Hz, kMinHz, kMaxHz);
  h.ratio = std::clamp(k.ratio, kMinRatio, std::min(kMaxRatio, kMaxTargetHz / h.f0));
  h.stretch = std::clamp(std::pow(h.ratio, std::clamp(k.formantFollow, 0.f, 1.f)) * std::exp2(k.formantSemis / 12.f), kMinStretch, kMaxStretch);
  ++hopCount_;
  const int64_t now = hopCount_ * kHop;

  // 測る。重い計算が 1 回の呼び出しに集まらないよう、3 段に分けて 1 hop ずつずらす
  for (;;) {
    const double t = static_cast<double>(nextFrame_ * step_ * kHop) + 0.5 * kHop;
    const int later = step_ > 1 ? stage_ * kHop : 0;
    if (t + need_ + later > static_cast<double>(now)) break;
    Frame& f = frame(nextFrame_);
    const Hop* v = voicedNear(nextFrame_ * step_);
    // ざらつきはゆっくりしか変わらないので、1 回おきに測る
    const Frame* last = nextFrame_ % 2 ? &frame(nextFrame_ - 1) : nullptr;
    const bool reuse = last && last->valid;
    if (stage_ == 0) {
      f.valid = f.envSame = f.keyed = false;
      f.donor = nullptr;
      f.index = nextFrame_;
      if (v) {
        f.keyed = true;
        f.keyF0 = v->f0;
        f.keyStretch = v->stretch;
        f.keyReuse = reuse;
        // 先に処理した声が同じ条件で測っていれば、その結果を使う
        for (int d = 0; d < donorCount_ && !f.donor; ++d) {
          const WorldShifter& o = *donors_[static_cast<size_t>(d)];
          const Frame& g = o.frames_[static_cast<size_t>(nextFrame_ & (kFrames - 1))];
          if (o.hopCount_ == hopCount_ && g.index == nextFrame_ && g.keyed && g.keyF0 == f.keyF0 && g.keyStretch == f.keyStretch &&
              g.keyReuse == reuse)
            f.donor = &g;
        }
        if (!f.donor) {
          f.envSame = sameChannels(t, v->f0);
          for (int c = 0; c < (f.envSame ? 1 : channels_); ++c) envelope(in_[c], t, v->f0, v->stretch, f.env[c]);
          if (f.envSame) for (int c = 1; c < channels_; ++c) f.env[c] = f.env[0];
        }
      }
    } else if (stage_ == 1) {
      if (v && !reuse && !f.donor) groupDelay(t, v->f0);
    } else if (f.donor) {
      const Frame& g = *f.donor;
      for (int c = 0; c < channels_; ++c) std::copy(g.env[c].begin(), g.env[c].end(), f.env[c].begin());
      std::copy(g.periodic.begin(), g.periodic.end(), f.periodic.begin());
      std::copy(g.noise.begin(), g.noise.end(), f.noise.begin());
      f.envSame = g.envSame;
      f.valid = g.valid;
    } else if (v) {
      if (reuse) {
        std::copy(last->periodic.begin(), last->periodic.end(), f.periodic.begin());
        std::copy(last->noise.begin(), last->noise.end(), f.noise.begin());
      } else {
        aperiodicity(v->f0, v->stretch, f);
      }
      f.valid = true;
    }
    if (++stage_ == 3) {
      stage_ = 0;
      ++nextFrame_;
    }
  }

  // 作る。音は置いた時刻より n_/2 前から始まる
  const double limit = static_cast<double>(now - latency_ + n_ / 2 + kHop);
  while (next_ < limit) {
    const int64_t at = static_cast<int64_t>(std::floor(next_ / kHop));
    const Hop* v = voicedNear(at);
    if (!v) { next_ = static_cast<double>((at + 1) * kHop); continue; }
    const double period = sr_ / (static_cast<double>(v->f0) * v->ratio);
    addPulse(next_, period);
    next_ += period;
  }
  for (int i = 0; i < kHop; ++i) {
    const size_t r = static_cast<size_t>(now - latency_ - kHop + i) & mask_;
    for (int c = 0; c < channels_; ++c) { out[c][i] = out_[c][r]; out_[c][r] = 0.f; }
  }
}

} // namespace skulpit
