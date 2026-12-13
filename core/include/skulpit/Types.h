#pragma once
#include <cmath>
#include <cstdint>

namespace skulpit {

// ピッチの候補。score は 0..1 で、大きいほどもっともらしい。
struct PitchCandidate { float f0Hz = 0.f; float score = 0.f; };

// 1 フレームの検出結果。f0Hz = 0 は無声。
struct PitchFrame { float f0Hz = 0.f; float voicedProb = 0.f; float confidence = 0.f; };

enum class FormantMode { None, Cepstrum, Lpc, TrueEnvelope };
// 音の高さの動かし方。Stretch＝周波数に分けて動かす、Psola＝波を 1 周期ずつ並べ直す、
// World＝声を測って新しく作り直す
enum class ShiftMode { Stretch, Psola, World };
enum class NoMidiMode { Scale, Bypass };
enum class TargetSource { Midi, Scale, Sine, Fixed };

// MIDI の出来事。value はピッチベンドの量（-1..1）
struct NoteEvent {
  enum class Type { On, Off, AllOff, Bend };
  Type type = Type::AllOff;
  int note = 0;
  float value = 0.f;
};

// シフト部品に渡す、ある時刻の指示
struct ShiftControl {
  float ratio = 1.f;          // 高さの比率
  float f0Hz = 0.f;           // 元の声の高さ
  bool voiced = false;        // 声の区間か
  float formantFollow = 0.f;  // 声の質感を高さと一緒に動かす割合（0 = 保つ、1 = 一緒に動く）
  float formantSemis = 0.f;   // 声の質感をさらにずらす量
};

struct Params {
  ShiftMode shiftMode = ShiftMode::Psola;
  float voiceStrength = 0.5f;      // 0..1 声として扱う強さ。0.5 が標準
  float keepInflection = 0.0f;     // 0..1 抑揚を残す量
  float retuneMs = 20.0f;          // 目標へ移る時間
  int   octaveShift = 0;           // -2..+2
  FormantMode formantMode = FormantMode::TrueEnvelope;
  float formantShiftSemis = 0.0f;  // -12..+12
  float formantFollow = 0.0f;      // 0..1 声の質感を高さと一緒に動かす割合（formantMode が None なら 1 とみなす）
  float noiseSync = 0.7f;          // 0..1 声以外を周期になじませる量（いまの方式では使わない）
  float voiceGainDb = 0.0f;         // 動かした声の音量
  float residualGainDb = 0.0f;      // 動かさない音（サ行・息・雑音）の音量
  bool limiter = true;             // 動かした音が 0 dBFS を超えないようにする（元の音は変えない）
  NoMidiMode noMidiMode = NoMidiMode::Scale;
  int   scaleRoot = 0;             // 0 = C
  uint16_t scaleMask = 0x0FFF;     // 12 ビット。0x0FFF = クロマチック、0x0AB5 = メジャー
  float pitchBendRangeSemis = 2.0f;
  bool operator==(const Params&) const = default;
  float sibilanceGainDb = 0.0f;    // サ行などの高い雑音の音量（residualGainDb に重ねて掛かる）
  // ビブラート：ノートの中で声が始まって vibratoDelayMs たってから、±vibratoSemis 半音で揺らす
  float vibratoSemis = 0.0f, vibratoHz = 5.5f, vibratoDelayMs = 300.0f;
  // しゃくり：ノートの頭を scoopSemis 半音下から始め、scoopMs かけて目標へ上げる
  float scoopSemis = 0.0f, scoopMs = 120.0f;
  bool chords = true;              // ポリ：同時に押されたノートを全部鳴らす。false ならモノ（最後に押したノート）
  bool legato = false;             // モノで、ノートが重なって移るときは、しゃくりとビブラートを最初からやり直さない
};

// 解析の刻み（入力のサンプルレートでのサンプル数）
constexpr int kHop = 128;
// 和音で同時に鳴らせる数
constexpr int kVoices = 16;

inline float hzToMidi(float hz) { return 69.f + 12.f * std::log2(hz / 440.f); }
inline float midiToHz(float note) { return 440.f * std::exp2((note - 69.f) / 12.f); }

} // namespace skulpit
