#include "skulpit/Fft.h"

#include <cassert>
#include <cmath>
#include <numbers>

namespace skulpit {

// n 点の実数 FFT を、n/2 点の複素 FFT 1 回で計算する。
Fft::Fft(int n) : n_(n) {
  assert(n >= 4 && (n & (n - 1)) == 0);
  const int h = n / 2;
  twiddle_.resize(n);
  for (int k = 0; k < n; ++k) {
    const double a = -2.0 * std::numbers::pi * k / n;
    twiddle_[k] = {static_cast<float>(std::cos(a)), static_cast<float>(std::sin(a))};
  }
  bitrev_.resize(h);
  int bits = 0;
  while ((1 << bits) < h) ++bits;
  for (int i = 0; i < h; ++i) {
    int r = 0;
    for (int b = 0; b < bits; ++b)
      if (i & (1 << b)) r |= 1 << (bits - 1 - b);
    bitrev_[i] = r;
  }
  work_.resize(h);
}

// 長さ n/2 の複素 FFT（その場で）。回転因子は長さ n の表を 2 刻みで使う。
void Fft::transform(std::complex<float>* d, bool inv) {
  const int h = n_ / 2;
  for (int i = 0; i < h; ++i)
    if (i < bitrev_[i]) std::swap(d[i], d[bitrev_[i]]);
  // std::complex の掛け算は遅いので、実部と虚部を直接計算する
  float* x = reinterpret_cast<float*>(d);
  const float* tw = reinterpret_cast<const float*>(twiddle_.data());
  const float sign = inv ? -1.f : 1.f;
  for (int len = 2; len <= h; len <<= 1) {
    const int step = n_ / len;  // 長さ n の表での刻み
    const int half = len / 2;
    for (int j = 0; j < half; ++j) {
      const float wr = tw[2 * j * step], wi = sign * tw[2 * j * step + 1];
      for (int i = j; i < h; i += len) {
        float* a = x + 2 * i;
        float* b = x + 2 * (i + half);
        const float vr = b[0] * wr - b[1] * wi;
        const float vi = b[0] * wi + b[1] * wr;
        b[0] = a[0] - vr;
        b[1] = a[1] - vi;
        a[0] += vr;
        a[1] += vi;
      }
    }
  }
}

void Fft::forward(const float* in, std::complex<float>* out) {
  const int h = n_ / 2;
  for (int i = 0; i < h; ++i) work_[i] = {in[2 * i], in[2 * i + 1]};
  transform(work_.data(), false);
  // 偶数と奇数の系列に分け直して組み合わせる
  for (int k = 0; k <= h; ++k) {
    const std::complex<float> zk = work_[k % h];
    const std::complex<float> zn = std::conj(work_[(h - k) % h]);
    const std::complex<float> even = 0.5f * (zk + zn);
    const std::complex<float> odd = std::complex<float>(0.f, -0.5f) * (zk - zn);
    out[k] = even + twiddle_[k % n_] * odd;
  }
}

void Fft::inverse(const std::complex<float>* in, float* out) {
  const int h = n_ / 2;
  for (int k = 0; k < h; ++k) {
    const std::complex<float> a = in[k];
    const std::complex<float> b = std::conj(in[h - k]);
    const std::complex<float> even = 0.5f * (a + b);
    const std::complex<float> odd = 0.5f * (a - b) * std::conj(twiddle_[k]);
    work_[k] = even + std::complex<float>(0.f, 1.f) * odd;
  }
  transform(work_.data(), true);
  const float s = 1.0f / static_cast<float>(h);
  for (int i = 0; i < h; ++i) {
    out[2 * i] = work_[i].real() * s;
    out[2 * i + 1] = work_[i].imag() * s;
  }
}

std::vector<float> hann(int n) {
  std::vector<float> w(n);
  for (int i = 0; i < n; ++i)
    w[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / n));
  return w;
}

} // namespace skulpit
