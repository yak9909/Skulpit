#pragma once
#include <array>
#include <cstdint>
#include <vector>

namespace testsig {

std::vector<float> sine(double sr, double hz, double sec, float amp = 0.5f);
// パルス列を 3 つの共振で色付けした合成母音
std::vector<float> vowel(double sr, double f0Hz, double sec,
                         std::array<double, 3> formantsHz = {700, 1220, 2600});
// 1 ms ごとの F0 の並びから作る合成母音
std::vector<float> vowelContour(double sr, const std::vector<float>& f0PerMs,
                                std::array<double, 3> formantsHz = {700, 1220, 2600});
std::vector<float> glide(double sr, double hz0, double hz1, double sec);
std::vector<float> whiteNoise(int n, float amp, uint32_t seed);
// 自己相関による試験用の F0 推定
double estimateF0(const std::vector<float>& x, double sr, int start, int len);

} // namespace testsig
