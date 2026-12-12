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
  for (int half = 1; half < h; half *= 2)
    for (int j = 0; j < half; ++j) {
      stageRe_.push_back(twiddle_[static_cast<size_t>(j) * (n / (2 * half))].real());
      stageIm_.push_back(twiddle_[static_cast<size_t>(j) * (n / (2 * half))].imag());
    }
  re_.resize(h);
  im_.resize(h);
}

// 長さ n/2 の複素 FFT。並べ替え済みの re, im をその場で変換する。
// 逆変換は re と im を入れ替えて渡す。実部と虚部を別の配列にして、まとめて計算（SIMD）できるようにしている。
void Fft::transform(float* re, float* im) {
  const int h = n_ / 2;
  const float *wr = stageRe_.data(), *wi = stageIm_.data();
  int first = 1;
  if (h >= 4) {  // 最初の 2 段は回転因子が 1 と -i だけなので、まとめて済ませる
    for (int i = 0; i < h; i += 4) {
      float* r = re + i;
      float* q = im + i;
      const float ar = r[0] + r[1], ai = q[0] + q[1], br = r[0] - r[1], bi = q[0] - q[1];
      const float cr = r[2] + r[3], ci = q[2] + q[3], dr = r[2] - r[3], di = q[2] - q[3];
      r[0] = ar + cr; q[0] = ai + ci;
      r[2] = ar - cr; q[2] = ai - ci;
      r[1] = br + di; q[1] = bi - dr;
      r[3] = br - di; q[3] = bi + dr;
    }
    first = 4;
    wr += 3;
    wi += 3;
  }
  for (int half = first; half < h; half *= 2) {
    for (int i = 0; i < h; i += 2 * half) {
      float* __restrict ar = re + i;
      float* __restrict ai = im + i;
      float* __restrict br = re + i + half;
      float* __restrict bi = im + i + half;
      for (int j = 0; j < half; ++j) {
        const float vr = br[j] * wr[j] - bi[j] * wi[j];
        const float vi = br[j] * wi[j] + bi[j] * wr[j];
        br[j] = ar[j] - vr;
        bi[j] = ai[j] - vi;
        ar[j] += vr;
        ai[j] += vi;
      }
    }
    wr += half;
    wi += half;
  }
}

void Fft::forward(const float* in, std::complex<float>* out) {
  const int h = n_ / 2;
  for (int i = 0; i < h; ++i) {
    re_[i] = in[2 * bitrev_[i]];
    im_[i] = in[2 * bitrev_[i] + 1];
  }
  transform(re_.data(), im_.data());
  // 偶数と奇数の系列に分け直して組み合わせる
  for (int k = 0; k <= h; ++k) {
    const int a = k & (h - 1), b = (h - k) & (h - 1);
    const float er = 0.5f * (re_[a] + re_[b]), ei = 0.5f * (im_[a] - im_[b]);
    const float odr = 0.5f * (im_[a] + im_[b]), odi = 0.5f * (re_[b] - re_[a]);
    const float wr = twiddle_[k].real(), wi = twiddle_[k].imag();
    out[k] = {er + wr * odr - wi * odi, ei + wr * odi + wi * odr};
  }
}

void Fft::inverse(const std::complex<float>* in, float* out) {
  const int h = n_ / 2;
  for (int i = 0; i < h; ++i) {
    const int k = bitrev_[i];
    const float ar = in[k].real(), ai = in[k].imag(), br = in[h - k].real(), bi = -in[h - k].imag();
    const float dr = 0.5f * (ar - br), di = 0.5f * (ai - bi);
    const float wr = twiddle_[k].real(), wi = -twiddle_[k].imag();
    re_[i] = 0.5f * (ar + br) - (dr * wi + di * wr);
    im_[i] = 0.5f * (ai + bi) + (dr * wr - di * wi);
  }
  transform(im_.data(), re_.data());
  const float s = 1.0f / static_cast<float>(h);
  for (int i = 0; i < h; ++i) {
    out[2 * i] = re_[i] * s;
    out[2 * i + 1] = im_[i] * s;
  }
}

std::vector<float> hann(int n) {
  std::vector<float> w(n);
  for (int i = 0; i < n; ++i)
    w[i] = static_cast<float>(0.5 - 0.5 * std::cos(2.0 * std::numbers::pi * i / n));
  return w;
}

} // namespace skulpit
