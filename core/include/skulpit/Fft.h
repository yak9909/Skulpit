#pragma once
#include <complex>
#include <vector>

namespace skulpit {

// 2 の冪の長さの実数 FFT。構築時にだけ確保し、forward / inverse では確保しない。
class Fft {
public:
  explicit Fft(int n);
  // in: n 個の実数 → out: n/2+1 個の複素数
  void forward(const float* in, std::complex<float>* out);
  // in: n/2+1 個の複素数 → out: n 個の実数（1/n で正規化済み）
  void inverse(const std::complex<float>* in, float* out);
  int size() const { return n_; }

private:
  void transform(std::complex<float>* data, bool inverse);
  int n_;
  std::vector<std::complex<float>> twiddle_;
  std::vector<int> bitrev_;
  std::vector<std::complex<float>> work_;
};

std::vector<float> hann(int n);  // 周期的な Hann 窓

} // namespace skulpit
