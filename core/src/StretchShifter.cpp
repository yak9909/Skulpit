#include "skulpit/StretchShifter.h"

#include <signalsmith-stretch/signalsmith-stretch.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <numbers>
#include <vector>

namespace skulpit {

namespace {
constexpr int kZeros = 16;      // 読み取りの補間（窓付き sinc）の片側の長さ
constexpr int kPhases = 256;    // 補間の表の細かさ
constexpr int kHopRing = 1024;  // hop ごとの情報の履歴
} // namespace

// t：元の時間。u：読む速さを変えたあとの時間。比率 r の区間では、u が 1 進むと t が r 進む。
struct StretchShifter::Impl {
  struct Hop { double u = 0.0; float ratio = 1.f, f0 = 0.f, formant = 1.f; };  // u は hop の頭の時刻。formant は質感の補正

  signalsmith::stretch::SignalsmithStretch<float> stretch{1L};  // 乱数の種を固定し、書き出すたびに同じ音にする
  double sr = 48000;
  int channels = 1;
  int look = 0;        // 先読み（hop）。比率 kMaxRatio でも窓の半分を先に読める長さ
  int64_t hop = 0;     // 次に入る hop の番号
  double uEnd = 0.0;   // 入った分の終わりの u
  int64_t fed = 0;     // Signalsmith に渡した u の数（番号）
  int64_t readHop = 0; // 読み取り中の hop
  std::vector<std::vector<float>> ring, warped;
  std::vector<Hop> hops;
  std::vector<float> table;

  Hop& at(int64_t h) { return hops[static_cast<size_t>(h & (kHopRing - 1))]; }

  void buildTable() {
    table.resize(static_cast<size_t>(kZeros) * kPhases + 2);
    for (size_t i = 0; i < table.size(); ++i) {
      const double x = static_cast<double>(i) / kPhases;
      if (x >= kZeros) { table[i] = 0.f; continue; }
      const double px = std::numbers::pi * x, c = std::cos(0.5 * px / kZeros);
      table[i] = static_cast<float>((x < 1e-9 ? 1.0 : std::sin(px) / px) * c * c);
    }
  }

  // 時刻 t の音を読む。速く読むとき（ratio > 1）は、折り返しが出ないよう高域を落とす
  void read(double t, float ratio, int index) {
    const float cut = ratio > 1.f ? 1.f / ratio : 1.f;
    const double reach = kZeros / cut;
    const int64_t a = static_cast<int64_t>(std::ceil(t - reach)), b = static_cast<int64_t>(std::floor(t + reach));
    float acc[2] = {0.f, 0.f};
    const size_t mask = ring[0].size() - 1;
    for (int64_t i = a; i <= b; ++i) {
      const float p = static_cast<float>(std::abs(static_cast<double>(i) - t)) * cut * kPhases;
      const int k = std::min(static_cast<int>(p), kZeros * kPhases);
      const float w = table[k] + (p - k) * (table[k + 1] - table[k]);
      for (int c = 0; c < channels; ++c) acc[c] += w * ring[c][static_cast<size_t>(i) & mask];
    }
    for (int c = 0; c < channels; ++c) warped[c][index] = acc[c] * cut;
  }
};

StretchShifter::StretchShifter() : impl_(std::make_unique<Impl>()) {}
StretchShifter::~StretchShifter() = default;
StretchShifter::StretchShifter(StretchShifter&&) noexcept = default;
StretchShifter& StretchShifter::operator=(StretchShifter&&) noexcept = default;

void StretchShifter::prepare(double sr, int numChannels) {
  Impl& m = *impl_;
  m.sr = sr;
  m.channels = std::clamp(numChannels, 1, 2);
  m.stretch.presetDefault(m.channels, static_cast<float>(sr), true);  // 重い計算を 1 回の呼び出しに集めず、分けて行う
  m.stretch.setTransposeFactor(1.f);  // 高さは読む速さで動かし済み
  const double need = (m.stretch.inputLatency() + 1) * kMaxRatio + kZeros * kMaxRatio + 2;
  m.look = static_cast<int>(std::ceil(need / kHop));
  size_t n = 1;
  while (n < static_cast<size_t>((m.look + 4) * kHop + 4 * kZeros * kMaxRatio)) n <<= 1;
  m.ring.assign(m.channels, std::vector<float>(n, 0.f));
  m.warped.assign(m.channels, std::vector<float>(static_cast<size_t>(kHop / kMinRatio) + 4, 0.f));
  m.hops.assign(kHopRing, Impl::Hop{});
  m.buildTable();
  reset();
}

void StretchShifter::reset() {
  Impl& m = *impl_;
  m.stretch.reset();
  for (auto& r : m.ring) std::fill(r.begin(), r.end(), 0.f);
  // 始まりより前は、比率 1 の無音が続いていたとみなす
  for (int64_t h = -kHopRing; h < 0; ++h) m.at(h) = {static_cast<double>(h * kHop), 1.f, 0.f, 1.f};
  m.hop = 0;
  m.uEnd = 0.0;
  m.fed = static_cast<int64_t>(-m.look) * kHop + m.stretch.inputLatency();
  m.readHop = -m.look;
}

int StretchShifter::latencySamples() const { return impl_->look * kHop + impl_->stretch.outputLatency(); }

void StretchShifter::process(const float* const* in, float* const* out, const ShiftControl& k) {
  Impl& m = *impl_;
  const float ratio = std::clamp(k.ratio, kMinRatio, kMaxRatio);
  const size_t mask = m.ring[0].size() - 1;
  for (int c = 0; c < m.channels; ++c)
    for (int i = 0; i < kHop; ++i) m.ring[c][static_cast<size_t>(m.hop * kHop + i) & mask] = in[c][i];
  // 速さを変えると声の質感も ratio 倍に動くので、追従させない分だけ逆に戻す
  const float formant = std::pow(ratio, std::clamp(k.formantFollow, 0.f, 1.f) - 1.f) * std::exp2(k.formantSemis / 12.f);
  m.at(m.hop) = {m.uEnd, ratio, k.f0Hz, formant};
  m.uEnd += kHop / static_cast<double>(ratio);

  // 窓の中心が hop c の終わりに来るところまで、速さを変えて読む
  const int64_t c = m.hop - m.look;
  const double centre = m.at(c + 1).u;
  const int64_t to = static_cast<int64_t>(std::floor(centre)) + m.stretch.inputLatency();
  int n = 0;
  const int cap = static_cast<int>(m.warped[0].size());
  for (; m.fed < to && n < cap; ++m.fed, ++n) {
    const double u = static_cast<double>(m.fed);
    while (m.readHop < m.hop && m.at(m.readHop + 1).u <= u) ++m.readHop;
    const Impl::Hop& h = m.at(m.readHop);
    m.read(static_cast<double>(m.readHop * kHop) + (u - h.u) * h.ratio, h.ratio, n);
  }

  const Impl::Hop& hc = m.at(c);
  m.stretch.setFormantFactor(hc.formant, false);
  m.stretch.setFormantBase(static_cast<float>(hc.f0 * hc.ratio / m.sr));  // サンプルレートに対する比で渡す
  float* w[2] = {m.warped[0].data(), m.warped[m.channels - 1].data()};
  m.stretch.process(w, n, out, kHop);
  ++m.hop;
}

} // namespace skulpit
