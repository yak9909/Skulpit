#pragma once
#include <cmath>
#include <cstdint>

namespace skulpit {

// ピッチの候補。score は 0..1 で、大きいほどもっともらしい。
struct PitchCandidate { float f0Hz = 0.f; float score = 0.f; };

// 1 フレームの検出結果。f0Hz = 0 は無声。
struct PitchFrame { float f0Hz = 0.f; float voicedProb = 0.f; float confidence = 0.f; };

enum class FormantMode { None, Cepstrum, Lpc, TrueEnvelope };
enum class NoMidiMode { Scale, Bypass };
enum class TargetSource { Midi, Scale, Sine, Fixed };

struct Params {
  float voiceStrength = 0.5f;      // 0..1 声として扱う強さ
  float keepInflection = 0.0f;     // 0..1 抑揚を残す量
  float retuneMs = 20.0f;          // 目標へ移る時間
  int   octaveShift = 0;           // -2..+2
  FormantMode formantMode = FormantMode::TrueEnvelope;
  float formantShiftSemis = 0.0f;  // -12..+12
  float formantFollow = 0.0f;      // 0..1 F0 に少し追従させる量
  float noiseSync = 0.7f;          // 0..1 声以外を周期になじませる量
  float voiceGainDb = 0.0f, residualGainDb = 0.0f;
  NoMidiMode noMidiMode = NoMidiMode::Scale;
  int   scaleRoot = 0;             // 0 = C
  uint16_t scaleMask = 0x0FFF;     // 12 ビット。0x0FFF = クロマチック、0x0AB5 = メジャー
  float pitchBendRangeSemis = 2.0f;
};

// 解析の刻み（入力のサンプルレートでのサンプル数）
constexpr int kHop = 128;

inline float hzToMidi(float hz) { return 69.f + 12.f * std::log2(hz / 440.f); }
inline float midiToHz(float note) { return 440.f * std::exp2((note - 69.f) / 12.f); }

} // namespace skulpit
