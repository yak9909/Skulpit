#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <catch2/catch_test_macros.hpp>
#include <chrono>
#include <cmath>
#include <vector>

#include "TestSignals.h"
#include "skulpit/Engine.h"
#include "skulpit/OnnxDetector.h"
#include "skulpit/OnnxRuntime.h"
#include "skulpit/YinDetector.h"

using namespace skulpit;

namespace {
constexpr double kSr = 48000;

// 信号を流し、各 hop の出力（遅れを差し引いた時刻に並べ直したもの）を返す。
std::vector<float> runOnnx(const std::vector<float>& x, bool gate = true, double sr = kSr) {
  OnnxDetector d;
  REQUIRE(d.load(SKULPIT_MODEL_PATH));
  d.prepare(sr);
  const int lat = d.latencySamples();
  std::vector<float> padded = x;
  padded.resize(x.size() + lat + kHop, 0.f);
  std::vector<float> f0;
  for (size_t i = 0; i + kHop <= padded.size(); i += kHop) {
    PitchCandidate c[1]; int n = 0; float aper = 1.f;
    d.push(padded.data() + i, c, 1, n, aper);
    f0.push_back(n > 0 && (!gate || aper < 0.5f) ? c[0].f0Hz : 0.f);
  }
  const int shift = lat / kHop;
  return std::vector<float>(f0.begin() + shift, f0.end());
}

int grossErrors(const std::vector<float>& f0, double truth, int from, int to) {
  int bad = 0;
  for (int i = from; i < to; ++i)
    if (std::abs(f0[i] - truth) > 0.2 * truth) ++bad;
  return bad;
}
} // namespace

TEST_CASE("onnx_uses_own_runtime") {
  // Windows の持つ同じ名前の DLL が先に読み込まれていても、隣に置いた自分の版を使う
  const HMODULE other = LoadLibraryW(L"C:\\Windows\\System32\\onnxruntime.dll");
  OnnxDetector d;
  REQUIRE(d.load(SKULPIT_MODEL_PATH));
  INFO("other " << (other != nullptr) << " using " << onnxRuntimePath().string());
  CHECK(std::filesystem::equivalent(onnxRuntimePath(), moduleFolder() / "onnxruntime.dll"));
}

TEST_CASE("onnx_missing_runtime_falls_back") {
  CHECK(!initOnnxRuntime(moduleFolder() / "no_such_folder" / "onnxruntime.dll"));
  CHECK(!initOnnxRuntime(SKULPIT_MODEL_PATH));  // DLL でないファイル
  CHECK(onnxRuntimePath().empty());
  OnnxDetector d;  // DLL を読む前に作っても落ちない
  CHECK(!d.loaded());
}

TEST_CASE("engine_prepare_reuses_model") {
  Engine e;
  e.prepare(48000, 512, 1, SKULPIT_MODEL_PATH);
  e.prepare(44100, 512, 2, SKULPIT_MODEL_PATH);
  CHECK(e.usingModel());
  CHECK(e.modelLoads() == 1);
}

TEST_CASE("onnx_vowel") {
  for (double f : {100.0, 200.0, 400.0}) {
    auto f0 = runOnnx(testsig::vowel(kSr, f, 1.5));
    for (int i = 100; i < 400; i += 10) {
      INFO("f0 = " << f << " frame " << i << " got " << f0[i]);
      REQUIRE(std::abs(f0[i] - f) <= 0.02 * f);
    }
  }
}

TEST_CASE("onnx_alignment_follows_glide") {
  // 100→400 Hz のグライドで、遅れの補正が合っていれば推定値が真値の ±3% に入る。
  // 純音はモデルの「有声らしさ」が低めに出るので、ここでは有声の判定で落とさない。
  const double sec = 2.0;
  auto x = testsig::glide(kSr, 100, 400, sec);
  auto f0 = runOnnx(x, false);
  const int frames = static_cast<int>(sec * kSr / kHop);
  for (int i = frames / 10; i < frames * 9 / 10; i += 20) {
    const double t = (i * kHop + kHop / 2.0) / (sec * kSr);
    const double truth = 100.0 * std::pow(4.0, t);
    INFO("frame " << i << " truth " << truth << " got " << f0[i]);
    REQUIRE(std::abs(f0[i] - truth) <= 0.03 * truth);
  }
}

TEST_CASE("onnx_noisy_vowel_beats_yin") {
  auto x = testsig::vowel(kSr, 150, 1.5);
  double ps = 0;
  for (float v : x) ps += v * v;
  const float amp = static_cast<float>(std::sqrt(3.0 * ps / x.size() / std::pow(10.0, 0.5)));
  auto noise = testsig::whiteNoise(static_cast<int>(x.size()), amp, 3);
  for (size_t i = 0; i < x.size(); ++i) x[i] += noise[i];

  auto onnx = runOnnx(x);
  YinDetector y;
  y.prepare(kSr);
  std::vector<float> yin;
  for (int i = 0; i + y.frameLength() < static_cast<int>(x.size()); i += kHop) {
    PitchCandidate c[5]; int n = 0; float aper = 1.f;
    y.analyze(x.data() + i, c, 5, n, aper);
    yin.push_back(n > 0 ? c[0].f0Hz : 0.f);
  }
  const int on = grossErrors(onnx, 150, 100, 200), yn = grossErrors(yin, 150, 100, 200);
  INFO("onnx " << on << " yin " << yn);
  REQUIRE(on <= yn);
}

TEST_CASE("onnx_silence_skips_model") {
  // 無音の間は推論しない。その後の声は、いつもどおり検出できる
  OnnxDetector d;
  REQUIRE(d.load(SKULPIT_MODEL_PATH));
  d.prepare(kSr);
  auto x = testsig::vowel(kSr, 200, 2.0);
  x.insert(x.begin(), static_cast<size_t>(5 * kSr), 0.f);
  int runsInSilence = -1, found = 0, frames = 0;
  for (size_t i = 0; i + kHop <= x.size(); i += kHop) {
    PitchCandidate c[1]; int n = 0; float aper = 1.f;
    d.push(x.data() + i, c, 1, n, aper);
    const double t = (static_cast<double>(i) - d.latencySamples()) / kSr;
    if (i < 5 * kSr) { runsInSilence = d.runCount(); CHECK((n == 0 || c[0].f0Hz == 0.f)); }
    if (t > 5.1) { ++frames; found += n > 0 && std::abs(c[0].f0Hz - 200) < 4; }
  }
  INFO("runs " << runsInSilence << " found " << found << " of " << frames);
  CHECK(runsInSilence <= 2);
  CHECK(found > 0.95 * frames);
}

TEST_CASE("onnx_frame_time") {
#ifdef NDEBUG
  OnnxDetector d;
  REQUIRE(d.load(SKULPIT_MODEL_PATH));
  d.prepare(kSr);
  auto x = testsig::vowel(kSr, 200, 3.0);
  const auto t0 = std::chrono::steady_clock::now();
  int hops = 0;
  for (size_t i = 0; i + kHop <= x.size(); i += kHop, ++hops) {
    PitchCandidate c[1]; int n = 0; float aper = 1.f;
    d.push(x.data() + i, c, 1, n, aper);
  }
  const double sec = std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count();
  REQUIRE(sec / hops < 0.25 * kHop / kSr);
#endif
}

