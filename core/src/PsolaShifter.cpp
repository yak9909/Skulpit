#include "skulpit/PsolaShifter.h"

#include <algorithm>
#include <cmath>
#include <numbers>

namespace skulpit {

namespace {
// 0.5 + 0.5 cos(π x)（-1 ≤ x ≤ 1）。粒の窓を毎回 cos で計算すると重いので、表から読む
constexpr int kHannTable = 4096;
const std::array<float, kHannTable + 2>& hannTable() {
  static const auto table = [] {
    std::array<float, kHannTable + 2> t{};
    for (int i = 0; i < kHannTable + 2; ++i) t[static_cast<size_t>(i)] = static_cast<float>(0.5 + 0.5 * std::cos(std::numbers::pi * i / kHannTable));
    return t;
  }();
  return table;
}
float hann(double x) {
  const double p = std::min(std::abs(x), 1.0) * kHannTable;
  const int i = static_cast<int>(p);
  const float f = static_cast<float>(p - i);
  const auto& t = hannTable();
  return t[static_cast<size_t>(i)] + f * (t[static_cast<size_t>(i) + 1] - t[static_cast<size_t>(i)]);
}
constexpr double kAnchorSec = 0.10;   // 区間の頭で、最初の印を決めるまでに待つ長さの標準（最大）
constexpr double kExtendSec = 0.015;  // 声の端の外まで並べ続ける長さ（切り替えの間に音が欠けないように）
constexpr double kSearch = 0.12;      // 次の印を探す幅（周期に対する割合）
constexpr double kMinRatio = 0.125, kMaxRatio = 8.0;  // 高さの比率
constexpr float kMinStretch = 0.25f, kMaxStretch = 4.f;  // 質感の伸び縮み
} // namespace

int PsolaShifter::minLatency(double sr) {
  // 印を決めるまでの待ち＋最も長い周期での、切り出しと重ね合わせの長さ
  return static_cast<int>(std::ceil(sr * (kAnchorSec + kExtendSec + 8.0 / kMinHz))) + 4 * kHop;
}

void PsolaShifter::prepare(double sr, int numChannels, int latency, double anchorSec) {
  sr_ = sr;
  anchorSec_ = std::clamp(anchorSec, 0.0, kAnchorSec);
  channels_ = std::clamp(numChannels, 1, 2);
  latency_ = std::max(latency, 4 * kHop);
  tight_ = latency_ < minLatency(sr);
  guard_ = static_cast<int>(std::ceil(sr / kMinHz * 4.0)) + 8;  // 1 つの粒の片側の最大の長さ
  size_t n = 1;
  while (n < static_cast<size_t>(latency_ + 4 * guard_ + 4 * kHop)) n <<= 1;
  mask_ = n - 1;
  in_.assign(channels_, std::vector<float>(n, 0.f));
  out_.assign(channels_, std::vector<float>(n, 0.f));
  low_.assign(n, 0.f);
  hops_.assign(kHops, Hop{});
  marks_.assign(kMarks, Mark{});
  segments_.assign(kSegments, Segment{});
  backMarks_.assign(static_cast<size_t>(kAnchorSec * kMaxHz * 2) + 8, 0.0);
  // 印を探すための音：60〜1200 Hz だけを残す（1 次の高域通過と 2 次の低域通過）
  filter_.fill(0.f);
  filter_[0] = static_cast<float>(std::exp(-2.0 * std::numbers::pi * 60.0 / sr));
  const double w = std::tan(std::numbers::pi * 1200.0 / sr), q = std::numbers::sqrt2, g = 1.0 / (1.0 + q * w + w * w);
  filter_[1] = static_cast<float>(w * w * g);
  filter_[2] = static_cast<float>(2.0 * (w * w - 1.0) * g);
  filter_[3] = static_cast<float>((1.0 - q * w + w * w) * g);
  reset();
}

void PsolaShifter::reset() {
  for (auto* v : {&in_, &out_}) for (auto& c : *v) std::fill(c.begin(), c.end(), 0.f);
  std::fill(low_.begin(), low_.end(), 0.f);
  std::fill(hops_.begin(), hops_.end(), Hop{});
  std::fill(filter_.begin() + 4, filter_.end(), 0.f);
  hopCount_ = segmentCount_ = trackSeg_ = markCount_ = synthSeg_ = synthMark_ = 0;
  tracking_ = placing_ = false;
  last_ = next_ = 0.0;
}

const PsolaShifter::Hop& PsolaShifter::inside(int64_t seg, double t) {
  const Segment& s = segment(seg);
  const int64_t last = s.last >= 0 ? s.last : hopCount_ - 1;
  return hop(std::clamp(static_cast<int64_t>(std::floor(t / kHop)), s.first, last));
}

double PsolaShifter::period(int64_t seg, double t) { return sr_ / std::clamp(inside(seg, t).f0, kMinHz, kMaxHz); }

double PsolaShifter::follow(double from, double step) {
  if (memo_)
    for (const Memo::Entry& e : memo_->entries)
      if (e.hop == hopCount_ && e.from == from && e.step == step) return e.result;
  const double P = std::abs(step);
  const int range = std::max(2, static_cast<int>(kSearch * P)), half = static_cast<int>(0.5 * P);
  const int64_t a = std::llround(from), b = std::llround(from + step);
  double best = -1e9, left = 0, right = 0, prev = 0;
  int at = 0;
  bool takeRight = false;
  for (int d = -range; d <= range; ++d) {
    double xy = 0, xx = 1e-12, yy = 1e-12;
    for (int i = -half; i < half; ++i) {
      const double u = low_[static_cast<size_t>(a + i) & mask_], v = low_[static_cast<size_t>(b + d + i) & mask_];
      xy += u * v; xx += u * u; yy += v * v;
    }
    const double e = static_cast<double>(d) / range, score = xy / std::sqrt(xx * yy) - 0.15 * e * e;
    if (takeRight) { right = score; takeRight = false; }
    if (score > best) { best = score; at = d; left = prev; right = score; takeRight = d < range; }
    prev = score;
  }
  double off = 0;
  if (at > -range && at < range) {
    const double den = left - 2 * best + right;
    if (std::abs(den) > 1e-12) off = std::clamp(0.5 * (left - right) / den, -0.5, 0.5);
  }
  // from の端数を保つ（丸めの誤差がたまらないように）
  const double result = from + static_cast<double>(b - a) + at + off;
  if (memo_) {
    memo_->entries[memo_->next] = {hopCount_, from, step, result};
    memo_->next = (memo_->next + 1) % memo_->entries.size();
  }
  return result;
}

// 区間の頭で、声が最も強い山を最初の印にし、そこから区間の頭まで戻りながら印を付ける
bool PsolaShifter::startSegment() {
  const Segment& s = segment(trackSeg_);
  const double begin = static_cast<double>(s.first * kHop), now = static_cast<double>(hopCount_ * kHop);
  const bool ended = s.last >= 0;
  const double end = ended ? static_cast<double>((s.last + 1) * kHop) : now;
  const double margin = 1.7 * (anchorSec_ < kAnchorSec ? period(trackSeg_, begin) : sr_ / kMinHz);
  if (!ended && now - begin < anchorSec_ * sr_ + margin) return false;
  const double stop = std::min(end, begin + std::max(anchorSec_ * sr_, 1.0));
  double bestE = -1, centre = begin;
  for (double t = begin; t < stop; t += kHop) {
    const int half = static_cast<int>(0.01 * sr_);
    double e = 0;
    for (int i = -half; i < half; i += 2) {
      const float v = low_[static_cast<size_t>(static_cast<int64_t>(t) + i) & mask_];
      e += v * v;
    }
    if (e > bestE) { bestE = e; centre = t; }
  }
  // 山の向き（上か下か）は、とがっているほうを選ぶ
  const double P = period(trackSeg_, centre);
  double skew = 0;
  for (int i = static_cast<int>(-1.5 * P); i < static_cast<int>(1.5 * P); ++i) {
    const double v = low_[static_cast<size_t>(static_cast<int64_t>(centre) + i) & mask_];
    skew += v * v * v;
  }
  const double sign = skew >= 0 ? 1.0 : -1.0;
  double top = -1e9, anchor = centre;
  for (int i = static_cast<int>(-P / 2); i < static_cast<int>(P / 2); ++i) {
    const int64_t k = static_cast<int64_t>(centre) + i;
    const double v = sign * low_[static_cast<size_t>(k) & mask_];
    if (k >= 0 && v > top) { top = v; anchor = static_cast<double>(k); }
  }
  size_t n = 0;
  for (double t = anchor; n < backMarks_.size();) {
    t = follow(t, -period(trackSeg_, t));
    if (t < begin) break;
    backMarks_[n++] = t;
  }
  while (n > 0) mark(markCount_++) = {backMarks_[--n], trackSeg_};
  mark(markCount_++) = {anchor, trackSeg_};
  last_ = anchor;
  return true;
}

void PsolaShifter::trackMarks() {
  while (trackSeg_ < segmentCount_) {
    if (!tracking_) {
      if (!startSegment()) return;
      tracking_ = true;
    }
    const Segment& s = segment(trackSeg_);
    const double P = period(trackSeg_, last_), now = static_cast<double>(hopCount_ * kHop);
    if (s.last >= 0 && last_ + P >= static_cast<double>((s.last + 1) * kHop)) {
      tracking_ = false;  // この区間は終わり
      ++trackSeg_;
      continue;
    }
    if (last_ + 1.7 * P + 4 >= now) return;  // まだ先の音が足りない
    last_ = follow(last_, P);
    mark(markCount_++) = {last_, trackSeg_};
  }
}

void PsolaShifter::addGrain(double at, double source, double radius, double stretch, float gain) {
  const double h = radius / stretch;
  const int64_t a = static_cast<int64_t>(std::ceil(at - h)), b = static_cast<int64_t>(std::floor(at + h));
  const int64_t ready = hopCount_ * kHop - latency_;  // これより前はもう出力した
  for (int64_t n = std::max(a, ready - kHop); n <= b; ++n) {
    const double u = (static_cast<double>(n) - at) * stretch, t = source + u;
    const float w = gain * hann(u / radius);
    const int64_t i = static_cast<int64_t>(std::floor(t));
    const float f = static_cast<float>(t - static_cast<double>(i));
    for (int c = 0; c < channels_; ++c) {
      const auto& x = in_[c];
      const float p = x[static_cast<size_t>(i - 1) & mask_], q = x[static_cast<size_t>(i) & mask_],
                  r = x[static_cast<size_t>(i + 1) & mask_], s = x[static_cast<size_t>(i + 2) & mask_];
      const float v = q + 0.5f * f * (r - p + f * (2 * p - 5 * q + 4 * r - s + f * (3 * (q - r) + s - p)));
      out_[c][static_cast<size_t>(n) & mask_] += w * v;
    }
  }
}

void PsolaShifter::synthesize() {
  // この呼び出しで出す音（outEnd まで）にかかる粒を、全部置いておく
  const double outEnd = static_cast<double>(hopCount_ * kHop - latency_);
  while (synthSeg_ < segmentCount_) {
    if (synthMark_ >= markCount_ && !(synthSeg_ < trackSeg_)) return;
    if (!placing_) {
      while (synthMark_ < markCount_ && mark(synthMark_).segment < synthSeg_) ++synthMark_;
      if (synthMark_ >= markCount_ || mark(synthMark_).segment != synthSeg_) {
        if (synthSeg_ < trackSeg_) { ++synthSeg_; continue; }  // 印の無い区間
        return;
      }
      next_ = mark(synthMark_).t;
      const double begin = static_cast<double>(segment(synthSeg_).first * kHop) - kExtendSec * sr_;
      for (;;) {  // 端の少し外から始める
        const Hop& h = inside(synthSeg_, next_);
        const double T = sr_ / (std::clamp(h.f0, kMinHz, kMaxHz) * h.ratio);
        if (next_ - T < begin) break;
        next_ -= T;
      }
      placing_ = true;
    }
    const Segment& s = segment(synthSeg_);
    if (s.last >= 0 && next_ >= static_cast<double>((s.last + 1) * kHop) + kExtendSec * sr_) {
      placing_ = false;
      ++synthSeg_;
      continue;
    }
    if (next_ > outEnd + guard_) return;
    const Hop& h = inside(synthSeg_, next_);
    const double now = static_cast<double>(hopCount_ * kHop), reach = sr_ / std::clamp(h.f0, kMinHz, kMaxHz);
    // 遅れが短いときは、この粒がかかる音を出す直前まで待つ（先の音が多く届いてから、いちばん近い周期を選ぶため）
    if (tight_ && next_ - reach / h.stretch > outEnd + kHop) return;
    while (synthMark_ + 1 < markCount_ && mark(synthMark_ + 1).segment == synthSeg_ &&
           std::abs(mark(synthMark_ + 1).t - next_) <= std::abs(mark(synthMark_).t - next_))
      ++synthMark_;
    const double P = sr_ / std::clamp(h.f0, kMinHz, kMaxHz), T = P / h.ratio;
    double source = mark(synthMark_).t;
    // まだ届いていない音に掛かるなら、1 周期ずつ前の音を使う
    while (tight_ && source + reach + 3 > now) source -= reach;
    // 端の外では、最後の印から周期ごとに延ばした位置を使う
    while (next_ - source > 0.75 * P && source + 2.1 * P < static_cast<double>(hopCount_ * kHop)) source += P;
    while (source - next_ > 0.75 * P && source - 2.1 * P > 0) source -= P;
    const double stretch = h.stretch, half = P / stretch;
    // 粒が密に重なる分の音量をそろえる
    const float gain = T < half ? static_cast<float>(std::sqrt(T / half)) : 1.f;
    addGrain(next_, source, P, stretch, gain);
    next_ += T;
  }
}

void PsolaShifter::process(const float* const* in, float* const* out, const ShiftControl& k) {
  const int64_t base = hopCount_ * kHop;
  for (int i = 0; i < kHop; ++i) {
    const size_t w = static_cast<size_t>(base + i) & mask_;
    float m = 0.f;
    for (int c = 0; c < channels_; ++c) { in_[c][w] = in[c][i]; m += in[c][i]; }
    auto& f = filter_;
    const float hp = m - f[4] + f[0] * f[5];
    f[4] = m;
    f[5] = hp;
    const float y = f[1] * hp + f[6];
    f[6] = 2.f * f[1] * hp - f[2] * y + f[7];
    f[7] = f[1] * hp - f[3] * y;
    low_[w] = y;
  }
  Hop& h = hop(hopCount_);
  h.voiced = k.voiced && k.f0Hz > 0.f;
  h.f0 = k.f0Hz;
  h.ratio = static_cast<float>(std::clamp<double>(k.ratio, kMinRatio, kMaxRatio));
  h.stretch = std::clamp(std::pow(h.ratio, std::clamp(k.formantFollow, 0.f, 1.f)) * std::exp2(k.formantSemis / 12.f),
                         kMinStretch, kMaxStretch);
  const bool open = segmentCount_ > 0 && segment(segmentCount_ - 1).last < 0;
  if (h.voiced && !open) segment(segmentCount_++) = {hopCount_, -1};
  if (!h.voiced && open) segment(segmentCount_ - 1).last = hopCount_ - 1;
  ++hopCount_;

  trackMarks();
  synthesize();
  const int64_t start = hopCount_ * kHop - latency_ - kHop;
  for (int i = 0; i < kHop; ++i) {
    const size_t r = static_cast<size_t>(start + i) & mask_;
    for (int c = 0; c < channels_; ++c) { out[c][i] = out_[c][r]; out_[c][r] = 0.f; }
  }
}

} // namespace skulpit
